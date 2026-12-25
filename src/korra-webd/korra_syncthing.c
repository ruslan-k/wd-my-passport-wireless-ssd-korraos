#define _GNU_SOURCE
#include "korra_syncthing.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>

#define ST_MAX_RESP_SZ  (512 * 1024)
#define ST_MAX_FOLDERS  32

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} sbuf_t;

static void sb_init(sbuf_t *sb, size_t cap) {
    sb->cap = cap < 256 ? 256 : cap;
    sb->buf = malloc(sb->cap);
    sb->len = 0;
    if (sb->buf) sb->buf[0] = '\0';
}

static bool sb_reserve(sbuf_t *sb, size_t extra) {
    if (!sb->buf) return false;
    if (sb->len + extra + 1 <= sb->cap) return true;
    size_t ncap = sb->cap * 2;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    if (ncap > 2 * 1024 * 1024) return false;
    char *nb = realloc(sb->buf, ncap);
    if (!nb) return false;
    sb->buf = nb;
    sb->cap = ncap;
    return true;
}

static void sb_append_n(sbuf_t *sb, const char *s, size_t n) {
    if (!s || n == 0 || !sb_reserve(sb, n)) return;
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void sb_append(sbuf_t *sb, const char *s) {
    if (s) sb_append_n(sb, s, strlen(s));
}

static void sb_appendf(sbuf_t *sb, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n < sizeof(tmp)) {
        sb_append_n(sb, tmp, (size_t)n);
    } else {
        char *big = malloc((size_t)n + 1);
        if (!big) return;
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1, fmt, ap);
        va_end(ap);
        sb_append_n(sb, big, (size_t)n);
        free(big);
    }
}

static void sb_append_json_str(sbuf_t *sb, const char *s) {
    sb_append_n(sb, "\"", 1);
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            if (*p == '"' || *p == '\\') {
                char e[2] = { '\\', (char)*p };
                sb_append_n(sb, e, 2);
            } else if (*p == '\n') {
                sb_append_n(sb, "\\n", 2);
            } else if (*p == '\r') {
                sb_append_n(sb, "\\r", 2);
            } else if (*p == '\t') {
                sb_append_n(sb, "\\t", 2);
            } else if (*p < 0x20) {
                char u[8];
                snprintf(u, sizeof(u), "\\u%04x", *p);
                sb_append(sb, u);
            } else {
                sb_append_n(sb, (const char *)p, 1);
            }
        }
    }
    sb_append_n(sb, "\"", 1);
}

static korra_sync_resp_t make_err(int status, const char *err) {
    sbuf_t sb;
    sb_init(&sb, 128);
    sb_append(&sb, "{\"ok\":false,\"error\":");
    sb_append_json_str(&sb, err ? err : "error");
    sb_append(&sb, "}");
    korra_sync_resp_t r = { status, sb.buf };
    return r;
}

typedef struct {
    bool enabled;
    int  mem_limit_mib;
    int  cpu_procs;
    int  nice_level;
    bool lan_only;
    int  rescan_interval_s;
    int  watcher_delay_s;
    int  max_send_kibs;
    int  max_recv_kibs;
    char api_key[96];
} st_cfg_t;

static void st_cfg_defaults(st_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->enabled = false;
    c->mem_limit_mib = 96;
    c->cpu_procs = 1;
    c->nice_level = 15;
    c->lan_only = false;
    c->rescan_interval_s = 21600;
    c->watcher_delay_s = 30;
    c->max_send_kibs = 0;
    c->max_recv_kibs = 0;
}

static void st_cfg_clamp(st_cfg_t *c) {
    if (c->mem_limit_mib < 32) c->mem_limit_mib = 32;
    if (c->mem_limit_mib > 256) c->mem_limit_mib = 256;
    if (c->cpu_procs != 1 && c->cpu_procs != 2) c->cpu_procs = 1;
    if (c->nice_level < 0) c->nice_level = 0;
    if (c->nice_level > 19) c->nice_level = 19;
    if (c->rescan_interval_s < 300) c->rescan_interval_s = 300;
    if (c->rescan_interval_s > 604800) c->rescan_interval_s = 604800;
    if (c->watcher_delay_s < 5) c->watcher_delay_s = 5;
    if (c->watcher_delay_s > 600) c->watcher_delay_s = 600;
    if (c->max_send_kibs < 0) c->max_send_kibs = 0;
    if (c->max_send_kibs > 1000000) c->max_send_kibs = 1000000;
    if (c->max_recv_kibs < 0) c->max_recv_kibs = 0;
    if (c->max_recv_kibs > 1000000) c->max_recv_kibs = 1000000;
}

static FILE *st_fopen_safe_reg(const char *path) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return NULL;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) close(fd);
    return f;
}

static void st_cfg_path(const char *cfg_dir, char *out, size_t osz) {
    snprintf(out, osz, "%s/syncthing.conf", cfg_dir);
}

static void st_legacy_cfg_path(const char *cfg_dir, char *out, size_t osz) {
    snprintf(out, osz, "%s/syncthing/korra.conf", cfg_dir);
}

static void st_gen_api_key(char *out, size_t osz) {
    uint8_t raw[16];
    int fd = open("/dev/urandom", O_RDONLY);
    bool ok = false;
    if (fd >= 0) {
        ok = (read(fd, raw, sizeof(raw)) == (ssize_t)sizeof(raw));
        close(fd);
    }
    if (!ok) {
        for (size_t i = 0; i < sizeof(raw); i++)
            raw[i] = (uint8_t)((getpid() * 31 + i * 17) & 0xFF);
    }
    static const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    for (size_t i = 0; i < sizeof(raw) && pos + 2 < osz; i++) {
        out[pos++] = hex[raw[i] >> 4];
        out[pos++] = hex[raw[i] & 0x0F];
    }
    out[pos] = '\0';
}

static void st_cfg_load(const char *cfg_dir, st_cfg_t *c) {
    st_cfg_defaults(c);
    char path[600], legacy[600];
    st_cfg_path(cfg_dir, path, sizeof(path));
    FILE *f = st_fopen_safe_reg(path);
    if (!f) {
        st_legacy_cfg_path(cfg_dir, legacy, sizeof(legacy));
        f = st_fopen_safe_reg(legacy);
    }
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;
        if (strcmp(k, "ENABLED") == 0) c->enabled = (atoi(v) != 0);
        else if (strcmp(k, "MEM_LIMIT_MIB") == 0) c->mem_limit_mib = atoi(v);
        else if (strcmp(k, "CPU_PROCS") == 0) c->cpu_procs = atoi(v);
        else if (strcmp(k, "NICE_LEVEL") == 0) c->nice_level = atoi(v);
        else if (strcmp(k, "LAN_ONLY") == 0) c->lan_only = (atoi(v) != 0);
        else if (strcmp(k, "RESCAN_INTERVAL_S") == 0) c->rescan_interval_s = atoi(v);
        else if (strcmp(k, "WATCHER_DELAY_S") == 0) c->watcher_delay_s = atoi(v);
        else if (strcmp(k, "MAX_SEND_KIBS") == 0) c->max_send_kibs = atoi(v);
        else if (strcmp(k, "MAX_RECV_KIBS") == 0) c->max_recv_kibs = atoi(v);
        else if (strcmp(k, "API_KEY") == 0) snprintf(c->api_key, sizeof(c->api_key), "%s", v);
    }
    fclose(f);
    st_cfg_clamp(c);
}

static bool st_cfg_save(const char *cfg_dir, const st_cfg_t *c) {
    char dir[560], path[600], tmp[620], legacy[600];
    snprintf(dir, sizeof(dir), "%s/syncthing", cfg_dir);
    mkdir(cfg_dir, 0710);
    mkdir(dir, 0700);
    st_cfg_path(cfg_dir, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s/.syncthing.conf.tmp", cfg_dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    char buf[512];
    int n = snprintf(buf, sizeof(buf),
        "ENABLED=%d\n"
        "MEM_LIMIT_MIB=%d\n"
        "CPU_PROCS=%d\n"
        "NICE_LEVEL=%d\n"
        "LAN_ONLY=%d\n"
        "RESCAN_INTERVAL_S=%d\n"
        "WATCHER_DELAY_S=%d\n"
        "MAX_SEND_KIBS=%d\n"
        "MAX_RECV_KIBS=%d\n"
        "API_KEY=%s\n",
        c->enabled ? 1 : 0,
        c->mem_limit_mib,
        c->cpu_procs,
        c->nice_level,
        c->lan_only ? 1 : 0,
        c->rescan_interval_s,
        c->watcher_delay_s,
        c->max_send_kibs,
        c->max_recv_kibs,
        c->api_key);
    bool ok = (n > 0 && write(fd, buf, (size_t)n) == n);
    fsync(fd);
    close(fd);
    if (!ok) { unlink(tmp); return false; }
    if (rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    st_legacy_cfg_path(cfg_dir, legacy, sizeof(legacy));
    unlink(legacy);
    return true;
}

static const char *st_get_addr(void) {
    const char *e = getenv("KORRA_SYNCTHING_ADDR");
    return (e && e[0]) ? e : "127.0.0.1:8384";
}

static const char *st_get_init(void) {
    const char *e = getenv("KORRA_SYNCTHING_INIT");
    return (e && e[0]) ? e : "/etc/init.d/S67korra-syncthing";
}

static const char *st_get_bin(void) {
    const char *e = getenv("KORRA_SYNCTHING_BIN");
    return (e && e[0]) ? e : "/usr/bin/syncthing";
}

static const char *st_get_pidfile(void) {
    const char *e = getenv("KORRA_SYNCTHING_PIDFILE");
    return (e && e[0]) ? e : "/run/korra-syncthing.pid";
}

static const char *st_get_logfile(void) {
    const char *e = getenv("KORRA_SYNCTHING_LOG");
    return (e && e[0]) ? e : "/run/korra-logs/syncthing.log";
}

static bool st_is_data_mounted(const char *data_root) {
    if (!data_root || !data_root[0]) return false;
    /* In unit tests with custom data_root != /mnt/data, check directory exists */
    if (strcmp(data_root, "/mnt/data") != 0) {
        struct stat st;
        return (stat(data_root, &st) == 0 && S_ISDIR(st.st_mode));
    }
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return false;
    char line[512];
    bool mounted = false;
    while (fgets(line, sizeof(line), f)) {
        char dev[128], mnt[256];
        if (sscanf(line, "%127s %255s", dev, mnt) == 2 && strcmp(mnt, data_root) == 0) {
            mounted = true;
            break;
        }
    }
    fclose(f);
    return mounted;
}

static long proc_read_rss_kb(long pid, long *ppid_out) {
    char sp[64];
    snprintf(sp, sizeof(sp), "/proc/%ld/status", pid);
    FILE *sf = fopen(sp, "r");
    if (!sf) return 0;
    long rss = 0, ppid = 0;
    char line[128];
    while (fgets(line, sizeof(line), sf)) {
        if (strncmp(line, "PPid:", 5) == 0) ppid = atol(line + 5);
        else if (strncmp(line, "VmRSS:", 6) == 0) rss = atol(line + 6);
    }
    fclose(sf);
    if (ppid_out) *ppid_out = ppid;
    return rss;
}

static int st_get_pid_and_rss(long *rss_kb) {
    static long s_cached_mon = 0;
    static long s_cached_wrk = 0;
    if (rss_kb) *rss_kb = 0;
    FILE *f = fopen(st_get_pidfile(), "r");
    if (!f) { s_cached_mon = 0; s_cached_wrk = 0; return 0; }
    long pid = 0;
    if (fscanf(f, "%ld", &pid) != 1 || pid <= 1) { fclose(f); s_cached_mon = 0; s_cached_wrk = 0; return 0; }
    fclose(f);
    if (kill((pid_t)pid, 0) != 0) { s_cached_mon = 0; s_cached_wrk = 0; return 0; }
    if (rss_kb) {
        /* Fast path: reuse cached worker PID without scanning /proc on every 5s UI poll */
        if (s_cached_mon == pid && s_cached_wrk == -1) {
            long mrss = proc_read_rss_kb(pid, NULL);
            if (mrss > 0) {
                *rss_kb = mrss;
                return (int)pid;
            }
            s_cached_wrk = 0;
        } else if (s_cached_mon == pid && s_cached_wrk > 1) {
            long wppid = 0;
            long wrss = proc_read_rss_kb(s_cached_wrk, &wppid);
            if (wppid == pid && wrss > 0) {
                *rss_kb = wrss;
                return (int)pid;
            }
            s_cached_wrk = 0;
        }
        long mon_rss = proc_read_rss_kb(pid, NULL);
        long worker_rss = 0, worker_pid = 0;
        /* Syncthing v2 runs either single-process (STMONITORED=1) or monitor (pid) -> worker (ppid == pid) */
        DIR *d = opendir("/proc");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (!isdigit((unsigned char)de->d_name[0])) continue;
                long cpid = atol(de->d_name);
                if (cpid <= 1 || cpid == pid) continue;
                long ppid = 0;
                long crss = proc_read_rss_kb(cpid, &ppid);
                if (ppid == pid && crss > worker_rss) {
                    worker_rss = crss;
                    worker_pid = cpid;
                }
            }
            closedir(d);
        }
        s_cached_mon = pid;
        s_cached_wrk = worker_pid > 1 ? worker_pid : -1;
        *rss_kb = worker_rss > 0 ? worker_rss : mon_rss;
    }
    return (int)pid;
}

/* Decode HTTP chunked transfer-encoding in-place or into newly allocated buffer */
static char *decode_chunked(const char *in, size_t in_len, size_t *out_len) {
    char *out = malloc(in_len + 1);
    if (!out) return NULL;
    size_t pos = 0, opos = 0;
    while (pos < in_len) {
        const char *crlf = memmem(in + pos, in_len - pos, "\r\n", 2);
        if (!crlf) break;
        size_t line_len = (size_t)(crlf - (in + pos));
        char hex[32];
        if (line_len >= sizeof(hex)) break;
        memcpy(hex, in + pos, line_len);
        hex[line_len] = '\0';
        char *semi = strchr(hex, ';');
        if (semi) *semi = '\0';
        unsigned long chunk_sz = strtoul(hex, NULL, 16);
        pos = (size_t)(crlf - in) + 2;
        if (chunk_sz == 0) break;
        if (pos + chunk_sz > in_len) chunk_sz = in_len - pos;
        memcpy(out + opos, in + pos, chunk_sz);
        opos += chunk_sz;
        pos += chunk_sz;
        if (pos + 2 <= in_len && in[pos] == '\r' && in[pos + 1] == '\n') pos += 2;
    }
    out[opos] = '\0';
    if (out_len) *out_len = opos;
    return out;
}

static int s_st_ka_fd = -1;
static int s_st_ka_port = 0;

static void st_ka_close(void) {
    if (s_st_ka_fd >= 0) {
        close(s_st_ka_fd);
        s_st_ka_fd = -1;
    }
    s_st_ka_port = 0;
}

static bool chunked_is_complete(const char *buf, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        const char *crlf = memmem(buf + pos, len - pos, "\r\n", 2);
        if (!crlf) return false;
        size_t llen = (size_t)(crlf - (buf + pos));
        if (llen == 0 || llen >= 32) return false;
        char hex[32];
        memcpy(hex, buf + pos, llen);
        hex[llen] = '\0';
        char *semi = strchr(hex, ';');
        if (semi) *semi = '\0';
        unsigned long csz = strtoul(hex, NULL, 16);
        pos = (size_t)(crlf - buf) + 2;
        if (csz == 0) {
            /* Expect trailing \r\n (or trailers ending in \r\n\r\n) */
            if (pos + 2 <= len && buf[pos] == '\r' && buf[pos + 1] == '\n') return true;
            return memmem(buf + pos, len - pos, "\r\n\r\n", 4) != NULL;
        }
        if (pos + csz + 2 > len) return false;
        pos += csz + 2;
    }
    return false;
}

/* Loopback-only HTTP/1.1 Keep-Alive client for Syncthing REST API (auto-retries stale sockets) */
static int st_http_req(const char *api_key, const char *method, const char *path,
                       const char *body, char **out_body, size_t *out_len) {
    if (out_body) *out_body = NULL;
    if (out_len) *out_len = 0;

    const char *addr_str = st_get_addr();
    char host[64] = "127.0.0.1";
    int port = 8384;
    const char *colon = strchr(addr_str, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - addr_str);
        if (hlen > 0 && hlen < sizeof(host)) {
            memcpy(host, addr_str, hlen);
            host[hlen] = '\0';
        }
        port = atoi(colon + 1);
    }
    /* Strictly restrict to loopback */
    if (strcmp(host, "127.0.0.1") != 0 && strcmp(host, "localhost") != 0)
        return -1;
    if (port <= 0 || port > 65535) return -1;

    size_t blen = body ? strlen(body) : 0;
    sbuf_t req;
    sb_init(&req, 512 + blen);
    sb_appendf(&req, "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: keep-alive\r\n",
               method, path, port);
    if (api_key && api_key[0])
        sb_appendf(&req, "X-API-Key: %s\r\n", api_key);
    if (body)
        sb_appendf(&req, "Content-Type: application/json\r\nContent-Length: %zu\r\n", blen);
    sb_append(&req, "\r\n");
    if (body && blen > 0) sb_append_n(&req, body, blen);

    char *raw = NULL;
    size_t len = 0;
    size_t hdr_off = 0;
    bool has_hdr = false;
    bool keep_open = false;
    bool body_complete = false;

    for (int attempt = 0; attempt < 2; attempt++) {
        bool reused = false;
        if (s_st_ka_fd >= 0 && s_st_ka_port == port) {
            reused = true;
        } else {
            st_ka_close();
            int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd < 0) { free(req.buf); return -1; }
            struct timeval tv = { .tv_sec = 2, .tv_usec = 500000 };
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            struct sockaddr_in sa;
            memset(&sa, 0, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)port);
            sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
                close(fd);
                free(req.buf);
                return -1;
            }
            s_st_ka_fd = fd;
            s_st_ka_port = port;
        }

        size_t sent = 0;
        bool send_ok = true;
        while (sent < req.len) {
            ssize_t w = send(s_st_ka_fd, req.buf + sent, req.len - sent, MSG_NOSIGNAL);
            if (w <= 0) {
                if (w < 0 && errno == EINTR) continue;
                send_ok = false;
                break;
            }
            sent += (size_t)w;
        }
        if (!send_ok) {
            st_ka_close();
            if (reused) continue;
            free(req.buf);
            return -1;
        }

        size_t cap = 8192;
        len = 0;
        hdr_off = 0;
        has_hdr = false;
        keep_open = false;
        body_complete = false;
        raw = malloc(cap);
        if (!raw) { st_ka_close(); free(req.buf); return -1; }

        bool is_chunked = false;
        bool has_cl = false;
        size_t content_len = 0;
        bool srv_close = false;
        bool got_eof = false;

        for (;;) {
            if (len + 4096 >= cap) {
                if (cap >= ST_MAX_RESP_SZ) break;
                size_t ncap = cap * 2;
                if (ncap > ST_MAX_RESP_SZ) ncap = ST_MAX_RESP_SZ;
                char *nb = realloc(raw, ncap);
                if (!nb) break;
                raw = nb;
                cap = ncap;
            }
            ssize_t r = recv(s_st_ka_fd, raw + len, cap - len - 1, 0);
            if (r < 0) {
                if (errno == EINTR) continue;
                st_ka_close();
                break;
            }
            if (r == 0) {
                got_eof = true;
                st_ka_close();
                break;
            }
            len += (size_t)r;
            raw[len] = '\0';

            if (!has_hdr) {
                char *he = memmem(raw, len, "\r\n\r\n", 4);
                if (he) {
                    has_hdr = true;
                    hdr_off = (size_t)(he - raw);
                    char saved = raw[hdr_off];
                    raw[hdr_off] = '\0';
                    if (strncmp(raw, "HTTP/1.0", 8) == 0 ||
                        strcasestr(raw, "Connection: close") != NULL) {
                        srv_close = true;
                    }
                    if (strcasestr(raw, "Transfer-Encoding: chunked") != NULL) {
                        is_chunked = true;
                    }
                    const char *cl = strcasestr(raw, "\r\nContent-Length:");
                    if (cl) {
                        content_len = (size_t)strtoull(cl + 17, NULL, 10);
                        has_cl = true;
                    }
                    raw[hdr_off] = saved;
                }
            }
            if (has_hdr) {
                size_t body_got = len - (hdr_off + 4);
                if (has_cl && body_got >= content_len) {
                    body_complete = true;
                    keep_open = (!srv_close && body_got == content_len);
                    break;
                }
                if (is_chunked && chunked_is_complete(raw + hdr_off + 4, body_got)) {
                    body_complete = true;
                    keep_open = !srv_close;
                    break;
                }
            }
        }

        if (has_hdr) {
            if (!body_complete && !has_cl && !is_chunked && got_eof) body_complete = true;
            break;
        }
        free(raw);
        raw = NULL;
        if (reused && got_eof) continue;
        free(req.buf);
        return -1;
    }

    free(req.buf);
    if (!keep_open) st_ka_close();
    if (!raw || !has_hdr || !body_complete) { free(raw); return -1; }
    raw[len] = '\0';
    int code = 0;
    if (sscanf(raw, "HTTP/%*d.%*d %d", &code) != 1) { free(raw); return -1; }

    raw[hdr_off] = '\0';
    bool chunked = (strcasestr(raw, "Transfer-Encoding: chunked") != NULL);
    const char *body_start = raw + hdr_off + 4;
    size_t body_len = len - (hdr_off + 4);

    char *res_body = NULL;
    size_t res_len = 0;
    if (chunked) {
        res_body = decode_chunked(body_start, body_len, &res_len);
    } else {
        res_body = malloc(body_len + 1);
        if (res_body) {
            memcpy(res_body, body_start, body_len);
            res_body[body_len] = '\0';
            res_len = body_len;
        }
    }
    free(raw);
    if (out_body) *out_body = res_body;
    else free(res_body);
    if (out_len) *out_len = res_len;
    return code;
}

static bool st_run_init(const char *action) {
    const char *init = st_get_init();
    if (access(init, X_OK) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execl(init, init, action, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* Lightweight JSON helpers (self-contained) */
static const char *j_find_key(const char *json, const char *key) {
    if (!json || !key) return NULL;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = p + plen;
        while (*q && isspace((unsigned char)*q)) q++;
        if (*q == ':') {
            q++;
            while (*q && isspace((unsigned char)*q)) q++;
            return q;
        }
        p += plen;
    }
    return NULL;
}

static bool j_get_str(const char *json, const char *key, char *out, size_t osz) {
    const char *v = j_find_key(json, key);
    if (!v || *v != '"') return false;
    v++;
    size_t i = 0;
    while (*v && *v != '"') {
        if (*v == '\\' && v[1]) {
            v++;
            char c = *v;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            if (i + 1 < osz) out[i++] = c;
        } else {
            if (i + 1 < osz) out[i++] = *v;
        }
        v++;
    }
    out[i] = '\0';
    return true;
}

static bool j_get_int(const char *json, const char *key, int *out) {
    const char *v = j_find_key(json, key);
    if (!v) return false;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    *out = atoi(v);
    return true;
}

static bool j_get_bool(const char *json, const char *key, bool *out) {
    const char *v = j_find_key(json, key);
    if (!v) return false;
    if (strncmp(v, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(v, "false", 5) == 0) { *out = false; return true; }
    if (*v == '1') { *out = true; return true; }
    if (*v == '0') { *out = false; return true; }
    return false;
}

/* Validation helpers */
static bool valid_device_id(const char *id) {
    size_t n = strlen(id);
    if (n < 10 || n > 80) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!isalnum(c) && c != '-') return false;
    }
    return true;
}

static bool valid_folder_id(const char *id) {
    size_t n = strlen(id);
    if (n < 1 || n > 64) return false;
    if (strstr(id, "..")) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

static bool resolve_folder_path(const char *data_root, const char *in, char *out, size_t osz) {
    if (!data_root || !in || !in[0]) return false;
    char tmp[512];
    size_t drlen = strlen(data_root);
    while (drlen > 1 && data_root[drlen - 1] == '/') drlen--;

    if (in[0] == '/') {
        if (strncmp(in, data_root, drlen) != 0) return false;
        if (in[drlen] != '\0' && in[drlen] != '/') return false;
        if (strlen(in) >= sizeof(tmp)) return false;
        memcpy(tmp, in, strlen(in) + 1);
    } else {
        size_t inlen = strlen(in);
        if (drlen + 1 + inlen >= sizeof(tmp)) return false;
        memcpy(tmp, data_root, drlen);
        tmp[drlen] = '/';
        memcpy(tmp + drlen + 1, in, inlen + 1);
    }

    /* Strip trailing slashes except root */
    size_t tl = strlen(tmp);
    while (tl > drlen && tmp[tl - 1] == '/') tmp[--tl] = '\0';

    /* Reject traversal, control chars, or internal DB directory */
    if (strstr(tmp, "..") || strstr(tmp, "//")) return false;
    for (size_t i = 0; i < tl; i++) {
        if ((unsigned char)tmp[i] < 0x20) return false;
    }
    char forbidden[560];
    snprintf(forbidden, sizeof(forbidden), "%.*s/.korra-syncthing", (int)drlen, data_root);
    if (strcmp(tmp, forbidden) == 0 ||
        (strncmp(tmp, forbidden, strlen(forbidden)) == 0 && tmp[strlen(forbidden)] == '/')) {
        return false;
    }
    snprintf(out, osz, "%s", tmp);
    return true;
}

/* Walk descriptors, never symlinks. Only grant access to the selected root
 * and traversal through its parents; regular files retain their mode. */
static bool prepare_folder(const char *root, const char *path) {
    size_t root_len = strlen(root);
    while (root_len > 1 && root[root_len-1] == '/') root_len--;
    if (strlen(path) <= root_len) return false;
    const char *rel = path + root_len;
    while (*rel == '/') rel++;
    if (!*rel || *rel == '.' || strstr(rel, "/.")) return false;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", rel);
    int dir = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return false;
    char *next = buf, *part;
    bool ok = true;
    while ((part = strsep(&next, "/"))) {
        if (!*part || *part == '.') { ok = false; break; }
        if (mkdirat(dir, part, 0755) && errno != EEXIST) { ok = false; break; }
        int child = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (child < 0) { ok = false; break; }
        close(dir);
        dir = child;
        if (geteuid() == 0 && !strcmp(root, "/mnt/data")) {
            struct stat st;
            if (fstat(dir, &st)) { ok = false; break; }
            if (next && ((st.st_gid == 200 && (st.st_mode & S_IXGRP)) ||
                         (st.st_gid != 200 && (st.st_mode & S_IXOTH)))) continue;
            mode_t want = next ? 0010 : 02770;
            if ((st.st_gid != 200 && fchown(dir, -1, 200)) ||
                ((st.st_mode & want) != want && fchmod(dir, (st.st_mode & 07777) | want))) {
                ok = false; break;
            }
        }
    }
    close(dir);
    return ok;
}

static void url_encode_id(const char *in, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && pos + 4 < osz; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.') {
            out[pos++] = (char)*p;
        } else {
            out[pos++] = '%';
            out[pos++] = hex[*p >> 4];
            out[pos++] = hex[*p & 0x0F];
        }
    }
    out[pos] = '\0';
}

/* Extract top-level folder "id" fields from Syncthing /rest/config/folders JSON array */
static int extract_folder_ids(const char *json, char ids[][65], int max_ids) {
    if (!json) return 0;
    int count = 0;
    int b_depth = 0, c_depth = 0;
    bool in_str = false, esc = false;
    for (const char *p = json; *p && count < max_ids; p++) {
        if (in_str) {
            if (esc) { esc = false; continue; }
            if (*p == '\\') { esc = true; continue; }
            if (*p == '"') { in_str = false; continue; }
            continue;
        }
        if (*p == '[') { b_depth++; continue; }
        if (*p == ']') { b_depth--; continue; }
        if (*p == '{') { c_depth++; continue; }
        if (*p == '}') { c_depth--; continue; }
        if (*p == '"') {
            if (b_depth == 1 && c_depth == 1 && strncmp(p, "\"id\"", 4) == 0) {
                const char *q = p + 4;
                while (*q && isspace((unsigned char)*q)) q++;
                if (*q == ':') {
                    q++;
                    while (*q && isspace((unsigned char)*q)) q++;
                    if (*q == '"') {
                        q++;
                        size_t i = 0;
                        while (*q && *q != '"' && i < 64) {
                            if (*q == '\\' && q[1]) q++;
                            ids[count][i++] = *q++;
                        }
                        ids[count][i] = '\0';
                        if (i > 0 && valid_folder_id(ids[count])) count++;
                        p = *q ? q : q - 1;
                        continue;
                    }
                }
            }
            in_str = true;
        }
    }
    return count;
}

static bool st_apply_live_tuning(const st_cfg_t *c) {
    char opt[640];
    const char *wan = c->lan_only ? "false" : "true";
    const char *listen = c->lan_only ? "[\"tcp://0.0.0.0:22000\"]" : "[\"default\"]";
    snprintf(opt, sizeof(opt),
        "{\"globalAnnounceEnabled\":%s,\"relaysEnabled\":%s,\"natEnabled\":%s,"
        "\"localAnnounceEnabled\":true,\"listenAddresses\":%s,"
        "\"maxFolderConcurrency\":1,\"maxConcurrentIncomingRequestKiB\":16384,"
        "\"progressUpdateIntervalS\":-1,\"autoUpgradeIntervalH\":0,"
        "\"urAccepted\":-1,\"crashReportingEnabled\":false,"
        "\"maxSendKbps\":%d,\"maxRecvKbps\":%d,"
        "\"defaultFolderPath\":\"/mnt/data/Sync\"}",
        wan, wan, wan, listen, c->max_send_kibs, c->max_recv_kibs);
    int r1 = st_http_req(c->api_key, "PATCH", "/rest/config/options", opt, NULL, NULL);

    char def[448];
    snprintf(def, sizeof(def),
        "{\"rescanIntervalS\":%d,\"fsWatcherEnabled\":true,"
        "\"fsWatcherDelayS\":%d,\"caseSensitiveFS\":true,\"weakHashThresholdPct\":101,"
        "\"copiers\":1,\"hashers\":1,\"pullerMaxPendingKiB\":8192,"
        "\"scanProgressIntervalS\":-1,\"minDiskFree\":{\"value\":1,\"unit\":\"%%\"}}",
        c->rescan_interval_s, c->watcher_delay_s);
    int r2 = st_http_req(c->api_key, "PATCH", "/rest/config/defaults/folder", def, NULL, NULL);
    return (r1 >= 200 && r1 < 300 && r2 >= 200 && r2 < 300);
}

static bool looks_like_json(const char *s, char open_ch) {
    if (!s) return false;
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s != open_ch) return false;
    char close_ch = (open_ch == '{') ? '}' : ((open_ch == '[') ? ']' : '\0');
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    return (n >= 2 && s[n - 1] == close_ch);
}

static char *devices, *folders, *pending_devices, *pending_folders;
static time_t expires;
static int owner_pid;

void korra_sync_invalidate(void) {
    free(devices); free(folders); free(pending_devices); free(pending_folders);
    devices = folders = pending_devices = pending_folders = NULL;
    expires = 0;
}

korra_sync_resp_t korra_sync_get_status(const char *cfg_dir, const char *data_root, bool poll) {
    st_cfg_t c;
    st_cfg_load(cfg_dir, &c);
    bool installed = (access(st_get_bin(), X_OK) == 0);
    bool data_mounted = st_is_data_mounted(data_root);
    long rss_kb = 0;
    int pid = st_get_pid_and_rss(&rss_kb);

    char *sys_json = NULL, *conn_json = NULL;
    struct timespec now = {0};
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (!poll || owner_pid != pid || now.tv_sec >= expires) korra_sync_invalidate();
    bool api_up = false;

    /* Probe REST API if daemon PID is alive OR custom mock addr is configured */
    bool custom_addr = (getenv("KORRA_SYNCTHING_ADDR") != NULL);
    if (pid > 0 || (custom_addr && c.enabled)) {
        int code = st_http_req(c.api_key, "GET", "/rest/system/status", NULL, &sys_json, NULL);
        if (code == 200 && looks_like_json(sys_json, '{')) {
            api_up = true;
            st_http_req(c.api_key, "GET", "/rest/system/connections", NULL, &conn_json, NULL);
            if (!expires) {
                owner_pid = pid;
                st_http_req(c.api_key, "GET", "/rest/config/devices", NULL, &devices, NULL);
                st_http_req(c.api_key, "GET", "/rest/config/folders", NULL, &folders, NULL);
                st_http_req(c.api_key, "GET", "/rest/cluster/pending/devices", NULL, &pending_devices, NULL);
                st_http_req(c.api_key, "GET", "/rest/cluster/pending/folders", NULL, &pending_folders, NULL);
                if (looks_like_json(devices, '[') && looks_like_json(folders, '[') &&
                    looks_like_json(pending_devices, '{') && looks_like_json(pending_folders, '{'))
                    expires = now.tv_sec + 30;
            }
        } else {
            free(sys_json);
            sys_json = NULL;
        }
    }

    sbuf_t sb;
    sb_init(&sb, 4096);
    sb_appendf(&sb,
        "{\"ok\":true,\"installed\":%s,\"enabled\":%s,\"running\":%s,"
        "\"api_ready\":%s,\"pid\":%d,\"rss_kb\":%ld,\"data_mounted\":%s,"
        "\"config\":{\"mem_limit_mib\":%d,\"cpu_procs\":%d,\"nice_level\":%d,"
        "\"lan_only\":%s,\"rescan_interval_s\":%d,\"watcher_delay_s\":%d,"
        "\"max_send_kibs\":%d,\"max_recv_kibs\":%d},",
        (installed || custom_addr) ? "true" : "false",
        c.enabled ? "true" : "false",
        (pid > 0 || api_up) ? "true" : "false",
        api_up ? "true" : "false",
        pid, rss_kb,
        data_mounted ? "true" : "false",
        c.mem_limit_mib, c.cpu_procs, c.nice_level,
        c.lan_only ? "true" : "false",
        c.rescan_interval_s, c.watcher_delay_s,
        c.max_send_kibs, c.max_recv_kibs);

    sb_append(&sb, "\"system\":");
    sb_append(&sb, looks_like_json(sys_json, '{') ? sys_json : "null");
    sb_append(&sb, ",\"connections\":");
    sb_append(&sb, looks_like_json(conn_json, '{') ? conn_json : "null");
    if (!api_up) korra_sync_invalidate();
    char *devs_json = devices, *flds_json = folders, *pdev_json = pending_devices, *pfld_json = pending_folders;
    sb_append(&sb, ",\"devices\":");
    sb_append(&sb, looks_like_json(devs_json, '[') ? devs_json : "[]");
    sb_append(&sb, ",\"folders\":");
    sb_append(&sb, looks_like_json(flds_json, '[') ? flds_json : "[]");
    sb_append(&sb, ",\"pending_devices\":");
    sb_append(&sb, looks_like_json(pdev_json, '{') ? pdev_json : "{}");
    sb_append(&sb, ",\"pending_folders\":");
    sb_append(&sb, looks_like_json(pfld_json, '{') ? pfld_json : "{}");

    sb_append(&sb, ",\"folder_stats\":{");
    bool scanning = false;
    if (api_up && looks_like_json(flds_json, '[')) {
        char fids[ST_MAX_FOLDERS][65];
        int nf = extract_folder_ids(flds_json, fids, ST_MAX_FOLDERS);
        int wrote = 0;
        for (int i = 0; i < nf; i++) {
            char enc[196], ep[256];
            url_encode_id(fids[i], enc, sizeof(enc));
            snprintf(ep, sizeof(ep), "/rest/db/status?folder=%s", enc);
            char *fs = NULL;
            int sc = st_http_req(c.api_key, "GET", ep, NULL, &fs, NULL);
            if (sc == 200 && looks_like_json(fs, '{')) {
                if (wrote > 0) sb_append_n(&sb, ",", 1);
                sb_append_json_str(&sb, fids[i]);
                sb_append_n(&sb, ":", 1);
                char state[32];
                if (j_get_str(fs, "state", state, sizeof(state)) && !strcmp(state, "scanning")) scanning = true;
                sb_append(&sb, fs);
                wrote++;
            }
            free(fs);
        }
    }
    sb_append(&sb, "}");
    if (scanning) {
        char *events = NULL;
        int code = st_http_req(c.api_key, "GET", "/rest/events?events=FolderScanProgress&limit=8&timeout=0", NULL, &events, NULL);
        if (code == 200 && looks_like_json(events, '[')) {
            sb_append(&sb, ",\"scan_events\":");
            sb_append(&sb, events);
        }
        free(events);
    }
    sb_append(&sb, "}");

    free(sys_json); free(conn_json);

    korra_sync_resp_t r = { 200, sb.buf };
    return r;
}

korra_sync_resp_t korra_sync_post_config(const char *cfg_dir, const char *data_root, const char *body) {
    if (!body) return make_err(400, "empty_body");
    st_cfg_t old_c, c;
    st_cfg_load(cfg_dir, &old_c);
    c = old_c;

    bool bval;
    int ival;
    if (j_get_bool(body, "enabled", &bval)) c.enabled = bval;
    if (j_get_int(body, "mem_limit_mib", &ival)) c.mem_limit_mib = ival;
    if (j_get_int(body, "cpu_procs", &ival)) c.cpu_procs = ival;
    if (j_get_int(body, "nice_level", &ival)) c.nice_level = ival;
    if (j_get_bool(body, "lan_only", &bval)) c.lan_only = bval;
    if (j_get_int(body, "rescan_interval_s", &ival)) c.rescan_interval_s = ival;
    if (j_get_int(body, "watcher_delay_s", &ival)) c.watcher_delay_s = ival;
    if (j_get_int(body, "max_send_kibs", &ival)) c.max_send_kibs = ival;
    if (j_get_int(body, "max_recv_kibs", &ival)) c.max_recv_kibs = ival;
    st_cfg_clamp(&c);

    if (c.enabled && !st_is_data_mounted(data_root)) {
        return make_err(400, "data_volume_not_mounted");
    }

    if (!c.api_key[0]) st_gen_api_key(c.api_key, sizeof(c.api_key));
    if (!st_cfg_save(cfg_dir, &c)) return make_err(500, "config_save_failed");

    bool need_restart = (c.mem_limit_mib != old_c.mem_limit_mib ||
                         c.cpu_procs != old_c.cpu_procs ||
                         c.nice_level != old_c.nice_level);
    int pid = st_get_pid_and_rss(NULL);

    if (!c.enabled) {
        if (pid > 0) st_run_init("stop");
    } else if (pid <= 0) {
        st_run_init("start");
    } else if (need_restart) {
        st_run_init("restart");
    } else {
        st_apply_live_tuning(&c);
    }

    return korra_sync_get_status(cfg_dir, data_root, false);
}

korra_sync_resp_t korra_sync_post_device(const char *cfg_dir, const char *body) {
    if (!body) return make_err(400, "empty_body");
    st_cfg_t c;
    st_cfg_load(cfg_dir, &c);
    char action[32] = "", dev_id[96] = "", name[128] = "";
    if (!j_get_str(body, "action", action, sizeof(action)))
        return make_err(400, "missing_action");
    if (!j_get_str(body, "device_id", dev_id, sizeof(dev_id)) || !valid_device_id(dev_id))
        return make_err(400, "invalid_device_id");

    /* Normalize device ID to uppercase */
    for (char *p = dev_id; *p; p++) *p = (char)toupper((unsigned char)*p);

    char ep[256];
    char *resp = NULL;
    int code = -1;

    if (strcmp(action, "add") == 0) {
        j_get_str(body, "name", name, sizeof(name));
        bool auto_accept = false, introducer = false;
        j_get_bool(body, "auto_accept", &auto_accept);
        j_get_bool(body, "introducer", &introducer);
        sbuf_t pl;
        sb_init(&pl, 384);
        sb_append(&pl, "{\"deviceID\":");
        sb_append_json_str(&pl, dev_id);
        sb_append(&pl, ",\"name\":");
        sb_append_json_str(&pl, name[0] ? name : dev_id);
        sb_appendf(&pl, ",\"addresses\":[\"dynamic\"],\"compression\":\"metadata\","
                        "\"introducer\":%s,\"autoAcceptFolders\":%s,\"paused\":false}",
                   introducer ? "true" : "false",
                   auto_accept ? "true" : "false");
        snprintf(ep, sizeof(ep), "/rest/config/devices/%s", dev_id);
        code = st_http_req(c.api_key, "PUT", ep, pl.buf, &resp, NULL);
        free(pl.buf);
    } else if (strcmp(action, "remove") == 0) {
        snprintf(ep, sizeof(ep), "/rest/config/devices/%s", dev_id);
        code = st_http_req(c.api_key, "DELETE", ep, NULL, &resp, NULL);
    } else if (strcmp(action, "pause") == 0 || strcmp(action, "resume") == 0) {
        snprintf(ep, sizeof(ep), "/rest/config/devices/%s", dev_id);
        const char *pl = (strcmp(action, "pause") == 0) ? "{\"paused\":true}" : "{\"paused\":false}";
        code = st_http_req(c.api_key, "PATCH", ep, pl, &resp, NULL);
    } else if (strcmp(action, "dismiss_pending") == 0) {
        snprintf(ep, sizeof(ep), "/rest/cluster/pending/devices?device=%s", dev_id);
        code = st_http_req(c.api_key, "DELETE", ep, NULL, &resp, NULL);
    } else {
        return make_err(400, "unknown_action");
    }

    if (code >= 200 && code < 300) {
        free(resp);
        korra_sync_resp_t ok = { 200, strdup("{\"ok\":true}") };
        return ok;
    }
    korra_sync_resp_t er = make_err(code > 0 ? code : 502,
                                    (resp && resp[0]) ? resp : "syncthing_api_unreachable");
    free(resp);
    return er;
}

/* Parse "device_ids":["ID1","ID2"] from request body */
static void append_folder_devices(sbuf_t *pl, const char *body, const char *my_id) {
    sb_append(pl, "\"devices\":[");
    int count = 0;
    if (my_id && valid_device_id(my_id)) {
        sb_append(pl, "{\"deviceID\":");
        sb_append_json_str(pl, my_id);
        sb_append(pl, "}");
        count++;
    }
    const char *arr = j_find_key(body, "device_ids");
    if (arr && *arr == '[') {
        const char *p = arr + 1;
        while (*p && *p != ']') {
            while (*p && *p != '"' && *p != ']') p++;
            if (*p != '"') break;
            p++;
            char id[96];
            size_t i = 0;
            while (*p && *p != '"' && i + 1 < sizeof(id)) {
                if (*p == '\\' && p[1]) p++;
                id[i++] = (char)toupper((unsigned char)*p++);
            }
            id[i] = '\0';
            if (*p == '"') p++;
            if (valid_device_id(id) && (!my_id || strcmp(id, my_id) != 0)) {
                if (count > 0) sb_append_n(pl, ",", 1);
                sb_append(pl, "{\"deviceID\":");
                sb_append_json_str(pl, id);
                sb_append(pl, "}");
                count++;
            }
        }
    }
    sb_append(pl, "]");
}

korra_sync_resp_t korra_sync_post_folder(const char *cfg_dir, const char *data_root, const char *body) {
    if (!body) return make_err(400, "empty_body");
    st_cfg_t c;
    st_cfg_load(cfg_dir, &c);
    char action[32] = "", fid[96] = "";
    if (!j_get_str(body, "action", action, sizeof(action)))
        return make_err(400, "missing_action");
    if (!j_get_str(body, "id", fid, sizeof(fid)) || !valid_folder_id(fid))
        return make_err(400, "invalid_folder_id");

    char enc_id[196], ep[320];
    url_encode_id(fid, enc_id, sizeof(enc_id));
    char *resp = NULL;
    int code = -1;

    if (strcmp(action, "add") == 0 || strcmp(action, "update") == 0) {
        char label[128] = "", raw_path[512] = "", safe_path[512] = "", ftype[32] = "sendreceive";
        j_get_str(body, "label", label, sizeof(label));
        if (!j_get_str(body, "path", raw_path, sizeof(raw_path)) ||
            !resolve_folder_path(data_root, raw_path, safe_path, sizeof(safe_path))) {
            return make_err(400, "invalid_folder_path");
        }
        j_get_str(body, "type", ftype, sizeof(ftype));
        if (strcmp(ftype, "sendreceive") != 0 &&
            strcmp(ftype, "receiveonly") != 0 &&
            strcmp(ftype, "sendonly") != 0) {
            return make_err(400, "invalid_folder_type");
        }
        int rescan_s = c.rescan_interval_s;
        int watch_delay = c.watcher_delay_s;
        bool watcher = true;
        j_get_int(body, "rescan_interval_s", &rescan_s);
        j_get_int(body, "watcher_delay_s", &watch_delay);
        j_get_bool(body, "fs_watcher", &watcher);
        if (rescan_s < 300) rescan_s = 300;
        if (rescan_s > 604800) rescan_s = 604800;
        if (watch_delay < 5) watch_delay = 5;
        if (watch_delay > 600) watch_delay = 600;

        if (!prepare_folder(data_root, safe_path)) return make_err(400, "invalid_folder_path");

        /* Fetch local device ID so it's included in folder devices */
        char my_id[96] = "";
        char *sys = NULL;
        if (st_http_req(c.api_key, "GET", "/rest/system/status", NULL, &sys, NULL) == 200 && sys) {
            j_get_str(sys, "myID", my_id, sizeof(my_id));
        }
        free(sys);

        sbuf_t pl;
        sb_init(&pl, 768);
        sb_append(&pl, "{\"id\":");
        sb_append_json_str(&pl, fid);
        sb_append(&pl, ",\"label\":");
        sb_append_json_str(&pl, label[0] ? label : fid);
        sb_append(&pl, ",\"path\":");
        sb_append_json_str(&pl, safe_path);
        sb_append(&pl, ",\"type\":");
        sb_append_json_str(&pl, ftype);
        /* Syncthing buffers all pending files for progress, so this is opt-in. */
        bool detail = false;
        if (j_get_bool(body, "scan_progress", &detail) || !strcmp(action, "add"))
            sb_appendf(&pl, ",\"scanProgressIntervalS\":%d", detail ? 10 : -1);
        bool ignore_perms = false;
        if (j_get_bool(body, "ignore_perms", &ignore_perms))
            sb_appendf(&pl, ",\"ignorePerms\":%s", ignore_perms ? "true" : "false");
        sb_appendf(&pl,
            ",\"rescanIntervalS\":%d,\"fsWatcherEnabled\":%s,\"fsWatcherDelayS\":%d,"
            "\"caseSensitiveFS\":true,\"weakHashThresholdPct\":101,"
            "\"copiers\":1,\"hashers\":1,\"pullerMaxPendingKiB\":8192,"
            "\"minDiskFree\":{\"value\":1,\"unit\":\"%%\"},",
            rescan_s, watcher ? "true" : "false", watch_delay);
        append_folder_devices(&pl, body, my_id);
        sb_append(&pl, "}");

        snprintf(ep, sizeof(ep), "/rest/config/folders/%s", enc_id);
        const char *m = (strcmp(action, "add") == 0) ? "PUT" : "PATCH";
        code = st_http_req(c.api_key, m, ep, pl.buf, &resp, NULL);
        free(pl.buf);
    } else if (strcmp(action, "remove") == 0) {
        snprintf(ep, sizeof(ep), "/rest/config/folders/%s", enc_id);
        code = st_http_req(c.api_key, "DELETE", ep, NULL, &resp, NULL);
    } else if (strcmp(action, "rescan") == 0) {
        snprintf(ep, sizeof(ep), "/rest/db/scan?folder=%s", enc_id);
        code = st_http_req(c.api_key, "POST", ep, "", &resp, NULL);
    } else if (strcmp(action, "revert") == 0) {
        snprintf(ep, sizeof(ep), "/rest/db/revert?folder=%s", enc_id);
        code = st_http_req(c.api_key, "POST", ep, "", &resp, NULL);
    } else if (strcmp(action, "pause") == 0 || strcmp(action, "resume") == 0) {
        snprintf(ep, sizeof(ep), "/rest/config/folders/%s", enc_id);
        const char *pl = (strcmp(action, "pause") == 0) ? "{\"paused\":true}" : "{\"paused\":false}";
        code = st_http_req(c.api_key, "PATCH", ep, pl, &resp, NULL);
    } else if (strcmp(action, "dismiss_pending") == 0) {
        char dev_id[96] = "";
        if (!j_get_str(body, "device_id", dev_id, sizeof(dev_id)) || !valid_device_id(dev_id))
            return make_err(400, "invalid_device_id");
        snprintf(ep, sizeof(ep), "/rest/cluster/pending/folders?folder=%.160s&device=%.95s", enc_id, dev_id);
        code = st_http_req(c.api_key, "DELETE", ep, NULL, &resp, NULL);
    } else {
        return make_err(400, "unknown_action");
    }

    if (code >= 200 && code < 300) {
        free(resp);
        korra_sync_resp_t ok = { 200, strdup("{\"ok\":true}") };
        return ok;
    }
    korra_sync_resp_t er = make_err(code > 0 ? code : 502,
                                    (resp && resp[0]) ? resp : "syncthing_api_unreachable");
    free(resp);
    return er;
}

korra_sync_resp_t korra_sync_get_ignores(const char *cfg_dir, const char *folder_id) {
    if (!folder_id || !valid_folder_id(folder_id))
        return make_err(400, "invalid_folder_id");
    st_cfg_t c;
    st_cfg_load(cfg_dir, &c);
    char enc_id[196], ep[256];
    url_encode_id(folder_id, enc_id, sizeof(enc_id));
    snprintf(ep, sizeof(ep), "/rest/db/ignores?folder=%s", enc_id);
    char *resp = NULL;
    int code = st_http_req(c.api_key, "GET", ep, NULL, &resp, NULL);
    if (code == 200 && looks_like_json(resp, '{')) {
        sbuf_t sb;
        sb_init(&sb, strlen(resp) + 32);
        sb_append(&sb, "{\"ok\":true,\"data\":");
        sb_append(&sb, resp);
        sb_append(&sb, "}");
        free(resp);
        korra_sync_resp_t r = { 200, sb.buf };
        return r;
    }
    korra_sync_resp_t er = make_err(code > 0 ? code : 502,
                                    (resp && resp[0]) ? resp : "syncthing_api_unreachable");
    free(resp);
    return er;
}

korra_sync_resp_t korra_sync_post_ignores(const char *cfg_dir, const char *body) {
    if (!body) return make_err(400, "empty_body");
    char fid[96] = "";
    if (!j_get_str(body, "folder", fid, sizeof(fid)) || !valid_folder_id(fid))
        return make_err(400, "invalid_folder_id");
    char text[16384] = "";
    j_get_str(body, "text", text, sizeof(text));

    sbuf_t pl;
    sb_init(&pl, strlen(text) + 128);
    sb_append(&pl, "{\"ignore\":[");
    int cnt = 0;
    char *p = text;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t l = strlen(p);
        while (l > 0 && p[l - 1] == '\r') p[--l] = '\0';
        if (cnt > 0) sb_append_n(&pl, ",", 1);
        sb_append_json_str(&pl, p);
        cnt++;
        if (!nl) break;
        p = nl + 1;
    }
    sb_append(&pl, "]}");

    st_cfg_t c;
    st_cfg_load(cfg_dir, &c);
    char enc_id[196], ep[256];
    url_encode_id(fid, enc_id, sizeof(enc_id));
    snprintf(ep, sizeof(ep), "/rest/db/ignores?folder=%s", enc_id);
    char *resp = NULL;
    int code = st_http_req(c.api_key, "POST", ep, pl.buf, &resp, NULL);
    free(pl.buf);
    if (code >= 200 && code < 300) {
        free(resp);
        korra_sync_resp_t ok = { 200, strdup("{\"ok\":true}") };
        return ok;
    }
    korra_sync_resp_t er = make_err(code > 0 ? code : 502,
                                    (resp && resp[0]) ? resp : "syncthing_api_unreachable");
    free(resp);
    return er;
}

korra_sync_resp_t korra_sync_get_logs(void) {
    sbuf_t sb;
    sb_init(&sb, 4096);
    sb_append(&sb, "{\"ok\":true,\"lines\":[");
    FILE *f = st_fopen_safe_reg(st_get_logfile());
    if (f) {
        char *ring[120];
        memset(ring, 0, sizeof(ring));
        size_t total = 0;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            free(ring[total % 120]);
            ring[total % 120] = strdup(line);
            total++;
        }
        fclose(f);
        size_t start = total > 120 ? total - 120 : 0;
        for (size_t i = start; i < total; i++) {
            if (i > start) sb_append_n(&sb, ",", 1);
            sb_append_json_str(&sb, ring[i % 120]);
        }
        for (size_t i = 0; i < 120; i++) free(ring[i]);
    }
    sb_append(&sb, "]}");
    korra_sync_resp_t r = { 200, sb.buf };
    return r;
}
