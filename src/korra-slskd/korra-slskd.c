/*
 * korra-slskd — Ultra-lightweight native C Soulseek daemon for KorraOS
 *
 * Features:
 *   - Non-blocking poll() event loop (~2 MiB idle RSS, <10 MiB under load)
 *   - Full Soulseek binary wire protocol (Login MD5, SetWaitPort, SharedFoldersFiles,
 *     FileSearch, GetPeerAddress, ConnectToPeer, PierceFirewall, PeerInit,
 *     SharesRequest/SharesResponse, FileSearchResponse, QueueUpload, TransferRequest/Response,
 *     FileTransferInit + uint64 FileOffset resume, Distributed leaf node)
 *   - On-disk binary inverted index + pre-compressed streaming shares.zlib for 250-500+ GB libraries
 *   - Forked non-blocking library scanner (returns 100% of temporary scan RAM to OS on exit)
 *   - Battery-aware upload pause via /run/korra-hwd.json
 *   - Local 0600 Unix-socket JSON IPC (/run/korra-slskd.sock) for korra-webd integration
 */

#define _GNU_SOURCE
#include "md5.h"
#include "slsk_index.h"
#include "slsk_proto.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/falloc.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_PEERS           64
#define MAX_PENDING         64
#define MAX_SEARCHES        6
#define MAX_SEARCH_RESULTS  250
#define MAX_WISHLIST        32
#define MAX_WISH_RESULTS    100
#define MAX_PM_MSGS         160
#define MAX_LOG_LINES       150
#define MAX_BROWSE_DIRS     1024
#define MAX_BROWSE_FILES    4000
#define MAX_TRANSFERS       128
#define MAX_CTRL_CLIENTS    8
#define MAX_MSG_SIZE        (4U * 1024U * 1024U)
#define STREAM_CHUNK        32768U

typedef struct {
    bool     enabled;
    char     username[64];
    char     password[128];
    char     server[128];
    uint16_t port;
    uint16_t listen_port;
    char     share_dir[512];
    char     download_dir[512];
    char     incomplete_dir[540];
    bool     incomplete_explicit;
    char     data_dir[512];
    char     cfg_path[512];
    char     sock_path[104];
    char     hwd_state[256];
    int      upload_slots;
    bool     pause_on_battery;
    bool     upnp;
} slsk_cfg_t;

typedef enum {
    ROLE_INCOMING = 0,
    ROLE_P,
    ROLE_F_DL,
    ROLE_F_UL,
    ROLE_D
} peer_role_t;

typedef struct {
    bool        used;
    int         fd;
    peer_role_t role;
    bool        connecting;
    bool        outbound;
    bool        init_done;
    char        username[64];
    uint32_t    token;
    int         transfer_id;
    time_t      last_active;
    time_t      connect_start;

    /* Read buffer */
    uint8_t    *rbuf;
    size_t      rlen;
    size_t      rcap;

    /* Write queue */
    uint8_t    *wbuf;
    size_t      wlen;
    size_t      wpos;
    size_t      wcap;

    /* Zero-RAM file / shares.zlib streaming */
    int         stream_fd;
    uint64_t    stream_rem;
    bool        f_got_token;
    bool        f_got_offset;
    uint64_t    f_offset;
} peer_conn_t;

typedef struct {
    bool     used;
    char     username[64];
    char     conn_type; /* 'P', 'F', 'D' */
    uint32_t token;
    int      transfer_id;
    time_t   created_at;
    bool     addr_requested;
    bool     direct_tried;
    bool     indirect_sent;
    /* Optional queued search response payload to send once P connects */
    uint8_t *queued_msg;
    size_t   queued_len;
} pending_conn_t;

typedef struct {
    char     user[64];
    char     vpath[512];
    uint64_t size;
    uint32_t bitrate;
    uint32_t duration;
    uint32_t sample_rate;
    uint16_t bit_depth;
    uint32_t speed;
    uint32_t queue_len;
    bool     slot_free;
} search_res_t;

typedef struct {
    bool         used;
    uint32_t     token;
    char         query[256];
    time_t       created_at;
    search_res_t *results;
    size_t       res_cnt;
    size_t       res_cap;
} search_slot_t;

typedef enum {
    XFER_QUEUED = 0,
    XFER_CONNECTING,
    XFER_ACTIVE,
    XFER_COMPLETED,
    XFER_FAILED,
    XFER_DENIED,
    XFER_CANCELLED
} xfer_state_t;

typedef struct {
    bool         used;
    int          id;
    int          direction; /* 0=download, 1=upload */
    uint32_t     token;
    char         username[64];
    char         vpath[512];
    char         local_path[768];
    char         part_path[800];
    uint64_t     size;
    uint64_t     done;
    uint32_t     place;
    xfer_state_t state;
    char         error[96];
    time_t       started_at;
    time_t       updated_at;
    uint64_t     speed_bytes;
    time_t       speed_tick;
    uint32_t     speed_bps;
    time_t       last_piq_at;
    int          retries;
    time_t       next_retry_at;
    bool         queue_sent;
    bool         req_sent;
} transfer_t;

#define SLSK_MAX_RETRIES 3

/* Global daemon state */
static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_reload = 0;
static int g_sig_pipe[2] = { -1, -1 };
static slsk_cfg_t    g_cfg;
static slsk_index_t  g_idx;
static int           g_srv_fd = -1;
static bool          g_srv_connecting = false;
static bool          g_logged_in = false;
static char          g_own_ip[32] = "";
static char          g_last_error[128] = "";
static time_t        g_next_reconnect = 0;
static int           g_backoff_sec = 5;
static int           g_rapid_disconnects = 0;
static time_t        g_srv_connect_mono = 0;
static time_t        g_last_ping = 0;
static uint32_t      g_next_token = 1000;
static int           g_next_xfer_id = 1;

static uint8_t      *g_srv_rbuf = NULL;
static size_t        g_srv_rlen = 0, g_srv_rcap = 0;
static uint8_t      *g_srv_wbuf = NULL;
static size_t        g_srv_wlen = 0, g_srv_wpos = 0, g_srv_wcap = 0;

static int           g_listen_fd = -1;
static int           g_ctrl_fd = -1;
static int           g_lock_fd = -1;
static uint64_t      g_inbound_peers = 0;
static pid_t         g_pchk_pid = -1;
static int           g_pchk_fd = -1;
static char          g_port_status[16] = "unchecked";
static time_t        g_port_checked_at = 0;
static pid_t         g_upnp_pid = -1;
static int           g_upnp_fd = -1;
static char          g_upnp_status[16] = "disabled";
static char          g_upnp_gw[64] = "";
static time_t        g_upnp_last_at = 0;

void trigger_port_check(void);
void trigger_upnp_map(void);
static void srv_disconnect(const char *err);

static time_t mono_now(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static int compute_reconnect_backoff(int rapid_disconnects, int cur_backoff) {
    if (rapid_disconnects >= 9) return 7500; /* 125 min: escalated multi-hour IP-ban cooldown */
    if (rapid_disconnects == 8) return 3900; /* 65 min: exceeds 1-hour escalated IP-ban window */
    if (rapid_disconnects == 7) return 1860; /* 31 min: exceeds vps.slsknet.org 30-min IP-ban window */
    if (rapid_disconnects == 6) return 300;  /* 5 min intermediate cooldown */
    int next = cur_backoff > 0 ? cur_backoff : 5;
    if (next > 80) next = 80;
    return next;
}

typedef struct {
    bool         used;
    int          id;
    uint32_t     token;
    char         query[256];
    time_t       last_searched;
    search_res_t *results;
    size_t       res_cnt;
    size_t       res_cap;
} wishlist_item_t;

typedef struct {
    uint32_t id;
    time_t   ts;
    char     peer[64];
    bool     from_me;
    char     text[384];
} pm_msg_t;

typedef struct {
    uint16_t dir_idx;
    char     name[200];
    uint64_t size;
    uint32_t bitrate;
    uint32_t duration;
} browse_file_t;

typedef struct {
    char           user[64];
    bool           loading;
    bool           ready;
    uint32_t       total_dirs;
    uint32_t       total_files;
    char         **dirs;
    size_t         dir_cnt;
    browse_file_t *files;
    size_t         file_cnt;
} browse_state_t;

static peer_conn_t    g_peers[MAX_PEERS];
static pending_conn_t g_pending[MAX_PENDING];
static search_slot_t  g_searches[MAX_SEARCHES];
static wishlist_item_t g_wishlist[MAX_WISHLIST];
static int            g_next_wish_id = 1;
static uint32_t       g_wish_interval = 720; /* Server WishlistInterval (104), default 12 min */
static time_t         g_next_wish_at = 0;
static int            g_wish_cursor = 0;

typedef struct {
    time_t ts;
    char   msg[224];
} log_line_t;

static pm_msg_t       g_pms[MAX_PM_MSGS];
static size_t         g_pm_head = 0, g_pm_cnt = 0;
static uint32_t       g_next_pm_local_id = 1;

static log_line_t     g_logs[MAX_LOG_LINES];
static size_t         g_log_head = 0, g_log_cnt = 0;

static browse_state_t g_browse;

static transfer_t     g_xfers[MAX_TRANSFERS];

/* Background scanner child */
static pid_t         g_scan_pid = -1;
static bool          g_scanning = false;
static time_t        g_last_scan = 0;

/* Battery state & search rate-limit */
static bool          g_on_battery = false;
static time_t        g_last_bat_check = 0;
static time_t        g_search_resp_sec = 0;
static int           g_search_resp_cnt = 0;
static bool          g_have_dparent = false;

static void on_sig(int s) {
    if (s == SIGHUP) g_reload = 1;
    else g_stop = 1;
    if (g_sig_pipe[1] >= 0) {
        char b = (char)s;
        ssize_t r = write(g_sig_pipe[1], &b, 1);
        (void)r;
    }
}

static uint32_t alloc_token(void) {
    g_next_token++;
    if (g_next_token == 0) g_next_token = 1;
    return g_next_token;
}

static bool set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return false;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

static void trim_crlf(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = '\0';
}

/* ---- Config & Battery Helpers ---- */

static void cfg_defaults(void) {
    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.enabled = false;
    snprintf(g_cfg.server, sizeof(g_cfg.server), "vps.slsknet.org");
    g_cfg.port = 2271;
    g_cfg.listen_port = 50300;
    snprintf(g_cfg.share_dir, sizeof(g_cfg.share_dir), "/mnt/data/Music");
    snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "/mnt/data/Downloads/Soulseek");
    snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "/mnt/data/Downloads/Soulseek/.incomplete");
    g_cfg.incomplete_explicit = false;
    snprintf(g_cfg.data_dir, sizeof(g_cfg.data_dir), "/mnt/data/.korraos/slsk");
    snprintf(g_cfg.cfg_path, sizeof(g_cfg.cfg_path), "/config/korraos/slsk/slsk.conf");
    snprintf(g_cfg.sock_path, sizeof(g_cfg.sock_path), "/run/korra-slskd.sock");
    snprintf(g_cfg.hwd_state, sizeof(g_cfg.hwd_state), "/run/korra-hwd.json");
    g_cfg.upload_slots = 2;
    g_cfg.pause_on_battery = true;
    g_cfg.upnp = false;
}

static bool slsk_path_jailed(const char *dir) {
    if (!dir || dir[0] != '/' || strstr(dir, "..") != NULL || strstr(dir, "//") != NULL) return false;
    for (const unsigned char *p = (const unsigned char *)dir; *p; p++) {
        if (*p < 0x20 || *p == 0x7F || *p == '\t') return false;
    }
    const char *env_root = getenv("KORRA_DATA_ROOT");
    bool enforce = (env_root && env_root[0]) || strncmp(g_cfg.cfg_path, "/config/", 8) == 0;
    if (!enforce) return true;
    const char *root = (env_root && env_root[0]) ? env_root : "/mnt/data";
    size_t rlen = strlen(root);
    while (rlen > 1 && root[rlen - 1] == '/') rlen--;
    if (strncmp(dir, root, rlen) != 0 || (dir[rlen] != '\0' && dir[rlen] != '/')) return false;
    const char *rel = dir + rlen;
    while (*rel == '/') rel++;
    if ((strncmp(rel, ".korraos", 8) == 0 && (rel[8] == '\0' || rel[8] == '/')) ||
        (strncmp(rel, ".korra-vault", 12) == 0 && (rel[12] == '\0' || rel[12] == '/')) ||
        (strncmp(rel, ".korra-trash", 12) == 0 && (rel[12] == '\0' || rel[12] == '/')) ||
        (strncmp(rel, ".korra-syncthing", 16) == 0 && (rel[16] == '\0' || rel[16] == '/'))) {
        return false;
    }
    return true;
}

static void cfg_load(void) {
    g_cfg.incomplete_explicit = false;
    int cfd = open(g_cfg.cfg_path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    FILE *f = NULL;
    if (cfd >= 0) {
        struct stat cst;
        if (fstat(cfd, &cst) == 0 && S_ISREG(cst.st_mode)) f = fdopen(cfd, "r");
        if (!f) close(cfd);
    }
    if (!f) {
        snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "%.500s/.incomplete", g_cfg.download_dir);
        return;
    }
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        trim_crlf(line);
        if (!line[0] || line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;
        if (strcmp(k, "SLSK_ENABLED") == 0)          g_cfg.enabled = (atoi(v) != 0);
        else if (strcmp(k, "SLSK_USERNAME") == 0)    snprintf(g_cfg.username, sizeof(g_cfg.username), "%s", v);
        else if (strcmp(k, "SLSK_PASSWORD") == 0)    snprintf(g_cfg.password, sizeof(g_cfg.password), "%s", v);
        else if (strcmp(k, "SLSK_SERVER") == 0 && v[0]) snprintf(g_cfg.server, sizeof(g_cfg.server), "%s", v);
        else if (strcmp(k, "SLSK_PORT") == 0 && atoi(v) > 0) g_cfg.port = (uint16_t)atoi(v);
        else if (strcmp(k, "SLSK_LISTEN_PORT") == 0 && atoi(v) > 0) g_cfg.listen_port = (uint16_t)atoi(v);
        else if (strcmp(k, "SLSK_SHARE_DIR") == 0 && v[0]) snprintf(g_cfg.share_dir, sizeof(g_cfg.share_dir), "%s", v);
        else if (strcmp(k, "SLSK_DOWNLOAD_DIR") == 0 && v[0]) snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "%s", v);
        else if (strcmp(k, "SLSK_INCOMPLETE_DIR") == 0 && v[0]) {
            snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "%.539s", v);
            g_cfg.incomplete_explicit = true;
        } else if (strcmp(k, "SLSK_DATA_DIR") == 0 && v[0]) snprintf(g_cfg.data_dir, sizeof(g_cfg.data_dir), "%s", v);
        else if (strcmp(k, "SLSK_UPLOAD_SLOTS") == 0) {
            int sl = atoi(v);
            if (sl < 0) sl = 0;
            if (sl > 8) sl = 8;
            g_cfg.upload_slots = sl;
        } else if (strcmp(k, "SLSK_PAUSE_ON_BATTERY") == 0) {
            g_cfg.pause_on_battery = (atoi(v) != 0);
        } else if (strcmp(k, "SLSK_UPNP") == 0) {
            g_cfg.upnp = (atoi(v) != 0);
        }
    }
    fclose(f);
    if (!slsk_path_jailed(g_cfg.share_dir)) {
        snprintf(g_cfg.share_dir, sizeof(g_cfg.share_dir), "/mnt/data/Music");
    }
    if (!slsk_path_jailed(g_cfg.download_dir)) {
        snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "/mnt/data/Downloads/Soulseek");
        g_cfg.incomplete_explicit = false;
    }
    if (!g_cfg.incomplete_explicit || !slsk_path_jailed(g_cfg.incomplete_dir)) {
        snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "%.500s/.incomplete", g_cfg.download_dir);
    }
}

static void wishlist_path_buf(char *out, size_t sz) {
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", g_cfg.cfg_path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0';
    else snprintf(dir, sizeof(dir), "/config/korraos/slsk");
    snprintf(out, sz, "%.480s/wishlist.conf", dir);
}

static void wishlist_load(void) {
    char wpath[540];
    wishlist_path_buf(wpath, sizeof(wpath));
    FILE *f = fopen(wpath, "r");
    if (!f) return;
    char line[300];
    while (fgets(line, sizeof(line), f)) {
        trim_crlf(line);
        if (!line[0] || line[0] == '#') continue;
        for (int i = 0; i < MAX_WISHLIST; i++) {
            if (!g_wishlist[i].used) {
                memset(&g_wishlist[i], 0, sizeof(wishlist_item_t));
                g_wishlist[i].used = true;
                g_wishlist[i].id = g_next_wish_id++;
                snprintf(g_wishlist[i].query, sizeof(g_wishlist[i].query), "%.255s", line);
                break;
            }
        }
    }
    fclose(f);
}

static void wishlist_save(void) {
    char wpath[540], tmp[560];
    wishlist_path_buf(wpath, sizeof(wpath));
    snprintf(tmp, sizeof(tmp), "%s.tmp", wpath);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    for (int i = 0; i < MAX_WISHLIST; i++) {
        if (!g_wishlist[i].used || !g_wishlist[i].query[0]) continue;
        ssize_t w1 = write(fd, g_wishlist[i].query, strlen(g_wishlist[i].query));
        ssize_t w2 = write(fd, "\n", 1);
        (void)w1; (void)w2;
    }
    (void)fsync(fd);
    close(fd);
    if (rename(tmp, wpath) != 0) unlink(tmp);
    else chmod(wpath, 0600);
}

static void dl_queue_save(void);
static void dl_queue_load(void);

static void pm_push(uint32_t id, time_t ts, const char *peer, bool from_me, const char *text) {
    size_t idx = (g_pm_head + g_pm_cnt) % MAX_PM_MSGS;
    if (g_pm_cnt == MAX_PM_MSGS) g_pm_head = (g_pm_head + 1) % MAX_PM_MSGS;
    else g_pm_cnt++;
    pm_msg_t *m = &g_pms[idx];
    m->id = id;
    m->ts = ts ? ts : time(NULL);
    snprintf(m->peer, sizeof(m->peer), "%.63s", peer ? peer : "");
    m->from_me = from_me;
    snprintf(m->text, sizeof(m->text), "%.383s", text ? text : "");
}

static void slsk_log(const char *fmt, ...) {
    char msg[224];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    time_t now = time(NULL);
    size_t idx = (g_log_head + g_log_cnt) % MAX_LOG_LINES;
    if (g_log_cnt == MAX_LOG_LINES) g_log_head = (g_log_head + 1) % MAX_LOG_LINES;
    else g_log_cnt++;
    g_logs[idx].ts = now;
    snprintf(g_logs[idx].msg, sizeof(g_logs[idx].msg), "%s", msg);
    struct tm tm_s;
    localtime_r(&now, &tm_s);
    fprintf(stderr, "[%02d:%02d:%02d] [korra-slskd] %s\n", tm_s.tm_hour, tm_s.tm_min, tm_s.tm_sec, msg);
    fflush(stderr);
}

static void browse_clear(void) {
    if (g_browse.dirs) {
        for (size_t i = 0; i < g_browse.dir_cnt; i++) free(g_browse.dirs[i]);
        free(g_browse.dirs);
    }
    free(g_browse.files);
    memset(&g_browse, 0, sizeof(g_browse));
}

static bool ci_contains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

static void check_battery_state(time_t now) {
    if (now >= g_last_bat_check && now - g_last_bat_check < 10) return;
    g_last_bat_check = now;
    FILE *f = fopen(g_cfg.hwd_state, "r");
    if (!f) { g_on_battery = false; return; }
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    g_on_battery = (strstr(buf, "\"charging\":false") || strstr(buf, "\"charging\": false")) &&
                   !strstr(buf, "\"ac_present\":true");
}

static bool uploads_paused_battery(void) {
    return g_cfg.pause_on_battery && g_on_battery;
}

static void mkdir_p(const char *path, mode_t mode) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    mkdir(tmp, mode);
}

static long read_rss_kb(void) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    long kb = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            sscanf(line + 6, "%ld", &kb);
            break;
        }
    }
    fclose(f);
    return kb;
}

/* ---- Buffer Queue Helpers ---- */

static bool queue_bytes(uint8_t **buf, size_t *len, size_t *pos, size_t *cap, const void *data, size_t n) {
    if (n == 0) return true;
    if (*pos > 0 && *pos == *len) { *pos = 0; *len = 0; }
    if (*pos > 65536 && *pos * 2 > *len) {
        memmove(*buf, *buf + *pos, *len - *pos);
        *len -= *pos;
        *pos = 0;
    }
    if (*len + n > *cap) {
        size_t nc = *cap ? *cap * 2 : 4096;
        while (nc < *len + n) {
            if (nc > MAX_MSG_SIZE) return false;
            nc *= 2;
        }
        uint8_t *nb = realloc(*buf, nc);
        if (!nb) return false;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    return true;
}

static bool srv_queue(const void *data, size_t n) {
    if (g_srv_fd < 0) return false;
    return queue_bytes(&g_srv_wbuf, &g_srv_wlen, &g_srv_wpos, &g_srv_wcap, data, n);
}

static bool peer_queue(peer_conn_t *p, const void *data, size_t n) {
    return queue_bytes(&p->wbuf, &p->wlen, &p->wpos, &p->wcap, data, n);
}

/* ---- Server Protocol Senders ---- */

static void srv_send_login(void) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 256);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_LOGIN);
    slsk_wbuf_put_str(&wb, g_cfg.username);
    slsk_wbuf_put_str(&wb, g_cfg.password);
    slsk_wbuf_put_u32(&wb, 177); /* Experimental/third-party client major version per SLSKPROTOCOL */
    char concat[256];
    snprintf(concat, sizeof(concat), "%s%s", g_cfg.username, g_cfg.password);
    char md5[33];
    korra_md5_hex(concat, strlen(concat), md5);
    slsk_wbuf_put_str(&wb, md5);
    slsk_wbuf_put_u32(&wb, 1); /* Minor version */
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_wait_port(uint16_t port) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 32);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_SET_WAIT_PORT);
    slsk_wbuf_put_u32(&wb, port);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_shared_counts(void) {
    if (!g_logged_in) return;
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 32);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_SHARED_FOLDERS_FILES);
    slsk_wbuf_put_u32(&wb, g_idx.dir_count);
    slsk_wbuf_put_u32(&wb, g_idx.file_count);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_accept_children(bool accept) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_ACCEPT_CHILDREN);
    slsk_wbuf_put_u8(&wb, accept ? 1 : 0);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_have_no_parent(bool no_parent) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_HAVE_NO_PARENT);
    slsk_wbuf_put_u8(&wb, no_parent ? 1 : 0);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_set_status(uint32_t st) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_SET_STATUS);
    slsk_wbuf_put_u32(&wb, st);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_ping(void) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_PING);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_get_peer_addr(const char *username) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 128);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_GET_PEER_ADDR);
    slsk_wbuf_put_str(&wb, username);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_connect_to_peer(uint32_t token, const char *username, char type) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 128);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_CONNECT_TO_PEER);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_str(&wb, username);
    char ts[2] = { type, '\0' };
    slsk_wbuf_put_str(&wb, ts);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_cant_connect(uint32_t token, const char *username) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 128);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_CANT_CONNECT_PEER);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_str(&wb, username);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_file_search(uint32_t token, const char *query) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 256);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_FILE_SEARCH);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_str(&wb, query);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_wishlist_search(uint32_t token, const char *query) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 256);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_WISHLIST_SEARCH);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_str(&wb, query);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_message_user(const char *user, const char *msg) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 512);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_MESSAGE_USER);
    slsk_wbuf_put_str(&wb, user);
    slsk_wbuf_put_str(&wb, msg);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void srv_send_message_acked(uint32_t msg_id) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_SRV_MESSAGE_ACKED);
    slsk_wbuf_put_u32(&wb, msg_id);
    slsk_msg_end(&wb, s);
    srv_queue(wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

/* ---- Peer Lifecycle & Helpers ---- */

static peer_conn_t *peer_alloc(int fd, peer_role_t role, bool outbound, const char *username) {
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!g_peers[i].used) {
            peer_conn_t *p = &g_peers[i];
            memset(p, 0, sizeof(*p));
            p->used = true;
            p->fd = fd;
            p->role = role;
            p->outbound = outbound;
            p->stream_fd = -1;
            p->transfer_id = -1;
            p->last_active = time(NULL);
            struct timespec ts = {0};
            clock_gettime(CLOCK_MONOTONIC, &ts);
            p->connect_start = ts.tv_sec;
            if (username) snprintf(p->username, sizeof(p->username), "%s", username);
            return p;
        }
    }
    return NULL;
}

static transfer_t *xfer_find_by_id(int id) {
    if (id <= 0) return NULL;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        if (g_xfers[i].used && g_xfers[i].id == id) return &g_xfers[i];
    }
    return NULL;
}

static transfer_t *xfer_find_by_token(uint32_t token, int direction) {
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        if (g_xfers[i].used && g_xfers[i].direction == direction && g_xfers[i].token == token)
            return &g_xfers[i];
    }
    return NULL;
}

static transfer_t *xfer_find_match(const char *user, const char *vpath, int direction) {
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        if (g_xfers[i].used && g_xfers[i].direction == direction &&
            (g_xfers[i].state == XFER_QUEUED || g_xfers[i].state == XFER_CONNECTING || g_xfers[i].state == XFER_ACTIVE) &&
            strcmp(g_xfers[i].username, user) == 0 && strcmp(g_xfers[i].vpath, vpath) == 0)
            return &g_xfers[i];
    }
    return NULL;
}

static void peer_close(peer_conn_t *p);

static peer_conn_t *peer_find_p(const char *username) {
    for (int i = 0; i < MAX_PEERS; i++) {
        if (g_peers[i].used && g_peers[i].role == ROLE_P && !g_peers[i].connecting &&
            strcmp(g_peers[i].username, username) == 0) {
            if (g_peers[i].fd >= 0) {
                char peek;
                ssize_t pr = recv(g_peers[i].fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT);
                if (pr == 0 || (pr < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    peer_close(&g_peers[i]);
                    continue;
                }
            }
            return &g_peers[i];
        }
    }
    return NULL;
}

static bool move_completed_file(const char *src, const char *dst) {
    if (rename(src, dst) == 0) return true;
    if (errno != EXDEV) return false;
    int in_fd = open(src, O_RDONLY | O_NOFOLLOW);
    if (in_fd < 0) return false;
    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0664);
    if (out_fd < 0) { close(in_fd); return false; }
    uint8_t buf[32768];
    bool ok = true;
    for (;;) {
        ssize_t r = read(in_fd, buf, sizeof(buf));
        if (r < 0) { if (errno == EINTR) continue; ok = false; break; }
        if (r == 0) break;
        ssize_t w = 0;
        while (w < r) {
            ssize_t n = write(out_fd, buf + w, (size_t)(r - w));
            if (n < 0) { if (errno == EINTR) continue; ok = false; break; }
            w += n;
        }
        if (!ok) break;
    }
    if (ok) (void)fsync(out_fd);
    close(in_fd);
    close(out_fd);
    if (ok) unlink(src);
    else unlink(dst);
    return ok;
}

static void cleanup_empty_inc_parent(const char *part_path) {
    char pdir[800];
    snprintf(pdir, sizeof(pdir), "%s", part_path);
    char *slash = strrchr(pdir, '/');
    if (slash && slash > pdir) {
        *slash = '\0';
        if (strcmp(pdir, g_cfg.incomplete_dir) != 0 &&
            strncmp(pdir, g_cfg.incomplete_dir, strlen(g_cfg.incomplete_dir)) == 0) {
            (void)rmdir(pdir); /* succeeds only if empty */
        }
    }
}

static void schedule_download_retry(transfer_t *x, const char *reason) {
    if (!x || x->direction != 0) return;
    if (x->retries < SLSK_MAX_RETRIES) {
        x->retries++;
        int delay = 15 << (x->retries - 1);
        x->state = XFER_QUEUED;
        x->queue_sent = false;
        x->token = 0;
        x->place = 0;
        x->speed_bps = 0;
        x->next_retry_at = time(NULL) + delay;
        snprintf(x->error, sizeof(x->error), "%s", reason ? reason : "failed");
        x->updated_at = time(NULL);
        slsk_log("Download %s from %s (%s) — auto-retry %d/%d in %ds",
                 x->error, x->username, x->vpath, x->retries, SLSK_MAX_RETRIES, delay);
    } else {
        x->state = XFER_FAILED;
        x->next_retry_at = 0;
        x->speed_bps = 0;
        snprintf(x->error, sizeof(x->error), "%s", reason ? reason : "failed");
        x->updated_at = time(NULL);
        slsk_log("Download failed (%s, %d/%d retries) from %s: %s",
                 x->error, x->retries, SLSK_MAX_RETRIES, x->username, x->vpath);
        dl_queue_save();
    }
}

static void peer_close(peer_conn_t *p) {
    if (!p->used) return;
    if (p->role == ROLE_D && !p->connecting) g_have_dparent = false;
    if (p->role == ROLE_F_DL && p->transfer_id > 0) {
        transfer_t *x = xfer_find_by_id(p->transfer_id);
        if (x && x->state == XFER_ACTIVE) {
            if (x->size > 0 && x->done >= x->size) {
                if (p->stream_fd >= 0) { (void)fsync(p->stream_fd); close(p->stream_fd); p->stream_fd = -1; }
                /* Ensure destination parent dir exists right before atomic move */
                char ddir[768];
                snprintf(ddir, sizeof(ddir), "%s", x->local_path);
                char *sl = strrchr(ddir, '/');
                if (sl && sl > ddir) { *sl = '\0'; mkdir_p(ddir, 0775); }
                if (move_completed_file(x->part_path, x->local_path)) {
                    cleanup_empty_inc_parent(x->part_path);
                    x->state = XFER_COMPLETED;
                    x->error[0] = '\0';
                    x->next_retry_at = 0;
                    slsk_log("Download completed: %s (%llu B) -> %s", x->username, (unsigned long long)x->done, x->local_path);
                } else {
                    x->state = XFER_FAILED;
                    snprintf(x->error, sizeof(x->error), "rename_failed");
                    slsk_log("Download move failed: %s -> %s (errno=%d)", x->part_path, x->local_path, errno);
                }
                x->updated_at = time(NULL);
                dl_queue_save();
            } else {
                if (p->stream_fd >= 0) { (void)fsync(p->stream_fd); close(p->stream_fd); p->stream_fd = -1; }
                if (!g_stop) schedule_download_retry(x, "connection_closed");
            }
        }
    } else if (p->role == ROLE_F_UL && p->transfer_id > 0) {
        transfer_t *x = xfer_find_by_id(p->transfer_id);
        if (x && (x->state == XFER_ACTIVE || x->state == XFER_CONNECTING)) {
            if (x->done >= x->size && x->size > 0) {
                x->state = XFER_COMPLETED;
                x->error[0] = '\0';
                slsk_log("Upload completed: %s (%llu B) <- %s", x->username, (unsigned long long)x->done, x->vpath);
            } else {
                x->state = XFER_FAILED;
                snprintf(x->error, sizeof(x->error), "peer_disconnected");
                slsk_log("Upload failed (peer_disconnected) to %s: %s", x->username, x->vpath);
            }
            x->updated_at = time(NULL);
        }
    }
    if (p->stream_fd >= 0) close(p->stream_fd);
    if (p->fd >= 0) close(p->fd);
    free(p->rbuf);
    free(p->wbuf);
    memset(p, 0, sizeof(*p));
    p->fd = -1;
    p->stream_fd = -1;
}

static unsigned g_connect_timeouts;
static int peer_counts(int *connecting) {
    int used = 0;
    *connecting = 0;
    for (int i = 0; i < MAX_PEERS; ++i) {
        if (!g_peers[i].used) continue;
        ++used;
        if (g_peers[i].connecting) ++*connecting;
    }
    return used;
}

static bool peer_capacity(bool transfer) {
    int connecting;
    int used = peer_counts(&connecting);
    /* Leave four slots for incoming peers, eight more for transfers. */
    int limit = g_on_battery ? 4 : 16;
    return used < MAX_PEERS - (transfer ? 4 : 12) && connecting < limit + (transfer ? 8 : 0);
}

static int tcp_connect_nb_ip(uint32_t ip_le, uint16_t port, bool *in_progress, bool transfer) {
    if (!peer_capacity(transfer)) return -1;
    *in_progress = false;
    if (ip_le == 0 || port == 0) return -1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    set_nonblock(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(ip_le); /* Soulseek IP uint32 is reversed little-endian octets */
    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (rc == 0) return fd;
    if (errno == EINPROGRESS) { *in_progress = true; return fd; }
    close(fd);
    return -1;
}

static void peer_send_init(peer_conn_t *p, char type) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 128);
    size_t s = slsk_msg_begin_u8(&wb, SLSK_PINIT_PEER_INIT);
    slsk_wbuf_put_str(&wb, g_cfg.username);
    char ts[2] = { type, '\0' };
    slsk_wbuf_put_str(&wb, ts);
    slsk_wbuf_put_u32(&wb, 0);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
    p->init_done = true;
}

static void peer_send_pierce_fw(peer_conn_t *p, uint32_t token) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 16);
    size_t s = slsk_msg_begin_u8(&wb, SLSK_PINIT_PIERCE_FW);
    slsk_wbuf_put_u32(&wb, token);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
    p->init_done = true;
}

static void peer_send_queue_upload(peer_conn_t *p, const char *vpath) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 540);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_QUEUE_UPLOAD);
    slsk_wbuf_put_str(&wb, vpath);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void peer_send_transfer_req(peer_conn_t *p, uint32_t dir, uint32_t token, const char *vpath, uint64_t size) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 560);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_TRANSFER_REQ);
    slsk_wbuf_put_u32(&wb, dir);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_str(&wb, vpath);
    if (dir == 1) slsk_wbuf_put_u64(&wb, size);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void peer_send_transfer_resp(peer_conn_t *p, uint32_t token, bool allowed, const char *reason) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 128);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_TRANSFER_RESP);
    slsk_wbuf_put_u32(&wb, token);
    slsk_wbuf_put_u8(&wb, allowed ? 1 : 0);
    if (!allowed) slsk_wbuf_put_str(&wb, reason ? reason : "Cancelled");
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void peer_send_place_in_queue(peer_conn_t *p, const char *vpath, uint32_t place) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 540);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_PLACE_IN_QUEUE_RESP);
    slsk_wbuf_put_str(&wb, vpath);
    slsk_wbuf_put_u32(&wb, place);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void peer_send_place_in_queue_req(peer_conn_t *p, const char *vpath) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 540);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_PLACE_IN_QUEUE_REQ);
    slsk_wbuf_put_str(&wb, vpath);
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void peer_send_upload_denied(peer_conn_t *p, const char *vpath, const char *reason) {
    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 560);
    size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_UPLOAD_DENIED);
    slsk_wbuf_put_str(&wb, vpath);
    slsk_wbuf_put_str(&wb, reason ? reason : "File not shared.");
    slsk_msg_end(&wb, s);
    peer_queue(p, wb.data, wb.len);
    slsk_wbuf_free(&wb);
}

static void pending_clear(pending_conn_t *pc) {
    free(pc->queued_msg);
    memset(pc, 0, sizeof(*pc));
}

static pending_conn_t *pending_request(const char *username, char conn_type, int transfer_id,
                                       const uint8_t *msg, size_t msg_len) {
    if (!g_logged_in || !username || !username[0]) return NULL;
    for (int i = 0; i < MAX_PENDING; i++) {
        if (!g_pending[i].used) {
            pending_conn_t *pc = &g_pending[i];
            memset(pc, 0, sizeof(*pc));
            pc->used = true;
            snprintf(pc->username, sizeof(pc->username), "%s", username);
            pc->conn_type = conn_type;
            pc->token = alloc_token();
            pc->transfer_id = transfer_id;
            pc->created_at = time(NULL);
            if (msg && msg_len > 0) {
                pc->queued_msg = malloc(msg_len);
                if (pc->queued_msg) {
                    memcpy(pc->queued_msg, msg, msg_len);
                    pc->queued_len = msg_len;
                }
            }
            /* Modern Peer Connection Order: send indirect ConnectToPeer + GetPeerAddress */
            srv_send_connect_to_peer(pc->token, username, conn_type);
            pc->indirect_sent = true;
            srv_send_get_peer_addr(username);
            pc->addr_requested = true;
            return pc;
        }
    }
    return NULL;
}

static void flush_queued_transfers_for_peer(peer_conn_t *p) {
    if (p->connecting || p->role != ROLE_P || !p->username[0]) return;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        transfer_t *x = &g_xfers[i];
        if (!x->used || strcmp(x->username, p->username) != 0) continue;
        if (x->direction == 0 && x->state == XFER_QUEUED && !x->queue_sent && x->next_retry_at == 0) {
            peer_send_queue_upload(p, x->vpath);
            x->queue_sent = true;
            x->updated_at = time(NULL);
        } else if (x->direction == 1 && x->state == XFER_CONNECTING && !x->req_sent) {
            peer_send_transfer_req(p, 1, x->token, x->vpath, x->size);
            x->req_sent = true;
            x->updated_at = time(NULL);
        }
    }
}

/* ---- Download Path Sanitization ---- */

static void build_download_paths(const char *vpath, char *out_local, size_t lsz, char *out_part, size_t psz, bool create_dirs) {
    /* Extract last up to 2 components (Album/Track.ext) and sanitize strictly */
    char clean[512];
    size_t clen = 0;
    for (const char *p = vpath; *p && clen + 1 < sizeof(clean); p++) {
        char c = (*p == '\\') ? '/' : *p;
        if ((unsigned char)c < 0x20 || c == 0x7F) continue;
        clean[clen++] = c;
    }
    clean[clen] = '\0';

    /* Find last 2 segments */
    char *last = strrchr(clean, '/');
    const char *base = last ? last + 1 : clean;
    char dir_seg[128] = "";
    if (last && last > clean) {
        *last = '\0';
        char *prev = strrchr(clean, '/');
        const char *parent = prev ? prev + 1 : clean;
        size_t o = 0;
        for (const char *s = parent; *s && o + 1 < sizeof(dir_seg); s++) {
            if (*s == '/' || *s == '\\' || (*s == '.' && (o == 0 || dir_seg[o - 1] == '.'))) continue;
            dir_seg[o++] = *s;
        }
        dir_seg[o] = '\0';
    }
    char file_seg[200] = "";
    size_t fo = 0;
    for (const char *s = base; *s && fo + 1 < sizeof(file_seg); s++) {
        if (*s == '/' || *s == '\\') continue;
        if (fo == 0 && *s == '.') continue;
        file_seg[fo++] = *s;
    }
    file_seg[fo] = '\0';
    if (!file_seg[0]) snprintf(file_seg, sizeof(file_seg), "download_%u.bin", alloc_token());

    if (create_dirs) {
        mkdir_p(g_cfg.download_dir, 0775);
        mkdir_p(g_cfg.incomplete_dir, 0775);
    }
    char ltmp[768], ptmp[780];
    if (dir_seg[0] && strcmp(dir_seg, "..") != 0 && strcmp(dir_seg, ".") != 0 && strncmp(dir_seg, "@@", 2) != 0) {
        if (create_dirs) {
            char isub[680];
            snprintf(isub, sizeof(isub), "%.530s/%.120s", g_cfg.incomplete_dir, dir_seg);
            mkdir_p(isub, 0775);
        }
        snprintf(ltmp, sizeof(ltmp), "%.400s/%.120s/%.180s", g_cfg.download_dir, dir_seg, file_seg);
        snprintf(ptmp, sizeof(ptmp), "%.420s/%.120s/%.180s.part", g_cfg.incomplete_dir, dir_seg, file_seg);
    } else {
        snprintf(ltmp, sizeof(ltmp), "%.500s/%.180s", g_cfg.download_dir, file_seg);
        snprintf(ptmp, sizeof(ptmp), "%.520s/%.180s.part", g_cfg.incomplete_dir, file_seg);
    }
    snprintf(out_local, lsz, "%s", ltmp);
    snprintf(out_part, psz, "%s", ptmp);
}

static bool download_already_exists(const char *local_path, uint64_t expected_size) {
    struct stat st;
    if (stat(local_path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
    if (expected_size > 0 && (uint64_t)st.st_size != expected_size) return false;
    return true;
}

static void dl_queue_path_buf(char *out, size_t sz) {
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", g_cfg.cfg_path);
    char *slash = strrchr(dir, '/');
    if (slash && slash > dir) *slash = '\0';
    else snprintf(dir, sizeof(dir), "/config/korraos/slsk");
    snprintf(out, sz, "%.480s/downloads.tsv", dir);
}

static void dl_queue_clean_field(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const char *p = in ? in : ""; *p && w + 1 < osz; p++) {
        out[w++] = (*p == '\t' || *p == '\r' || *p == '\n') ? ' ' : *p;
    }
    out[w] = '\0';
}

static bool slsk_write_all_fd(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = write(fd, p + sent, len - sent);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (w == 0) return false;
        sent += (size_t)w;
    }
    return true;
}

static void dl_queue_save(void) {
    char qpath[540], tmp[560];
    dl_queue_path_buf(qpath, sizeof(qpath));
    int cnt = 0;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        const transfer_t *x = &g_xfers[i];
        if (x->used && x->direction == 0 &&
            (x->state == XFER_QUEUED || x->state == XFER_CONNECTING || x->state == XFER_ACTIVE)) {
            cnt++;
        }
    }
    if (cnt == 0) {
        (void)unlink(qpath);
        return;
    }
    char qdir[540];
    snprintf(qdir, sizeof(qdir), "%s", qpath);
    char *slash = strrchr(qdir, '/');
    if (slash && slash > qdir) { *slash = '\0'; mkdir_p(qdir, 0700); }
    snprintf(tmp, sizeof(tmp), "%.540s.tmp", qpath);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    const char *hdr = "# korra-slskd downloads v1\n";
    bool ok = slsk_write_all_fd(fd, hdr, strlen(hdr));
    for (int i = 0; ok && i < MAX_TRANSFERS; i++) {
        const transfer_t *x = &g_xfers[i];
        if (!x->used || x->direction != 0) continue;
        if (x->state != XFER_QUEUED && x->state != XFER_CONNECTING && x->state != XFER_ACTIVE) continue;
        char user[64], vp[512], line[700];
        dl_queue_clean_field(x->username, user, sizeof(user));
        dl_queue_clean_field(x->vpath, vp, sizeof(vp));
        int ln = snprintf(line, sizeof(line), "%llu\t%s\t%s\n", (unsigned long long)x->size, user, vp);
        if (ln > 0 && (size_t)ln < sizeof(line)) ok = slsk_write_all_fd(fd, line, (size_t)ln);
        else ok = false;
    }
    if (ok && fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (ok) {
        if (rename(tmp, qpath) != 0) (void)unlink(tmp);
        else (void)chmod(qpath, 0600);
    } else {
        (void)unlink(tmp);
    }
}

static void dl_queue_load(void) {
    char qpath[540];
    dl_queue_path_buf(qpath, sizeof(qpath));
    FILE *f = fopen(qpath, "r");
    if (!f) return;
    char line[1024];
    int restored = 0;
    time_t now = time(NULL);
    while (fgets(line, sizeof(line), f)) {
        trim_crlf(line);
        if (!line[0] || line[0] == '#') continue;
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2) continue;
        *t1 = '\0';
        *t2 = '\0';
        uint64_t fsz = strtoull(line, NULL, 10);
        const char *user = t1 + 1;
        const char *vpath = t2 + 1;
        if (!user[0] || !vpath[0]) continue;
        if (xfer_find_match(user, vpath, 0)) continue;
        char chk_local[768], chk_part[780];
        build_download_paths(vpath, chk_local, sizeof(chk_local), chk_part, sizeof(chk_part), false);
        if (download_already_exists(chk_local, fsz)) continue;
        transfer_t *x = NULL;
        for (int i = 0; i < MAX_TRANSFERS; i++) {
            if (!g_xfers[i].used) { x = &g_xfers[i]; break; }
        }
        if (!x) break;
        memset(x, 0, sizeof(*x));
        x->used = true;
        x->id = g_next_xfer_id++;
        x->direction = 0;
        snprintf(x->username, sizeof(x->username), "%.63s", user);
        snprintf(x->vpath, sizeof(x->vpath), "%.511s", vpath);
        x->size = fsz;
        x->state = XFER_QUEUED;
        x->queue_sent = false;
        x->retries = 0;
        x->next_retry_at = 1;
        x->started_at = now;
        x->updated_at = now;
        build_download_paths(vpath, x->local_path, sizeof(x->local_path), x->part_path, sizeof(x->part_path), true);
        struct stat st;
        if (stat(x->part_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            x->done = (uint64_t)st.st_size;
        }
        restored++;
    }
    fclose(f);
    if (restored > 0) slsk_log("Restored %d pending download(s) from queue", restored);
}

/* ---- Upload Scheduler ---- */

static int count_active_uploads(void) {
    int c = 0;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        if (g_xfers[i].used && g_xfers[i].direction == 1 &&
            (g_xfers[i].state == XFER_CONNECTING || g_xfers[i].state == XFER_ACTIVE))
            c++;
    }
    return c;
}

static uint32_t count_queued_uploads(void) {
    uint32_t c = 0;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        if (g_xfers[i].used && g_xfers[i].direction == 1 && g_xfers[i].state == XFER_QUEUED)
            c++;
    }
    return c;
}

static void pump_download_queue(time_t now) {
    if (!g_logged_in || (g_on_battery && !access("/run/korra-pause-low", F_OK))) return;
    for (int i = 0; i < MAX_TRANSFERS; i++) {
        transfer_t *x = &g_xfers[i];
        if (!x->used || x->direction != 0) continue;

        /* 1. Fire scheduled auto-retries when backoff expires */
        if (x->state == XFER_QUEUED && !x->queue_sent && x->next_retry_at > 0) {
            if (now >= x->next_retry_at) {
                x->next_retry_at = 0;
                x->updated_at = now;
                if (x->retries == 0) {
                    slsk_log("Resuming queued download from %s: %s", x->username, x->vpath);
                } else {
                    slsk_log("Retrying download (%d/%d) from %s: %s",
                             x->retries, SLSK_MAX_RETRIES, x->username, x->vpath);
                }
                peer_conn_t *p = peer_find_p(x->username);
                if (p) {
                    peer_send_queue_upload(p, x->vpath);
                    x->queue_sent = true;
                } else {
                    bool have_pend = false;
                    for (int j = 0; j < MAX_PENDING; j++) {
                        if (g_pending[j].used && g_pending[j].conn_type == 'P' &&
                            strcmp(g_pending[j].username, x->username) == 0) {
                            have_pend = true;
                            break;
                        }
                    }
                    if (!have_pend) pending_request(x->username, 'P', x->id, NULL, 0);
                }
            }
            continue;
        }

        /* 2. Timeout stuck XFER_CONNECTING (>45s without F-socket arriving) */
        if (x->state == XFER_CONNECTING && now - x->updated_at > 45) {
            schedule_download_retry(x, "connect_timeout");
            continue;
        }

        /* 3. Timeout stuck initial peer connect (>45s waiting for P-socket) */
        if (x->state == XFER_QUEUED && !x->queue_sent && x->next_retry_at == 0 && now - x->updated_at > 45) {
            schedule_download_retry(x, "peer_unreachable");
            continue;
        }

        /* 4. Periodically poll remote queue position for queued downloads */
        if (x->state == XFER_QUEUED && x->queue_sent) {
            time_t interval = (x->place == 0) ? 5 : 30;
            if (now - x->last_piq_at >= interval) {
                peer_conn_t *p = peer_find_p(x->username);
                /* A lost control socket used to leave queue_sent set forever. */
                x->last_piq_at = now;
                if ((!p && !x->place) || now - x->updated_at > 120) {
                    schedule_download_retry(x, p ? "queue_timeout" : "peer_disconnected");
                } else if (p) {
                    peer_send_place_in_queue_req(p, x->vpath);
                }
            }
        }
    }
}

static void pump_upload_queue(void) {
    if (!g_logged_in || uploads_paused_battery()) return;
    int active = count_active_uploads();
    for (int i = 0; i < MAX_TRANSFERS && active < g_cfg.upload_slots; i++) {
        transfer_t *x = &g_xfers[i];
        if (!x->used || x->direction != 1 || x->state != XFER_QUEUED) continue;
        x->state = XFER_CONNECTING;
        x->token = alloc_token();
        x->req_sent = false;
        x->updated_at = time(NULL);
        active++;
        peer_conn_t *p = peer_find_p(x->username);
        if (p) {
            peer_send_transfer_req(p, 1, x->token, x->vpath, x->size);
            x->req_sent = true;
        } else {
            pending_request(x->username, 'P', x->id, NULL, 0);
        }
    }
}

/* ---- Local Search Responder (for incoming FileSearch & DistribSearch) ---- */

static void respond_to_search(const char *requester, uint32_t token, const char *query) {
    if (!g_logged_in || g_idx.file_count == 0 || !requester[0] || !query[0]) return;
    if (strcmp(requester, g_cfg.username) == 0) return;

    time_t now = time(NULL);
    if (now != g_search_resp_sec) {
        g_search_resp_sec = now;
        g_search_resp_cnt = 0;
    }
    if (g_search_resp_cnt >= 10) return; /* Rate limit CPU/Wi-Fi */

    slsk_hit_t hits[50];
    size_t nhits = slsk_index_search(&g_idx, query, hits, 50);
    if (nhits == 0) return;
    g_search_resp_cnt++;

    /* Build uncompressed FileSearchResponse payload (Peer Code 9) */
    slsk_wbuf_t raw;
    slsk_wbuf_init(&raw, 4096);
    slsk_wbuf_put_str(&raw, g_cfg.username);
    slsk_wbuf_put_u32(&raw, token);
    slsk_wbuf_put_u32(&raw, (uint32_t)nhits);
    for (size_t i = 0; i < nhits; i++) {
        const slsk_hit_t *h = &hits[i];
        slsk_wbuf_put_u8(&raw, 1);
        slsk_wbuf_put_str(&raw, h->vpath);
        slsk_wbuf_put_u64(&raw, h->size);
        slsk_wbuf_put_str(&raw, "");
        uint32_t nattr = 0;
        if (h->bitrate)     nattr++;
        if (h->duration)    nattr++;
        if (h->vbr)         nattr++;
        if (h->sample_rate) nattr++;
        if (h->bit_depth)   nattr++;
        slsk_wbuf_put_u32(&raw, nattr);
        if (h->bitrate)     { slsk_wbuf_put_u32(&raw, SLSK_ATTR_BITRATE);     slsk_wbuf_put_u32(&raw, h->bitrate); }
        if (h->duration)    { slsk_wbuf_put_u32(&raw, SLSK_ATTR_DURATION);    slsk_wbuf_put_u32(&raw, h->duration); }
        if (h->vbr)         { slsk_wbuf_put_u32(&raw, SLSK_ATTR_VBR);         slsk_wbuf_put_u32(&raw, 1); }
        if (h->sample_rate) { slsk_wbuf_put_u32(&raw, SLSK_ATTR_SAMPLE_RATE); slsk_wbuf_put_u32(&raw, h->sample_rate); }
        if (h->bit_depth)   { slsk_wbuf_put_u32(&raw, SLSK_ATTR_BIT_DEPTH);   slsk_wbuf_put_u32(&raw, h->bit_depth); }
    }
    bool slot_free = (!uploads_paused_battery()) && (count_active_uploads() < g_cfg.upload_slots);
    slsk_wbuf_put_u8(&raw, slot_free ? 1 : 0);
    slsk_wbuf_put_u32(&raw, 1024 * 1024); /* nominal 1 MB/s upload speed */
    slsk_wbuf_put_u32(&raw, count_queued_uploads());
    slsk_wbuf_put_u32(&raw, 0); /* obsolete unknown */
    slsk_wbuf_put_u32(&raw, 0); /* private results */

    uint8_t *zdata = NULL;
    size_t zlen = 0;
    bool zok = (!raw.err) && slsk_zlib_compress(raw.data, raw.len, &zdata, &zlen);
    slsk_wbuf_free(&raw);
    if (!zok) return;

    slsk_wbuf_t framed;
    slsk_wbuf_init(&framed, zlen + 16);
    size_t s = slsk_msg_begin_u32(&framed, SLSK_PEER_SEARCH_RESP);
    slsk_wbuf_put_bytes(&framed, zdata, zlen);
    slsk_msg_end(&framed, s);
    free(zdata);

    peer_conn_t *p = peer_find_p(requester);
    if (p) {
        peer_queue(p, framed.data, framed.len);
    } else {
        pending_request(requester, 'P', -1, framed.data, framed.len);
    }
    slsk_wbuf_free(&framed);
}

/* ---- Peer Message Dispatcher (P / D / F) ---- */

static void start_f_upload_on_peer(peer_conn_t *p, transfer_t *x) {
    p->role = ROLE_F_UL;
    p->transfer_id = x->id;
    p->token = x->token;
    p->f_got_offset = false;
    /* Uploader sends raw uint32 token (4 bytes, no length prefix) */
    uint8_t tok[4] = {
        (uint8_t)(x->token & 0xFF),
        (uint8_t)((x->token >> 8) & 0xFF),
        (uint8_t)((x->token >> 16) & 0xFF),
        (uint8_t)((x->token >> 24) & 0xFF)
    };
    peer_queue(p, tok, 4);
}

static void handle_peer_search_response(const uint8_t *payload, size_t len) {
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!slsk_zlib_decompress(payload, len, 2U * 1024U * 1024U, &raw, &raw_len)) return;

    slsk_rbuf_t r;
    slsk_rbuf_init(&r, raw, raw_len);
    char user[64] = "";
    slsk_rbuf_get_str(&r, user, sizeof(user));
    uint32_t token = slsk_rbuf_get_u32(&r);
    uint32_t nfiles = slsk_rbuf_get_u32(&r);
    if (r.err || nfiles > 10000) { free(raw); return; }

    search_slot_t *slot = NULL;
    wishlist_item_t *wslot = NULL;
    for (int i = 0; i < MAX_SEARCHES; i++) {
        if (g_searches[i].used && g_searches[i].token == token) { slot = &g_searches[i]; break; }
    }
    if (!slot) {
        for (int i = 0; i < MAX_WISHLIST; i++) {
            if (g_wishlist[i].used && g_wishlist[i].token == token) { wslot = &g_wishlist[i]; break; }
        }
    }
    if (!slot && !wslot) { free(raw); return; }

    size_t max_lim = slot ? MAX_SEARCH_RESULTS : MAX_WISH_RESULTS;
    size_t cur_cnt = slot ? slot->res_cnt : wslot->res_cnt;
    size_t room = (cur_cnt < max_lim) ? (max_lim - cur_cnt) : 0;
    size_t take = nfiles < room ? nfiles : room;
    search_res_t *tmp = take > 0 ? calloc(take, sizeof(search_res_t)) : NULL;
    size_t got = 0;

    for (uint32_t i = 0; i < nfiles && !r.err; i++) {
        uint8_t fcode = slsk_rbuf_get_u8(&r);
        char vpath[512] = "";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        uint64_t fsize = slsk_rbuf_get_u64(&r);
        slsk_rbuf_get_str(&r, NULL, 0); /* deprecated ext */
        uint32_t nattr = slsk_rbuf_get_u32(&r);
        uint32_t br = 0, dur = 0, sr = 0;
        uint16_t bd = 0;
        for (uint32_t a = 0; a < nattr && a < 16 && !r.err; a++) {
            uint32_t ac = slsk_rbuf_get_u32(&r);
            uint32_t av = slsk_rbuf_get_u32(&r);
            if (ac == SLSK_ATTR_BITRATE)     br = av;
            else if (ac == SLSK_ATTR_DURATION)    dur = av;
            else if (ac == SLSK_ATTR_SAMPLE_RATE) sr = av;
            else if (ac == SLSK_ATTR_BIT_DEPTH)   bd = (uint16_t)av;
        }
        if (fcode == 0) { r.err = true; break; }
        if (tmp && got < take) {
            snprintf(tmp[got].user, sizeof(tmp[got].user), "%s", user);
            snprintf(tmp[got].vpath, sizeof(tmp[got].vpath), "%s", vpath);
            tmp[got].size = fsize;
            tmp[got].bitrate = br;
            tmp[got].duration = dur;
            tmp[got].sample_rate = sr;
            tmp[got].bit_depth = bd;
            got++;
        }
    }

    uint8_t slot_free = slsk_rbuf_get_u8(&r);
    uint32_t speed = slsk_rbuf_get_u32(&r);
    uint32_t qlen = slsk_rbuf_get_u32(&r);

    if (!r.err && tmp && got > 0) {
        search_res_t **dst_arr = slot ? &slot->results : &wslot->results;
        size_t *dst_cnt = slot ? &slot->res_cnt : &wslot->res_cnt;
        size_t *dst_cap = slot ? &slot->res_cap : &wslot->res_cap;
        if (*dst_cnt + got > *dst_cap) {
            size_t nc = *dst_cap ? *dst_cap * 2 : 32;
            while (nc < *dst_cnt + got) nc *= 2;
            if (nc > max_lim) nc = max_lim;
            search_res_t *nr = realloc(*dst_arr, nc * sizeof(search_res_t));
            if (nr) { *dst_arr = nr; *dst_cap = nc; }
        }
        for (size_t i = 0; i < got && *dst_cnt < *dst_cap; i++) {
            /* Deduplicate by (user, vpath) */
            bool dup = false;
            for (size_t j = 0; j < *dst_cnt; j++) {
                if (strcmp((*dst_arr)[j].user, tmp[i].user) == 0 &&
                    strcmp((*dst_arr)[j].vpath, tmp[i].vpath) == 0) {
                    (*dst_arr)[j].slot_free = (slot_free != 0);
                    (*dst_arr)[j].speed = speed;
                    (*dst_arr)[j].queue_len = qlen;
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                tmp[i].slot_free = (slot_free != 0);
                tmp[i].speed = speed;
                tmp[i].queue_len = qlen;
                (*dst_arr)[(*dst_cnt)++] = tmp[i];
            }
        }
    }
    free(tmp);
    free(raw);
}

static void handle_peer_p_msg(peer_conn_t *p, uint32_t code, const uint8_t *payload, size_t len) {
    slsk_rbuf_t r;
    slsk_rbuf_init(&r, payload, len);

    if (code == SLSK_PEER_SHARES_REQ) {
        /* Stream pre-compressed shares.zlib straight from disk (0 MiB RAM spike!) */
        if (p->stream_fd >= 0) return; /* already streaming */
        int zfd = open(g_idx.zlib_path, O_RDONLY | O_NOFOLLOW);
        struct stat st;
        if (zfd >= 0 && fstat(zfd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            uint32_t msg_len = (uint32_t)(4 + (uint64_t)st.st_size);
            slsk_wbuf_t hdr;
            slsk_wbuf_init(&hdr, 16);
            slsk_wbuf_put_u32(&hdr, msg_len);
            slsk_wbuf_put_u32(&hdr, SLSK_PEER_SHARES_RESP);
            peer_queue(p, hdr.data, hdr.len);
            slsk_wbuf_free(&hdr);
            p->stream_fd = zfd;
            p->stream_rem = (uint64_t)st.st_size;
        } else {
            if (zfd >= 0) close(zfd);
            /* Empty share list fallback */
            uint8_t empty_raw[12] = {0};
            uint8_t *zd = NULL;
            size_t zl = 0;
            if (slsk_zlib_compress(empty_raw, sizeof(empty_raw), &zd, &zl)) {
                slsk_wbuf_t wb;
                slsk_wbuf_init(&wb, zl + 16);
                size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_SHARES_RESP);
                slsk_wbuf_put_bytes(&wb, zd, zl);
                slsk_msg_end(&wb, s);
                peer_queue(p, wb.data, wb.len);
                slsk_wbuf_free(&wb);
                free(zd);
            }
        }
    } else if (code == SLSK_PEER_SHARES_RESP) {
        if (!g_browse.user[0] || strcmp(p->username, g_browse.user) != 0) return;
        uint8_t *raw = NULL;
        size_t raw_len = 0;
        if (!slsk_zlib_decompress(payload, len, 12U * 1024U * 1024U, &raw, &raw_len)) {
            g_browse.loading = false;
            return;
        }
        char who[64];
        snprintf(who, sizeof(who), "%s", g_browse.user);
        browse_clear();
        snprintf(g_browse.user, sizeof(g_browse.user), "%s", who);

        slsk_rbuf_t br;
        slsk_rbuf_init(&br, raw, raw_len);
        uint32_t ndirs = slsk_rbuf_get_u32(&br);
        if (!br.err && ndirs <= 200000) {
            g_browse.total_dirs = ndirs;
            size_t dcap = ndirs < MAX_BROWSE_DIRS ? ndirs : MAX_BROWSE_DIRS;
            g_browse.dirs = dcap > 0 ? calloc(dcap, sizeof(char *)) : NULL;
            size_t fcap = 256;
            g_browse.files = calloc(fcap, sizeof(browse_file_t));

            for (uint32_t d = 0; d < ndirs && !br.err; d++) {
                char dpath[512] = "";
                slsk_rbuf_get_str(&br, dpath, sizeof(dpath));
                uint32_t nf = slsk_rbuf_get_u32(&br);
                if (br.err || nf > 200000) break;
                g_browse.total_files += nf;

                int didx = -1;
                if (g_browse.dirs && g_browse.dir_cnt < dcap && nf > 0) {
                    didx = (int)g_browse.dir_cnt;
                    g_browse.dirs[g_browse.dir_cnt++] = strdup(dpath);
                }

                for (uint32_t f = 0; f < nf && !br.err; f++) {
                    uint8_t fcode = slsk_rbuf_get_u8(&br);
                    char bname[200] = "";
                    slsk_rbuf_get_str(&br, bname, sizeof(bname));
                    uint64_t fsz = slsk_rbuf_get_u64(&br);
                    slsk_rbuf_get_str(&br, NULL, 0);
                    uint32_t nattr = slsk_rbuf_get_u32(&br);
                    uint32_t b_br = 0, b_dur = 0;
                    for (uint32_t a = 0; a < nattr && a < 16 && !br.err; a++) {
                        uint32_t ac = slsk_rbuf_get_u32(&br);
                        uint32_t av = slsk_rbuf_get_u32(&br);
                        if (ac == SLSK_ATTR_BITRATE) b_br = av;
                        else if (ac == SLSK_ATTR_DURATION) b_dur = av;
                    }
                    if (fcode == 0) { br.err = true; break; }
                    if (didx >= 0 && g_browse.files && g_browse.file_cnt < MAX_BROWSE_FILES) {
                        if (g_browse.file_cnt >= fcap) {
                            size_t nc = fcap * 2;
                            if (nc > MAX_BROWSE_FILES) nc = MAX_BROWSE_FILES;
                            browse_file_t *nf_arr = realloc(g_browse.files, nc * sizeof(browse_file_t));
                            if (nf_arr) { g_browse.files = nf_arr; fcap = nc; }
                        }
                        if (g_browse.file_cnt < fcap) {
                            browse_file_t *bf = &g_browse.files[g_browse.file_cnt++];
                            bf->dir_idx = (uint16_t)didx;
                            snprintf(bf->name, sizeof(bf->name), "%s", bname);
                            bf->size = fsz;
                            bf->bitrate = b_br;
                            bf->duration = b_dur;
                        }
                    }
                }
            }
        }
        g_browse.loading = false;
        g_browse.ready = true;
        slsk_log("Shares received from %s: %u dirs, %u files (cached %zu)", g_browse.user, g_browse.total_dirs, g_browse.total_files, g_browse.file_cnt);
        free(raw);
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
        (void)malloc_trim(0);
#endif
    } else if (code == SLSK_PEER_USER_INFO_REQ) {
        slsk_wbuf_t wb;
        slsk_wbuf_init(&wb, 128);
        size_t s = slsk_msg_begin_u32(&wb, SLSK_PEER_USER_INFO_RESP);
        slsk_wbuf_put_str(&wb, "KorraOS Portable NAS (korra-slskd)");
        slsk_wbuf_put_u8(&wb, 0); /* no picture */
        slsk_wbuf_put_u32(&wb, (uint32_t)g_cfg.upload_slots);
        slsk_wbuf_put_u32(&wb, count_queued_uploads());
        slsk_wbuf_put_u8(&wb, (!uploads_paused_battery() && count_active_uploads() < g_cfg.upload_slots) ? 1 : 0);
        slsk_msg_end(&wb, s);
        peer_queue(p, wb.data, wb.len);
        slsk_wbuf_free(&wb);
    } else if (code == SLSK_PEER_SEARCH_RESP) {
        handle_peer_search_response(payload, len);
    } else if (code == SLSK_PEER_QUEUE_UPLOAD) {
        char vpath[512] = "";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        if (r.err || !vpath[0]) return;
        char realp[512];
        uint64_t fsz = 0;
        if (!slsk_index_lookup_vpath(&g_idx, vpath, realp, sizeof(realp), &fsz)) {
            peer_send_upload_denied(p, vpath, "File not shared.");
            return;
        }
        if (uploads_paused_battery()) {
            peer_send_upload_denied(p, vpath, "Paused on battery");
            return;
        }
        if (!xfer_find_match(p->username, vpath, 1)) {
            for (int i = 0; i < MAX_TRANSFERS; i++) {
                if (!g_xfers[i].used) {
                    transfer_t *x = &g_xfers[i];
                    memset(x, 0, sizeof(*x));
                    x->used = true;
                    x->id = g_next_xfer_id++;
                    x->direction = 1;
                    snprintf(x->username, sizeof(x->username), "%s", p->username);
                    snprintf(x->vpath, sizeof(x->vpath), "%s", vpath);
                    snprintf(x->local_path, sizeof(x->local_path), "%s", realp);
                    x->size = fsz;
                    x->state = XFER_QUEUED;
                    x->started_at = time(NULL);
                    x->updated_at = x->started_at;
                    break;
                }
            }
        }
        peer_send_place_in_queue(p, vpath, count_queued_uploads());
        pump_upload_queue();
    } else if (code == SLSK_PEER_PLACE_IN_QUEUE_REQ) {
        char vpath[512] = "";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        if (!r.err && vpath[0]) peer_send_place_in_queue(p, vpath, count_queued_uploads());
    } else if (code == SLSK_PEER_PLACE_IN_QUEUE_RESP) {
        char vpath[512] = "";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        uint32_t place = slsk_rbuf_get_u32(&r);
        if (!r.err) {
            transfer_t *x = xfer_find_match(p->username, vpath, 0);
            if (x && x->state == XFER_QUEUED && x->queue_sent) { x->place = place; x->updated_at = time(NULL); }
        }
    } else if (code == SLSK_PEER_TRANSFER_REQ) {
        uint32_t dir = slsk_rbuf_get_u32(&r);
        uint32_t token = slsk_rbuf_get_u32(&r);
        char vpath[512] = "";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        uint64_t fsz = (dir == 1) ? slsk_rbuf_get_u64(&r) : 0;
        if (r.err) return;

        if (dir == 0) {
            /* Deprecated download request: reject with Queued and enqueue safely per spec */
            peer_send_transfer_resp(p, token, false, "Queued");
            char realp[512];
            uint64_t rsz = 0;
            if (!uploads_paused_battery() && slsk_index_lookup_vpath(&g_idx, vpath, realp, sizeof(realp), &rsz)) {
                if (!xfer_find_match(p->username, vpath, 1)) {
                    for (int i = 0; i < MAX_TRANSFERS; i++) {
                        if (!g_xfers[i].used) {
                            transfer_t *x = &g_xfers[i];
                            memset(x, 0, sizeof(*x));
                            x->used = true;
                            x->id = g_next_xfer_id++;
                            x->direction = 1;
                            snprintf(x->username, sizeof(x->username), "%s", p->username);
                            snprintf(x->vpath, sizeof(x->vpath), "%s", vpath);
                            snprintf(x->local_path, sizeof(x->local_path), "%s", realp);
                            x->size = rsz;
                            x->state = XFER_QUEUED;
                            x->started_at = time(NULL);
                            x->updated_at = x->started_at;
                            break;
                        }
                    }
                }
                pump_upload_queue();
            }
        } else if (dir == 1) {
            /* Peer wants to upload a file we queued for download! */
            transfer_t *x = xfer_find_match(p->username, vpath, 0);
            if (!x || x->state != XFER_QUEUED) {
                peer_send_transfer_resp(p, token, false, "Cancelled");
                return;
            }
            if (fsz && x->size && x->size != fsz) {
                peer_send_transfer_resp(p, token, false, "File size changed");
                x->state = XFER_FAILED;
                x->next_retry_at = 0;
                strcpy(x->error, "size_changed");
                dl_queue_save();
                return;
            }
            if (fsz > 0) x->size = fsz;
            x->token = token;
            x->state = XFER_CONNECTING;
            x->next_retry_at = 0;
            x->error[0] = '\0';
            x->updated_at = time(NULL);
            peer_send_transfer_resp(p, token, true, NULL);
        }
    } else if (code == SLSK_PEER_TRANSFER_RESP) {
        uint32_t token = slsk_rbuf_get_u32(&r);
        uint8_t allowed = slsk_rbuf_get_u8(&r);
        char reason[96] = "";
        if (!allowed) slsk_rbuf_get_str(&r, reason, sizeof(reason));
        if (r.err) return;

        transfer_t *x = xfer_find_by_token(token, 1);
        if (!x) return;
        if (!allowed) {
            x->state = XFER_DENIED;
            snprintf(x->error, sizeof(x->error), "%s", reason[0] ? reason : "denied");
            x->updated_at = time(NULL);
            slsk_log("Upload denied by %s (%s): %s", x->username, x->error, x->vpath);
            pump_upload_queue();
            return;
        }
        /* Peer accepted our upload! Establish 'F' connection */
        pending_request(x->username, 'F', x->id, NULL, 0);
    } else if (code == SLSK_PEER_UPLOAD_DENIED || code == SLSK_PEER_UPLOAD_FAILED) {
        char vpath[512] = "", reason[96] = "upload_failed";
        slsk_rbuf_get_str(&r, vpath, sizeof(vpath));
        if (code == SLSK_PEER_UPLOAD_DENIED) slsk_rbuf_get_str(&r, reason, sizeof(reason));
        if (!r.err) {
            transfer_t *x = xfer_find_match(p->username, vpath, 0);
            if (x) {
                if (x->next_retry_at || x->state == XFER_ACTIVE) return; /* F socket owns active transfers. */
                if (code == SLSK_PEER_UPLOAD_FAILED || !strcasecmp(reason, "Queue full") ||
                    !strcasecmp(reason, "Busy") || !strcasecmp(reason, "Too many files") ||
                    !strcasecmp(reason, "Too many megabytes")) {
                    schedule_download_retry(x, reason);
                } else {
                    x->state = XFER_DENIED;
                    x->next_retry_at = 0;
                    snprintf(x->error, sizeof(x->error), "%s", reason[0] ? reason : "denied");
                    x->updated_at = time(NULL);
                    slsk_log("Download denied by %s (%s): %s", p->username, x->error, x->vpath);
                    dl_queue_save();
                }
            } else {
                slsk_log("Peer %s reported %s for unmatched file: %s",
                         p->username, (code == SLSK_PEER_UPLOAD_FAILED) ? "upload_failed" : reason, vpath);
            }
        }
    }
}

static void handle_peer_d_msg(peer_conn_t *p, uint8_t code, const uint8_t *payload, size_t len) {
    (void)p;
    slsk_rbuf_t r;
    slsk_rbuf_init(&r, payload, len);
    if (code == SLSK_DIST_SEARCH) {
        uint32_t ident = slsk_rbuf_get_u32(&r);
        char user[64] = "", query[256] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        uint32_t token = slsk_rbuf_get_u32(&r);
        slsk_rbuf_get_str(&r, query, sizeof(query));
        if (!r.err && ident == 49) {
            if (!g_have_dparent) {
                g_have_dparent = true;
                srv_send_have_no_parent(false);
            }
            respond_to_search(user, token, query);
        }
    }
}

static bool handle_peer_incoming_init(peer_conn_t *p, uint8_t code, const uint8_t *payload, size_t len) {
    slsk_rbuf_t r;
    slsk_rbuf_init(&r, payload, len);
    if (code == SLSK_PINIT_PEER_INIT) {
        char user[64] = "", ctype[8] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        slsk_rbuf_get_str(&r, ctype, sizeof(ctype));
        uint32_t tok = slsk_rbuf_get_u32(&r);
        (void)tok;
        if (r.err || !user[0] || !ctype[0]) return false;
        snprintf(p->username, sizeof(p->username), "%s", user);
        p->init_done = true;
        g_inbound_peers++;
        if (g_inbound_peers == 1 && strcmp(g_port_status, "open") != 0) {
            snprintf(g_port_status, sizeof(g_port_status), "open");
            slsk_log("Inbound peer connection verified on port %u/tcp (%s)", g_cfg.listen_port, user);
        }
        if (ctype[0] == 'P') {
            p->role = ROLE_P;
            flush_queued_transfers_for_peer(p);
        } else if (ctype[0] == 'F') {
            p->role = ROLE_F_DL;
            p->f_got_token = false;
        } else if (ctype[0] == 'D') {
            p->role = ROLE_D;
        } else {
            return false;
        }
        return true;
    } else if (code == SLSK_PINIT_PIERCE_FW) {
        uint32_t tok = slsk_rbuf_get_u32(&r);
        if (r.err) return false;
        /* Match against pending outbound indirect connection */
        for (int i = 0; i < MAX_PENDING; i++) {
            pending_conn_t *pc = &g_pending[i];
            if (!pc->used || pc->token != tok) continue;
            snprintf(p->username, sizeof(p->username), "%s", pc->username);
            p->init_done = true;
            g_inbound_peers++;
            if (g_inbound_peers == 1 && strcmp(g_port_status, "open") != 0) {
                snprintf(g_port_status, sizeof(g_port_status), "open");
                slsk_log("Inbound peer connection verified on port %u/tcp (%s)", g_cfg.listen_port, pc->username);
            }
            if (pc->conn_type == 'P') {
                p->role = ROLE_P;
                if (pc->queued_msg && pc->queued_len > 0) peer_queue(p, pc->queued_msg, pc->queued_len);
                flush_queued_transfers_for_peer(p);
            } else if (pc->conn_type == 'F') {
                transfer_t *x = xfer_find_by_id(pc->transfer_id);
                if (!x || x->direction != 1) { pending_clear(pc); return false; }
                start_f_upload_on_peer(p, x);
            } else if (pc->conn_type == 'D') {
                p->role = ROLE_D;
            }
            pending_clear(pc);
            return true;
        }
        return false;
    }
    return false;
}

static bool peer_process_read(peer_conn_t *p) {
    /* File transfer F socket uses unframed binary stream */
    if (p->role == ROLE_F_DL) {
        if (!p->f_got_token) {
            if (p->rlen < 4) return true;
            uint32_t tok = (uint32_t)p->rbuf[0] | ((uint32_t)p->rbuf[1] << 8) |
                           ((uint32_t)p->rbuf[2] << 16) | ((uint32_t)p->rbuf[3] << 24);
            memmove(p->rbuf, p->rbuf + 4, p->rlen - 4);
            p->rlen -= 4;
            transfer_t *x = xfer_find_by_token(tok, 0);
            if (!x || x->state != XFER_CONNECTING || strcmp(x->username, p->username)) return false;
            p->f_got_token = true;
            p->token = tok;
            p->transfer_id = x->id;

            /* Ensure .incomplete parent dir exists (an earlier track in the same
               album may have cleaned up the temporarily-empty folder on finish) */
            char pdir[800];
            snprintf(pdir, sizeof(pdir), "%s", x->part_path);
            char *psl = strrchr(pdir, '/');
            if (psl && psl > pdir) { *psl = '\0'; mkdir_p(pdir, 0775); }

            /* Resume check on .part file */
            struct stat st;
            uint64_t off = 0;
            if (stat(x->part_path, &st) == 0 && S_ISREG(st.st_mode) &&
                (uint64_t)st.st_size > 0 && (x->size == 0 || (uint64_t)st.st_size < x->size)) {
                off = (uint64_t)st.st_size;
            }
            int fd = open(x->part_path, O_WRONLY | O_CREAT | O_NOFOLLOW | (off > 0 ? O_APPEND : O_TRUNC), 0664);
            if (fd < 0) {
                x->state = XFER_FAILED;
                snprintf(x->error, sizeof(x->error), "open_part_failed");
                slsk_log("Download open_part_failed: %s (errno=%d)", x->part_path, errno);
                dl_queue_save();
                return false;
            }
            if (x->size > 65536 && x->size > off) {
                (void)fallocate(fd, FALLOC_FL_KEEP_SIZE, 0, (off_t)x->size);
            }
            p->stream_fd = fd;
            p->f_offset = off;
            x->done = off;
            x->state = XFER_ACTIVE;
            x->speed_tick = time(NULL);
            x->speed_bytes = 0;
            x->updated_at = x->speed_tick;

            /* Send raw uint64 FileOffset (8 bytes) */
            uint8_t ob[8];
            for (int i = 0; i < 8; i++) ob[i] = (uint8_t)((off >> (8 * i)) & 0xFF);
            peer_queue(p, ob, 8);
        }
        if (p->rlen > 0 && p->stream_fd >= 0) {
            transfer_t *x = xfer_find_by_id(p->transfer_id);
            if (!x || x->state != XFER_ACTIVE) return false;
            size_t to_write = p->rlen;
            if (x->size > 0 && x->done + to_write > x->size) {
                to_write = (size_t)(x->size - x->done);
            }
            if (to_write > 0) {
                uint64_t prev_done = x->done;
                size_t written = 0;
                while (written < to_write) {
                    ssize_t wn = write(p->stream_fd, p->rbuf + written, to_write - written);
                    if (wn < 0) {
                        if (errno == EINTR) continue;
                        x->state = XFER_FAILED;
                        snprintf(x->error, sizeof(x->error), "disk_write_failed");
                        dl_queue_save();
                        return false;
                    }
                    if (wn == 0) {
                        x->state = XFER_FAILED;
                        snprintf(x->error, sizeof(x->error), "disk_write_failed");
                        dl_queue_save();
                        return false;
                    }
                    written += (size_t)wn;
                }
                x->done += (uint64_t)written;
                x->speed_bytes += (uint64_t)written;
                if ((x->done >> 22) != (prev_done >> 22)) {
                    (void)posix_fadvise(p->stream_fd, 0, (off_t)x->done, POSIX_FADV_DONTNEED);
                }
                time_t now = time(NULL);
                if (now > x->speed_tick) {
                    x->speed_bps = (uint32_t)(x->speed_bytes / (uint64_t)(now - x->speed_tick));
                    x->speed_bytes = 0;
                    x->speed_tick = now;
                }
                x->updated_at = now;
            }
            p->rlen = 0;
            if (x->size > 0 && x->done >= x->size) {
                if (x->size >= 1048576 && p->stream_fd >= 0) {
                    (void)posix_fadvise(p->stream_fd, 0, 0, POSIX_FADV_DONTNEED);
                }
                /* Per Soulseek spec: downloader closes F socket on completion */
                return false;
            }
        }
        return true;
    }

    if (p->role == ROLE_F_UL) {
        if (!p->f_got_offset) {
            if (p->rlen < 8) return true;
            uint64_t off = 0;
            for (int i = 0; i < 8; i++) off |= ((uint64_t)p->rbuf[i] << (8 * i));
            memmove(p->rbuf, p->rbuf + 8, p->rlen - 8);
            p->rlen -= 8;
            p->f_got_offset = true;

            transfer_t *x = xfer_find_by_id(p->transfer_id);
            if (!x) return false;
            int fd = open(x->local_path, O_RDONLY | O_NOFOLLOW);
            struct stat st;
            if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
                if (fd >= 0) close(fd);
                x->state = XFER_FAILED;
                snprintf(x->error, sizeof(x->error), "file_open_failed");
                slsk_log("Upload failed (file_open_failed) to %s: %s", x->username, x->local_path);
                return false;
            }
            if (off > (uint64_t)st.st_size) off = (uint64_t)st.st_size;
            if (lseek(fd, (off_t)off, SEEK_SET) < 0) {
                close(fd);
                x->state = XFER_FAILED;
                return false;
            }
            p->stream_fd = fd;
            p->stream_rem = (uint64_t)st.st_size - off;
            x->size = (uint64_t)st.st_size;
            x->done = off;
            x->state = XFER_ACTIVE;
            x->speed_tick = time(NULL);
            x->speed_bytes = 0;
            x->updated_at = x->speed_tick;
        }
        return true;
    }

    /* Length-prefixed frames (INCOMING init, P messages, D messages) */
    while (p->rlen >= 4) {
        uint32_t mlen = (uint32_t)p->rbuf[0] | ((uint32_t)p->rbuf[1] << 8) |
                        ((uint32_t)p->rbuf[2] << 16) | ((uint32_t)p->rbuf[3] << 24);
        if (mlen == 0 || mlen > MAX_MSG_SIZE) return false;
        if (p->rlen < 4 + mlen) break;

        uint8_t *frame = p->rbuf + 4;
        if (p->role == ROLE_INCOMING) {
            if (!handle_peer_incoming_init(p, frame[0], frame + 1, mlen - 1)) return false;
            size_t cons = 4 + mlen;
            memmove(p->rbuf, p->rbuf + cons, p->rlen - cons);
            p->rlen -= cons;
            /* If transitioned into ROLE_F_DL or ROLE_F_UL, immediately handle any trailing bytes */
            if (p->role == ROLE_F_DL || p->role == ROLE_F_UL) {
                return peer_process_read(p);
            }
            continue;
        } else if (p->role == ROLE_P) {
            if (mlen < 4) return false;
            uint32_t code = (uint32_t)frame[0] | ((uint32_t)frame[1] << 8) |
                            ((uint32_t)frame[2] << 16) | ((uint32_t)frame[3] << 24);
            handle_peer_p_msg(p, code, frame + 4, mlen - 4);
        } else if (p->role == ROLE_D) {
            handle_peer_d_msg(p, frame[0], frame + 1, mlen - 1);
        }
        size_t cons = 4 + mlen;
        memmove(p->rbuf, p->rbuf + cons, p->rlen - cons);
        p->rlen -= cons;
    }
    return true;
}

/* ---- Server Message Dispatcher ---- */

static void handle_srv_msg(uint32_t code, const uint8_t *payload, size_t len) {
    slsk_rbuf_t r;
    slsk_rbuf_init(&r, payload, len);

    if (code == SLSK_SRV_LOGIN) {
        uint8_t ok = slsk_rbuf_get_u8(&r);
        if (ok) {
            char motd[256] = "";
            slsk_rbuf_get_str(&r, motd, sizeof(motd));
            uint32_t ip = slsk_rbuf_get_u32(&r);
            snprintf(g_own_ip, sizeof(g_own_ip), "%u.%u.%u.%u",
                     (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
            g_logged_in = true;
            g_backoff_sec = 5;
            g_rapid_disconnects = 0;
            g_last_error[0] = '\0';
            g_last_ping = time(NULL);
            srv_send_wait_port(g_cfg.listen_port);
            srv_send_shared_counts();
            srv_send_set_status(2); /* Online */
            srv_send_accept_children(false); /* Never become a distributed parent (saves CPU & battery) */
            if (g_idx.file_count > 0) srv_send_have_no_parent(true);
            slsk_log("Logged in as %s (ip=%s, shares=%u files in %u dirs)",
                     g_cfg.username, g_own_ip, g_idx.file_count, g_idx.dir_count);
            if (g_listen_fd >= 0 && g_cfg.listen_port > 0 && strcmp(g_cfg.server, "127.0.0.1") != 0) {
                extern void trigger_upnp_map(void);
                extern void trigger_port_check(void);
                if (g_cfg.upnp) {
                    trigger_upnp_map();
                } else if (strcmp(g_port_status, "unchecked") == 0) {
                    trigger_port_check();
                }
            }
        } else {
            char reason[96] = "login_rejected";
            slsk_rbuf_get_str(&r, reason, sizeof(reason));
            if (!reason[0]) snprintf(reason, sizeof(reason), "login_rejected");
            g_logged_in = false;
            slsk_log("Login failed: %s", reason);
            srv_disconnect(reason);
        }
    } else if (code == SLSK_SRV_GET_PEER_ADDR) {
        char user[64] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        uint32_t ip = slsk_rbuf_get_u32(&r);
        uint32_t port = slsk_rbuf_get_u32(&r);
        if (r.err || !user[0] || ip == 0 || port == 0) return;

        for (int i = 0; i < MAX_PENDING; i++) {
            pending_conn_t *pc = &g_pending[i];
            if (!pc->used || pc->direct_tried || strcmp(pc->username, user) != 0) continue;
            pc->direct_tried = true;
            bool in_prog = false;
            int fd = tcp_connect_nb_ip(ip, (uint16_t)port, &in_prog, pc->conn_type == 'F' || pc->transfer_id > 0);
            if (fd < 0) continue;
            peer_role_t role = (pc->conn_type == 'F') ? ROLE_F_UL : (pc->conn_type == 'D' ? ROLE_D : ROLE_P);
            peer_conn_t *p = peer_alloc(fd, role, true, user);
            if (!p) { close(fd); continue; }
            p->connecting = in_prog;
            p->transfer_id = pc->transfer_id;
            peer_send_init(p, pc->conn_type);
            if (pc->conn_type == 'P') {
                if (pc->queued_msg && pc->queued_len > 0) peer_queue(p, pc->queued_msg, pc->queued_len);
                flush_queued_transfers_for_peer(p);
            } else if (pc->conn_type == 'F') {
                transfer_t *x = xfer_find_by_id(pc->transfer_id);
                if (x && x->direction == 1) start_f_upload_on_peer(p, x);
            }
            pending_clear(pc);
            break;
        }
    } else if (code == SLSK_SRV_CONNECT_TO_PEER) {
        char user[64] = "", ctype[8] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        slsk_rbuf_get_str(&r, ctype, sizeof(ctype));
        uint32_t ip = slsk_rbuf_get_u32(&r);
        uint32_t port = slsk_rbuf_get_u32(&r);
        uint32_t tok = slsk_rbuf_get_u32(&r);
        if (r.err || !user[0] || !ctype[0]) return;
        if (ctype[0] == 'D' && g_have_dparent) {
            srv_send_cant_connect(tok, user);
            return;
        }
        bool in_prog = false;
        int fd = tcp_connect_nb_ip(ip, (uint16_t)port, &in_prog, ctype[0] == 'F');
        if (fd < 0) {
            srv_send_cant_connect(tok, user);
            return;
        }
        peer_role_t role = (ctype[0] == 'F') ? ROLE_F_DL : (ctype[0] == 'D' ? ROLE_D : ROLE_P);
        peer_conn_t *p = peer_alloc(fd, role, true, user);
        if (!p) { close(fd); srv_send_cant_connect(tok, user); return; }
        p->connecting = in_prog;
        p->token = tok;
        peer_send_pierce_fw(p, tok);
    } else if (code == SLSK_SRV_FILE_SEARCH) {
        char user[64] = "", query[256] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        uint32_t tok = slsk_rbuf_get_u32(&r);
        slsk_rbuf_get_str(&r, query, sizeof(query));
        if (!r.err) respond_to_search(user, tok, query);
    } else if (code == SLSK_SRV_EMBEDDED_MSG) {
        uint8_t dcode = slsk_rbuf_get_u8(&r);
        if (!r.err && dcode == SLSK_DIST_SEARCH) {
            handle_peer_d_msg(NULL, dcode, payload + 1, len - 1);
        }
    } else if (code == SLSK_SRV_WISHLIST_INTERVAL) {
        uint32_t sec = slsk_rbuf_get_u32(&r);
        if (!r.err && sec > 0) {
            g_wish_interval = sec;
            slsk_log("Wishlist interval set by server: %u s", g_wish_interval);
        }
    } else if (code == SLSK_SRV_MESSAGE_USER) {
        uint32_t mid = slsk_rbuf_get_u32(&r);
        uint32_t ts = slsk_rbuf_get_u32(&r);
        char user[64] = "", msg[384] = "";
        slsk_rbuf_get_str(&r, user, sizeof(user));
        slsk_rbuf_get_str(&r, msg, sizeof(msg));
        if (!r.err && user[0]) {
            pm_push(mid, (time_t)ts, user, false, msg);
            srv_send_message_acked(mid);
            slsk_log("PM received from %s (acked id=%u)", user, mid);
        }
    } else if (code == SLSK_SRV_POSSIBLE_PARENTS) {
        if (g_have_dparent || g_idx.file_count == 0) return;
        uint32_t cnt = slsk_rbuf_get_u32(&r);
        /* Connect to at most 1 distributed parent as a leaf node */
        for (uint32_t i = 0; i < cnt && i < 3 && !r.err; i++) {
            char user[64] = "";
            slsk_rbuf_get_str(&r, user, sizeof(user));
            uint32_t ip = slsk_rbuf_get_u32(&r);
            uint32_t port = slsk_rbuf_get_u32(&r);
            if (!user[0] || ip == 0 || port == 0) continue;
            bool in_prog = false;
            int fd = tcp_connect_nb_ip(ip, (uint16_t)port, &in_prog, false);
            if (fd >= 0) {
                peer_conn_t *p = peer_alloc(fd, ROLE_D, true, user);
                if (p) {
                    p->connecting = in_prog;
                    peer_send_init(p, 'D');
                    break;
                }
                close(fd);
            }
        }
    }
}

/* ---- Server Connection Management ---- */

static void srv_disconnect(const char *err) {
    bool was_logged_in = g_logged_in;
    bool had_srv_conn = (g_srv_connect_mono > 0);
    time_t conn_age = had_srv_conn ? (mono_now() - g_srv_connect_mono) : 0;

    if (g_srv_fd >= 0) { close(g_srv_fd); g_srv_fd = -1; }
    g_srv_connecting = false;
    g_logged_in = false;
    g_have_dparent = false;
    g_srv_connect_mono = 0;
    g_srv_rlen = 0;
    g_srv_wlen = 0;
    g_srv_wpos = 0;

    if (!err || !err[0] || strcmp(err, "disabled") == 0) {
        g_backoff_sec = 5;
        g_rapid_disconnects = 0;
        g_next_reconnect = 0;
        if (err && err[0]) {
            snprintf(g_last_error, sizeof(g_last_error), "%s", err);
            slsk_log("Server disconnected: %s", err);
        }
        return;
    }

    if (was_logged_in && conn_age >= 10) {
        g_rapid_disconnects = 0;
        g_backoff_sec = 5;
    } else if (had_srv_conn) {
        g_rapid_disconnects++;
    }

    int delay = compute_reconnect_backoff(g_rapid_disconnects, g_backoff_sec);
    snprintf(g_last_error, sizeof(g_last_error), "%s", err);
    if (g_rapid_disconnects >= 6) {
        slsk_log("Server disconnected: %s (retry in %ds — rapid disconnects #%d, server IP-ban cooldown)",
                 err, delay, g_rapid_disconnects);
    } else {
        slsk_log("Server disconnected: %s (retry in %ds)", err, delay);
    }
    g_next_reconnect = time(NULL) + delay;
    if (g_backoff_sec < 80) {
        g_backoff_sec *= 2;
        if (g_backoff_sec > 80) g_backoff_sec = 80;
    }
}

static void srv_try_connect(void) {
    if (!g_cfg.enabled || !g_cfg.username[0] || !g_cfg.password[0]) return;
    if (g_srv_fd >= 0) return;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%u", g_cfg.port);
    if (getaddrinfo(g_cfg.server, port_s, &hints, &res) != 0 || !res) {
        srv_disconnect("dns_failed");
        return;
    }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); srv_disconnect("socket_failed"); return; }
    set_nonblock(fd);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc < 0 && errno != EINPROGRESS) {
        int cerr = errno;
        close(fd);
        char ebuf[96];
        snprintf(ebuf, sizeof(ebuf), "connect_failed: %s", strerror(cerr));
        srv_disconnect(ebuf);
        return;
    }
    g_srv_fd = fd;
    g_srv_connecting = (rc < 0);
    g_srv_connect_mono = mono_now();
    g_last_error[0] = '\0';
    slsk_log("Connecting to %s:%u as %s...", g_cfg.server, g_cfg.port, g_cfg.username);
    if (!g_srv_connecting) srv_send_login();
}

static void open_listen_port(void) {
    if (g_listen_fd >= 0) { close(g_listen_fd); g_listen_fd = -1; }
    if (g_cfg.listen_port == 0) return;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    set_nonblock(fd);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(g_cfg.listen_port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0 && listen(fd, 16) == 0) {
        g_listen_fd = fd;
    } else {
        close(fd);
    }
}

/* ---- Non-Blocking Native C UPnP IGD Port Mapping Worker ---- */

static bool parse_http_url(const char *url, char *host, size_t hsz, uint16_t *port, char *path, size_t psz) {
    if (strncasecmp(url, "http://", 7) != 0) return false;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        size_t hl = (size_t)(colon - p);
        if (hl == 0 || hl >= hsz) return false;
        memcpy(host, p, hl); host[hl] = '\0';
        int prt = atoi(colon + 1);
        *port = (prt > 0 && prt <= 65535) ? (uint16_t)prt : 80;
    } else {
        size_t hl = slash ? (size_t)(slash - p) : strlen(p);
        if (hl == 0 || hl >= hsz) return false;
        memcpy(host, p, hl); host[hl] = '\0';
        *port = 80;
    }
    snprintf(path, psz, "%s", slash ? slash : "/");
    return true;
}

static bool upnp_http_req(const char *host, uint16_t port, const char *req, size_t req_len, char *resp, size_t rsz) {
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv = { 4, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    bool ok = false;
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
        size_t sent = 0;
        while (sent < req_len) {
            ssize_t w = write(fd, req + sent, req_len - sent);
            if (w <= 0) break;
            sent += (size_t)w;
        }
        if (sent == req_len) {
            size_t tot = 0;
            while (tot + 1 < rsz) {
                ssize_t r = read(fd, resp + tot, rsz - 1 - tot);
                if (r <= 0) break;
                tot += (size_t)r;
            }
            resp[tot] = '\0';
            ok = (tot > 0);
        }
    }
    close(fd);
    return ok;
}

static bool upnp_extract_tag(const char *xml, const char *tag, char *out, size_t osz) {
    char open_t[64], close_t[64];
    snprintf(open_t, sizeof(open_t), "<%s>", tag);
    snprintf(close_t, sizeof(close_t), "</%s>", tag);
    const char *a = strstr(xml, open_t);
    if (!a) return false;
    a += strlen(open_t);
    const char *b = strstr(a, close_t);
    if (!b || b <= a) return false;
    size_t n = (size_t)(b - a);
    if (n >= osz) n = osz - 1;
    memcpy(out, a, n);
    out[n] = '\0';
    return true;
}

static bool upnp_post_add_mapping(const char *host, uint16_t port, const char *ctrl_path,
                                  const char *stype, const char *lan_ip, uint16_t lport, int lease) {
    char body[1024], req[1536], resp[2048];
    int blen = snprintf(body, sizeof(body),
        "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
        "<s:Body><u:AddPortMapping xmlns:u=\"%s\">"
        "<NewRemoteHost></NewRemoteHost>"
        "<NewExternalPort>%u</NewExternalPort>"
        "<NewProtocol>TCP</NewProtocol>"
        "<NewInternalPort>%u</NewInternalPort>"
        "<NewInternalClient>%s</NewInternalClient>"
        "<NewEnabled>1</NewEnabled>"
        "<NewPortMappingDescription>KorraOS-Soulseek</NewPortMappingDescription>"
        "<NewLeaseDuration>%d</NewLeaseDuration>"
        "</u:AddPortMapping></s:Body></s:Envelope>",
        stype, lport, lport, lan_ip, lease);
    if (blen <= 0 || (size_t)blen >= sizeof(body)) return false;
    int rlen = snprintf(req, sizeof(req),
        "POST %s HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Content-Type: text/xml; charset=\"utf-8\"\r\n"
        "Content-Length: %d\r\n"
        "SOAPACTION: \"%s#AddPortMapping\"\r\n"
        "Connection: close\r\n\r\n%s",
        ctrl_path, host, port, blen, stype, body);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) return false;
    if (!upnp_http_req(host, port, req, (size_t)rlen, resp, sizeof(resp))) return false;
    return (strstr(resp, " 200 OK") != NULL);
}

void trigger_upnp_map(void) {
    if (!g_cfg.upnp) {
        snprintf(g_upnp_status, sizeof(g_upnp_status), "disabled");
        g_upnp_gw[0] = '\0';
        return;
    }
    if (g_listen_fd < 0 || g_cfg.listen_port == 0 || g_upnp_pid > 0) return;
    int pfd[2];
    if (pipe(pfd) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        if (g_lock_fd >= 0) close(g_lock_fd);
        if (g_ctrl_fd >= 0) close(g_ctrl_fd);
        if (g_listen_fd >= 0) close(g_listen_fd);
        if (g_srv_fd >= 0) close(g_srv_fd);
        for (int i = 0; i < MAX_PEERS; i++) {
            if (g_peers[i].used && g_peers[i].fd >= 0) close(g_peers[i].fd);
            if (g_peers[i].used && g_peers[i].stream_fd >= 0) close(g_peers[i].stream_fd);
        }
        char result[96] = "unavailable";
        int ufd = socket(AF_INET, SOCK_DGRAM, 0);
        if (ufd >= 0) {
            struct sockaddr_in mcast;
            memset(&mcast, 0, sizeof(mcast));
            mcast.sin_family = AF_INET;
            mcast.sin_port = htons(1900);
            inet_pton(AF_INET, "239.255.255.250", &mcast.sin_addr);

            static const char *targets[3] = {
                "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
                "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
                "urn:schemas-upnp-org:service:WANIPConnection:1"
            };
            for (int t = 0; t < 3; t++) {
                char probe[256];
                int plen = snprintf(probe, sizeof(probe),
                    "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
                    "MAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n", targets[t]);
                if (plen > 0) (void)sendto(ufd, probe, (size_t)plen, 0, (struct sockaddr *)&mcast, sizeof(mcast));
            }

            char loc[256] = "";
            struct pollfd pf = { .fd = ufd, .events = POLLIN };
            time_t end_t = time(NULL) + 3;
            while (time(NULL) <= end_t && !loc[0]) {
                if (poll(&pf, 1, 600) <= 0) continue;
                char pkt[2048];
                ssize_t n = recv(ufd, pkt, sizeof(pkt) - 1, 0);
                if (n <= 0) continue;
                pkt[n] = '\0';
                for (char *ln = pkt; ln && *ln; ) {
                    char *nl = strstr(ln, "\r\n");
                    if (nl) *nl = '\0';
                    if (strncasecmp(ln, "LOCATION:", 9) == 0) {
                        const char *v = ln + 9;
                        while (*v == ' ' || *v == '\t') v++;
                        if (strncasecmp(v, "http://", 7) == 0) {
                            snprintf(loc, sizeof(loc), "%.255s", v);
                            break;
                        }
                    }
                    ln = nl ? nl + 2 : NULL;
                }
            }
            close(ufd);

            char host[64] = "", desc_path[192] = "";
            uint16_t port = 0;
            if (loc[0] && parse_http_url(loc, host, sizeof(host), &port, desc_path, sizeof(desc_path))) {
                char get_req[384], xml[16384];
                int glen = snprintf(get_req, sizeof(get_req),
                    "GET %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n\r\n", desc_path, host, port);
                if (glen > 0 && upnp_http_req(host, port, get_req, (size_t)glen, xml, sizeof(xml))) {
                    const char *svcs[3] = {
                        "urn:schemas-upnp-org:service:WANIPConnection:2",
                        "urn:schemas-upnp-org:service:WANIPConnection:1",
                        "urn:schemas-upnp-org:service:WANPPPConnection:1"
                    };
                    const char *hit = NULL, *matched_st = NULL;
                    for (int s = 0; s < 3; s++) {
                        hit = strstr(xml, svcs[s]);
                        if (hit) { matched_st = svcs[s]; break; }
                    }
                    char ctrl[192] = "";
                    if (hit && upnp_extract_tag(hit, "controlURL", ctrl, sizeof(ctrl))) {
                        char chost[64], cpath[192];
                        uint16_t cport = port;
                        snprintf(chost, sizeof(chost), "%s", host);
                        if (strncasecmp(ctrl, "http://", 7) == 0) {
                            (void)parse_http_url(ctrl, chost, sizeof(chost), &cport, cpath, sizeof(cpath));
                        } else if (ctrl[0] == '/') {
                            snprintf(cpath, sizeof(cpath), "%s", ctrl);
                        } else {
                            snprintf(cpath, sizeof(cpath), "/%.190s", ctrl);
                        }
                        /* Discover our own LAN IP toward the router */
                        char lan_ip[32] = "";
                        int ipfd = socket(AF_INET, SOCK_DGRAM, 0);
                        if (ipfd >= 0) {
                            struct sockaddr_in dst, src;
                            socklen_t slen = sizeof(src);
                            memset(&dst, 0, sizeof(dst));
                            dst.sin_family = AF_INET;
                            dst.sin_port = htons(cport);
                            inet_pton(AF_INET, chost, &dst.sin_addr);
                            if (connect(ipfd, (struct sockaddr *)&dst, sizeof(dst)) == 0 &&
                                getsockname(ipfd, (struct sockaddr *)&src, &slen) == 0) {
                                inet_ntop(AF_INET, &src.sin_addr, lan_ip, sizeof(lan_ip));
                            }
                            close(ipfd);
                        }
                        if (lan_ip[0]) {
                            bool ok = upnp_post_add_mapping(chost, cport, cpath, matched_st, lan_ip, g_cfg.listen_port, 3600);
                            if (!ok) ok = upnp_post_add_mapping(chost, cport, cpath, matched_st, lan_ip, g_cfg.listen_port, 0);
                            snprintf(result, sizeof(result), "%s %s", ok ? "mapped" : "failed", chost);
                        } else {
                            snprintf(result, sizeof(result), "failed %s", chost);
                        }
                    }
                }
            }
        }
        if (write(pfd[1], result, strlen(result)) < 0) { /* ignore */ }
        close(pfd[1]);
        _exit(0);
    } else if (pid > 0) {
        close(pfd[1]);
        set_nonblock(pfd[0]);
        g_upnp_pid = pid;
        g_upnp_fd = pfd[0];
        snprintf(g_upnp_status, sizeof(g_upnp_status), "mapping");
    } else {
        close(pfd[0]);
        close(pfd[1]);
    }
}

static void check_upnp_child(void) {
    if (g_upnp_pid <= 0) return;
    int st = 0;
    pid_t r = waitpid(g_upnp_pid, &st, WNOHANG);
    if (r == g_upnp_pid) {
        char buf[96] = "unavailable";
        if (g_upnp_fd >= 0) {
            ssize_t n = read(g_upnp_fd, buf, sizeof(buf) - 1);
            if (n > 0) buf[n] = '\0';
            close(g_upnp_fd);
            g_upnp_fd = -1;
        }
        g_upnp_pid = -1;
        g_upnp_last_at = time(NULL);
        if (strncmp(buf, "mapped ", 7) == 0) {
            snprintf(g_upnp_status, sizeof(g_upnp_status), "mapped");
            snprintf(g_upnp_gw, sizeof(g_upnp_gw), "%.63s", buf + 7);
            slsk_log("UPnP mapped TCP %u on router %s", g_cfg.listen_port, g_upnp_gw);
        } else if (strncmp(buf, "failed ", 7) == 0) {
            snprintf(g_upnp_status, sizeof(g_upnp_status), "failed");
            snprintf(g_upnp_gw, sizeof(g_upnp_gw), "%.63s", buf + 7);
            slsk_log("UPnP mapping failed for TCP %u on router %s", g_cfg.listen_port, g_upnp_gw);
        } else {
            snprintf(g_upnp_status, sizeof(g_upnp_status), "unavailable");
            g_upnp_gw[0] = '\0';
            slsk_log("UPnP IGD not found on LAN");
        }
        if (g_logged_in && g_listen_fd >= 0 && strcmp(g_cfg.server, "127.0.0.1") != 0) {
            trigger_port_check();
        }
    }
}

/* ---- Non-Blocking External Port-Forwarding Self-Check ---- */

void trigger_port_check(void) {
    if (g_listen_fd < 0 || g_cfg.listen_port == 0) {
        snprintf(g_port_status, sizeof(g_port_status), "closed");
        g_port_checked_at = time(NULL);
        return;
    }
    if (g_pchk_pid > 0) return;
    int pfd[2];
    if (pipe(pfd) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        if (g_lock_fd >= 0) close(g_lock_fd);
        if (g_ctrl_fd >= 0) close(g_ctrl_fd);
        if (g_listen_fd >= 0) close(g_listen_fd);
        if (g_srv_fd >= 0) close(g_srv_fd);
        for (int i = 0; i < MAX_PEERS; i++) {
            if (g_peers[i].used && g_peers[i].fd >= 0) close(g_peers[i].fd);
            if (g_peers[i].used && g_peers[i].stream_fd >= 0) close(g_peers[i].stream_fd);
        }
        const char *res_str = "error";
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo("tools.slsknet.org", "80", &hints, &res) == 0 && res) {
            int sfd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
            if (sfd >= 0) {
                struct timeval tv = { 6, 0 };
                setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                if (connect(sfd, res->ai_addr, res->ai_addrlen) == 0) {
                    char req[256];
                    int rlen = snprintf(req, sizeof(req),
                        "GET /porttest.php?port=%u HTTP/1.0\r\n"
                        "Host: tools.slsknet.org\r\n"
                        "User-Agent: korra-slskd/1.0\r\n"
                        "Connection: close\r\n\r\n", g_cfg.listen_port);
                    if (rlen > 0 && write(sfd, req, (size_t)rlen) == rlen) {
                        char resp[8192];
                        size_t tot = 0;
                        while (tot + 1 < sizeof(resp)) {
                            ssize_t n = read(sfd, resp + tot, sizeof(resp) - 1 - tot);
                            if (n <= 0) break;
                            tot += (size_t)n;
                        }
                        resp[tot] = '\0';
                        if (ci_contains(resp, "/tcp open")) res_str = "open";
                        else if (ci_contains(resp, "/tcp closed")) res_str = "closed";
                    }
                }
                close(sfd);
            }
            freeaddrinfo(res);
        }
        if (write(pfd[1], res_str, strlen(res_str)) < 0) { /* ignore */ }
        close(pfd[1]);
        _exit(0);
    } else if (pid > 0) {
        close(pfd[1]);
        set_nonblock(pfd[0]);
        g_pchk_pid = pid;
        g_pchk_fd = pfd[0];
        snprintf(g_port_status, sizeof(g_port_status), "checking");
    } else {
        close(pfd[0]);
        close(pfd[1]);
    }
}

static void check_port_child(void) {
    if (g_pchk_pid <= 0) return;
    int st = 0;
    pid_t r = waitpid(g_pchk_pid, &st, WNOHANG);
    if (r == g_pchk_pid) {
        char buf[32] = "error";
        if (g_pchk_fd >= 0) {
            ssize_t n = read(g_pchk_fd, buf, sizeof(buf) - 1);
            if (n > 0) buf[n] = '\0';
            close(g_pchk_fd);
            g_pchk_fd = -1;
        }
        g_pchk_pid = -1;
        g_port_checked_at = time(NULL);
        if (strcmp(buf, "open") == 0) {
            snprintf(g_port_status, sizeof(g_port_status), "open");
            slsk_log("Port check %u/tcp: OPEN (port forwarding works)", g_cfg.listen_port);
        } else if (strcmp(buf, "closed") == 0) {
            if (g_inbound_peers > 0) {
                snprintf(g_port_status, sizeof(g_port_status), "open");
            } else {
                snprintf(g_port_status, sizeof(g_port_status), "closed");
                slsk_log("Port check %u/tcp: CLOSED (forward TCP %u on router for inbound peers)", g_cfg.listen_port, g_cfg.listen_port);
            }
        } else {
            snprintf(g_port_status, sizeof(g_port_status), "error");
            slsk_log("Port check %u/tcp: test server unreachable", g_cfg.listen_port);
        }
    }
}

/* ---- Background Library Scanner (Forked Worker) ---- */

static void trigger_rescan(void) {
    if (g_scanning) return;
    mkdir_p(g_cfg.data_dir, 0700);
    pid_t pid = fork();
    if (pid == 0) {
        /* Close inherited network & IPC sockets before indexing */
        if (g_lock_fd >= 0) close(g_lock_fd);
        if (g_ctrl_fd >= 0) close(g_ctrl_fd);
        if (g_listen_fd >= 0) close(g_listen_fd);
        if (g_srv_fd >= 0) close(g_srv_fd);
        for (int i = 0; i < MAX_PEERS; i++) {
            if (g_peers[i].used && g_peers[i].fd >= 0) close(g_peers[i].fd);
            if (g_peers[i].used && g_peers[i].stream_fd >= 0) close(g_peers[i].stream_fd);
        }
        /* Child builds on-disk index & shares.zlib, then exits so kernel reclaims 100% RAM */
        uint32_t nd = 0, nf = 0;
        uint64_t nb = 0;
        bool ok = slsk_index_build(g_cfg.share_dir, g_cfg.data_dir, &nd, &nf, &nb);
        _exit(ok ? 0 : 1);
    } else if (pid > 0) {
        g_scan_pid = pid;
        g_scanning = true;
        slsk_log("Library rescan started: %s", g_cfg.share_dir);
    }
}

static void check_scan_child(void) {
    if (!g_scanning || g_scan_pid <= 0) return;
    int st = 0;
    pid_t r = waitpid(g_scan_pid, &st, WNOHANG);
    if (r == g_scan_pid) {
        g_scanning = false;
        g_scan_pid = -1;
        g_last_scan = time(NULL);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            if (slsk_index_open(&g_idx, g_cfg.share_dir, g_cfg.data_dir)) {
                slsk_log("Index ready: %u dirs, %u files, %llu bytes (shares.zlib=%llu B)",
                         g_idx.dir_count, g_idx.file_count,
                         (unsigned long long)g_idx.total_bytes, (unsigned long long)g_idx.zlib_size);
                srv_send_shared_counts();
                if (g_logged_in && g_idx.file_count > 0 && !g_have_dparent)
                    srv_send_have_no_parent(true);
            }
        } else {
            slsk_log("Library scan failed (status=%d)", st);
        }
    }
}

/* ---- JSON Escaping & Unix Control Socket IPC ---- */

static void json_append_esc(slsk_wbuf_t *wb, const char *s) {
    slsk_wbuf_put_u8(wb, '"');
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { slsk_wbuf_put_u8(wb, '\\'); slsk_wbuf_put_u8(wb, c); }
        else if (c == '\n') slsk_wbuf_put_bytes(wb, "\\n", 2);
        else if (c == '\r') slsk_wbuf_put_bytes(wb, "\\r", 2);
        else if (c == '\t') slsk_wbuf_put_bytes(wb, "\\t", 2);
        else if (c >= 0x20) slsk_wbuf_put_u8(wb, c);
    }
    slsk_wbuf_put_u8(wb, '"');
}

static void json_append_fmt(slsk_wbuf_t *wb, const char *s) {
    slsk_wbuf_put_bytes(wb, s, strlen(s));
}

static const char *xfer_state_str(xfer_state_t s) {
    switch (s) {
        case XFER_QUEUED:     return "queued";
        case XFER_CONNECTING: return "connecting";
        case XFER_ACTIVE:     return "active";
        case XFER_COMPLETED:  return "completed";
        case XFER_FAILED:     return "failed";
        case XFER_DENIED:     return "denied";
        case XFER_CANCELLED:  return "cancelled";
    }
    return "unknown";
}

static void handle_ctrl_cmd(int cfd, char *cmd) {
    trim_crlf(cmd);
    slsk_wbuf_t out;
    slsk_wbuf_init(&out, 2048);

    if (strcmp(cmd, "status") == 0) {
        char buf[512];
        int connecting, used = peer_counts(&connecting);
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"peers\":%d,\"peer_limit\":%d,\"connecting_peers\":%d,\"connect_timeouts\":%u",
                 used, MAX_PEERS, connecting, g_connect_timeouts);
        json_append_fmt(&out, buf);
        snprintf(buf, sizeof(buf), ",\"enabled\":%s,\"connected\":%s,\"logged_in\":%s,\"scanning\":%s",
                 g_cfg.enabled ? "true" : "false",
                 (g_srv_fd >= 0 && !g_srv_connecting) ? "true" : "false",
                 g_logged_in ? "true" : "false",
                 g_scanning ? "true" : "false");
        json_append_fmt(&out, buf);
        json_append_fmt(&out, ",\"username\":"); json_append_esc(&out, g_cfg.username);
        snprintf(buf, sizeof(buf), ",\"has_password\":%s", g_cfg.password[0] ? "true" : "false");
        json_append_fmt(&out, buf);
        json_append_fmt(&out, ",\"server\":"); json_append_esc(&out, g_cfg.server);
        snprintf(buf, sizeof(buf), ",\"port\":%u,\"listen_port\":%u,\"listen_open\":%s,\"port_status\":\"%s\",\"inbound_peers\":%llu,\"upnp\":%s,\"upnp_status\":\"%s\",\"upnp_gw\":",
                 g_cfg.port, g_cfg.listen_port, (g_listen_fd >= 0) ? "true" : "false",
                 g_port_status, (unsigned long long)g_inbound_peers,
                 g_cfg.upnp ? "true" : "false", g_upnp_status);
        json_append_fmt(&out, buf);
        json_append_esc(&out, g_upnp_gw);
        json_append_fmt(&out, ",\"own_ip\":"); json_append_esc(&out, g_own_ip);
        json_append_fmt(&out, ",\"share_dir\":"); json_append_esc(&out, g_cfg.share_dir);
        json_append_fmt(&out, ",\"download_dir\":"); json_append_esc(&out, g_cfg.download_dir);
        json_append_fmt(&out, ",\"incomplete_dir\":"); json_append_esc(&out, g_cfg.incomplete_dir);
        int wcnt = 0, act_xfers = 0, q_xfers = 0;
        for (int i = 0; i < MAX_WISHLIST; i++) if (g_wishlist[i].used) wcnt++;
        for (int i = 0; i < MAX_TRANSFERS; i++) {
            if (!g_xfers[i].used) continue;
            if (g_xfers[i].state == XFER_ACTIVE || g_xfers[i].state == XFER_CONNECTING)
                act_xfers++;
            else if (g_xfers[i].state == XFER_QUEUED)
                q_xfers++;
        }
        time_t now_s = time(NULL);
        long reconn_in = (g_cfg.enabled && g_srv_fd < 0 && g_next_reconnect > now_s)
                         ? (long)(g_next_reconnect - now_s) : 0;
        snprintf(buf, sizeof(buf),
                 ",\"active_transfers\":%d,\"queued_transfers\":%d,"
                 "\"upload_slots\":%d,\"pause_on_battery\":%s,\"battery_paused\":%s,"
                 "\"shared_dirs\":%u,\"shared_files\":%u,\"shared_bytes\":%llu,\"shares_zlib_bytes\":%llu,"
                 "\"wishlist_count\":%d,\"wishlist_interval\":%u,\"pm_count\":%zu,"
                 "\"rapid_disconnects\":%d,\"reconnect_in\":%ld,"
                 "\"rss_kb\":%ld,\"last_error\":",
                 act_xfers, q_xfers,
                 g_cfg.upload_slots,
                 g_cfg.pause_on_battery ? "true" : "false",
                 uploads_paused_battery() ? "true" : "false",
                 g_idx.dir_count, g_idx.file_count,
                 (unsigned long long)g_idx.total_bytes, (unsigned long long)g_idx.zlib_size,
                 wcnt, g_wish_interval, g_pm_cnt,
                 g_rapid_disconnects, reconn_in,
                 read_rss_kb());
        json_append_fmt(&out, buf);
        json_append_esc(&out, g_last_error);
        json_append_fmt(&out, "}\n");
    } else if (strcmp(cmd, "rescan") == 0) {
        trigger_rescan();
        json_append_fmt(&out, "{\"ok\":true,\"scanning\":true}\n");
    } else if (strcmp(cmd, "port_check") == 0) {
        if (g_cfg.upnp && strcmp(g_cfg.server, "127.0.0.1") != 0 && strcmp(g_upnp_status, "mapped") != 0) {
            trigger_upnp_map();
        } else {
            trigger_port_check();
        }
        char buf[128];
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"listen_open\":%s,\"port_status\":\"%s\",\"upnp_status\":\"%s\"}\n",
                 (g_listen_fd >= 0) ? "true" : "false", g_port_status, g_upnp_status);
        json_append_fmt(&out, buf);
    } else if (strncmp(cmd, "search ", 7) == 0) {
        const char *q = cmd + 7;
        while (*q == ' ') q++;
        if (!*q) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"empty_query\"}\n");
        } else if (!g_logged_in) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"not_logged_in\"}\n");
        } else {
            uint32_t tok = alloc_token();
            /* Pick free or oldest search slot */
            int best = 0;
            for (int i = 0; i < MAX_SEARCHES; i++) {
                if (!g_searches[i].used) { best = i; break; }
                if (g_searches[i].created_at < g_searches[best].created_at) best = i;
            }
            free(g_searches[best].results);
            memset(&g_searches[best], 0, sizeof(search_slot_t));
            g_searches[best].used = true;
            g_searches[best].token = tok;
            snprintf(g_searches[best].query, sizeof(g_searches[best].query), "%.255s", q);
            g_searches[best].created_at = time(NULL);
            srv_send_file_search(tok, q);
            slsk_log("Search started: \"%s\" (token=%u)", q, tok);
            char buf[128];
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"token\":%u}\n", tok);
            json_append_fmt(&out, buf);
        }
    } else if (strncmp(cmd, "results ", 8) == 0) {
        uint32_t tok = (uint32_t)strtoul(cmd + 8, NULL, 10);
        search_slot_t *slot = NULL;
        for (int i = 0; i < MAX_SEARCHES; i++) {
            if (g_searches[i].used && g_searches[i].token == tok) { slot = &g_searches[i]; break; }
        }
        if (!slot) {
            json_append_fmt(&out, "{\"ok\":true,\"token\":0,\"results\":[]}\n");
        } else {
            char buf[256];
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"token\":%u,\"query\":", slot->token);
            json_append_fmt(&out, buf);
            json_append_esc(&out, slot->query);
            json_append_fmt(&out, ",\"results\":[");
            for (size_t i = 0; i < slot->res_cnt; i++) {
                const search_res_t *sr = &slot->results[i];
                if (i > 0) slsk_wbuf_put_u8(&out, ',');
                json_append_fmt(&out, "{\"user\":"); json_append_esc(&out, sr->user);
                json_append_fmt(&out, ",\"path\":"); json_append_esc(&out, sr->vpath);
                snprintf(buf, sizeof(buf),
                         ",\"size\":%llu,\"bitrate\":%u,\"duration\":%u,\"sample_rate\":%u,"
                         "\"bit_depth\":%u,\"speed\":%u,\"queue\":%u,\"slot_free\":%s}",
                         (unsigned long long)sr->size, sr->bitrate, sr->duration,
                         sr->sample_rate, sr->bit_depth, sr->speed, sr->queue_len,
                         sr->slot_free ? "true" : "false");
                json_append_fmt(&out, buf);
            }
            json_append_fmt(&out, "]}\n");
        }
    } else if (strncmp(cmd, "download ", 9) == 0) {
        /* Format: download <user>\t<size>\t<vpath> */
        char *p1 = cmd + 9;
        char *t1 = strchr(p1, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2 || !g_logged_in) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"bad_args_or_offline\"}\n");
        } else {
            *t1 = '\0';
            *t2 = '\0';
            const char *user = p1;
            uint64_t fsz = strtoull(t1 + 1, NULL, 10);
            const char *vpath = t2 + 1;
            char chk_local[768], chk_part[780];
            build_download_paths(vpath, chk_local, sizeof(chk_local), chk_part, sizeof(chk_part), false);
            if (download_already_exists(chk_local, fsz)) {
                slsk_log("Download skipped (already exists): %s", chk_local);
                json_append_fmt(&out, "{\"ok\":true,\"skipped\":true,\"reason\":\"already_exists\"}\n");
            } else if (xfer_find_match(user, vpath, 0)) {
                json_append_fmt(&out, "{\"ok\":true,\"skipped\":true,\"reason\":\"already_queued\"}\n");
            } else {
                transfer_t *x = NULL;
                for (int i = 0; i < MAX_TRANSFERS; i++) {
                    if (!g_xfers[i].used) { x = &g_xfers[i]; break; }
                }
                if (!x) {
                    json_append_fmt(&out, "{\"ok\":false,\"error\":\"queue_full\"}\n");
                } else {
                    memset(x, 0, sizeof(*x));
                    x->used = true;
                    x->id = g_next_xfer_id++;
                    x->direction = 0;
                    snprintf(x->username, sizeof(x->username), "%.63s", user);
                    snprintf(x->vpath, sizeof(x->vpath), "%.511s", vpath);
                    x->size = fsz;
                    x->state = XFER_QUEUED;
                    x->started_at = time(NULL);
                    x->updated_at = x->started_at;
                    build_download_paths(vpath, x->local_path, sizeof(x->local_path), x->part_path, sizeof(x->part_path), true);

                    peer_conn_t *p = peer_find_p(user);
                    if (!access("/run/korra-pause-low", F_OK)) x->next_retry_at = time(NULL);
                    else if (p) {
                        peer_send_queue_upload(p, vpath);
                        x->queue_sent = true;
                    } else {
                        pending_request(user, 'P', x->id, NULL, 0);
                    }
                    char buf[96];
                    snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d}\n", x->id);
                    json_append_fmt(&out, buf);
                    dl_queue_save();
                }
            }
        }
    } else if (strcmp(cmd, "transfers") == 0) {
        json_append_fmt(&out, "{\"ok\":true,\"downloads\":[");
        bool first = true;
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) { json_append_fmt(&out, "],\"uploads\":["); first = true; }
            for (int i = 0; i < MAX_TRANSFERS; i++) {
                const transfer_t *x = &g_xfers[i];
                if (!x->used || x->direction != pass) continue;
                if (!first) slsk_wbuf_put_u8(&out, ',');
                first = false;
                char buf[256];
                snprintf(buf, sizeof(buf), "{\"id\":%d,\"user\":", x->id);
                json_append_fmt(&out, buf);
                json_append_esc(&out, x->username);
                json_append_fmt(&out, ",\"path\":");
                json_append_esc(&out, x->vpath);
                time_t now_t = time(NULL);
                long retry_in = (x->next_retry_at > now_t) ? (long)(x->next_retry_at - now_t) : 0;
                snprintf(buf, sizeof(buf),
                         ",\"size\":%llu,\"done\":%llu,\"speed\":%u,\"place\":%u,\"queue_sent\":%s,\"retries\":%d,\"max_retries\":%d,\"retry_in\":%ld,\"state\":\"%s\",\"error\":",
                         (unsigned long long)x->size, (unsigned long long)x->done,
                         x->speed_bps, x->place, x->queue_sent ? "true" : "false",
                         x->retries, SLSK_MAX_RETRIES, retry_in, xfer_state_str(x->state));
                json_append_fmt(&out, buf);
                json_append_esc(&out, x->error);
                slsk_wbuf_put_u8(&out, '}');
            }
        }
        json_append_fmt(&out, "]}\n");
    } else if (strncmp(cmd, "cancel ", 7) == 0) {
        int id = atoi(cmd + 7);
        transfer_t *x = xfer_find_by_id(id);
        if (x) {
            if (x->state == XFER_COMPLETED || x->state == XFER_FAILED ||
                x->state == XFER_DENIED || x->state == XFER_CANCELLED) {
                x->used = false;
            } else {
                x->state = XFER_CANCELLED;
                x->next_retry_at = 0;
                for (int i = 0; i < MAX_PEERS; i++) {
                    if (g_peers[i].used && g_peers[i].transfer_id == id &&
                        (g_peers[i].role == ROLE_F_DL || g_peers[i].role == ROLE_F_UL)) {
                        peer_close(&g_peers[i]);
                    }
                }
                if (x->direction == 0) dl_queue_save();
            }
            json_append_fmt(&out, "{\"ok\":true}\n");
        } else {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"not_found\"}\n");
        }
    } else if (strcmp(cmd, "clear") == 0 || strncmp(cmd, "clear ", 6) == 0) {
        const char *scope = (cmd[5] == ' ') ? (cmd + 6) : "";
        int dir_filter = -1; /* -1 = both, 0 = dl, 1 = ul */
        bool failed_only = false;
        if (strcmp(scope, "dl") == 0) { dir_filter = 0; }
        else if (strcmp(scope, "ul") == 0) { dir_filter = 1; }
        else if (strcmp(scope, "dl_failed") == 0) { dir_filter = 0; failed_only = true; }
        else if (strcmp(scope, "ul_failed") == 0) { dir_filter = 1; failed_only = true; }
        for (int i = 0; i < MAX_TRANSFERS; i++) {
            if (!g_xfers[i].used) continue;
            if (dir_filter >= 0 && g_xfers[i].direction != dir_filter) continue;
            bool match = failed_only
                ? (g_xfers[i].state == XFER_FAILED || g_xfers[i].state == XFER_DENIED || g_xfers[i].state == XFER_CANCELLED)
                : (g_xfers[i].state == XFER_COMPLETED);
            if (match) g_xfers[i].used = false;
        }
        json_append_fmt(&out, "{\"ok\":true}\n");
    } else if (strcmp(cmd, "wish_list") == 0) {
        time_t now = time(NULL);
        long next_in = (g_next_wish_at > now) ? (long)(g_next_wish_at - now) : 0;
        char buf[160];
        snprintf(buf, sizeof(buf), "{\"ok\":true,\"interval\":%u,\"next_in\":%ld,\"items\":[", g_wish_interval, next_in);
        json_append_fmt(&out, buf);
        bool first = true;
        for (int i = 0; i < MAX_WISHLIST; i++) {
            if (!g_wishlist[i].used) continue;
            if (!first) slsk_wbuf_put_u8(&out, ',');
            first = false;
            snprintf(buf, sizeof(buf), "{\"id\":%d,\"query\":", g_wishlist[i].id);
            json_append_fmt(&out, buf);
            json_append_esc(&out, g_wishlist[i].query);
            snprintf(buf, sizeof(buf), ",\"token\":%u,\"hits\":%zu,\"last_searched\":%lld}",
                     g_wishlist[i].token, g_wishlist[i].res_cnt, (long long)g_wishlist[i].last_searched);
            json_append_fmt(&out, buf);
        }
        json_append_fmt(&out, "]}\n");
    } else if (strncmp(cmd, "wish_add ", 9) == 0) {
        const char *q = cmd + 9;
        while (*q == ' ') q++;
        if (!*q) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"empty_query\"}\n");
        } else {
            int slot = -1;
            for (int i = 0; i < MAX_WISHLIST; i++) {
                if (g_wishlist[i].used && strcmp(g_wishlist[i].query, q) == 0) { slot = i; break; }
            }
            if (slot < 0) {
                for (int i = 0; i < MAX_WISHLIST; i++) {
                    if (!g_wishlist[i].used) {
                        memset(&g_wishlist[i], 0, sizeof(wishlist_item_t));
                        g_wishlist[i].used = true;
                        g_wishlist[i].id = g_next_wish_id++;
                        snprintf(g_wishlist[i].query, sizeof(g_wishlist[i].query), "%.255s", q);
                        slot = i;
                        wishlist_save();
                        break;
                    }
                }
            }
            if (slot < 0) {
                json_append_fmt(&out, "{\"ok\":false,\"error\":\"wishlist_full\"}\n");
            } else {
                char buf[96];
                snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d}\n", g_wishlist[slot].id);
                json_append_fmt(&out, buf);
            }
        }
    } else if (strncmp(cmd, "wish_del ", 9) == 0) {
        int id = atoi(cmd + 9);
        bool found = false;
        for (int i = 0; i < MAX_WISHLIST; i++) {
            if (g_wishlist[i].used && g_wishlist[i].id == id) {
                free(g_wishlist[i].results);
                memset(&g_wishlist[i], 0, sizeof(wishlist_item_t));
                wishlist_save();
                found = true;
                break;
            }
        }
        json_append_fmt(&out, found ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_found\"}\n");
    } else if (strncmp(cmd, "wish_results ", 13) == 0) {
        int id = atoi(cmd + 13);
        wishlist_item_t *w = NULL;
        for (int i = 0; i < MAX_WISHLIST; i++) {
            if (g_wishlist[i].used && g_wishlist[i].id == id) { w = &g_wishlist[i]; break; }
        }
        if (!w) {
            json_append_fmt(&out, "{\"ok\":true,\"id\":0,\"results\":[]}\n");
        } else {
            char buf[256];
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d,\"query\":", w->id);
            json_append_fmt(&out, buf);
            json_append_esc(&out, w->query);
            json_append_fmt(&out, ",\"results\":[");
            for (size_t i = 0; i < w->res_cnt; i++) {
                const search_res_t *sr = &w->results[i];
                if (i > 0) slsk_wbuf_put_u8(&out, ',');
                json_append_fmt(&out, "{\"user\":"); json_append_esc(&out, sr->user);
                json_append_fmt(&out, ",\"path\":"); json_append_esc(&out, sr->vpath);
                snprintf(buf, sizeof(buf),
                         ",\"size\":%llu,\"bitrate\":%u,\"duration\":%u,\"sample_rate\":%u,"
                         "\"bit_depth\":%u,\"speed\":%u,\"queue\":%u,\"slot_free\":%s}",
                         (unsigned long long)sr->size, sr->bitrate, sr->duration,
                         sr->sample_rate, sr->bit_depth, sr->speed, sr->queue_len,
                         sr->slot_free ? "true" : "false");
                json_append_fmt(&out, buf);
            }
            json_append_fmt(&out, "]}\n");
        }
    } else if (strcmp(cmd, "chat_list") == 0) {
        char buf[160];
        json_append_fmt(&out, "{\"ok\":true,\"pm\":[");
        for (size_t i = 0; i < g_pm_cnt; i++) {
            const pm_msg_t *m = &g_pms[(g_pm_head + i) % MAX_PM_MSGS];
            if (i > 0) slsk_wbuf_put_u8(&out, ',');
            snprintf(buf, sizeof(buf), "{\"id\":%u,\"ts\":%lld,\"from_me\":%s,\"peer\":",
                     m->id, (long long)m->ts, m->from_me ? "true" : "false");
            json_append_fmt(&out, buf);
            json_append_esc(&out, m->peer);
            json_append_fmt(&out, ",\"text\":");
            json_append_esc(&out, m->text);
            slsk_wbuf_put_u8(&out, '}');
        }
        json_append_fmt(&out, "]}\n");
    } else if (strncmp(cmd, "pm_send ", 8) == 0) {
        char *p1 = cmd + 8;
        char *tab = strchr(p1, '\t');
        if (!tab || !g_logged_in) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"bad_args_or_offline\"}\n");
        } else {
            *tab = '\0';
            const char *user = p1, *msg = tab + 1;
            if (!user[0] || !msg[0]) {
                json_append_fmt(&out, "{\"ok\":false,\"error\":\"empty_user_or_msg\"}\n");
            } else {
                srv_send_message_user(user, msg);
                pm_push(g_next_pm_local_id++, time(NULL), user, true, msg);
                json_append_fmt(&out, "{\"ok\":true}\n");
            }
        }
    } else if (strncmp(cmd, "browse ", 7) == 0) {
        const char *user = cmd + 7;
        while (*user == ' ') user++;
        if (!*user || !g_logged_in) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"bad_user_or_offline\"}\n");
        } else {
            browse_clear();
            snprintf(g_browse.user, sizeof(g_browse.user), "%.63s", user);
            g_browse.loading = true;
            g_browse.ready = false;

            slsk_wbuf_t req;
            slsk_wbuf_init(&req, 16);
            size_t s = slsk_msg_begin_u32(&req, SLSK_PEER_SHARES_REQ);
            slsk_msg_end(&req, s);
            peer_conn_t *p = peer_find_p(user);
            if (p) peer_queue(p, req.data, req.len);
            else   pending_request(user, 'P', -1, req.data, req.len);
            slsk_wbuf_free(&req);
            json_append_fmt(&out, "{\"ok\":true,\"loading\":true}\n");
            slsk_log("Browse shares requested: %s", user);
        }
    } else if (strcmp(cmd, "browse_get") == 0 || strncmp(cmd, "browse_get ", 11) == 0) {
        const char *flt = (strncmp(cmd, "browse_get ", 11) == 0) ? cmd + 11 : "";
        while (*flt == ' ') flt++;
        char buf[256];
        json_append_fmt(&out, "{\"ok\":true,\"user\":");
        json_append_esc(&out, g_browse.user);
        snprintf(buf, sizeof(buf), ",\"loading\":%s,\"ready\":%s,\"total_dirs\":%u,\"total_files\":%u,\"files\":[",
                 g_browse.loading ? "true" : "false", g_browse.ready ? "true" : "false",
                 g_browse.total_dirs, g_browse.total_files);
        json_append_fmt(&out, buf);
        size_t emitted = 0;
        for (size_t i = 0; i < g_browse.file_cnt && emitted < 250; i++) {
            const browse_file_t *bf = &g_browse.files[i];
            if (bf->dir_idx >= g_browse.dir_cnt || !g_browse.dirs[bf->dir_idx]) continue;
            const char *dpath = g_browse.dirs[bf->dir_idx];
            if (flt[0] && !ci_contains(dpath, flt) && !ci_contains(bf->name, flt)) continue;
            char vpath[512];
            snprintf(vpath, sizeof(vpath), "%.300s\\%.199s", dpath, bf->name);
            if (emitted > 0) slsk_wbuf_put_u8(&out, ',');
            emitted++;
            json_append_fmt(&out, "{\"dir\":"); json_append_esc(&out, dpath);
            json_append_fmt(&out, ",\"name\":"); json_append_esc(&out, bf->name);
            json_append_fmt(&out, ",\"path\":"); json_append_esc(&out, vpath);
            snprintf(buf, sizeof(buf), ",\"size\":%llu,\"bitrate\":%u,\"duration\":%u}",
                     (unsigned long long)bf->size, bf->bitrate, bf->duration);
            json_append_fmt(&out, buf);
        }
        json_append_fmt(&out, "]}\n");
    } else if (strncmp(cmd, "download_dir ", 13) == 0) {
        char *p1 = cmd + 13;
        char *tab = strchr(p1, '\t');
        if (!tab || !g_logged_in) {
            json_append_fmt(&out, "{\"ok\":false,\"error\":\"bad_args_or_offline\"}\n");
        } else {
            *tab = '\0';
            const char *user = p1, *target_dir = tab + 1;
            int queued = 0, skipped = 0;
            if (strcmp(g_browse.user, user) == 0 && g_browse.ready) {
                for (size_t i = 0; i < g_browse.file_cnt; i++) {
                    const browse_file_t *bf = &g_browse.files[i];
                    if (bf->dir_idx >= g_browse.dir_cnt || !g_browse.dirs[bf->dir_idx]) continue;
                    if (strcmp(g_browse.dirs[bf->dir_idx], target_dir) != 0) continue;
                    char vpath[512];
                    snprintf(vpath, sizeof(vpath), "%.300s\\%.199s", g_browse.dirs[bf->dir_idx], bf->name);
                    if (xfer_find_match(user, vpath, 0)) { skipped++; continue; }
                    char chk_local[768], chk_part[780];
                    build_download_paths(vpath, chk_local, sizeof(chk_local), chk_part, sizeof(chk_part), false);
                    if (download_already_exists(chk_local, bf->size)) { skipped++; continue; }
                    transfer_t *x = NULL;
                    for (int k = 0; k < MAX_TRANSFERS; k++) {
                        if (!g_xfers[k].used) { x = &g_xfers[k]; break; }
                    }
                    if (!x) break;
                    memset(x, 0, sizeof(*x));
                    x->used = true;
                    x->id = g_next_xfer_id++;
                    x->direction = 0;
                    snprintf(x->username, sizeof(x->username), "%.63s", user);
                    snprintf(x->vpath, sizeof(x->vpath), "%.511s", vpath);
                    x->size = bf->size;
                    x->state = XFER_QUEUED;
                    x->started_at = time(NULL);
                    x->updated_at = x->started_at;
                    build_download_paths(vpath, x->local_path, sizeof(x->local_path), x->part_path, sizeof(x->part_path), true);
                    peer_conn_t *p = peer_find_p(user);
                    if (!access("/run/korra-pause-low", F_OK)) x->next_retry_at = time(NULL);
                    else if (p) { peer_send_queue_upload(p, vpath); x->queue_sent = true; }
                    else if (queued == 0) { pending_request(user, 'P', x->id, NULL, 0); }
                    queued++;
                }
            }
            char buf[128];
            snprintf(buf, sizeof(buf), "{\"ok\":true,\"queued\":%d,\"skipped\":%d}\n", queued, skipped);
            json_append_fmt(&out, buf);
            if (queued > 0) dl_queue_save();
            if (queued > 0 || skipped > 0) slsk_log("Queued folder from %s (%d queued, %d skipped): %s", user, queued, skipped, target_dir);
        }
    } else if (strcmp(cmd, "logs") == 0) {
        char buf[64];
        json_append_fmt(&out, "{\"ok\":true,\"lines\":[");
        for (size_t i = 0; i < g_log_cnt; i++) {
            const log_line_t *l = &g_logs[(g_log_head + i) % MAX_LOG_LINES];
            if (i > 0) slsk_wbuf_put_u8(&out, ',');
            snprintf(buf, sizeof(buf), "{\"ts\":%lld,\"msg\":", (long long)l->ts);
            json_append_fmt(&out, buf);
            json_append_esc(&out, l->msg);
            slsk_wbuf_put_u8(&out, '}');
        }
        json_append_fmt(&out, "]}\n");
    } else if (strcmp(cmd, "logs_clear") == 0) {
        g_log_head = 0;
        g_log_cnt = 0;
        json_append_fmt(&out, "{\"ok\":true}\n");
    } else {
        json_append_fmt(&out, "{\"ok\":false,\"error\":\"unknown_command\"}\n");
    }

    size_t sent = 0;
    while (sent < out.len) {
        ssize_t n = write(cfd, out.data + sent, out.len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }
            break;
        }
        if (n == 0) break;
        sent += (size_t)n;
    }
    slsk_wbuf_free(&out);
}

static int acquire_instance_lock(const char *sock_path) {
    char lock_path[128];
    snprintf(lock_path, sizeof(lock_path), "%.104s.lock", sock_path);
    int fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) {
        perror("open(instance lock)");
        return -1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            fprintf(stderr, "[korra-slskd] ERROR: another korra-slskd instance is already running (lock: %s)\n", lock_path);
        } else {
            perror("flock(instance lock)");
        }
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0) {
        char pbuf[32];
        int plen = snprintf(pbuf, sizeof(pbuf), "%ld\n", (long)getpid());
        if (plen > 0) {
            ssize_t wr = write(fd, pbuf, (size_t)plen);
            (void)wr;
        }
    }
    return fd;
}

static int run_self_test(void) {
    static const int exp_rapid[] = { 5, 10, 20, 40, 80, 300, 1860, 3900, 7500, 7500 };
    int cur = 5;
    for (int i = 0; i < 10; i++) {
        int got = compute_reconnect_backoff(i + 1, cur);
        if (got != exp_rapid[i]) {
            fprintf(stderr, "self-test FAIL: rapid=%d cur=%d got=%d want=%d\n", i + 1, cur, got, exp_rapid[i]);
            return 1;
        }
        if (cur < 80) { cur *= 2; if (cur > 80) cur = 80; }
    }
    /* Local/DNS failures (rapid=0) stay capped at 80s and never enter 31-min ban cooldown */
    if (compute_reconnect_backoff(0, 80) != 80 || compute_reconnect_backoff(0, 5) != 5) {
        fprintf(stderr, "self-test FAIL: local backoff cap mismatch\n");
        return 1;
    }
    printf("korra-slskd: self-test PASS\n");
    return 0;
}

static int open_ctrl_socket(const char *path) {
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    mode_t old_mask = umask(0077);
    int rc = (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0 && listen(fd, 8) == 0) ? 0 : -1;
    umask(old_mask);
    if (rc != 0) {
        close(fd);
        return -1;
    }
    chmod(path, 0600);
    set_nonblock(fd);
    return fd;
}

static void pump_wishlist(time_t now) {
    if (!g_logged_in || now < g_next_wish_at) return;
    for (int step = 0; step < MAX_WISHLIST; step++) {
        int idx = (g_wish_cursor + step) % MAX_WISHLIST;
        if (!g_wishlist[idx].used || !g_wishlist[idx].query[0]) continue;
        if (g_wishlist[idx].token == 0) g_wishlist[idx].token = alloc_token();
        srv_send_wishlist_search(g_wishlist[idx].token, g_wishlist[idx].query);
        slsk_log("Wishlist poll: \"%s\" (token=%u)", g_wishlist[idx].query, g_wishlist[idx].token);
        g_wishlist[idx].last_searched = now;
        g_wish_cursor = (idx + 1) % MAX_WISHLIST;
        g_next_wish_at = now + (time_t)(g_wish_interval ? g_wish_interval : 720);
        return;
    }
}

static int run_cli_cmd(const char *sock_path, const char *cmd) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket"); return 1; }
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("connect");
        close(fd);
        return 1;
    }
    size_t clen = strlen(cmd);
    /* The daemon answers one read and closes. A separate newline can hit EPIPE. */
    struct iovec parts[] = {{(void *)cmd, clen}, {(void *)"\n", 1}};
    struct msghdr msg = { .msg_iov = parts, .msg_iovlen = 2 };
    if (sendmsg(fd, &msg, MSG_NOSIGNAL) != (ssize_t)(clen + 1)) {
        close(fd);
        return 1;
    }
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (write(STDOUT_FILENO, buf, (size_t)n) < 0) break;
    }
    close(fd);
    return 0;
}

/* ---- Main Event Loop ---- */

static bool drop_privileges(const char *user, const char *sock_path) {
    if (!user || !user[0]) return true;
    struct passwd *pw = getpwnam(user);
    if (!pw) {
        fprintf(stderr, "[korra-slskd] ERROR: unknown --user '%s'\n", user);
        return false;
    }
    if (sock_path && sock_path[0]) {
        if (chown(sock_path, pw->pw_uid, pw->pw_gid) != 0) { /* best effort */ }
        (void)chmod(sock_path, 0660);
    }
    if (setgroups(0, NULL) != 0 || setgid(pw->pw_gid) != 0 || setuid(pw->pw_uid) != 0) {
        perror("drop_privileges");
        return false;
    }
    if (pw->pw_uid != 0 && setuid(0) == 0) {
        fprintf(stderr, "[korra-slskd] ERROR: privilege drop was not irreversible\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
    (void)mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif
    cfg_defaults();
    const char *cli_cmd = NULL;
    const char *drop_user = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
            snprintf(g_cfg.cfg_path, sizeof(g_cfg.cfg_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc)
            snprintf(g_cfg.sock_path, sizeof(g_cfg.sock_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--hwd-state") == 0 && i + 1 < argc)
            snprintf(g_cfg.hwd_state, sizeof(g_cfg.hwd_state), "%s", argv[++i]);
        else if (strcmp(argv[i], "--user") == 0 && i + 1 < argc)
            drop_user = argv[++i];
        else if (strcmp(argv[i], "--cmd") == 0 && i + 1 < argc)
            cli_cmd = argv[++i];
        else if (strcmp(argv[i], "--self-test") == 0)
            return run_self_test();
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "Usage: %s [--config PATH] [--sock PATH] [--hwd-state PATH] [--user USER] [--cmd CMD] [--self-test]\n", argv[0]);
            return 0;
        } else {
            fprintf(stderr, "[korra-slskd] ERROR: unknown or incomplete argument '%s'\n"
                            "Usage: %s [--config PATH] [--sock PATH] [--hwd-state PATH] [--user USER] [--cmd CMD] [--self-test]\n",
                    argv[i], argv[0]);
            return 2;
        }
    }
    if (cli_cmd) return run_cli_cmd(g_cfg.sock_path, cli_cmd);

    g_lock_fd = acquire_instance_lock(g_cfg.sock_path);
    if (g_lock_fd < 0) return 1;

    g_ctrl_fd = open_ctrl_socket(g_cfg.sock_path);
    if (g_ctrl_fd < 0) {
        perror("open_ctrl_socket");
        close(g_lock_fd);
        g_lock_fd = -1;
        return 1;
    }
    if (!drop_privileges(drop_user, g_cfg.sock_path)) {
        close(g_ctrl_fd);
        close(g_lock_fd);
        g_lock_fd = -1;
        return 1;
    }

    cfg_load();
    wishlist_load();
    dl_queue_load();

    if (pipe(g_sig_pipe) == 0) {
        set_nonblock(g_sig_pipe[0]);
        set_nonblock(g_sig_pipe[1]);
        fcntl(g_sig_pipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(g_sig_pipe[1], F_SETFD, FD_CLOEXEC);
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    g_idx.fd = -1;
    mkdir_p(g_cfg.data_dir, 0700);
    if (!slsk_index_open(&g_idx, g_cfg.share_dir, g_cfg.data_dir)) {
        trigger_rescan();
    } else {
        slsk_log("Loaded index: %u dirs, %u files, %llu bytes",
                 g_idx.dir_count, g_idx.file_count, (unsigned long long)g_idx.total_bytes);
    }

    open_listen_port();
    if (g_cfg.enabled) srv_try_connect();

    while (!g_stop) {
        time_t now = time(NULL);
        check_scan_child();
        check_upnp_child();
        check_port_child();
        check_battery_state(now);

        if (g_cfg.upnp && g_logged_in && g_listen_fd >= 0 && g_upnp_pid <= 0 &&
            strcmp(g_cfg.server, "127.0.0.1") != 0 &&
            g_upnp_last_at > 0 && now - g_upnp_last_at >= 2700) {
            trigger_upnp_map();
        }

        if (g_reload) {
            g_reload = 0;
            bool was_en = g_cfg.enabled;
            bool was_upnp = g_cfg.upnp;
            uint16_t old_lp = g_cfg.listen_port;
            char old_share[512];
            snprintf(old_share, sizeof(old_share), "%s", g_cfg.share_dir);
            cfg_load();
            if (g_cfg.listen_port != old_lp) {
                open_listen_port();
                snprintf(g_port_status, sizeof(g_port_status), "unchecked");
                if (g_logged_in && g_listen_fd >= 0 && strcmp(g_cfg.server, "127.0.0.1") != 0) {
                    if (g_cfg.upnp) trigger_upnp_map();
                    else trigger_port_check();
                }
            } else if (g_cfg.upnp != was_upnp) {
                if (!g_cfg.upnp) {
                    snprintf(g_upnp_status, sizeof(g_upnp_status), "disabled");
                    g_upnp_gw[0] = '\0';
                } else if (g_logged_in && g_listen_fd >= 0 && strcmp(g_cfg.server, "127.0.0.1") != 0) {
                    trigger_upnp_map();
                }
            }
            if (strcmp(old_share, g_cfg.share_dir) != 0) trigger_rescan();
            if (!g_cfg.enabled && g_srv_fd >= 0) srv_disconnect("disabled");
            else if (g_cfg.enabled && (!was_en || g_srv_fd < 0)) {
                g_backoff_sec = 5;
                g_rapid_disconnects = 0;
                g_next_reconnect = 0;
                srv_try_connect();
            }
        }

        if (g_cfg.enabled && g_srv_fd < 0 && now >= g_next_reconnect) {
            srv_try_connect();
        }
        if (g_logged_in && now - g_last_ping >= 60) {
            srv_send_ping();
            g_last_ping = now;
        }
        pump_wishlist(now);
        pump_download_queue(now);
        pump_upload_queue();

        /* Expire stale pending connections & idle peers */
        struct timespec mono = {0};
        clock_gettime(CLOCK_MONOTONIC, &mono);
        for (int i = 0; i < MAX_PENDING; i++) {
            if (g_pending[i].used && now - g_pending[i].created_at > 45)
                pending_clear(&g_pending[i]);
        }
        for (int i = 0; i < MAX_PEERS; i++) {
            peer_conn_t *p = &g_peers[i];
            if (!p->used) continue;
            if (p->connecting && mono.tv_sec - p->connect_start >= 10) {
                ++g_connect_timeouts;
                peer_close(p);
            } else if (!p->connecting && p->role != ROLE_D && now - p->last_active > 120) peer_close(p);
        }

        /* Build pollfd table */
        struct pollfd pfds[4 + MAX_PEERS];
        int map[4 + MAX_PEERS];
        int nfds = 0;

        if (g_sig_pipe[0] >= 0) { pfds[nfds].fd = g_sig_pipe[0]; pfds[nfds].events = POLLIN; map[nfds++] = -4; }
        if (g_ctrl_fd >= 0) { pfds[nfds].fd = g_ctrl_fd; pfds[nfds].events = POLLIN; map[nfds++] = -1; }
        if (g_listen_fd >= 0) { pfds[nfds].fd = g_listen_fd; pfds[nfds].events = POLLIN; map[nfds++] = -2; }
        /* Poll peers before server fd so peer EOF/RST is reaped before new server search/connect messages */
        int n_peers = 0, active_peers = 0;
        for (int i = 0; i < MAX_PEERS; i++) {
            if (!g_peers[i].used || g_peers[i].fd < 0) continue;
            n_peers++;
            peer_conn_t *p = &g_peers[i];
            short ev = POLLIN;
            bool want_out = p->connecting || (p->wpos < p->wlen) ||
                            (p->stream_fd >= 0 && (p->role == ROLE_P || (p->role == ROLE_F_UL && p->f_got_offset)));
            if (want_out) ev |= POLLOUT;
            /* Idle ROLE_D distributed parent connection must not force 500ms 2Hz CPU wakeups */
            if (p->role != ROLE_D || want_out) active_peers++;
            pfds[nfds].fd = p->fd;
            pfds[nfds].events = ev;
            map[nfds++] = i;
        }
        (void)n_peers;
        if (g_srv_fd >= 0) {
            pfds[nfds].fd = g_srv_fd;
            pfds[nfds].events = POLLIN | ((g_srv_connecting || g_srv_wpos < g_srv_wlen) ? POLLOUT : 0);
            map[nfds++] = -3;
        }

        /* Adaptive poll timeout: 0 Hz when disabled & idle, 0.2 Hz when enabled & idle, 2 Hz when active */
        int poll_ms = 500;
        if (!g_scanning && active_peers == 0 && !g_srv_connecting && g_srv_wpos == g_srv_wlen) {
            if (!g_cfg.enabled && g_srv_fd < 0) poll_ms = -1;
            else poll_ms = 5000;
        }
        if (g_stop) break;
        int prc = poll(pfds, (nfds_t)nfds, poll_ms);
        if (prc <= 0) continue;

        for (int k = 0; k < nfds; k++) {
            short re = pfds[k].revents;
            if (!re) continue;
            int idx = map[k];

            if (idx == -4 && (re & POLLIN)) {
                char sb[32];
                while (read(g_sig_pipe[0], sb, sizeof(sb)) > 0) {}
            } else if (idx == -1 && (re & POLLIN)) {
                int cfd = accept(g_ctrl_fd, NULL, NULL);
                if (cfd >= 0) {
                    struct timeval tv = { 2, 0 };
                    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                    char cbuf[1024];
                    ssize_t n = read(cfd, cbuf, sizeof(cbuf) - 1);
                    if (n > 0) {
                        cbuf[n] = '\0';
                        handle_ctrl_cmd(cfd, cbuf);
                    }
                    close(cfd);
                }
            } else if (idx == -2 && (re & POLLIN)) {
                int pfd = accept(g_listen_fd, NULL, NULL);
                if (pfd >= 0) {
                    set_nonblock(pfd);
                    if (!peer_alloc(pfd, ROLE_INCOMING, false, NULL)) close(pfd);
                }
            } else if (idx == -3) {
                if (re & POLLNVAL) {
                    srv_disconnect("invalid_fd");
                    continue;
                }
                if (g_srv_connecting && (re & (POLLOUT | POLLERR | POLLHUP))) {
                    int soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if (getsockopt(g_srv_fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0 || soerr != 0) {
                        char ebuf[96];
                        snprintf(ebuf, sizeof(ebuf), "connect_error: %s", soerr ? strerror(soerr) : strerror(errno));
                        srv_disconnect(ebuf);
                        continue;
                    }
                    g_srv_connecting = false;
                    srv_send_login();
                }
                if ((re & POLLOUT) && g_srv_fd >= 0 && g_srv_wpos < g_srv_wlen) {
                    ssize_t wn = write(g_srv_fd, g_srv_wbuf + g_srv_wpos, g_srv_wlen - g_srv_wpos);
                    if (wn > 0) {
                        g_srv_wpos += (size_t)wn;
                        if (g_srv_wpos == g_srv_wlen) { g_srv_wpos = 0; g_srv_wlen = 0; }
                    } else if (wn < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                        char ebuf[96];
                        snprintf(ebuf, sizeof(ebuf), "write_error: %s", strerror(errno));
                        srv_disconnect(ebuf);
                        continue;
                    }
                }
                /* Drain POLLIN before checking POLLERR/POLLHUP so server rejection frames are never lost */
                if ((re & POLLIN) && g_srv_fd >= 0) {
                    uint8_t tmp[16384];
                    ssize_t rn = read(g_srv_fd, tmp, sizeof(tmp));
                    if (rn <= 0) {
                        if (rn == 0) {
                            srv_disconnect("eof");
                            continue;
                        }
                        if (errno != EAGAIN && errno != EWOULDBLOCK) {
                            char ebuf[96];
                            snprintf(ebuf, sizeof(ebuf), "read_error: %s", strerror(errno));
                            srv_disconnect(ebuf);
                            continue;
                        }
                    } else {
                        if (g_srv_rlen + (size_t)rn > g_srv_rcap) {
                            size_t nc = g_srv_rcap ? g_srv_rcap * 2 : 16384;
                            while (nc < g_srv_rlen + (size_t)rn) nc *= 2;
                            uint8_t *nb = realloc(g_srv_rbuf, nc);
                            if (!nb) { srv_disconnect("oom"); continue; }
                            g_srv_rbuf = nb; g_srv_rcap = nc;
                        }
                        memcpy(g_srv_rbuf + g_srv_rlen, tmp, (size_t)rn);
                        g_srv_rlen += (size_t)rn;

                        size_t roff = 0;
                        while (g_srv_rlen - roff >= 4) {
                            const uint8_t *fp = g_srv_rbuf + roff;
                            uint32_t mlen = (uint32_t)fp[0] | ((uint32_t)fp[1] << 8) |
                                            ((uint32_t)fp[2] << 16) | ((uint32_t)fp[3] << 24);
                            if (mlen < 4 || mlen > MAX_MSG_SIZE) { srv_disconnect("bad_frame"); roff = g_srv_rlen; break; }
                            if (g_srv_rlen - roff < 4 + mlen) break;
                            uint32_t mcode = (uint32_t)fp[4] | ((uint32_t)fp[5] << 8) |
                                             ((uint32_t)fp[6] << 16) | ((uint32_t)fp[7] << 24);
                            handle_srv_msg(mcode, fp + 8, mlen - 4);
                            if (g_srv_fd < 0) { roff = g_srv_rlen; break; }
                            roff += 4 + mlen;
                        }
                        if (roff > 0 && g_srv_rbuf) {
                            if (roff < g_srv_rlen) memmove(g_srv_rbuf, g_srv_rbuf + roff, g_srv_rlen - roff);
                            g_srv_rlen = (roff < g_srv_rlen) ? (g_srv_rlen - roff) : 0;
                        }
                    }
                }
                if (g_srv_fd >= 0 && (re & (POLLERR | POLLHUP))) {
                    int soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if (getsockopt(g_srv_fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr != 0) {
                        char ebuf[96];
                        snprintf(ebuf, sizeof(ebuf), "socket_error: %s", strerror(soerr));
                        srv_disconnect(ebuf);
                    } else {
                        srv_disconnect("server_disconnected");
                    }
                    continue;
                }
            } else if (idx >= 0) {
                peer_conn_t *p = &g_peers[idx];
                if (!p->used) continue;
                if (re & (POLLERR | POLLNVAL)) { peer_close(p); continue; }
                if (p->connecting && (re & POLLOUT)) {
                    int soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if (getsockopt(p->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0 || soerr != 0) {
                        peer_close(p);
                        continue;
                    }
                    p->connecting = false;
                    flush_queued_transfers_for_peer(p);
                }
                if (re & POLLOUT) {
                    /* Zero-copy sendfile() directly from stream_fd to peer TCP socket (no stack/heap copy) */
                    if (p->wpos == p->wlen && p->stream_fd >= 0 &&
                        (p->role == ROLE_P || (p->role == ROLE_F_UL && p->f_got_offset))) {
                        if (p->stream_rem > 0) {
                            size_t want = p->stream_rem < 65536 ? (size_t)p->stream_rem : 65536;
                            ssize_t sn = sendfile(p->fd, p->stream_fd, NULL, want);
                            if (sn > 0) {
                                p->stream_rem -= (uint64_t)sn;
                                p->last_active = now;
                                if (p->role == ROLE_F_UL && p->transfer_id > 0) {
                                    transfer_t *x = xfer_find_by_id(p->transfer_id);
                                    if (x) {
                                        x->done += (uint64_t)sn;
                                        x->speed_bytes += (uint64_t)sn;
                                        if (now > x->speed_tick) {
                                            x->speed_bps = (uint32_t)(x->speed_bytes / (uint64_t)(now - x->speed_tick));
                                            x->speed_bytes = 0;
                                            x->speed_tick = now;
                                        }
                                        x->updated_at = now;
                                    }
                                }
                            } else if (sn < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                                /* Wait for next POLLOUT */
                            } else if (sn < 0 && (errno == EINVAL || errno == ENOSYS)) {
                                uint8_t chunk[STREAM_CHUNK];
                                size_t cwant = p->stream_rem < sizeof(chunk) ? (size_t)p->stream_rem : sizeof(chunk);
                                ssize_t rn = read(p->stream_fd, chunk, cwant);
                                if (rn > 0) {
                                    peer_queue(p, chunk, (size_t)rn);
                                    p->stream_rem -= (uint64_t)rn;
                                    if (p->role == ROLE_F_UL && p->transfer_id > 0) {
                                        transfer_t *x = xfer_find_by_id(p->transfer_id);
                                        if (x) {
                                            x->done += (uint64_t)rn;
                                            x->speed_bytes += (uint64_t)rn;
                                            x->updated_at = now;
                                        }
                                    }
                                } else {
                                    close(p->stream_fd);
                                    p->stream_fd = -1;
                                    p->stream_rem = 0;
                                }
                            } else if (sn == 0) {
                                close(p->stream_fd);
                                p->stream_fd = -1;
                                p->stream_rem = 0;
                            } else {
                                peer_close(p);
                                continue;
                            }
                        } else {
                            (void)posix_fadvise(p->stream_fd, 0, 0, POSIX_FADV_DONTNEED);
                            close(p->stream_fd);
                            p->stream_fd = -1;
                            if (p->role == ROLE_F_UL && p->transfer_id > 0) {
                                transfer_t *x = xfer_find_by_id(p->transfer_id);
                                if (x && x->done >= x->size) {
                                    x->state = XFER_COMPLETED;
                                    x->error[0] = '\0';
                                    slsk_log("Upload completed: %s (%llu B) <- %s", x->username, (unsigned long long)x->done, x->vpath);
                                }
                                pump_upload_queue();
                            }
                        }
                    }
                    if (p->wpos < p->wlen) {
                        ssize_t wn = write(p->fd, p->wbuf + p->wpos, p->wlen - p->wpos);
                        if (wn > 0) {
                            p->wpos += (size_t)wn;
                            p->last_active = now;
                            if (p->wpos == p->wlen) { p->wpos = 0; p->wlen = 0; }
                        } else if (wn < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                            peer_close(p);
                            continue;
                        }
                    }
                }
                if (re & (POLLIN | POLLHUP)) {
                    uint8_t tmp[STREAM_CHUNK];
                    ssize_t rn = read(p->fd, tmp, sizeof(tmp));
                    if (rn > 0) {
                        p->last_active = now;
                        if (p->rlen + (size_t)rn > p->rcap) {
                            size_t nc = p->rcap ? p->rcap * 2 : 16384;
                            while (nc < p->rlen + (size_t)rn) nc *= 2;
                            if (nc > MAX_MSG_SIZE + 65536) { peer_close(p); continue; }
                            uint8_t *nb = realloc(p->rbuf, nc);
                            if (!nb) { peer_close(p); continue; }
                            p->rbuf = nb; p->rcap = nc;
                        }
                        memcpy(p->rbuf + p->rlen, tmp, (size_t)rn);
                        p->rlen += (size_t)rn;
                        if (!peer_process_read(p)) { peer_close(p); continue; }
                    } else if (rn == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                        peer_close(p);
                        continue;
                    }
                }
            }
        }
    }

    /* Clean shutdown */
    for (int i = 0; i < MAX_PEERS; i++) peer_close(&g_peers[i]);
    dl_queue_save();
    for (int i = 0; i < MAX_PENDING; i++) pending_clear(&g_pending[i]);
    for (int i = 0; i < MAX_SEARCHES; i++) free(g_searches[i].results);
    for (int i = 0; i < MAX_WISHLIST; i++) free(g_wishlist[i].results);
    browse_clear();
    srv_disconnect(NULL);
    free(g_srv_rbuf);
    free(g_srv_wbuf);
    slsk_index_close(&g_idx);
    if (g_listen_fd >= 0) close(g_listen_fd);
    if (g_ctrl_fd >= 0) close(g_ctrl_fd);
    unlink(g_cfg.sock_path);
    if (g_lock_fd >= 0) close(g_lock_fd);
    return 0;
}
