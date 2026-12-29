/*
 * korra-hwd — Event-driven hardware daemon for WD My Passport Wireless SSD (KORRA)
 *
 * Replaces stock mcu_daemon + polling bash scripts with a single low-memory
 * poll()-based C daemon communicating with the STM32F0 MCU over /dev/ttyS1,
 * system LED sysfs, and a local Unix domain control socket (/run/korra-hwd.sock).
 *
 * Copyright (c) 2026 Ruslan K. (MIT License)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <sched.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define KORRA_HWD_DEFAULT_UART   "/dev/ttyS1"
#define KORRA_HWD_DEFAULT_SOCK   "/run/korra-hwd.sock"
#define KORRA_HWD_DEFAULT_STATE  "/run/korra-hwd.json"

#define MCU_RX_HDR   0xA0
#define MCU_TX_HDR   0xB0
#define MCU_ACK_BYTE 0xEE
#define MCU_NAK_BYTE 0xEA

/* Verified TX command IDs */
#define MCU_CMD_GET_VERSION      0x01
#define MCU_CMD_FW_UPG_START     0x0A
#define MCU_CMD_FW_UPG_STOP      0x0B
#define MCU_CMD_GET_BATTERY      0x0C
#define MCU_CMD_DEBUG_CTRL       0x0F
#define MCU_CMD_SD_RW_LED        0x12
#define MCU_CMD_NAS_MODE_ACK     0x15
#define MCU_CMD_NET_LED          0x18
#define MCU_CMD_SW_POWEROFF      0x19
#define MCU_CMD_DAS_LOCK         0x1D
#define MCU_CMD_GET_DAS_LOCK     0x1E
#define MCU_CMD_SOC_RESET        0x1F
#define MCU_CMD_GET_CYCLES       0x20
#define MCU_CMD_STANDBY_ENTER    0x25
#define MCU_CMD_STANDBY_EXIT     0x26
#define MCU_CMD_RECOVERY_LED     0x27
#define MCU_CMD_GET_CHEM_ID      0x28
#define MCU_CMD_USB_HOST_NOTICE  0x29
#define MCU_CMD_SYNC_PROGRESS    0x2A
#define MCU_CMD_QUERY_BTN        0x2C
#define MCU_CMD_BAT_PROTECT_SET  0x2E
#define MCU_CMD_BAT_PROTECT_GET  0x2F

#define KORRA_POWER_CONF         "/config/korraos/power.conf"

/* Thermal thresholds (Celsius) matching Korra safe envelope */
#define TEMP_WARN_BAT_C   52
#define TEMP_CRIT_BAT_C   58
#define TEMP_CRIT_SOC_C   85
#define BAT_CRIT_PERCENT  5

typedef struct {
    char     mcu_version[16];
    int      battery_percent;
    bool     charging;
    bool     ac_present;
    int      battery_mv;
    int      battery_cycles;
    char     chemical_id[8];
    int      temp_c[4];
    bool     das_locked;
    bool     overheat_warn;
    bool     fw_updating;
    bool     shutdown_requested;
    bool     bat_protect_supported;
    int      bat_protect_mode;
    bool     bat_protect_paused;
    int      idle_poweroff_min;
    int      idle_seconds;
    char     idle_busy_reason[32];
    char     last_event[64];
    time_t   updated_at;
} korra_hw_state_t;

typedef struct {
    int  (*send_bytes)(void *ctx, const uint8_t *buf, size_t len);
    void (*on_event)(void *ctx, const char *event, const korra_hw_state_t *st);
    void *ctx;
} korra_hw_ops_t;

static size_t mcu_rx_payload_len(uint8_t cmd) {
    switch (cmd) {
        case 0x01: case 0x07: case 0x08: case 0x09:
        case 0x0A: case 0x10: case 0x12: case 0x20:
            return 0;
        case 0x02: case 0x05: case 0x06: case 0x0C:
        case 0x0E: case 0x15:
            return 1;
        case 0x0D: case 0x11: case 0x14: case 0x21:
            return 2;
        case 0x04:
            return 3;
        case 0x0F:
            return 4;
        default:
            return 0;
    }
}

int korra_mcu_send_cmd(const korra_hw_ops_t *ops, uint8_t cmd, uint8_t arg) {
    /* Hard safety guard: never send MCU firmware flash or factory test commands */
    if (cmd == 0x1B || cmd == 0x1C || cmd == 0x22 || cmd == 0x23 || cmd == 0x24) {
        return -EPERM;
    }
    uint8_t frame[3] = { MCU_TX_HDR, cmd, arg };
    return ops->send_bytes(ops->ctx, frame, sizeof(frame));
}

int korra_mcu_send_ack(const korra_hw_ops_t *ops) {
    uint8_t ack = MCU_ACK_BYTE;
    return ops->send_bytes(ops->ctx, &ack, 1);
}

/*
 * Parse as many complete MCU packets as available in buf[0..len).
 * Returns number of bytes consumed from buf.
 */
size_t korra_mcu_parse_rx(korra_hw_state_t *st, const korra_hw_ops_t *ops,
                          const uint8_t *buf, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        if (buf[pos] == MCU_NAK_BYTE) {
            snprintf(st->last_event, sizeof(st->last_event), "mcu_nak");
            st->updated_at = time(NULL);
            pos += 1;
            continue;
        }
        if (buf[pos] != MCU_RX_HDR) {
            pos += 1;
            continue;
        }
        if (pos + 2 > len) {
            break; /* wait for command byte */
        }
        uint8_t cmd = buf[pos + 1];
        size_t plen = mcu_rx_payload_len(cmd);
        if (pos + 2 + plen > len) {
            break; /* wait for full payload */
        }
        const uint8_t *p = &buf[pos + 2];
        korra_mcu_send_ack(ops);
        st->updated_at = time(NULL);

        switch (cmd) {
            case 0x01:
            case 0x10:
                if (!st->fw_updating) {
                    st->shutdown_requested = true;
                    snprintf(st->last_event, sizeof(st->last_event), "power_button_off");
                    if (ops->on_event) ops->on_event(ops->ctx, "power_button_off", st);
                }
                break;
            case 0x04: {
                char c = (p[2] >= 32 && p[2] < 127) ? (char)p[2] : '\0';
                if (c)
                    snprintf(st->mcu_version, sizeof(st->mcu_version), "%u.%02u%c", p[0], p[1], c);
                else
                    snprintf(st->mcu_version, sizeof(st->mcu_version), "%u.%02u", p[0], p[1]);
                snprintf(st->last_event, sizeof(st->last_event), "mcu_version");
                break;
            }
            case 0x05:
                st->charging = (p[0] & 0x80) != 0;
                st->battery_percent = p[0] & 0x7F;
                snprintf(st->last_event, sizeof(st->last_event), "battery_update");
                if (!st->charging && st->battery_percent >= 0 && st->battery_percent <= BAT_CRIT_PERCENT) {
                    st->shutdown_requested = true;
                    snprintf(st->last_event, sizeof(st->last_event), "battery_critical");
                    if (ops->on_event) ops->on_event(ops->ctx, "battery_critical", st);
                }
                break;
            case 0x07:
                snprintf(st->last_event, sizeof(st->last_event), "factory_reset_combo");
                if (ops->on_event) ops->on_event(ops->ctx, "factory_reset_combo", st);
                break;
            case 0x0A:
                st->shutdown_requested = true;
                snprintf(st->last_event, sizeof(st->last_event), "switch_to_das");
                if (ops->on_event) ops->on_event(ops->ctx, "switch_to_das", st);
                break;
            case 0x0C:
                st->das_locked = (p[0] != 0);
                snprintf(st->last_event, sizeof(st->last_event), "das_status");
                break;
            case 0x0D:
                st->battery_cycles = ((int)p[0] << 8) | (int)p[1];
                snprintf(st->last_event, sizeof(st->last_event), "battery_cycles");
                break;
            case 0x0F:
                st->temp_c[0] = (int)(int8_t)p[0];
                st->temp_c[1] = (int)(int8_t)p[1];
                st->temp_c[2] = (int)(int8_t)p[2];
                st->temp_c[3] = (int)(int8_t)p[3];
                st->overheat_warn = (st->temp_c[3] >= TEMP_WARN_BAT_C || st->temp_c[0] >= TEMP_CRIT_SOC_C - 10);
                snprintf(st->last_event, sizeof(st->last_event), "temperature_update");
                if (st->temp_c[3] >= TEMP_CRIT_BAT_C || st->temp_c[0] >= TEMP_CRIT_SOC_C) {
                    st->shutdown_requested = true;
                    snprintf(st->last_event, sizeof(st->last_event), "overheat_critical");
                    if (ops->on_event) ops->on_event(ops->ctx, "overheat_critical", st);
                }
                break;
            case 0x11:
                st->ac_present = (p[0] & 0x80) != 0;
                st->battery_mv = (((int)p[0] & 0x7F) << 8) | (int)p[1];
                snprintf(st->last_event, sizeof(st->last_event), "voltage_update");
                break;
            case 0x12:
                st->overheat_warn = true;
                st->shutdown_requested = true;
                snprintf(st->last_event, sizeof(st->last_event), "battery_overheat");
                if (ops->on_event) ops->on_event(ops->ctx, "battery_overheat", st);
                break;
            case 0x14:
                snprintf(st->chemical_id, sizeof(st->chemical_id), "%02x%02x", p[0], p[1]);
                snprintf(st->last_event, sizeof(st->last_event), "chemical_id");
                break;
            case 0x15:
                snprintf(st->last_event, sizeof(st->last_event), "sd_copy_button");
                if (ops->on_event) ops->on_event(ops->ctx, "sd_copy_button", st);
                break;
            case 0x20:
                snprintf(st->last_event, sizeof(st->last_event), "usb_eject");
                if (ops->on_event) ops->on_event(ops->ctx, "usb_eject", st);
                break;
            case 0x21:
                st->bat_protect_supported = true;
                st->bat_protect_mode = p[0];
                st->bat_protect_paused = (p[1] != 0);
                snprintf(st->last_event, sizeof(st->last_event), "battery_protect");
                break;
            default:
                snprintf(st->last_event, sizeof(st->last_event), "mcu_cmd_0x%02x", cmd);
                break;
        }
        pos += 2 + plen;
    }
    return pos;
}

static bool idle_poweroff_valid(int m) {
    return (m == 0 || (m >= 5 && m <= 720));
}

static bool battery_profile(const korra_hw_state_t *st) {
    /* On WD STM32F0 MCU, 0x05 bit7 (charging) tracks physical USB VBUS even when
     * bat_protect_paused holds BQ2419x charge-enable off; bat_protect_paused stays
     * true on battery while SoC > limit-5%, so it must NOT mask battery discharge. */
    return st->battery_percent >= 0 && !st->charging && !st->ac_present;
}

bool korra_idle_step(korra_hw_state_t *st, const korra_hw_ops_t *ops,
                     int elapsed_sec, const char *active_reason) {
    if (!battery_profile(st)) {
        st->idle_seconds = 0;
        snprintf(st->idle_busy_reason, sizeof(st->idle_busy_reason), "usb_power");
        return false;
    }
    if (active_reason && active_reason[0]) {
        st->idle_seconds = 0;
        snprintf(st->idle_busy_reason, sizeof(st->idle_busy_reason), "%s", active_reason);
        return false;
    }
    st->idle_busy_reason[0] = '\0';
    if (st->idle_poweroff_min <= 0) {
        st->idle_seconds = 0;
        return false;
    }
    if (elapsed_sec > 0) {
        st->idle_seconds += elapsed_sec;
    }
    if (!st->shutdown_requested && st->idle_seconds >= st->idle_poweroff_min * 60) {
        st->shutdown_requested = true;
        snprintf(st->last_event, sizeof(st->last_event), "idle_poweroff");
        if (ops && ops->on_event) ops->on_event(ops->ctx, "idle_poweroff", st);
        return true;
    }
    return false;
}

int korra_hw_state_to_json(const korra_hw_state_t *st, char *out, size_t out_sz) {
    return snprintf(
        out, out_sz,
        "{\"mcu_version\":\"%s\",\"battery_percent\":%d,\"charging\":%s,"
        "\"ac_present\":%s,\"battery_mv\":%d,\"battery_cycles\":%d,"
        "\"chemical_id\":\"%s\",\"temp_c\":[%d,%d,%d,%d],"
        "\"das_locked\":%s,\"overheat_warn\":%s,"
        "\"bat_protect_supported\":%s,\"bat_protect_mode\":%d,\"bat_protect_paused\":%s,"
        "\"idle_poweroff_min\":%d,\"idle_seconds\":%d,\"idle_busy_reason\":\"%s\","
        "\"last_event\":\"%s\",\"updated_at\":%lld}\n",
        st->mcu_version,
        st->battery_percent,
        st->charging ? "true" : "false",
        st->ac_present ? "true" : "false",
        st->battery_mv,
        st->battery_cycles,
        st->chemical_id,
        st->temp_c[0], st->temp_c[1], st->temp_c[2], st->temp_c[3],
        st->das_locked ? "true" : "false",
        st->overheat_warn ? "true" : "false",
        st->bat_protect_supported ? "true" : "false",
        st->bat_protect_mode,
        st->bat_protect_paused ? "true" : "false",
        st->idle_poweroff_min,
        st->idle_seconds,
        st->idle_busy_reason,
        st->last_event,
        (long long)st->updated_at
    );
}

#define KORRA_BAT_HIST_MAX  720
#define KORRA_BAT_HIST_PATH "/run/korra-battery-history"

typedef struct {
    long uptime_s;
    int  percent;
    int  mv;
} korra_bat_sample_t;

typedef struct {
    int                on_battery; /* -1 = uninit, 0 = USB, 1 = battery */
    int                count;
    korra_bat_sample_t items[KORRA_BAT_HIST_MAX];
} korra_bat_hist_t;

static bool korra_bat_hist_record(korra_bat_hist_t *h, long uptime_s, int percent, int mv, bool on_battery) {
    if (!h || percent < 0 || percent > 100 || uptime_s < 0) return false;
    int mode = on_battery ? 1 : 0;
    if (h->on_battery != mode || (h->count > 0 && uptime_s < h->items[h->count - 1].uptime_s)) {
        h->on_battery = mode;
        h->count = 0;
    }
    if (h->count > 0) {
        const korra_bat_sample_t *last = &h->items[h->count - 1];
        long dt = uptime_s - last->uptime_s;
        if (dt < 60 && last->percent == percent) return false;
        if (dt < 10) return false;
    }
    if (h->count >= KORRA_BAT_HIST_MAX) {
        memmove(&h->items[0], &h->items[1], (KORRA_BAT_HIST_MAX - 1) * sizeof(h->items[0]));
        h->count = KORRA_BAT_HIST_MAX - 1;
    }
    h->items[h->count].uptime_s = uptime_s;
    h->items[h->count].percent = percent;
    h->items[h->count].mv = mv;
    h->count++;
    return true;
}

#ifndef KORRA_HWD_UNIT_TEST

#define KORRA_GPIO_DEV      "/dev/gpio"
#define KORRA_GPIO_PWR_BTN  77
#define KORRA_GPIO_SD_BTN   78

typedef struct {
    int gpio;
    int unused;
    int sig;
    int pid;
} rtk_gpio_req_t;

static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_sd_btn_irq = 0;
static volatile sig_atomic_t g_pwr_btn_irq = 0;

static void handle_signal(int sig) {
    if (sig == SIGUSR2) {
        g_sd_btn_irq = 1;
    } else if (sig == SIGUSR1) {
        g_pwr_btn_irq = 1;
    } else {
        g_running = 0;
    }
}

static void gpio_btn_register(int gpio, int sig, bool enable) {
    int fd = open(KORRA_GPIO_DEV, O_RDWR);
    if (fd < 0) return;
    rtk_gpio_req_t req;
    memset(&req, 0, sizeof(req));
    req.gpio = gpio;
    req.sig = sig;
    req.pid = (int)getpid();
    (void)ioctl(fd, enable ? 1UL : 0UL, &req);
    close(fd);
}

/* Returns 1 if pressed (lo), 0 if released (hi), -1 if debugfs unavailable */
static int gpio_is_pressed(int gpio) {
    FILE *f = fopen("/sys/kernel/debug/gpio", "r");
    if (!f) return -1;
    char needle[32];
    snprintf(needle, sizeof(needle), "gpio-%d ", gpio);
    char line[256];
    int state = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, needle) != NULL) {
            if (strstr(line, " lo") != NULL) state = 1;
            else if (strstr(line, " hi") != NULL) state = 0;
            break;
        }
    }
    fclose(f);
    return state;
}

static int g_uart_fd = -1;
static bool g_dry_run = false;
static korra_bat_hist_t g_bat_hist = { .on_battery = -1 };

static long read_uptime_sec(void) {
    FILE *f = fopen("/proc/uptime", "r");
    if (f) {
        double up = 0.0;
        int ok = (fscanf(f, "%lf", &up) == 1);
        fclose(f);
        if (ok && up >= 0.0) return (long)up;
    }
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec;
}

static void bat_hist_load(void) {
    FILE *f = fopen(KORRA_BAT_HIST_PATH, "r");
    if (!f) return;
    int mode = -1;
    char line[96];
    if (fgets(line, sizeof(line), f) && sscanf(line, "# mode=%d", &mode) == 1 && (mode == 0 || mode == 1)) {
        g_bat_hist.on_battery = mode;
        g_bat_hist.count = 0;
        long now_up = read_uptime_sec();
        while (fgets(line, sizeof(line), f) && g_bat_hist.count < KORRA_BAT_HIST_MAX) {
            long t = 0;
            int p = -1, mv = 0;
            if (sscanf(line, "%ld %d %d", &t, &p, &mv) == 3 &&
                t >= 0 && t <= now_up + 5 && p >= 0 && p <= 100) {
                g_bat_hist.items[g_bat_hist.count].uptime_s = t;
                g_bat_hist.items[g_bat_hist.count].percent = p;
                g_bat_hist.items[g_bat_hist.count].mv = mv;
                g_bat_hist.count++;
            }
        }
    }
    fclose(f);
}

static void bat_hist_sample(const korra_hw_state_t *st) {
    if (g_dry_run || !st || st->battery_percent < 0) return;
    if (!korra_bat_hist_record(&g_bat_hist, read_uptime_sec(), st->battery_percent,
                               st->battery_mv, battery_profile(st))) {
        return;
    }
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", KORRA_BAT_HIST_PATH);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return; }
    fprintf(f, "# mode=%d\n", g_bat_hist.on_battery);
    for (int i = 0; i < g_bat_hist.count; i++) {
        fprintf(f, "%ld %d %d\n",
                g_bat_hist.items[i].uptime_s,
                g_bat_hist.items[i].percent,
                g_bat_hist.items[i].mv);
    }
    if (fclose(f) == 0) {
        (void)rename(tmp, KORRA_BAT_HIST_PATH);
    } else {
        unlink(tmp);
    }
}

/* Syncthing runs either directly as PID in /run/korra-syncthing.pid (STMONITORED=1)
 * or as a child worker of the monitor PID. Pin background threads to CPU1 on battery
 * so CPU0 stays dedicated to xhci-hcd USB3 SSD + Wi-Fi hardirqs. */
static bool read_syncthing_stat(int pid, int *ppid_out, unsigned long long *u_out, unsigned long long *s_out) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    int ppid = 0;
    unsigned long long u = 0, s = 0;
    int got = fscanf(fp, "%*d (syncthing) %*c %d %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu %llu", &ppid, &u, &s);
    fclose(fp);
    if (got != 3) return false;
    if (ppid_out) *ppid_out = ppid;
    if (u_out) *u_out = u;
    if (s_out) *s_out = s;
    return true;
}

static bool sync_profile(bool battery) {
    static int last_pid;
    static unsigned long long last_ticks;
    static bool pinned;
    if (!battery && !pinned) return false;
    int mon = 0, worker = 0;
    FILE *fp = fopen("/run/korra-syncthing.pid", "r");
    if (!fp) { last_pid = 0; pinned = false; return false; }
    if (fscanf(fp, "%d", &mon) != 1) mon = 0;
    fclose(fp);
    if (mon <= 1) { last_pid = 0; pinned = false; return false; }

    unsigned long long u = 0, s = 0;
    int ppid = 0;
    /* O(1) fast path: reuse cached worker PID (or direct STMONITORED=1 mon PID) */
    if (last_pid > 1 && last_pid != mon && read_syncthing_stat(last_pid, &ppid, &u, &s) && ppid == mon) {
        worker = last_pid;
    } else if (last_pid == mon && read_syncthing_stat(mon, NULL, &u, &s)) {
        worker = mon;
    } else {
        DIR *d = opendir("/proc");
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                int pid = atoi(e->d_name);
                if (pid <= 1 || pid == mon) continue;
                if (read_syncthing_stat(pid, &ppid, &u, &s) && ppid == mon) {
                    worker = pid;
                    break;
                }
            }
            closedir(d);
        }
        if (!worker && read_syncthing_stat(mon, NULL, &u, &s)) {
            worker = mon;
        }
    }
    if (!worker) { last_pid = 0; pinned = false; return false; }
    if (last_pid != worker) pinned = false;
    bool busy = last_pid == worker && u + s > last_ticks + (unsigned long long)sysconf(_SC_CLK_TCK);
    last_pid = worker;
    last_ticks = u + s;
    if (battery != pinned) {
        char path[96];
        snprintf(path, sizeof(path), "/proc/%d/task", worker);
        DIR *d = opendir(path);
        if (!d) return busy;
        cpu_set_t mask;
        CPU_ZERO(&mask);
        if (sysconf(_SC_NPROCESSORS_ONLN) >= 2) {
            CPU_SET(1, &mask);
            if (!battery) CPU_SET(0, &mask);
        } else {
            CPU_SET(0, &mask);
        }
        bool retry = false;
        struct dirent *e;
        while ((e = readdir(d))) {
            int tid = atoi(e->d_name);
            if (tid > 1 && sched_setaffinity(tid, sizeof(mask), &mask) && errno != ESRCH) retry = true;
        }
        closedir(d);
        pinned = retry ? !battery : battery;
    }
    return busy;
}

static bool apply_profile(const korra_hw_state_t *st) {
    if (g_dry_run || st->battery_percent < 0) return false;
    bool battery = battery_profile(st);
    const char *flag = "/run/korra-on-battery";
    if (battery != (access(flag, F_OK) == 0)) {
        if (battery) {
            int fd = open(flag, O_CREAT | O_WRONLY | O_NOFOLLOW, 0644);
            if (fd >= 0) close(fd);
        } else unlink(flag);
        /* Notify remote tunnel managers asynchronously for pause-on-battery policy */
        if (access("/usr/sbin/korra-tailscale", X_OK) == 0 && fork() == 0) {
            execl("/usr/sbin/korra-tailscale", "korra-tailscale", "battery-hook", (char *)NULL);
            _exit(127);
        }
        if (access("/usr/sbin/korra-cloudflared", X_OK) == 0 && fork() == 0) {
            execl("/usr/sbin/korra-cloudflared", "korra-cloudflared", "battery-hook", (char *)NULL);
            _exit(127);
        }
    }
    const char *pause = "/run/korra-pause-low";
    if (battery && st->battery_percent <= 20 && access("/config/korraos/pause-low", F_OK) == 0) {
        int fd = open(pause, O_CREAT | O_WRONLY | O_NOFOLLOW, 0644);
        if (fd >= 0) close(fd);
    } else if (!access(pause, F_OK)) unlink(pause);
    const char *rate = "/sys/devices/system/cpu/cpufreq/ondemand/sampling_rate";
    FILE *f = fopen(rate, "r");
    if (f) {
        int cur, want = battery ? 200000 : 100000;
        bool change = fscanf(f, "%d", &cur) == 1 && cur != want &&
                      (cur == 50000 || cur == 100000 || cur == 150000 || cur == 200000);
        fclose(f);
        if (change && (f = fopen(rate, "w"))) { fprintf(f, "%d\n", want); fclose(f); }
    }
    const char *upth = "/sys/devices/system/cpu/cpufreq/ondemand/up_threshold";
    f = fopen(upth, "r");
    if (f) {
        int cur, want_up = battery ? 85 : 80;
        bool change = fscanf(f, "%d", &cur) == 1 && cur != want_up &&
                      (cur == 45 || cur == 80 || cur == 85);
        fclose(f);
        if (change && (f = fopen(upth, "w"))) { fprintf(f, "%d\n", want_up); fclose(f); }
    }
    return sync_profile(battery);
}

static int uart_send_bytes(void *ctx, const uint8_t *buf, size_t len) {
    int fd = *(int *)ctx;
    if (fd < 0) return -EBADF;
    ssize_t n = write(fd, buf, len);
    return (n == (ssize_t)len) ? 0 : -EIO;
}

static void safe_write_str(int fd, const char *s, size_t len) {
    ssize_t r = write(fd, s, len);
    (void)r;
}

static void write_state_file(const char *path, const korra_hw_state_t *st) {
    char tmp[256];
    char json[1024];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int n = korra_hw_state_to_json(st, json, sizeof(json));
    if (n <= 0) return;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    safe_write_str(fd, json, (size_t)n);
    close(fd);
    rename(tmp, path);
}

static void set_system_led(const char *color, const char *blink) {
    int fd = open("/sys/class/leds/system_led/color", O_WRONLY);
    if (fd >= 0) {
        safe_write_str(fd, color, strlen(color));
        close(fd);
    }
    if (blink) {
        fd = open("/sys/class/leds/system_led/blink", O_WRONLY);
        if (fd >= 0) {
            safe_write_str(fd, blink, strlen(blink));
            close(fd);
        }
    }
}

/* Adaptive Wi-Fi power save: OFF on external USB/AC power (eliminates DTIM latency jitter), ON on battery */
static void sync_wifi_powersave(const korra_hw_state_t *st) {
    static int s_last_ps = -1;
    static char s_last_if[16] = "";
    if (g_dry_run || !st || st->battery_percent < 0) return;

    FILE *f = fopen("/run/korra-sta-iface", "r");
    if (!f) return;
    char iface[16] = "";
    if (!fgets(iface, sizeof(iface), f)) { fclose(f); return; }
    fclose(f);
    size_t len = strlen(iface);
    while (len > 0 && (iface[len - 1] == '\n' || iface[len - 1] == '\r' || iface[len - 1] == ' '))
        iface[--len] = '\0';
    if (strncmp(iface, "wlan", 4) != 0 || len < 5 || len > 7) return;
    for (size_t i = 4; i < len; i++) {
        if (iface[i] < '0' || iface[i] > '9') return;
    }

    int want_ps = (st->charging || st->ac_present) ? 0 : 1;
    if (want_ps == s_last_ps && strcmp(iface, s_last_if) == 0) return;

    /* Wait until STA interface has carrier (associated) so iw power_save succeeds */
    char cpath[64], cbuf[8] = "";
    snprintf(cpath, sizeof(cpath), "/sys/class/net/%s/carrier", iface);
    FILE *cf = fopen(cpath, "r");
    if (!cf) return;
    bool has_carrier = (fgets(cbuf, sizeof(cbuf), cf) != NULL && cbuf[0] == '1');
    fclose(cf);
    if (!has_carrier) return;

    const char *iw_bin = (access("/usr/sbin/iw", X_OK) == 0) ? "/usr/sbin/iw"
                       : (access("/sbin/iw", X_OK) == 0) ? "/sbin/iw" : NULL;
    if (!iw_bin) return;

    /* SIGCHLD is SIG_IGN in main(), so child is auto-reaped asynchronously */
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execl(iw_bin, "iw", "dev", iface, "set", "power_save", want_ps ? "on" : "off", (char *)NULL);
        _exit(127);
    } else if (pid > 0) {
        s_last_ps = want_ps;
        snprintf(s_last_if, sizeof(s_last_if), "%s", iface);
    }
}

static void dispatch_hw_event(void *ctx, const char *event, const korra_hw_state_t *st) {
    (void)ctx;
    (void)st;
    fprintf(stderr, "[korra-hwd] event: %s\n", event);
    if (g_dry_run) return;

    if (strcmp(event, "power_button_off") == 0 ||
        strcmp(event, "battery_critical") == 0 ||
        strcmp(event, "overheat_critical") == 0 ||
        strcmp(event, "battery_overheat") == 0 ||
        strcmp(event, "idle_poweroff") == 0 ||
        strcmp(event, "switch_to_das") == 0) {
        if ((strcmp(event, "battery_critical") == 0 ||
             strcmp(event, "overheat_critical") == 0 ||
             strcmp(event, "battery_overheat") == 0) &&
            access("/usr/sbin/korra-notify", X_OK) == 0) {
            bool is_ru = false;
            int lfd = open("/config/korraos/lang", O_RDONLY | O_NOFOLLOW);
            if (lfd >= 0) {
                char lbuf[16];
                ssize_t ln = read(lfd, lbuf, sizeof(lbuf) - 1);
                close(lfd);
                if (ln >= 2 && lbuf[0] == 'r' && lbuf[1] == 'u' && (ln == 2 || lbuf[2] == '\n' || lbuf[2] == '\r'))
                    is_ru = true;
            }
            const char *msg = strcmp(event, "battery_critical") == 0
                ? (is_ru ? "🔴 Критический заряд батареи — KorraOS выключается!"
                         : "🔴 Critical battery level — KorraOS is shutting down!")
                : (is_ru ? "🔴 Критический перегрев — KorraOS аварийно выключается!"
                         : "🔴 Critical overheating — KorraOS emergency shutdown!");
            if (fork() == 0) {
                execl("/usr/sbin/korra-notify", "korra-notify", "power", "crit", event, "30", msg, (char *)NULL);
                _exit(127);
            }
            sleep(1);
        }
        int mfd = open("/run/korra-poweroff", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (mfd >= 0) close(mfd);
        set_system_led("off", "off");
        sync();
        if (fork() == 0) {
            execl("/sbin/poweroff", "poweroff", (char *)NULL);
            _exit(127);
        }
    } else if (strcmp(event, "sd_copy_button") == 0) {
        if (access("/usr/sbin/korra-import", X_OK) == 0) {
            if (fork() == 0) {
                execl("/usr/sbin/korra-import", "korra-import", "--button", (char *)NULL);
                _exit(127);
            }
        }
    } else if (strcmp(event, "factory_reset_combo") == 0) {
        if (access("/usr/sbin/korra-net-reset", X_OK) == 0) {
            if (fork() == 0) {
                execl("/usr/sbin/korra-net-reset", "korra-net-reset", (char *)NULL);
                _exit(127);
            }
        }
    }
}

static int open_uart(const char *dev) {
    int fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) {
        memset(&tio, 0, sizeof(tio));
    }
    cfmakeraw(&tio);
    tio.c_cflag &= ~(PARENB | PARODD | CSTOPB | CSIZE);
#ifdef CRTSCTS
    tio.c_cflag &= ~CRTSCTS;
#endif
    tio.c_cflag |= (B115200 | CS8 | CREAD | CLOCAL);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cc[VMIN] = 1;
    tio.c_cc[VTIME] = 0;
    tcflush(fd, TCIFLUSH);
    (void)tcsetattr(fd, TCSANOW, &tio);
    return fd;
}

static int open_control_socket(const char *sock_path) {
    unlink(sock_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, sock_path, sizeof(sun.sun_path) - 1);
    if (bind(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    chmod(sock_path, 0600);
    return fd;
}

static bool bat_protect_mode_valid(int m) {
    return (m == 0 || m == 1 || m == 2 || (m >= 50 && m <= 99));
}

static void load_power_cfg(int *bp_mode, int *idle_min) {
    *bp_mode = 0;
    *idle_min = 0;
    FILE *f = fopen(KORRA_POWER_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "BAT_PROTECT_MODE=", 17) == 0) {
            int v = atoi(line + 17);
            if (bat_protect_mode_valid(v)) *bp_mode = v;
        } else if (strncmp(line, "IDLE_POWEROFF_MIN=", 18) == 0) {
            int v = atoi(line + 18);
            if (idle_poweroff_valid(v)) *idle_min = v;
        }
    }
    fclose(f);
}

static void save_power_cfg(int bp_mode, int idle_min) {
    mkdir("/config/korraos", 0700);
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", KORRA_POWER_CONF);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    char buf[128];
    int n = snprintf(buf, sizeof(buf), "BAT_PROTECT_MODE=%d\nIDLE_POWEROFF_MIN=%d\n", bp_mode, idle_min);
    if (n > 0) safe_write_str(fd, buf, (size_t)n);
    fsync(fd);
    close(fd);
    rename(tmp, KORRA_POWER_CONF);
    chmod(KORRA_POWER_CONF, 0600);
}

static int query_unix_sock(const char *path, const char *cmd, char *out, size_t out_sz) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    strncpy(sun.sun_path, path, sizeof(sun.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    struct pollfd pfd = { .fd = fd, .events = POLLOUT };
    if (poll(&pfd, 1, 150) <= 0) { close(fd); return -1; }
    size_t clen = strlen(cmd);
    if (write(fd, cmd, clen) != (ssize_t)clen) { close(fd); return -1; }
    size_t got = 0;
    pfd.events = POLLIN;
    while (got + 1 < out_sz && poll(&pfd, 1, 150) > 0) {
        ssize_t n = read(fd, out + got, out_sz - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    out[got] = '\0';
    close(fd);
    return (int)got;
}

static bool check_proc_tcp_active(const char *path, char *reason, size_t rsz) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[256];
    if (!fgets(line, sizeof(line), f)) { fclose(f); return false; } /* skip header */
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        unsigned int lport = 0, st = 0;
        char laddr[64], raddr[64];
        if (sscanf(line, " %*d: %63[^:]:%x %63[^ ] %x", laddr, &lport, raddr, &st) == 4) {
            if (st != 0x01) continue; /* TCP_ESTABLISHED only */
            if (lport == 445) { snprintf(reason, rsz, "smb"); found = true; break; }
            if (lport == 22)  { snprintf(reason, rsz, "ssh"); found = true; break; }
            if (lport == 443 || lport == 80) { snprintf(reason, rsz, "web"); found = true; break; }
        }
    }
    fclose(f);
    return found;
}

static void detect_system_activity(char *reason, size_t rsz) {
    reason[0] = '\0';
    if (check_proc_tcp_active("/proc/net/tcp", reason, rsz)) return;
    if (check_proc_tcp_active("/proc/net/tcp6", reason, rsz)) return;

    /* Recent Web UI / Music stream / OPDS activity */
    struct stat wst;
    if (stat("/run/korra-web-activity", &wst) == 0) {
        time_t now = time(NULL);
        if (now >= wst.st_mtime && (now - wst.st_mtime) < 90) {
            snprintf(reason, rsz, "web");
            return;
        }
    }

    /* Active EXT4 fsck */
    FILE *ff = fopen("/run/korra-fsck/running.pid", "r");
    if (ff) {
        long pid = 0;
        if (fscanf(ff, "%ld", &pid) == 1 && pid > 1 && kill((pid_t)pid, 0) == 0) {
            fclose(ff);
            snprintf(reason, rsz, "fsck");
            return;
        }
        fclose(ff);
    }

    /* Active SD/USB import */
    FILE *fi = fopen("/run/korra-import.json", "r");
    if (fi) {
        char ibuf[512];
        size_t n = fread(ibuf, 1, sizeof(ibuf) - 1, fi);
        ibuf[n] = '\0';
        fclose(fi);
        if (strstr(ibuf, "\"running\"") != NULL) {
            snprintf(reason, rsz, "import");
            return;
        }
    }

    /* Active Debrid tasks */
    char qbuf[4096];
    if (query_unix_sock("/run/korra-debridd.sock", "status\n", qbuf, sizeof(qbuf)) > 0) {
        const char *p = strstr(qbuf, "\"active_tasks\":");
        if (p && atoi(p + 15) > 0) {
            snprintf(reason, rsz, "debrid");
            return;
        }
    }

    /* Active Soulseek downloads/uploads (use compact status counters to avoid 4 KiB truncation) */
    if (query_unix_sock("/run/korra-slskd.sock", "status\n", qbuf, sizeof(qbuf)) > 0 &&
        strstr(qbuf, "\"active_transfers\":") != NULL) {
        const char *pa = strstr(qbuf, "\"active_transfers\":");
        const char *pq = strstr(qbuf, "\"queued_transfers\":");
        int act = pa ? atoi(pa + 19) : 0;
        int qd  = pq ? atoi(pq + 19) : 0;
        if (act > 0 || (qd > 0 && access("/run/korra-pause-low", F_OK) != 0)) {
            snprintf(reason, rsz, "soulseek");
            return;
        }
    } else if (query_unix_sock("/run/korra-slskd.sock", "transfers\n", qbuf, sizeof(qbuf)) > 0) {
        if (strstr(qbuf, "\"state\":\"active\"") != NULL ||
            strstr(qbuf, "\"state\":\"connecting\"") != NULL ||
            (strstr(qbuf, "\"state\":\"queued\"") != NULL && access("/run/korra-pause-low", F_OK))) {
            snprintf(reason, rsz, "soulseek");
            return;
        }
    }

    /* Active Syncthing transfer (ignore idle keepalives; flag busy only if >=32 KiB moved recently) */
    {
        static uint64_t s_last_st_bytes = 0;
        static bool s_has_st_sample = false;
        static time_t s_last_st_active = 0;
        FILE *pf = fopen("/run/korra-syncthing.pid", "r");
        long spid = 0;
        bool st_alive = false;
        if (pf) {
            if (fscanf(pf, "%ld", &spid) == 1 && spid > 1 && kill((pid_t)spid, 0) == 0)
                st_alive = true;
            fclose(pf);
        }
        if (st_alive) {
            static char s_cached_akey[96] = "";
            static time_t s_cached_akey_mt = 0;
            struct stat cst;
            const char *st_cpath = "/config/korraos/syncthing.conf";
            if (lstat(st_cpath, &cst) != 0 || !S_ISREG(cst.st_mode))
                st_cpath = "/config/korraos/syncthing/korra.conf";
            if (lstat(st_cpath, &cst) == 0 && S_ISREG(cst.st_mode)) {
                if (cst.st_mtime != s_cached_akey_mt || !s_cached_akey[0]) {
                    s_cached_akey[0] = '\0';
                    int cfd = open(st_cpath, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
                    FILE *cf = (cfd >= 0) ? fdopen(cfd, "r") : NULL;
                    if (!cf && cfd >= 0) close(cfd);
                    if (cf) {
                        char line[160];
                        while (fgets(line, sizeof(line), cf)) {
                            if (strncmp(line, "API_KEY=", 8) == 0) {
                                size_t l = strlen(line + 8);
                                while (l > 0 && (line[8 + l - 1] == '\n' || line[8 + l - 1] == '\r')) l--;
                                if (l < sizeof(s_cached_akey)) {
                                    memcpy(s_cached_akey, line + 8, l);
                                    s_cached_akey[l] = '\0';
                                }
                                break;
                            }
                        }
                        fclose(cf);
                        s_cached_akey_mt = cst.st_mtime;
                    }
                }
            }
            const char *akey = s_cached_akey;
            if (akey[0]) {
                int sfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
                if (sfd >= 0) {
                    struct sockaddr_in sa;
                    memset(&sa, 0, sizeof(sa));
                    sa.sin_family = AF_INET;
                    sa.sin_port = htons(8384);
                    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                    if (connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) == 0 || errno == EINPROGRESS) {
                        struct pollfd pfd = { .fd = sfd, .events = POLLOUT };
                        if (poll(&pfd, 1, 150) > 0) {
                            char hreq[256];
                            int rn = snprintf(hreq, sizeof(hreq),
                                "GET /rest/system/connections HTTP/1.1\r\nHost: 127.0.0.1:8384\r\n"
                                "X-API-Key: %s\r\nConnection: close\r\n\r\n", akey);
                            if (rn > 0 && write(sfd, hreq, (size_t)rn) == rn) {
                                size_t got = 0;
                                pfd.events = POLLIN;
                                while (got + 1 < sizeof(qbuf) && poll(&pfd, 1, 150) > 0) {
                                    ssize_t n = read(sfd, qbuf + got, sizeof(qbuf) - 1 - got);
                                    if (n <= 0) break;
                                    got += (size_t)n;
                                }
                                qbuf[got] = '\0';
                                const char *tot = strstr(qbuf, "\"total\"");
                                if (tot) {
                                    const char *ib = strstr(tot, "\"inBytesTotal\":");
                                    const char *ob = strstr(tot, "\"outBytesTotal\":");
                                    if (ib && ob) {
                                        uint64_t cur = strtoull(ib + 15, NULL, 10) + strtoull(ob + 16, NULL, 10);
                                        time_t now = time(NULL);
                                        if (s_has_st_sample && cur >= s_last_st_bytes &&
                                            (cur - s_last_st_bytes) >= 32768ULL) {
                                            s_last_st_active = now;
                                        }
                                        s_last_st_bytes = cur;
                                        s_has_st_sample = true;
                                        if (s_last_st_active > 0 && now >= s_last_st_active &&
                                            (now - s_last_st_active) < 90) {
                                            close(sfd);
                                            snprintf(reason, rsz, "syncthing");
                                            return;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    close(sfd);
                }
            }
        } else {
            s_has_st_sample = false;
            s_last_st_bytes = 0;
            s_last_st_active = 0;
        }
    }
}

static void handle_client_cmd(int cfd, korra_hw_state_t *st, const korra_hw_ops_t *ops, const char *state_path) {
    char req[128];
    ssize_t n = read(cfd, req, sizeof(req) - 1);
    if (n <= 0) return;
    req[n] = '\0';
    while (n > 0 && (req[n - 1] == '\n' || req[n - 1] == '\r')) req[--n] = '\0';

    char resp[1024];
    if (strcmp(req, "status") == 0) {
        int r = korra_hw_state_to_json(st, resp, sizeof(resp));
        if (r > 0) safe_write_str(cfd, resp, (size_t)r);
    } else if (strncmp(req, "net_led ", 8) == 0) {
        int v = atoi(req + 8);
        int rc = korra_mcu_send_cmd(ops, MCU_CMD_NET_LED, (uint8_t)v);
        snprintf(resp, sizeof(resp), "{\"ok\":%s}\n", rc == 0 ? "true" : "false");
        safe_write_str(cfd, resp, strlen(resp));
    } else if (strncmp(req, "sync_progress ", 14) == 0) {
        int v = atoi(req + 14);
        int rc = korra_mcu_send_cmd(ops, MCU_CMD_SYNC_PROGRESS, (uint8_t)v);
        snprintf(resp, sizeof(resp), "{\"ok\":%s}\n", rc == 0 ? "true" : "false");
        safe_write_str(cfd, resp, strlen(resp));
    } else if (strncmp(req, "sys_led ", 8) == 0) {
        char col[16] = "blue", blk[16] = "on";
        sscanf(req + 8, "%15s %15s", col, blk);
        set_system_led(col, blk);
        safe_write_str(cfd, "{\"ok\":true}\n", 12);
    } else if (strcmp(req, "poweroff") == 0) {
        (void)korra_mcu_send_cmd(ops, MCU_CMD_SW_POWEROFF, 0);
        safe_write_str(cfd, "{\"ok\":true}\n", 12);
    } else if (strcmp(req, "reboot") == 0) {
        (void)korra_mcu_send_cmd(ops, MCU_CMD_SOC_RESET, 0);
        safe_write_str(cfd, "{\"ok\":true}\n", 12);
    } else if (strcmp(req, "poll_mcu") == 0) {
        (void)korra_mcu_send_cmd(ops, MCU_CMD_GET_BATTERY, 0);
        if (st->bat_protect_supported) {
            usleep(60000);
            (void)korra_mcu_send_cmd(ops, MCU_CMD_BAT_PROTECT_GET, 0);
        }
        safe_write_str(cfd, "{\"ok\":true}\n", 12);
    } else if (strncmp(req, "bat_protect ", 12) == 0) {
        int m = atoi(req + 12);
        if (!bat_protect_mode_valid(m)) {
            safe_write_str(cfd, "{\"ok\":false,\"error\":\"invalid_mode\"}\n", 36);
            return;
        }
        save_power_cfg(m, st->idle_poweroff_min);
        int rc = korra_mcu_send_cmd(ops, MCU_CMD_BAT_PROTECT_SET, (uint8_t)m);
        if (rc == 0) {
            st->bat_protect_mode = m;
            if (m == 0) st->bat_protect_paused = false;
        }
        write_state_file(state_path, st);
        snprintf(resp, sizeof(resp), "{\"ok\":%s,\"mode\":%d}\n", rc == 0 ? "true" : "false", m);
        safe_write_str(cfd, resp, strlen(resp));
    } else if (strcmp(req, "bat_protect_status") == 0) {
        (void)korra_mcu_send_cmd(ops, MCU_CMD_BAT_PROTECT_GET, 0);
        safe_write_str(cfd, "{\"ok\":true}\n", 12);
    } else if (strncmp(req, "idle_poweroff ", 14) == 0) {
        int m = atoi(req + 14);
        if (!idle_poweroff_valid(m)) {
            safe_write_str(cfd, "{\"ok\":false,\"error\":\"invalid_minutes\"}\n", 39);
            return;
        }
        st->idle_poweroff_min = m;
        st->idle_seconds = 0;
        save_power_cfg(st->bat_protect_mode, m);
        write_state_file(state_path, st);
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"minutes\":%d}\n", m);
        safe_write_str(cfd, resp, strlen(resp));
    } else {
        safe_write_str(cfd, "{\"ok\":false,\"error\":\"unknown_cmd\"}\n", 35);
    }
}

int main(int argc, char **argv) {
    const char *uart_dev = KORRA_HWD_DEFAULT_UART;
    const char *sock_path = KORRA_HWD_DEFAULT_SOCK;
    const char *state_path = KORRA_HWD_DEFAULT_STATE;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: %s [--uart DEV] [--sock PATH] [--state PATH] [--dry-run]\n", argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--uart") == 0 && i + 1 < argc) uart_dev = argv[++i];
        else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) sock_path = argv[++i];
        else if (strcmp(argv[i], "--state") == 0 && i + 1 < argc) state_path = argv[++i];
        else if (strcmp(argv[i], "--dry-run") == 0) g_dry_run = true;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);

    korra_hw_state_t st;
    memset(&st, 0, sizeof(st));
    strcpy(st.mcu_version, "unknown");
    strcpy(st.chemical_id, "0000");
    strcpy(st.last_event, "startup");
    st.battery_percent = -1;
    st.updated_at = time(NULL);

    g_uart_fd = open_uart(uart_dev);
    if (g_uart_fd < 0) {
        fprintf(stderr, "[korra-hwd] WARN: failed to open %s: %s (running socket-only)\n",
                uart_dev, strerror(errno));
    }
    int sock_fd = open_control_socket(sock_path);
    if (sock_fd < 0) {
        fprintf(stderr, "[korra-hwd] ERROR: failed to bind %s: %s\n", sock_path, strerror(errno));
        return 1;
    }

    korra_hw_ops_t ops = {
        .send_bytes = uart_send_bytes,
        .on_event = dispatch_hw_event,
        .ctx = &g_uart_fd,
    };

    if (g_uart_fd >= 0) {
        korra_mcu_send_ack(&ops);
        usleep(100000);
        korra_mcu_send_cmd(&ops, MCU_CMD_DEBUG_CTRL, 0);
    }
    write_state_file(state_path, &st);

    if (!g_dry_run) {
        bat_hist_load();
        gpio_btn_register(KORRA_GPIO_SD_BTN, SIGUSR2, true);
        gpio_btn_register(KORRA_GPIO_PWR_BTN, SIGUSR1, true);
    }

    uint8_t rxbuf[256];
    size_t rxlen = 0;
    int init_probe_step = 0; /* 0: version, 1: battery, 2: cycles, 3: chem_id, 4: bat_protect, 5+: steady */
    int saved_bp_mode = 0, saved_idle_min = 0;
    load_power_cfg(&saved_bp_mode, &saved_idle_min);
    st.bat_protect_mode = saved_bp_mode;
    st.idle_poweroff_min = saved_idle_min;
    write_state_file(state_path, &st);
    time_t last_sd_btn = 0;
    time_t last_mcu_poll = time(NULL);
    time_t last_idle_check = time(NULL);

    while (g_running) {
        if (g_sd_btn_irq) {
            g_sd_btn_irq = 0;
            time_t now = time(NULL);
            int pressed = gpio_is_pressed(KORRA_GPIO_SD_BTN);
            if (pressed != 0 && (now - last_sd_btn >= 2)) {
                last_sd_btn = now;
                st.updated_at = now;
                st.idle_seconds = 0;
                snprintf(st.last_event, sizeof(st.last_event), "sd_copy_button");
                write_state_file(state_path, &st);
                dispatch_hw_event(&g_uart_fd, "sd_copy_button", &st);
            }
        }
        if (g_pwr_btn_irq) {
            g_pwr_btn_irq = 0;
            st.updated_at = time(NULL);
            st.idle_seconds = 0;
            snprintf(st.last_event, sizeof(st.last_event), "power_button_gpio");
            write_state_file(state_path, &st);
        }

        struct pollfd pfds[2];
        int nfds = 0;
        pfds[nfds].fd = sock_fd;
        pfds[nfds].events = POLLIN;
        nfds++;
        int uart_idx = -1;
        if (g_uart_fd >= 0) {
            uart_idx = nfds;
            pfds[nfds].fd = g_uart_fd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }

        bool need_idle_track = (st.idle_poweroff_min > 0 && battery_profile(&st));
        int timeout_ms = (init_probe_step < 5) ? 1500 : (need_idle_track ? 15000 : 60000);
        int rc = poll(pfds, (nfds_t)nfds, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        time_t now = time(NULL);
        if (rc == 0 && init_probe_step < 5) {
            if (g_uart_fd >= 0) {
                if (init_probe_step == 0 && strcmp(st.mcu_version, "unknown") == 0) {
                    korra_mcu_send_cmd(&ops, MCU_CMD_GET_VERSION, 0);
                    init_probe_step = 1;
                } else if (init_probe_step <= 1) {
                    korra_mcu_send_cmd(&ops, MCU_CMD_GET_BATTERY, 0);
                    init_probe_step = 2;
                } else if (init_probe_step == 2) {
                    korra_mcu_send_cmd(&ops, MCU_CMD_GET_CYCLES, 0);
                    init_probe_step = 3;
                } else if (init_probe_step == 3) {
                    korra_mcu_send_cmd(&ops, MCU_CMD_GET_CHEM_ID, 0);
                    init_probe_step = 4;
                } else if (init_probe_step == 4) {
                    if (saved_bp_mode > 0)
                        korra_mcu_send_cmd(&ops, MCU_CMD_BAT_PROTECT_SET, (uint8_t)saved_bp_mode);
                    else
                        korra_mcu_send_cmd(&ops, MCU_CMD_BAT_PROTECT_GET, 0);
                    init_probe_step = 5;
                    last_mcu_poll = now;
                    last_idle_check = now;
                }
            } else {
                init_probe_step = 5;
            }
            continue;
        }
        if (pfds[0].revents & POLLIN) {
            int cfd = accept4(sock_fd, NULL, NULL, SOCK_CLOEXEC);
            if (cfd >= 0) {
                struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
                (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                handle_client_cmd(cfd, &st, &ops, state_path);
                close(cfd);
            }
        }
        if (uart_idx >= 0 && (pfds[uart_idx].revents & POLLIN)) {
            ssize_t r = read(g_uart_fd, rxbuf + rxlen, sizeof(rxbuf) - rxlen);
            if (r > 0) {
                rxlen += (size_t)r;
                size_t used = korra_mcu_parse_rx(&st, &ops, rxbuf, rxlen);
                if (used > 0) {
                    memmove(rxbuf, rxbuf + used, rxlen - used);
                    rxlen -= used;
                    sync_wifi_powersave(&st);
                    write_state_file(state_path, &st);
                    bat_hist_sample(&st);
                }
                if (rxlen == sizeof(rxbuf)) rxlen = 0; /* resync */
            }
        }
        if (init_probe_step >= 5) {
            static int prev_profile = -1;
            if (st.battery_percent >= 0 && prev_profile != (int)battery_profile(&st)) {
                prev_profile = battery_profile(&st);
                apply_profile(&st);
            }
            if (now - last_mcu_poll >= 60) {
                last_mcu_poll = now;
                if (g_uart_fd >= 0) {
                    korra_mcu_send_cmd(&ops, MCU_CMD_GET_BATTERY, 0);
                    if (st.bat_protect_supported) {
                        usleep(60000);
                        korra_mcu_send_cmd(&ops, MCU_CMD_BAT_PROTECT_GET, 0);
                    }
                }
            }
            if (now - last_idle_check >= 30 || now < last_idle_check) {
                int elapsed = (int)(now - last_idle_check);
                if (elapsed < 0 || elapsed > 300) elapsed = 30; /* guard against NTP cold-boot clock jump */
                last_idle_check = now;
                bool hashing = apply_profile(&st);
                bat_hist_sample(&st);
                int prev_idle = st.idle_seconds;
                char prev_reason[32];
                snprintf(prev_reason, sizeof(prev_reason), "%s", st.idle_busy_reason);
                char reason[32] = "";
                /* Skip waking debridd/slskd/syncthing every 30s when idle poweroff is off or on USB power */
                if (st.idle_poweroff_min > 0 && battery_profile(&st)) {
                    if (hashing) snprintf(reason, sizeof(reason), "local_scan");
                    else detect_system_activity(reason, sizeof(reason));
                }
                korra_idle_step(&st, &ops, elapsed, reason);
                sync_wifi_powersave(&st);
                if (st.idle_seconds != prev_idle || strcmp(st.idle_busy_reason, prev_reason) != 0) {
                    write_state_file(state_path, &st);
                }
            }
        }
    }

    if (!g_dry_run) {
        st.ac_present = true;
        st.battery_percent = 0;
        apply_profile(&st);
        gpio_btn_register(KORRA_GPIO_SD_BTN, SIGUSR2, false);
        gpio_btn_register(KORRA_GPIO_PWR_BTN, SIGUSR1, false);
    }
    unlink(sock_path);
    if (g_uart_fd >= 0) close(g_uart_fd);
    close(sock_fd);
    return 0;
}
#endif
