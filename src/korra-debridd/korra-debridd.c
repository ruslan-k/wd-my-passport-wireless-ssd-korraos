/*
 * korra-debridd — Ultra-lightweight native C Debrid Client Daemon for KorraOS
 *
 * - Supports 8 popular Stremio Debrid providers:
 *   TorBox (Torrent/Magnet/NZB), Real-Debrid, AllDebrid, Premiumize (NZB),
 *   Debrid-Link, Offcloud (NZB), EasyDebrid, Put.io
 * - Native GnuTLS HTTPS client (zero new runtime dependencies, ~1.5 MiB RSS)
 * - Partial downloads stream into /mnt/data/Downloads/Debrid/.incomplete
 *   with HTTP Range resume, then move atomically into per-task dest_dir
 * - 0600 Unix control socket (/run/korra-debridd.sock) + --cmd CLI
 */

#define _GNU_SOURCE
#include "debrid_http.h"
#include "korra_search.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#ifdef KORRA_TLS
#include <gnutls/crypto.h>
#endif

#define MAX_TASKS       64
#define MAX_CLOUD_FILES 1024
#define MAX_LOG_LINES   128
#define MAX_RETRIES     3


#include "search.inc"

typedef enum {
    PROV_TORBOX = 0,
    PROV_REALDEBRID,
    PROV_ALLDEBRID,
    PROV_PREMIUMIZE,
    PROV_DEBRIDLINK,
    PROV_OFFCLOUD,
    PROV_EASYDEBRID,
    PROV_PUTIO,
    PROV_COUNT
} prov_id_t;

typedef struct {
    const char *id;
    const char *name;
    const char *cfg_key;
    bool        torrent;
    bool        magnet;
    bool        nzb;
    const char *api_base;
} prov_info_t;

static const prov_info_t g_provs[PROV_COUNT] = {
    { "torbox",     "TorBox",      "DEBRID_KEY_TORBOX",     true, true, true,  "https://api.torbox.app/v1/api" },
    { "realdebrid", "Real-Debrid", "DEBRID_KEY_REALDEBRID", true, true, false, "https://api.real-debrid.com/rest/1.0" },
    { "alldebrid",  "AllDebrid",   "DEBRID_KEY_ALLDEBRID",  true, true, false, "https://api.alldebrid.com/v4" },
    { "premiumize", "Premiumize",  "DEBRID_KEY_PREMIUMIZE", true, true, true,  "https://www.premiumize.me/api" },
    { "debridlink", "Debrid-Link", "DEBRID_KEY_DEBRIDLINK", true, true, false, "https://debrid-link.com/api/v2" },
    { "offcloud",   "Offcloud",    "DEBRID_KEY_OFFCLOUD",   true, true, true,  "https://offcloud.com/api" },
    { "easydebrid", "EasyDebrid",  "DEBRID_KEY_EASYDEBRID", true, true, false, "https://easydebrid.com/api/v1" },
    { "putio",      "Put.io",      "DEBRID_KEY_PUTIO",      true, true, false, "https://api.put.io/v2" },
};

typedef enum {
    DT_QUEUED = 0,
    DT_SUBMITTING,
    DT_CLOUD,
    DT_READY,
    DT_DOWNLOADING,
    DT_COMPLETED,
    DT_FAILED,
    DT_CANCELLED
} task_state_t;

typedef struct {
    char     id[64];
    char     name[384];
    char     dl_url[1024];
    uint64_t size;
} cloud_file_t;

typedef struct {
    bool         used;
    int          id;
    int          priority;
    prov_id_t    prov;
    char         kind[16];      /* magnet, torrent, nzb, url */
    char         name[256];
    char         source[4096];  /* magnet/url or temp upload path */
    char         orig_file[256];
    char         dest_dir[512];
    char         dedup_key[80];
    char         extra_btih[48];
    char         saved_path[1040];
    char         cloud_id[128];
    char         cloud_state[160];
    char         current_file[256];
    int          cloud_pct;     /* 0..100 */
    uint64_t     total_bytes;
    uint64_t     done_bytes;
    uint32_t     speed_bps;
    int          files_total;
    int          files_done;
    task_state_t state;
    bool         cancel_req;
    bool         force;
    bool         skipped_all;
    char         error[160];
    time_t       created_at;
    time_t       updated_at;
    time_t       next_poll_at;
    unsigned     retries;
    unsigned     retry_max;
    cloud_file_t *ready_files;
    size_t       ready_nfiles;
} debrid_task_t;

static bool task_is_pending(task_state_t s) {
    return (s == DT_QUEUED || s == DT_SUBMITTING || s == DT_CLOUD || s == DT_READY);
}

static bool task_is_active(task_state_t s) {
    return (task_is_pending(s) || s == DT_DOWNLOADING);
}

static void task_free_files(debrid_task_t *t) {
    if (t && t->ready_files) {
        free(t->ready_files);
        t->ready_files = NULL;
        t->ready_nfiles = 0;
    }
}

typedef struct {
    char cfg_path[512];
    char sock_path[104];
    char api_override[256];
    char active_prov[32];
    char download_dir[512];
    char incomplete_dir[540];
    bool incomplete_explicit;
    bool pause_on_battery;
    char keys[PROV_COUNT][256];
} debrid_cfg_t;

typedef struct {
    time_t ts;
    char   msg[240];
} log_entry_t;

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_reload = 0;
static search_ctx_t *g_search;
static pthread_mutex_t       g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t        g_cloud_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t        g_dl_cv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t       g_hist_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t       g_queue_mu = PTHREAD_MUTEX_INITIALIZER;
static debrid_cfg_t          g_cfg;
static debrid_task_t         g_tasks[MAX_TASKS];
static int                   g_next_task_id = 1;
static int                   g_next_prio = 1000;
static log_entry_t           g_logs[MAX_LOG_LINES];
static size_t                g_log_head = 0, g_log_cnt = 0;
static int                   g_ctrl_fd = -1;

static void on_sig(int s) {
    if (s == SIGHUP) g_reload = 1;
    else g_stop = 1;
}

void dlog(const char *fmt, ...) {
    char buf[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    time_t now = time(NULL);
    pthread_mutex_lock(&g_mu);
    size_t idx = (g_log_head + g_log_cnt) % MAX_LOG_LINES;
    if (g_log_cnt == MAX_LOG_LINES) g_log_head = (g_log_head + 1) % MAX_LOG_LINES;
    else g_log_cnt++;
    g_logs[idx].ts = now;
    snprintf(g_logs[idx].msg, sizeof(g_logs[idx].msg), "%s", buf);
    pthread_mutex_unlock(&g_mu);

    struct tm tm_s;
    localtime_r(&now, &tm_s);
    fprintf(stderr, "[%02d:%02d:%02d] [korra-debridd] %s\n", tm_s.tm_hour, tm_s.tm_min, tm_s.tm_sec, buf);
    fflush(stderr);
}

static int find_prov(const char *id) {
    if (!id) return -1;
    for (int i = 0; i < PROV_COUNT; i++) {
        if (strcasecmp(g_provs[i].id, id) == 0) return i;
    }
    return -1;
}

static const char *prov_base_url(prov_id_t p) {
    if (g_cfg.api_override[0]) return g_cfg.api_override;
    return g_provs[p].api_base;
}

static void mkdir_p(const char *dir, mode_t mode) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, mode);
            *p = '/';
        }
    }
    (void)mkdir(tmp, mode);
}

static void sanitize_filename(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && w + 1 < osz; p++) {
        if (*p < 0x20 || *p == 0x7F || *p == '/' || *p == '\\' || *p == ':' || *p == '*' ||
            *p == '?' || *p == '"' || *p == '<' || *p == '>' || *p == '|') {
            out[w++] = '_';
        } else {
            out[w++] = (char)*p;
        }
    }
    out[w] = '\0';
    while (out[0] == '.') memmove(out, out + 1, strlen(out));
    if (!out[0]) snprintf(out, osz, "download.bin");
}

static bool g_enforce_data_jail = false;

static bool debrid_path_jailed(const char *dir) {
    if (!dir || dir[0] != '/' || strstr(dir, "..") != NULL || strstr(dir, "//") != NULL) return false;
    for (const unsigned char *p = (const unsigned char *)dir; *p; p++) {
        if (*p < 0x20 || *p == 0x7F || *p == '\t') return false;
    }
    const char *root = getenv("KORRA_DATA_ROOT");
    if (!root || !root[0]) root = "/mnt/data";
    if (!g_enforce_data_jail && !getenv("KORRA_DATA_ROOT")) return true;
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

/* Check as the unprivileged worker, not as the root web server. */
static bool dest_writable(const char *dir) {
    char path[512];
    if (!dir || dir[0] != '/' || strlen(dir) >= sizeof(path) || !debrid_path_jailed(dir)) return false;
    strcpy(path, dir);
    struct stat st;
    while (stat(path, &st)) {
        if (errno != ENOENT) return false;
        char *slash = strrchr(path, '/');
        if (!slash || slash == path) return false;
        *slash = 0;
    }
    return S_ISDIR(st.st_mode) && !access(path, W_OK | X_OK);
}

static bool move_file_atomic(const char *src, const char *dst) {
    if (rename(src, dst) == 0) return true;
    if (errno != EXDEV) return false;
    int in_fd = open(src, O_RDONLY | O_NOFOLLOW);
    if (in_fd < 0) return false;
    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (out_fd < 0) { close(in_fd); return false; }
    uint8_t buf[65536];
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
    if (ok) unlink(src); else unlink(dst);
    return ok;
}

/* ---- Config Loader ---- */

static void cfg_defaults(void) {
    memset(&g_cfg, 0, sizeof(g_cfg));
    snprintf(g_cfg.cfg_path, sizeof(g_cfg.cfg_path), "/config/korraos/debrid/debrid.conf");
    snprintf(g_cfg.sock_path, sizeof(g_cfg.sock_path), "/run/korra-debridd.sock");
    snprintf(g_cfg.active_prov, sizeof(g_cfg.active_prov), "torbox");
    snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "/mnt/data/Downloads/Debrid");
    snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "/mnt/data/Downloads/Debrid/.incomplete");
    g_cfg.incomplete_explicit = false;
    g_cfg.pause_on_battery = false;
}

static void cfg_load(void) {
    pthread_mutex_lock(&g_mu);
    g_cfg.incomplete_explicit = false;
    memset(g_cfg.keys, 0, sizeof(g_cfg.keys));
    int cfd = open(g_cfg.cfg_path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    FILE *f = NULL;
    if (cfd >= 0) {
        struct stat cst;
        if (fstat(cfd, &cst) == 0 && S_ISREG(cst.st_mode)) f = fdopen(cfd, "r");
        if (!f) close(cfd);
    }
    if (f) {
        char line[768];
        while (fgets(line, sizeof(line), f)) {
            size_t n = strlen(line);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
            if (!line[0] || line[0] == '#') continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            const char *k = line, *v = eq + 1;
            if (strcmp(k, "DEBRID_ACTIVE") == 0 && find_prov(v) >= 0) {
                snprintf(g_cfg.active_prov, sizeof(g_cfg.active_prov), "%s", v);
            } else if (strcmp(k, "DEBRID_DOWNLOAD_DIR") == 0 && v[0]) {
                snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "%.511s", v);
            } else if (strcmp(k, "DEBRID_INCOMPLETE_DIR") == 0 && v[0]) {
                snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "%.539s", v);
                g_cfg.incomplete_explicit = true;
            } else if (strcmp(k, "DEBRID_PAUSE_ON_BATTERY") == 0) {
                g_cfg.pause_on_battery = (atoi(v) != 0);
            } else {
                for (int i = 0; i < PROV_COUNT; i++) {
                    if (strcmp(k, g_provs[i].cfg_key) == 0) {
                        snprintf(g_cfg.keys[i], sizeof(g_cfg.keys[i]), "%.255s", v);
                        break;
                    }
                }
            }
        }
        fclose(f);
    }
    if (!debrid_path_jailed(g_cfg.download_dir)) {
        snprintf(g_cfg.download_dir, sizeof(g_cfg.download_dir), "/mnt/data/Downloads/Debrid");
        g_cfg.incomplete_explicit = false;
    }
    if (!g_cfg.incomplete_explicit || !debrid_path_jailed(g_cfg.incomplete_dir)) {
        snprintf(g_cfg.incomplete_dir, sizeof(g_cfg.incomplete_dir), "%.500s/.incomplete", g_cfg.download_dir);
    }
    pthread_mutex_unlock(&g_mu);
}

/* ---- Lightweight JSON Field Extractors ---- */

static const char *json_find_key(const char *json, const char *key) {
    if (!json || !key) return NULL;
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = p + plen;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q == ':') {
            q++;
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
            return q;
        }
        p += plen;
    }
    return NULL;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    const char *v = json_find_key(json, key);
    if (!v || *v != '"') return false;
    v++;
    size_t w = 0;
    while (*v && *v != '"' && w + 1 < osz) {
        if (*v == '\\' && v[1]) {
            v++;
            if (*v == 'n') out[w++] = '\n';
            else if (*v == 'r') out[w++] = '\r';
            else if (*v == 't') out[w++] = '\t';
            else if (*v == '/') out[w++] = '/';
            else out[w++] = *v;
            v++;
        } else {
            out[w++] = *v++;
        }
    }
    out[w] = '\0';
    return true;
}

static bool json_get_num(const char *json, const char *key, double *out) {
    const char *v = json_find_key(json, key);
    if (!v) return false;
    if (*v == '"') v++;
    if (!isdigit((unsigned char)*v) && *v != '-') return false;
    *out = strtod(v, NULL);
    return true;
}

static bool json_get_bool(const char *json, const char *key, bool *out) {
    const char *v = json_find_key(json, key);
    if (!v) return false;
    if (strncmp(v, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(v, "false", 5) == 0) { *out = false; return true; }
    return false;
}

static bool json_get_id_str(const char *json, const char *key, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    const char *v = json_find_key(json, key);
    if (!v) return false;
    if (*v == '"') return json_get_str(json, key, out, osz);
    size_t w = 0;
    while (*v && (isdigit((unsigned char)*v) || *v == '-') && w + 1 < osz) out[w++] = *v++;
    out[w] = '\0';
    return w > 0;
}

static void json_esc(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && w + 6 < osz; p++) {
        if (*p == '"' || *p == '\\') { out[w++] = '\\'; out[w++] = (char)*p; }
        else if (*p == '\n') { out[w++] = '\\'; out[w++] = 'n'; }
        else if (*p == '\r') { out[w++] = '\\'; out[w++] = 'r'; }
        else if (*p == '\t') { out[w++] = '\\'; out[w++] = 't'; }
        else if (*p >= 0x20) out[w++] = (char)*p;
    }
    if (osz) out[w] = '\0';
}

static uint8_t *read_entire_file(const char *path, size_t max_bytes, size_t *out_len) {
    *out_len = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > max_bytes) {
        close(fd);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)st.st_size);
    if (!buf) { close(fd); return NULL; }
    size_t got = 0;
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n <= 0) { free(buf); close(fd); return NULL; }
        got += (size_t)n;
    }
    close(fd);
    *out_len = got;
    return buf;
}

static uint64_t read_rss_kb(void) {
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[128];
    uint64_t kb = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) { kb = strtoull(line + 6, NULL, 10); break; }
    }
    fclose(f);
    return kb;
}

/* ---- Deduplication Fingerprints & Persistent SSD History ---- */

static void bytes_to_hex(const uint8_t *in, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2]     = hx[(in[i] >> 4) & 0x0f];
        out[i * 2 + 1] = hx[in[i] & 0x0f];
    }
    out[n * 2] = '\0';
}

static uint32_t sha1_rol(uint32_t v, unsigned bits) {
    return (v << bits) | (v >> (32U - bits));
}

static void sha1_block(uint32_t st[5], const uint8_t blk[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
               ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) w[i] = sha1_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999U; }
        else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1U; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCU; }
        else             { f = b ^ c ^ d;            k = 0xCA62C1D6U; }
        uint32_t t = sha1_rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = sha1_rol(b, 30); b = a; a = t;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d; st[4] += e;
}

static bool sha1_hex(const void *data, size_t len, char out[41]) {
    uint32_t st[5] = { 0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U };
    const uint8_t *p = (const uint8_t *)data;
    size_t rem = len;
    while (rem >= 64) { sha1_block(st, p); p += 64; rem -= 64; }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    if (rem > 0) memcpy(tail, p, rem);
    tail[rem] = 0x80;
    size_t pad_len = (rem < 56) ? 64 : 128;
    uint64_t bitlen = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) tail[pad_len - 1 - (size_t)i] = (uint8_t)(bitlen >> (i * 8));
    sha1_block(st, tail);
    if (pad_len == 128) sha1_block(st, tail + 64);
    uint8_t dig[20];
    for (int i = 0; i < 5; i++) {
        dig[i * 4]     = (uint8_t)(st[i] >> 24);
        dig[i * 4 + 1] = (uint8_t)(st[i] >> 16);
        dig[i * 4 + 2] = (uint8_t)(st[i] >> 8);
        dig[i * 4 + 3] = (uint8_t)st[i];
    }
    bytes_to_hex(dig, 20, out);
    return true;
}

static bool sha256_hex(const void *data, size_t len, char out[65]) {
    uint8_t dig[32];
#ifdef KORRA_TLS
    if (gnutls_hash_fast(GNUTLS_DIG_SHA256, data, len, dig) != 0) return false;
#else
    uint64_t h1 = 14695981039346656037ULL, h2 = 0x9e3779b97f4a7c15ULL;
    uint64_t h3 = 0x517cc1b727220a95ULL, h4 = 0x94d049bb133111ebULL;
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h1 = (h1 ^ p[i]) * 1099511628211ULL;
        h2 = (h2 ^ (uint64_t)(p[i] ^ 0x5a)) * 0xbf58476d1ce4e5b9ULL;
        h3 = (h3 + p[i] + 1) * 0x94d049bb133111ebULL;
        h4 = (h4 ^ (h1 >> 17)) * 1099511628211ULL;
    }
    memcpy(dig, &h1, 8); memcpy(dig + 8, &h2, 8);
    memcpy(dig + 16, &h3, 8); memcpy(dig + 24, &h4, 8);
#endif
    bytes_to_hex(dig, 32, out);
    return true;
}

static bool bencode_skip(const uint8_t *buf, size_t len, size_t *pos, int depth) {
    if (depth > 64 || *pos >= len) return false;
    uint8_t c = buf[*pos];
    if (c == 'i') {
        (*pos)++;
        if (*pos < len && buf[*pos] == '-') (*pos)++;
        size_t start = *pos;
        while (*pos < len && buf[*pos] >= '0' && buf[*pos] <= '9') (*pos)++;
        if (*pos == start || *pos >= len || buf[*pos] != 'e') return false;
        (*pos)++;
        return true;
    }
    if (c == 'l') {
        (*pos)++;
        while (*pos < len && buf[*pos] != 'e') {
            if (!bencode_skip(buf, len, pos, depth + 1)) return false;
        }
        if (*pos >= len || buf[*pos] != 'e') return false;
        (*pos)++;
        return true;
    }
    if (c == 'd') {
        (*pos)++;
        while (*pos < len && buf[*pos] != 'e') {
            if (buf[*pos] < '0' || buf[*pos] > '9') return false;
            if (!bencode_skip(buf, len, pos, depth + 1)) return false;
            if (!bencode_skip(buf, len, pos, depth + 1)) return false;
        }
        if (*pos >= len || buf[*pos] != 'e') return false;
        (*pos)++;
        return true;
    }
    if (c >= '0' && c <= '9') {
        size_t slen = 0;
        while (*pos < len && buf[*pos] >= '0' && buf[*pos] <= '9') {
            if (slen > (len / 10) + 1) return false;
            slen = slen * 10 + (size_t)(buf[*pos] - '0');
            (*pos)++;
        }
        if (*pos >= len || buf[*pos] != ':') return false;
        (*pos)++;
        if (slen > len - *pos) return false;
        *pos += slen;
        return true;
    }
    return false;
}

/* Extract canonical BitTorrent v1 info-hash (SHA-1 of bencoded "info" dict) */
static bool torrent_extract_info_hash(const uint8_t *buf, size_t len, char hex40[41]) {
    if (!buf || len < 8 || buf[0] != 'd') return false;
    size_t pos = 1;
    while (pos < len && buf[pos] != 'e') {
        if (buf[pos] < '0' || buf[pos] > '9') return false;
        size_t klen = 0;
        while (pos < len && buf[pos] >= '0' && buf[pos] <= '9') {
            if (klen > 1024) return false;
            klen = klen * 10 + (size_t)(buf[pos] - '0');
            pos++;
        }
        if (pos >= len || buf[pos] != ':') return false;
        pos++;
        if (klen > len - pos) return false;
        bool is_info = (klen == 4 && memcmp(buf + pos, "info", 4) == 0);
        pos += klen;
        size_t v_start = pos;
        if (!bencode_skip(buf, len, &pos, 0)) return false;
        size_t v_end = pos;
        if (is_info && v_end > v_start) {
            return sha1_hex(buf + v_start, v_end - v_start, hex40);
        }
    }
    return false;
}

static bool decode_base32_20(const char *s, uint8_t out[20]) {
    uint32_t acc = 0;
    int bits = 0;
    size_t w = 0;
    for (int i = 0; i < 32; i++) {
        unsigned char c = (unsigned char)s[i];
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a';
        else if (c >= '2' && c <= '7') v = 26 + (c - '2');
        else return false;
        acc = (acc << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (w < 20) out[w++] = (uint8_t)((acc >> bits) & 0xff);
        }
    }
    return (w == 20);
}

static bool is_hex_str(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool extract_magnet_dedup_key(const char *src, char out[80]) {
    if (!src || strncasecmp(src, "magnet:", 7) != 0) return false;
    const char *q = strchr(src, '?');
    if (!q) return false;
    const char *p = q + 1;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t plen = amp ? (size_t)(amp - p) : strlen(p);
        if (plen > 3 && strncasecmp(p, "xt=", 3) == 0) {
            /* URL-decode param value so both urn:btih: and urn%3Abtih%3A work */
            char val[160];
            size_t w = 0;
            for (size_t i = 3; i < plen && w + 1 < sizeof(val); i++) {
                if (p[i] == '%' && i + 2 < plen && isxdigit((unsigned char)p[i + 1]) && isxdigit((unsigned char)p[i + 2])) {
                    char hx[3] = { p[i + 1], p[i + 2], 0 };
                    val[w++] = (char)strtol(hx, NULL, 16);
                    i += 2;
                } else {
                    val[w++] = p[i];
                }
            }
            val[w] = '\0';
            if (strncasecmp(val, "urn:btih:", 9) == 0) {
                const char *h = val + 9;
                size_t hl = strlen(h);
                if (hl == 40 && is_hex_str(h, 40)) {
                    memcpy(out, "btih:", 5);
                    for (size_t i = 0; i < 40; i++) out[5 + i] = (char)tolower((unsigned char)h[i]);
                    out[45] = '\0';
                    return true;
                }
                if (hl == 32) {
                    uint8_t raw[20];
                    if (decode_base32_20(h, raw)) {
                        memcpy(out, "btih:", 5);
                        bytes_to_hex(raw, 20, out + 5);
                        return true;
                    }
                }
            } else if (strncasecmp(val, "urn:btmh:1220", 13) == 0) {
                const char *h = val + 13;
                if (strlen(h) == 64 && is_hex_str(h, 64)) {
                    memcpy(out, "btmh:", 5);
                    for (size_t i = 0; i < 64; i++) out[5 + i] = (char)tolower((unsigned char)h[i]);
                    out[69] = '\0';
                    return true;
                }
            }
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void normalize_url_str(const char *src, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    if (!src) return;
    while (*src && isspace((unsigned char)*src)) src++;
    size_t len = strlen(src);
    while (len > 0 && isspace((unsigned char)src[len - 1])) len--;

    const char *sep = strstr(src, "://");
    if (!sep || (size_t)(sep - src) >= len) {
        size_t n = len < osz - 1 ? len : osz - 1;
        memcpy(out, src, n);
        out[n] = '\0';
        return;
    }
    size_t w = 0;
    size_t sch_len = (size_t)(sep - src);
    bool is_http = (sch_len == 4 && strncasecmp(src, "http", 4) == 0);
    bool is_https = (sch_len == 5 && strncasecmp(src, "https", 5) == 0);
    for (size_t i = 0; i < sch_len && w + 1 < osz; i++)
        out[w++] = (char)tolower((unsigned char)src[i]);
    if (w + 3 < osz) { out[w++] = ':'; out[w++] = '/'; out[w++] = '/'; }

    const char *auth = sep + 3;
    const char *end = src + len;
    const char *p = auth;
    while (p < end && *p != '/' && *p != '?' && *p != '#') p++;

    /* Preserve optional userinfo@ case; lowercase host; strip default :80/:443 */
    const char *at = memchr(auth, '@', (size_t)(p - auth));
    const char *host = at ? (at + 1) : auth;
    if (at) {
        for (const char *u = auth; u <= at && w + 1 < osz; u++) out[w++] = *u;
    }
    const char *host_end = p;
    if (is_http && host_end - host > 3 && memcmp(host_end - 3, ":80", 3) == 0) host_end -= 3;
    else if (is_https && host_end - host > 4 && memcmp(host_end - 4, ":443", 4) == 0) host_end -= 4;
    for (const char *h = host; h < host_end && w + 1 < osz; h++)
        out[w++] = (char)tolower((unsigned char)*h);

    /* Normalize bare trailing slash on root URL (https://host/ == https://host) */
    if (p + 1 == end && *p == '/') {
        out[w] = '\0';
        return;
    }
    while (p < end && w + 1 < osz) out[w++] = *p++;
    out[w] = '\0';
}

static void compute_dedup_key(const char *kind, const char *src, char out[80]) {
    out[0] = '\0';
    if (!src || !src[0]) return;

    if (strncasecmp(src, "magnet:", 7) == 0) {
        if (extract_magnet_dedup_key(src, out)) return;
    }

    bool is_file = (src[0] == '/' && (strcmp(kind, "torrent") == 0 || strcmp(kind, "nzb") == 0));
    if (is_file) {
        size_t flen = 0;
        uint8_t *fdata = read_entire_file(src, 64 * 1024 * 1024, &flen);
        if (fdata && flen > 0) {
            char hx[65];
            if (strcmp(kind, "torrent") == 0 && torrent_extract_info_hash(fdata, flen, hx)) {
                snprintf(out, 80, "btih:%s", hx);
                free(fdata);
                return;
            }
            if (sha256_hex(fdata, flen, hx)) {
                snprintf(out, 80, "file:%s", hx);
                free(fdata);
                return;
            }
        }
        free(fdata);
    }

    char norm[4096];
    normalize_url_str(src, norm, sizeof(norm));
    char hx[65];
    if (sha256_hex(norm, strlen(norm), hx)) {
        snprintf(out, 80, "url:%s", hx);
    }
}

static void make_cloud_sig(prov_id_t prov, const char *kind, const char *cloud_id, char *out, size_t osz) {
    out[0] = '\0';
    if (!cloud_id || !cloud_id[0]) return;
    if (strcmp(cloud_id, "instant") == 0 || strcmp(cloud_id, "instant_url") == 0) return;
    const char *ns = (strcmp(kind, "nzb") == 0) ? "nzb" : (strcmp(kind, "url") == 0 ? "url" : "torrent");
    snprintf(out, osz, "%s:%s:%s", g_provs[prov].id, ns, cloud_id);
}

static void history_clean_field(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const char *p = in ? in : ""; *p && w + 1 < osz; p++) {
        out[w++] = (*p == '\t' || *p == '\r' || *p == '\n') ? ' ' : *p;
    }
    out[w] = '\0';
}

static void history_get_path(char *out, size_t osz) {
    char dl[512];
    pthread_mutex_lock(&g_mu);
    snprintf(dl, sizeof(dl), "%s", g_cfg.download_dir);
    pthread_mutex_unlock(&g_mu);
    snprintf(out, osz, "%.500s/.debrid-history.tsv", dl);
}

static void history_compact_locked(const char *hpath) {
    struct stat st;
    if (stat(hpath, &st) != 0 || st.st_size <= 512 * 1024) return;
    int fd = open(hpath, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    off_t keep = 256 * 1024;
    if (lseek(fd, st.st_size - keep, SEEK_SET) < 0) { close(fd); return; }
    char *buf = malloc((size_t)keep + 1);
    if (!buf) { close(fd); return; }
    ssize_t n = read(fd, buf, (size_t)keep);
    close(fd);
    if (n <= 0) { free(buf); return; }
    buf[n] = '\0';
    char *nl = strchr(buf, '\n');
    const char *start = nl ? (nl + 1) : buf;
    char tmp[560];
    snprintf(tmp, sizeof(tmp), "%.540s.tmp", hpath);
    int out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (out_fd >= 0) {
        size_t wlen = (size_t)(buf + n - start);
        ssize_t w = write(out_fd, start, wlen);
        close(out_fd);
        if (w == (ssize_t)wlen) (void)rename(tmp, hpath);
        else unlink(tmp);
    }
    free(buf);
}

static void history_record(const char *dedup_key, const char *dest_dir, const char *name,
                           const char *saved_path, const char *cloud_sig) {
    if (!dedup_key || !dedup_key[0] || !saved_path || !saved_path[0]) return;
    char hpath[540], hdir[512];
    pthread_mutex_lock(&g_mu);
    snprintf(hdir, sizeof(hdir), "%s", g_cfg.download_dir);
    pthread_mutex_unlock(&g_mu);
    snprintf(hpath, sizeof(hpath), "%.500s/.debrid-history.tsv", hdir);

    char ck[80], cd[512], cn[256], cp[1040], cs[160];
    history_clean_field(dedup_key, ck, sizeof(ck));
    history_clean_field(dest_dir, cd, sizeof(cd));
    history_clean_field(name, cn, sizeof(cn));
    history_clean_field(saved_path, cp, sizeof(cp));
    history_clean_field(cloud_sig, cs, sizeof(cs));

    pthread_mutex_lock(&g_hist_mu);
    mkdir_p(hdir, 0755);
    FILE *f = fopen(hpath, "a");
    if (f) {
        fprintf(f, "%s\t%lld\t%s\t%s\t%s\t%s\n", ck, (long long)time(NULL), cd, cn, cp, cs);
        fclose(f);
        history_compact_locked(hpath);
    }
    pthread_mutex_unlock(&g_hist_mu);
}

static bool history_find(const char *dedup_key, const char *extra_key, const char *cloud_sig,
                         char *name_out, size_t nsz, char *dest_out, size_t dsz,
                         char *path_out, size_t psz, time_t *ts_out) {
    if (nsz) name_out[0] = '\0';
    if (dsz) dest_out[0] = '\0';
    if (psz) path_out[0] = '\0';
    if (ts_out) *ts_out = 0;

    bool has_k1 = (dedup_key && dedup_key[0]);
    bool has_k2 = (extra_key && extra_key[0]);
    bool has_cs = (cloud_sig && cloud_sig[0]);
    if (!has_k1 && !has_k2 && !has_cs) return false;

    char hpath[540];
    history_get_path(hpath, sizeof(hpath));

    bool found = false;
    pthread_mutex_lock(&g_hist_mu);
    FILE *f = fopen(hpath, "r");
    if (f) {
        char line[2400];
        while (fgets(line, sizeof(line), f)) {
            size_t ln = strlen(line);
            while (ln > 0 && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) line[--ln] = '\0';
            if (!line[0]) continue;
            char *t1 = strchr(line, '\t'); if (!t1) continue; *t1 = '\0';
            char *t2 = strchr(t1 + 1, '\t'); if (!t2) continue; *t2 = '\0';
            char *t3 = strchr(t2 + 1, '\t'); if (!t3) continue; *t3 = '\0';
            char *t4 = strchr(t3 + 1, '\t'); if (!t4) continue; *t4 = '\0';
            char *t5 = strchr(t4 + 1, '\t');
            if (t5) *t5 = '\0';
            const char *fk = line;
            const char *fts = t1 + 1;
            const char *fdst = t2 + 1;
            const char *fnm = t3 + 1;
            const char *fsp = t4 + 1;
            const char *fcs = t5 ? (t5 + 1) : "";

            bool match = (has_k1 && strcmp(fk, dedup_key) == 0) ||
                         (has_k2 && strcmp(fk, extra_key) == 0) ||
                         (has_cs && fcs[0] && strcmp(fcs, cloud_sig) == 0);
            if (!match) continue;

            /* Only treat as already downloaded if the recorded file/folder still exists on SSD */
            struct stat st;
            if (fsp[0] && stat(fsp, &st) == 0) {
                found = true;
                if (nsz) snprintf(name_out, nsz, "%s", fnm);
                if (dsz) snprintf(dest_out, dsz, "%s", fdst);
                if (psz) snprintf(path_out, psz, "%s", fsp);
                if (ts_out) *ts_out = (time_t)strtoll(fts, NULL, 10);
            }
        }
        fclose(f);
    }
    pthread_mutex_unlock(&g_hist_mu);
    return found;
}

/* ---- Persistent Active Queue (0600 alongside debrid.conf) ---- */

static void queue_get_path(char *out, size_t osz) {
    char dir[512];
    pthread_mutex_lock(&g_mu);
    snprintf(dir, sizeof(dir), "%s", g_cfg.cfg_path);
    pthread_mutex_unlock(&g_mu);
    char *slash = strrchr(dir, '/');
    if (slash && slash > dir) *slash = '\0';
    else snprintf(dir, sizeof(dir), "/config/korraos/debrid");
    snprintf(out, osz, "%.480s/queue.tsv", dir);
}

static bool write_all_fd(int fd, const void *buf, size_t len) {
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

static void queue_save(void) {
    debrid_task_t *snaps = calloc(MAX_TASKS, sizeof(debrid_task_t));
    if (!snaps) return;
    int cnt = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (g_tasks[i].used && task_is_active(g_tasks[i].state) && !g_tasks[i].cancel_req) {
            snaps[cnt] = g_tasks[i];
            snaps[cnt].ready_files = NULL;
            snaps[cnt].ready_nfiles = 0;
            cnt++;
        }
    }
    pthread_mutex_unlock(&g_mu);

    char qpath[520], tmp[540];
    queue_get_path(qpath, sizeof(qpath));
    snprintf(tmp, sizeof(tmp), "%.510s.tmp", qpath);

    pthread_mutex_lock(&g_queue_mu);
    if (cnt == 0) {
        (void)unlink(qpath);
        pthread_mutex_unlock(&g_queue_mu);
        free(snaps);
        return;
    }
    char qdir[520];
    snprintf(qdir, sizeof(qdir), "%s", qpath);
    char *slash = strrchr(qdir, '/');
    if (slash && slash > qdir) { *slash = '\0'; mkdir_p(qdir, 0700); }

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    bool ok = false;
    if (fd >= 0) {
        const char *hdr = "# korra-debridd queue v1\n";
        ok = write_all_fd(fd, hdr, strlen(hdr));
        char *line = malloc(6144);
        if (!line) ok = false;
        for (int i = 0; ok && i < cnt; i++) {
            const debrid_task_t *t = &snaps[i];
            char dest[512], name[256], orig[256], cid[128], dkey[80], ebtih[48], src[4096];
            history_clean_field(t->dest_dir, dest, sizeof(dest));
            history_clean_field(t->name, name, sizeof(name));
            history_clean_field(t->orig_file, orig, sizeof(orig));
            history_clean_field(t->cloud_id, cid, sizeof(cid));
            history_clean_field(t->dedup_key, dkey, sizeof(dkey));
            history_clean_field(t->extra_btih, ebtih, sizeof(ebtih));
            history_clean_field(t->source, src, sizeof(src));
            int ln = snprintf(line, 6144,
                "%d\t%d\t%s\t%s\t%d\t%llu\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                t->id, t->priority, g_provs[t->prov].id, t->kind, t->force ? 1 : 0,
                (unsigned long long)t->total_bytes,
                dest, name, orig, cid, dkey, ebtih, src);
            if (ln > 0 && ln < 6144) ok = write_all_fd(fd, line, (size_t)ln);
            else ok = false;
        }
        free(line);
        if (ok && fsync(fd) != 0) ok = false;
        if (close(fd) != 0) ok = false;
        if (ok) {
            if (rename(tmp, qpath) != 0) (void)unlink(tmp);
            else (void)chmod(qpath, 0600);
        } else {
            (void)unlink(tmp);
        }
    }
    pthread_mutex_unlock(&g_queue_mu);
    free(snaps);
}

static void queue_load(void) {
    char qpath[520];
    queue_get_path(qpath, sizeof(qpath));
    FILE *f = fopen(qpath, "r");
    if (!f) return;
    char *line = malloc(6144);
    if (!line) { fclose(f); return; }
    int restored = 0;
    time_t now = time(NULL);
    while (fgets(line, 6144, f)) {
        size_t ln = strlen(line);
        while (ln > 0 && (line[ln - 1] == '\n' || line[ln - 1] == '\r')) line[--ln] = '\0';
        if (!ln || line[0] == '#') continue;
        char *flds[13];
        flds[0] = line;
        bool ok_cols = true;
        for (int c = 1; c < 13; c++) {
            char *tab = strchr(flds[c - 1], '\t');
            if (!tab) { ok_cols = false; break; }
            *tab = '\0';
            flds[c] = tab + 1;
        }
        if (!ok_cols) continue;
        int id = atoi(flds[0]);
        int prio = atoi(flds[1]);
        int pi = find_prov(flds[2]);
        const char *kind = flds[3];
        bool force = (atoi(flds[4]) != 0);
        uint64_t total_b = strtoull(flds[5], NULL, 10);
        const char *dest = flds[6];
        const char *name = flds[7];
        const char *orig = flds[8];
        const char *cid = flds[9];
        const char *dkey = flds[10];
        const char *ebtih = flds[11];
        const char *src = flds[12];
        if (pi < 0) continue;
        if (strcmp(kind, "magnet") != 0 && strcmp(kind, "torrent") != 0 &&
            strcmp(kind, "nzb") != 0 && strcmp(kind, "url") != 0) continue;
        if (!src[0] && !cid[0]) continue;
        if (src[0] == '/' && !cid[0]) {
            struct stat st;
            if (stat(src, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        }
        pthread_mutex_lock(&g_mu);
        bool dup = false;
        if (dkey[0]) {
            for (int i = 0; i < MAX_TASKS; i++) {
                if (g_tasks[i].used && task_is_active(g_tasks[i].state) &&
                    g_tasks[i].dedup_key[0] && strcmp(g_tasks[i].dedup_key, dkey) == 0) {
                    dup = true;
                    break;
                }
            }
        }
        debrid_task_t *slot = NULL;
        if (!dup) {
            for (int i = 0; i < MAX_TASKS; i++) {
                if (!g_tasks[i].used) { slot = &g_tasks[i]; break; }
            }
        }
        if (slot) {
            memset(slot, 0, sizeof(*slot));
            slot->used = true;
            slot->id = (id > 0) ? id : g_next_task_id++;
            slot->priority = (prio > 0) ? prio : g_next_prio++;
            if (slot->id >= g_next_task_id) g_next_task_id = slot->id + 1;
            if (slot->priority >= g_next_prio) g_next_prio = slot->priority + 1;
            slot->prov = (prov_id_t)pi;
            slot->force = force;
            slot->total_bytes = total_b;
            snprintf(slot->kind, sizeof(slot->kind), "%.15s", kind);
            snprintf(slot->dest_dir, sizeof(slot->dest_dir), "%.511s",
                     (dest[0] && debrid_path_jailed(dest)) ? dest : g_cfg.download_dir);
            snprintf(slot->name, sizeof(slot->name), "%.255s", name[0] ? name : (cid[0] ? cid : "download"));
            snprintf(slot->orig_file, sizeof(slot->orig_file), "%.255s", orig);
            snprintf(slot->cloud_id, sizeof(slot->cloud_id), "%.127s", cid);
            snprintf(slot->dedup_key, sizeof(slot->dedup_key), "%.79s", dkey);
            snprintf(slot->extra_btih, sizeof(slot->extra_btih), "%.47s", ebtih);
            snprintf(slot->source, sizeof(slot->source), "%.4095s", src);
            if (slot->cloud_id[0]) {
                /* Already accepted in cloud: clear force so restart resumes .part instead of unlinking it */
                slot->force = false;
                slot->state = DT_CLOUD;
                snprintf(slot->cloud_state, sizeof(slot->cloud_state), "resuming");
            } else {
                slot->state = DT_QUEUED;
            }
            slot->next_poll_at = 0;
            slot->created_at = now;
            slot->updated_at = now;
            restored++;
        }
        pthread_mutex_unlock(&g_mu);
    }
    free(line);
    fclose(f);
    if (restored > 0) dlog("Restored %d pending task(s) from queue", restored);
}

/* ---- Provider Account Verification ---- */

static bool verify_provider_account(prov_id_t prov, char *info_out, size_t isz, char *err_out, size_t esz) {
    char key[256];
    pthread_mutex_lock(&g_mu);
    snprintf(key, sizeof(key), "%s", g_cfg.keys[prov]);
    pthread_mutex_unlock(&g_mu);
    if (!key[0]) {
        snprintf(err_out, esz, "no_api_key");
        return false;
    }

    char url[640], hdr[384] = "";
    const char *base = prov_base_url(prov);
    switch (prov) {
        case PROV_TORBOX:
            snprintf(url, sizeof(url), "%s/user/me", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        case PROV_REALDEBRID:
            snprintf(url, sizeof(url), "%s/user", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        case PROV_ALLDEBRID:
            snprintf(url, sizeof(url), "%s/user?agent=KorraOS", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        case PROV_PREMIUMIZE: {
            char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
            snprintf(url, sizeof(url), "%s/account/info?apikey=%s", base, ek);
            break;
        }
        case PROV_DEBRIDLINK:
            snprintf(url, sizeof(url), "%s/account/infos", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        case PROV_OFFCLOUD: {
            char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
            snprintf(url, sizeof(url), "%s/account/stats?key=%s", base, ek);
            break;
        }
        case PROV_EASYDEBRID:
            snprintf(url, sizeof(url), "%s/user/details", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        case PROV_PUTIO:
            snprintf(url, sizeof(url), "%s/account/info", base);
            snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
            break;
        default:
            snprintf(err_out, esz, "unsupported");
            return false;
    }

    dhttp_resp_t r;
    if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 65536, &r)) {
        snprintf(err_out, esz, "%s", r.error[0] ? r.error : "request_failed");
        dhttp_resp_free(&r);
        return false;
    }

    bool ok = (r.status >= 200 && r.status < 300 && r.body);
    if (ok && prov == PROV_TORBOX) {
        bool succ = false;
        if (!json_get_bool(r.body, "success", &succ) || !succ) ok = false;
    }
    if (ok && prov == PROV_ALLDEBRID) {
        char st[32] = "";
        if (json_get_str(r.body, "status", st, sizeof(st)) && strcmp(st, "success") != 0) ok = false;
    }
    if (ok && prov == PROV_PREMIUMIZE) {
        char st[32] = "";
        if (json_get_str(r.body, "status", st, sizeof(st)) && strcmp(st, "success") != 0) ok = false;
    }

    if (!ok) {
        char det[120] = "";
        if (r.body) {
            if (!json_get_str(r.body, "detail", det, sizeof(det)))
                if (!json_get_str(r.body, "message", det, sizeof(det)))
                    (void)json_get_str(r.body, "error", det, sizeof(det));
        }
        snprintf(err_out, esz, "HTTP %d%s%s", r.status, det[0] ? ": " : "", det);
        dhttp_resp_free(&r);
        return false;
    }

    char who[96] = "", exp[64] = "";
    double plan = -1;
    if (!json_get_str(r.body, "email", who, sizeof(who)))
        if (!json_get_str(r.body, "username", who, sizeof(who)))
            (void)json_get_str(r.body, "customer_id", who, sizeof(who));
    if (!json_get_str(r.body, "premium_expires_at", exp, sizeof(exp)))
        (void)json_get_str(r.body, "expiration", exp, sizeof(exp));
    (void)json_get_num(r.body, "plan", &plan);

    if (prov == PROV_TORBOX && plan >= 0) {
        const char *pn = (plan == 0) ? "Free" : (plan == 1) ? "Essential" : (plan == 2) ? "Pro" : (plan == 3) ? "Standard" : "Active";
        snprintf(info_out, isz, "%s (%s%s%.10s)", who[0] ? who : "TorBox OK", pn, exp[0] ? " · exp " : "", exp);
    } else {
        snprintf(info_out, isz, "%s%s%.16s", who[0] ? who : "API key valid", exp[0] ? " · " : "", exp);
    }
    dhttp_resp_free(&r);
    return true;
}

/* ---- Provider Submit, Poll & Link Resolution ---- */

static void discard_upload(const debrid_task_t *t) {
    if (t->source[0] != '/' || (strcmp(t->kind,"torrent") && strcmp(t->kind,"nzb"))) return;
    const char *base = strrchr(t->source, '/') + 1;
    if (!strncmp(base, ".upload-", 8) || !strncmp(base, ".korra-debrid-upload-", 21)) unlink(t->source);
}

static int submit_backoff(const debrid_task_t *t, const dhttp_resp_t *r, unsigned *max_out) {
    /* Transient HTTP overload / rate-limit explicitly rejected before acceptance: safe to retry. */
    if (r->status == 503 || r->status == 429) {
        static const int http_delays[4] = { 15, 30, 60, 120 };
        if (max_out) *max_out = 4;
        if (t->retries >= 4) return 0;
        return g_cfg.api_override[0] ? (1 << t->retries) : http_delays[t->retries];
    }
    /* Never replay a POST after other HTTP responses or uncertain delivery. */
    if (max_out) *max_out = 3;
    if (r->status || t->retries >= 3 ||
        (strcmp(r->error, "dns_failed") && strcmp(r->error, "connect_failed"))) return 0;
    return 2 << (2 * t->retries);
}

static bool is_generic_dl_name(const char *s) {
    if (!s) return true;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return true;
    if (strncasecmp(s, "NZB #", 5) == 0) return true;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '.')) len--;
    if (!len) return true;
    static const char *const bad[] = {
        "download", "download.nzb", "upload", "upload.nzb",
        "getnzb", "getnzb.nzb", "api", "api.php",
        "nzb", "file", "unnamed", NULL
    };
    for (int i = 0; bad[i]; i++) {
        if (strlen(bad[i]) == len && strncasecmp(s, bad[i], len) == 0) return true;
    }
    return false;
}

static void decode_xml_entities(const char *in, char *out, size_t osz) {
    if (!osz) return;
    size_t w = 0;
    for (const char *p = in ? in : ""; *p && w + 1 < osz; ) {
        if (*p == '&') {
            if (strncmp(p, "&amp;", 5) == 0) { out[w++] = '&'; p += 5; continue; }
            if (strncmp(p, "&quot;", 6) == 0) { out[w++] = '"'; p += 6; continue; }
            if (strncmp(p, "&apos;", 6) == 0) { out[w++] = '\''; p += 6; continue; }
            if (strncmp(p, "&lt;", 4) == 0) { out[w++] = '<'; p += 4; continue; }
            if (strncmp(p, "&gt;", 4) == 0) { out[w++] = '>'; p += 4; continue; }
            if (p[1] == '#') {
                char *semi = NULL;
                long code = (p[2] == 'x' || p[2] == 'X') ? strtol(p + 3, &semi, 16) : strtol(p + 2, &semi, 10);
                if (semi && *semi == ';' && (size_t)(semi - p) <= 10) {
                    if (code >= 0x20 && code <= 0x7E) out[w++] = (char)code;
                    else out[w++] = ' ';
                    p = semi + 1;
                    continue;
                }
            }
        }
        out[w++] = *p++;
    }
    out[w] = '\0';
}

static bool sanitize_nzb_title(const char *in, char *out, size_t osz) {
    if (!osz) return false;
    out[0] = '\0';
    if (!in || !in[0]) return false;
    const char *base = in;
    const char *s1 = strrchr(in, '/');
    const char *s2 = strrchr(in, '\\');
    if (s1 && (!s2 || s1 > s2)) base = s1 + 1;
    else if (s2) base = s2 + 1;
    char tmp[320];
    size_t w = 0;
    bool prev_sp = false;
    for (const unsigned char *p = (const unsigned char *)base; *p && w + 1 < sizeof(tmp); p++) {
        unsigned char c = *p;
        if (c < 0x20 || c == 0x7F || c == '/' || c == '\\' || c == '"' || c == '\'' ||
            c == '&' || c == '?' || c == ';' || c == '*' || c == ':' || c == '<' ||
            c == '>' || c == '|') {
            if (!prev_sp && w > 0) { tmp[w++] = ' '; prev_sp = true; }
        } else if (c == ' ') {
            if (!prev_sp && w > 0) { tmp[w++] = ' '; prev_sp = true; }
        } else {
            tmp[w++] = (char)c;
            prev_sp = false;
        }
    }
    tmp[w] = '\0';
    size_t len = strlen(tmp);
    while (len > 0 && (tmp[len - 1] == ' ' || tmp[len - 1] == '.' || tmp[len - 1] == '-' || tmp[len - 1] == '_')) {
        tmp[--len] = '\0';
    }
    if (len > 4 && strcasecmp(tmp + len - 4, ".nzb") == 0) {
        tmp[len - 4] = '\0';
        len -= 4;
    }
    size_t lead = 0;
    while (tmp[lead] == ' ' || tmp[lead] == '.' || tmp[lead] == '-' || tmp[lead] == '_') lead++;
    const char *res = tmp + lead;
    len = strlen(res);
    while (len > 0 && (res[len - 1] == ' ' || res[len - 1] == '.' || res[len - 1] == '-' || res[len - 1] == '_')) {
        ((char *)res)[--len] = '\0';
    }
    if (!res[0] || is_generic_dl_name(res)) return false;
    snprintf(out, osz, "%s", res);
    return true;
}

static bool extract_cd_nzb_name(const char *cd, char *out, size_t osz) {
    if (!osz) return false;
    out[0] = '\0';
    if (!cd || !cd[0]) return false;
    const char *p = strcasestr(cd, "filename*=");
    char raw[320] = "";
    if (p) {
        p += 10;
        while (*p == ' ' || *p == '"') p++;
        const char *q1 = strchr(p, '\'');
        const char *q2 = q1 ? strchr(q1 + 1, '\'') : NULL;
        const char *semi = strchr(p, ';');
        if (q2 && (!semi || q2 < semi)) p = q2 + 1;
        size_t w = 0;
        while (*p && *p != ';' && *p != '"' && w + 1 < sizeof(raw)) {
            if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                char hx[3] = { p[1], p[2], 0 };
                long v = strtol(hx, NULL, 16);
                raw[w++] = (v >= 0x20 && v != 0x7F) ? (char)v : ' ';
                p += 3;
            } else {
                raw[w++] = *p++;
            }
        }
        raw[w] = '\0';
        if (sanitize_nzb_title(raw, out, osz)) return true;
    }
    p = cd;
    while ((p = strcasestr(p, "filename=")) != NULL) {
        if (p > cd && (isalnum((unsigned char)p[-1]) || p[-1] == '*' || p[-1] == '-' || p[-1] == '_')) {
            p += 9;
            continue;
        }
        p += 9;
        while (*p == ' ') p++;
        bool quoted = (*p == '"');
        if (quoted) p++;
        size_t w = 0;
        while (*p && (quoted ? (*p != '"') : (*p != ';' && *p != ' ')) && w + 1 < sizeof(raw)) {
            if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                char hx[3] = { p[1], p[2], 0 };
                long v = strtol(hx, NULL, 16);
                raw[w++] = (v >= 0x20 && v != 0x7F) ? (char)v : ' ';
                p += 3;
            } else {
                raw[w++] = *p++;
            }
        }
        raw[w] = '\0';
        if (sanitize_nzb_title(raw, out, osz)) return true;
    }
    return false;
}

static void strip_usenet_part_suffix(char *s) {
    size_t len = strlen(s);
    if (len > 5 && strcasecmp(s + len - 5, ".par2") == 0) {
        s[len - 5] = '\0';
        len -= 5;
        char *vol = strcasestr(s, ".vol");
        if (vol && vol > s + 2) {
            const char *vp = vol + 4;
            if (isdigit((unsigned char)*vp)) {
                while (isdigit((unsigned char)*vp)) vp++;
                if (*vp == '+' && isdigit((unsigned char)vp[1])) {
                    while (isdigit((unsigned char)vp[1])) vp++;
                    if (vp[1] == '\0') { *vol = '\0'; len = (size_t)(vol - s); }
                }
            }
        }
    }
    if (len > 4 && strcasecmp(s + len - 4, ".rar") == 0) {
        char *pt = strcasestr(s, ".part");
        if (pt && pt > s + 2) {
            const char *pp = pt + 5;
            size_t dg = 0;
            while (isdigit((unsigned char)pp[dg])) dg++;
            if (dg > 0 && strcasecmp(pp + dg, ".rar") == 0) *pt = '\0';
        }
    }
}

static bool extract_nzb_xml_name(const char *xml, size_t len, char *out, size_t osz) {
    if (!osz) return false;
    out[0] = '\0';
    if (!xml || len == 0) return false;
    size_t slen = len < 65536 ? len : 65536;
    char *buf = malloc(slen + 1);
    if (!buf) return false;
    memcpy(buf, xml, slen);
    buf[slen] = '\0';

    /* Priority 1: <meta type="title">...</meta> */
    const char *p = buf;
    while ((p = strcasestr(p, "<meta")) != NULL) {
        const char *gt = strchr(p, '>');
        if (!gt) break;
        const char *tp = strcasestr(p, "type=\"title\"");
        if (!tp || tp > gt) tp = strcasestr(p, "type='title'");
        if (tp && tp < gt) {
            const char *end = strcasestr(gt + 1, "</meta>");
            if (end && end > gt + 1) {
                size_t tl = (size_t)(end - (gt + 1));
                if (tl >= 320) tl = 319;
                char raw[320], dec[320];
                memcpy(raw, gt + 1, tl);
                raw[tl] = '\0';
                decode_xml_entities(raw, dec, sizeof(dec));
                if (sanitize_nzb_title(dec, out, osz)) { free(buf); return true; }
            }
        }
        p = gt + 1;
    }

    /* Priority 2: First <file ... subject="..."> */
    p = strcasestr(buf, "<file");
    if (p) {
        const char *gt = strchr(p, '>');
        if (gt) {
            const char *sp = strcasestr(p, "subject=");
            if (sp && sp < gt) {
                sp += 8;
                char qch = (*sp == '"' || *sp == '\'') ? *sp++ : '\0';
                const char *se = sp;
                while (se < gt && (qch ? (*se != qch) : !isspace((unsigned char)*se))) se++;
                size_t tl = (size_t)(se - sp);
                if (tl > 0) {
                    if (tl >= 384) tl = 383;
                    char raw[384], dec[384];
                    memcpy(raw, sp, tl);
                    raw[tl] = '\0';
                    decode_xml_entities(raw, dec, sizeof(dec));
                    char *yenc = strcasestr(dec, " yenc");
                    if (yenc) *yenc = '\0';
                    size_t dl = strlen(dec);
                    while (dl > 0 && dec[dl - 1] == ' ') dec[--dl] = '\0';
                    if (dl > 4 && (dec[dl - 1] == ')' || dec[dl - 1] == ']')) {
                        char op = dec[dl - 1] == ')' ? '(' : '[';
                        char *lp = strrchr(dec, op);
                        if (lp && lp > dec) {
                            const char *c = lp + 1;
                            bool has_l = false, has_r = false;
                            while (isdigit((unsigned char)*c)) { has_l = true; c++; }
                            if (has_l && *c == '/') {
                                c++;
                                while (isdigit((unsigned char)*c)) { has_r = true; c++; }
                                if (has_r && c == dec + dl - 1) *lp = '\0';
                            }
                        }
                    }
                    char *q1 = strchr(dec, '"');
                    char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                    if (q1 && q2 && (size_t)(q2 - q1 - 1) >= 4) {
                        char qsub[320];
                        size_t ql = (size_t)(q2 - q1 - 1);
                        if (ql >= sizeof(qsub)) ql = sizeof(qsub) - 1;
                        memcpy(qsub, q1 + 1, ql);
                        qsub[ql] = '\0';
                        strip_usenet_part_suffix(qsub);
                        if (sanitize_nzb_title(qsub, out, osz)) { free(buf); return true; }
                    }
                    if (sanitize_nzb_title(dec, out, osz)) { free(buf); return true; }
                }
            }
        }
    }
    free(buf);
    return false;
}

static bool submit_task_to_cloud(debrid_task_t *t, const char *key, char *err, size_t esz, int *delay, unsigned *retry_max) {
    if (retry_max) *retry_max = 3;
    const char *base = prov_base_url(t->prov);
    char url[640], hdr[384] = "";
    bool is_nzb = (strcmp(t->kind, "nzb") == 0);
    bool is_web = (strcmp(t->kind, "url") == 0);
    bool is_file = (strcmp(t->kind, "torrent") == 0 || (is_nzb && t->source[0] == '/'));

    if (is_nzb && !g_provs[t->prov].nzb) {
        snprintf(err, esz, "%s does not support NZB (use TorBox, Premiumize, or Offcloud)", g_provs[t->prov].name);
        return false;
    }

    size_t flen = 0;
    uint8_t *fdata = NULL;
    if (is_file) {
        fdata = read_entire_file(t->source, 64 * 1024 * 1024, &flen);
        if (!fdata) { snprintf(err, esz, "upload_file_missing"); return false; }
    } else if (is_nzb) {
        /* Fetch signed links verbatim. Only sign a keyless grab at the exact configured API. */
        char fetch_url[1024];
        if (!sr_url(t->source) || strlen(t->source) >= sizeof(fetch_url)) {
            snprintf(err, esz, "invalid_nzb_url");
            return false;
        }
        strcpy(fetch_url, t->source);
        if (g_search) {
            pthread_mutex_lock(&g_search->mu);
            for (int si = 0; si < g_search->nidx; si++) {
                const search_indexer_t *ix = &g_search->idx[si];
                size_t bl = strlen(ix->url);
                if (strcmp(ix->type, "newznab") || !ix->key[0] || !bl || strncmp(fetch_url, ix->url, bl)) continue;
                const char *q = fetch_url + bl;
                if (*q != (strchr(ix->url, '?') ? '&' : '?') ||
                    (strncmp(q+1, "t=nzb&id=", 9) && strncmp(q+1, "t=get&id=", 9)) ||
                    !q[10] || strpbrk(q+10, "&?#")) continue;
                char encoded[3 * sizeof(ix->key) + 1];
                dhttp_url_encode(ix->key, encoded, sizeof(encoded));
                size_t fl = strlen(fetch_url);
                if (fl + 8 + strlen(encoded) >= sizeof(fetch_url)) fetch_url[0] = 0;
                else { strcat(fetch_url, "&apikey="); strcat(fetch_url, encoded); }
                break;
            }
            pthread_mutex_unlock(&g_search->mu);
        }
        dhttp_resp_t fr;
        if (!dhttp_request("GET", fetch_url, NULL, NULL, NULL, 0, 8 * 1024 * 1024, &fr)) {
            *delay = submit_backoff(t, &fr, retry_max);
            snprintf(err, esz, "nzb_fetch_failed: %s", fr.error[0] ? fr.error : "request_failed");
            dhttp_resp_free(&fr);
            return false;
        }
        if (fr.status < 200 || fr.status >= 300 || !fr.body || fr.body_len == 0) {
            if (fr.status == 503 || fr.status == 429) *delay = submit_backoff(t, &fr, retry_max);
            snprintf(err, esz, "nzb_fetch_failed http=%d", fr.status);
            dhttp_resp_free(&fr);
            return false;
        }
        /* HTTP 200 can also carry a login page, quota error or truncated XML. */
        const char *root = strstr(fr.body, "<nzb");
        if (!root || !(root[4] == '>' || isspace((unsigned char)root[4])) ||
            !strstr(root, "<file") || !strstr(root, "</nzb>") || memchr(fr.body, 0, fr.body_len)) {
            snprintf(err, esz, "nzb_invalid_response");
            dhttp_resp_free(&fr);
            return false;
        }
        fdata = (uint8_t *)fr.body;
        flen = fr.body_len;
        /* Never use a URL tail as a multipart filename: .nzb&i=...&r=... leaks tokens and fails extension checks. */
        char clean_nzb[250] = "";
        if (!sanitize_nzb_title(t->orig_file, clean_nzb, sizeof(clean_nzb)))
            if (!extract_cd_nzb_name(fr.content_disp, clean_nzb, sizeof(clean_nzb)))
                (void)extract_nzb_xml_name(fr.body, fr.body_len, clean_nzb, sizeof(clean_nzb));
        if (clean_nzb[0]) {
            snprintf(t->orig_file, sizeof(t->orig_file), "%.250s.nzb", clean_nzb);
            if (is_generic_dl_name(t->name))
                snprintf(t->name, sizeof(t->name), "%.255s", clean_nzb);
        } else {
            strcpy(t->orig_file, "download.nzb");
        }
        is_file = true;
    }

    dhttp_resp_t r;
    memset(&r, 0, sizeof(r));
    bool req_ok = false;
    const char *bnd = "----KorraDebridBoundary7f9a";
    char mp_ct[96];
    snprintf(mp_ct, sizeof(mp_ct), "multipart/form-data; boundary=%s", bnd);

    if (t->prov == PROV_TORBOX) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (is_nzb) {
            snprintf(url, sizeof(url), "%s/usenet/createusenetdownload", base);
            char tb_name[256] = "";
            if (!sanitize_nzb_title(t->name, tb_name, sizeof(tb_name)))
                (void)sanitize_nzb_title(t->orig_file, tb_name, sizeof(tb_name));
            size_t mlen = 0;
            uint8_t *mp;
            if (is_file) {
                dhttp_form_field_t flds[2] = { { "post_processing", "-1" }, { "name", tb_name } };
                mp = dhttp_build_multipart(bnd, flds, tb_name[0] ? 2 : 1, "file",
                                           t->orig_file[0] ? t->orig_file : "upload.nzb", fdata, flen, &mlen);
            } else {
                dhttp_form_field_t flds[2] = { { "post_processing", "-1" }, { "link", t->source } };
                mp = dhttp_build_multipart(bnd, flds, 2, NULL, NULL, NULL, 0, &mlen);
            }
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else if (is_web) {
            snprintf(url, sizeof(url), "%s/webdl/createwebdownload", base);
            dhttp_form_field_t flds[1] = { { "link", t->source } };
            size_t mlen = 0;
            uint8_t *mp = dhttp_build_multipart(bnd, flds, 1, NULL, NULL, NULL, 0, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else {
            snprintf(url, sizeof(url), "%s/torrents/createtorrent", base);
            dhttp_form_field_t flds[3] = { { "seed", "1" }, { "allow_zip", "false" }, { "magnet", t->source } };
            size_t mlen = 0;
            uint8_t *mp = is_file
                ? dhttp_build_multipart(bnd, flds, 2, "file", t->orig_file[0] ? t->orig_file : "upload.torrent", fdata, flen, &mlen)
                : dhttp_build_multipart(bnd, flds, 3, NULL, NULL, NULL, 0, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            bool succ = false;
            if (json_get_bool(r.body, "success", &succ) && succ) {
                if (is_nzb) json_get_id_str(r.body, "usenetdownload_id", t->cloud_id, sizeof(t->cloud_id));
                if (is_web) json_get_id_str(r.body, "webdownload_id", t->cloud_id, sizeof(t->cloud_id));
                if (is_web && !t->cloud_id[0]) json_get_id_str(r.body, "webdl_id", t->cloud_id, sizeof(t->cloud_id));
                if (!t->cloud_id[0]) json_get_id_str(r.body, "torrent_id", t->cloud_id, sizeof(t->cloud_id));
                if (!t->cloud_id[0]) json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id));
            }
        }
    } else if (t->prov == PROV_REALDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (is_web) {
            snprintf(t->cloud_id, sizeof(t->cloud_id), "instant_url");
            free(fdata);
            return true;
        }
        if (is_file) {
            snprintf(url, sizeof(url), "%s/torrents/addTorrent", base);
            req_ok = dhttp_request("PUT", url, hdr, "application/octet-stream", fdata, flen, 65536, &r);
        } else {
            snprintf(url, sizeof(url), "%s/torrents/addMagnet", base);
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "magnet=%s", enc);
            if (fl > 0) req_ok = dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            if (json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id))) {
                /* Select all files immediately */
                char surl[512];
                snprintf(surl, sizeof(surl), "%s/torrents/selectFiles/%s", base, t->cloud_id);
                dhttp_resp_t sr;
                if (dhttp_request("POST", surl, hdr, "application/x-www-form-urlencoded", "files=all", 9, 16384, &sr))
                    dhttp_resp_free(&sr);
            }
        }
    } else if (t->prov == PROV_ALLDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (is_web) {
            snprintf(t->cloud_id, sizeof(t->cloud_id), "instant_url");
            free(fdata);
            return true;
        }
        if (is_file) {
            snprintf(url, sizeof(url), "%s/magnet/upload/file?agent=KorraOS", base);
            size_t mlen = 0;
            uint8_t *mp = dhttp_build_multipart(bnd, NULL, 0, "files[]", t->orig_file[0] ? t->orig_file : "upload.torrent", fdata, flen, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else {
            snprintf(url, sizeof(url), "%s/magnet/upload?agent=KorraOS", base);
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "magnets[]=%s", enc);
            if (fl > 0) req_ok = dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id));
        }
    } else if (t->prov == PROV_PREMIUMIZE) {
        char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
        snprintf(url, sizeof(url), "%s/transfer/create?apikey=%s", base, ek);
        if (is_file) {
            size_t mlen = 0;
            uint8_t *mp = dhttp_build_multipart(bnd, NULL, 0, "file", t->orig_file[0] ? t->orig_file : (is_nzb ? "upload.nzb" : "upload.torrent"), fdata, flen, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, NULL, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else {
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "src=%s", enc);
            if (fl > 0) req_ok = dhttp_request("POST", url, NULL, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id));
        }
    } else if (t->prov == PROV_DEBRIDLINK) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (is_web) {
            snprintf(t->cloud_id, sizeof(t->cloud_id), "instant_url");
            free(fdata);
            return true;
        }
        snprintf(url, sizeof(url), "%s/seedbox/add", base);
        if (is_file) {
            size_t mlen = 0;
            uint8_t *mp = dhttp_build_multipart(bnd, NULL, 0, "file", t->orig_file[0] ? t->orig_file : "upload.torrent", fdata, flen, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else {
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "url=%s&async=true", enc);
            if (fl > 0) req_ok = dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id));
        }
    } else if (t->prov == PROV_OFFCLOUD) {
        char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
        snprintf(url, sizeof(url), "%s/cloud?key=%s", base, ek);
        char enc[2048], form[2100];
        dhttp_url_encode(t->source, enc, sizeof(enc));
        int fl = snprintf(form, sizeof(form), "url=%s", enc);
        if (fl > 0) req_ok = dhttp_request("POST", url, NULL, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            json_get_id_str(r.body, "requestId", t->cloud_id, sizeof(t->cloud_id));
        }
    } else if (t->prov == PROV_EASYDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        snprintf(url, sizeof(url), "%s/link/generate", base);
        char esrc[2048], jbody[2200];
        json_esc(t->source, esrc, sizeof(esrc));
        int jl = snprintf(jbody, sizeof(jbody), "{\"url\":\"%s\"}", esrc);
        if (jl > 0) req_ok = dhttp_request("POST", url, hdr, "application/json", jbody, (size_t)jl, 131072, &r);
        if (req_ok && r.status >= 200 && r.status < 300 && r.body && strstr(r.body, "\"url\"")) {
            snprintf(t->cloud_id, sizeof(t->cloud_id), "instant");
        }
    } else if (t->prov == PROV_PUTIO) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (is_file) {
            snprintf(url, sizeof(url), "%s/files/upload", base);
            size_t mlen = 0;
            uint8_t *mp = dhttp_build_multipart(bnd, NULL, 0, "file", t->orig_file[0] ? t->orig_file : "upload.torrent", fdata, flen, &mlen);
            if (mp) { req_ok = dhttp_request("POST", url, hdr, mp_ct, mp, mlen, 65536, &r); free(mp); }
        } else {
            snprintf(url, sizeof(url), "%s/transfers/add", base);
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "url=%s", enc);
            if (fl > 0) req_ok = dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r);
        }
        if (req_ok && r.status >= 200 && r.status < 300 && r.body) {
            json_get_id_str(r.body, "id", t->cloud_id, sizeof(t->cloud_id));
        }
    }

    free(fdata);
    if (!req_ok || !t->cloud_id[0]) *delay = submit_backoff(t, &r, retry_max);
    if (!*delay && is_file) discard_upload(t);

    if (!req_ok) {
        snprintf(err, esz, "%s", r.error[0] ? r.error : "submit_failed");
        dhttp_resp_free(&r);
        return false;
    }
    if (!t->cloud_id[0]) {
        char det[120] = "";
        if (r.body) {
            if (!json_get_str(r.body, "detail", det, sizeof(det)))
                if (!json_get_str(r.body, "message", det, sizeof(det)))
                    (void)json_get_str(r.body, "error", det, sizeof(det));
        }
        snprintf(err, esz, "HTTP %d%s%s", r.status, det[0] ? ": " : "", det);
        dhttp_resp_free(&r);
        return false;
    }
    dhttp_resp_free(&r);
    return true;
}

/* Parse TorBox "files":[{ "id":..., "short_name":..., "name":..., "size":... }, ...] */
static size_t parse_torbox_files(const char *json, cloud_file_t *out, size_t max_out) {
    const char *fp = json_find_key(json, "files");
    if (!fp || *fp != '[') return 0;
    size_t cnt = 0;
    const char *p = fp + 1;
    while (*p && *p != ']' && cnt < max_out) {
        const char *obj = strchr(p, '{');
        if (!obj) break;
        const char *end = strchr(obj, '}');
        if (!end) break;
        size_t olen = (size_t)(end - obj) + 1;
        char *sub = malloc(olen + 1);
        if (!sub) break;
        memcpy(sub, obj, olen); sub[olen] = '\0';
        cloud_file_t *cf = &out[cnt];
        memset(cf, 0, sizeof(*cf));
        if (json_get_id_str(sub, "id", cf->id, sizeof(cf->id))) {
            char full_nm[384] = "", short_nm[256] = "";
            (void)json_get_str(sub, "name", full_nm, sizeof(full_nm));
            (void)json_get_str(sub, "short_name", short_nm, sizeof(short_nm));
            if (full_nm[0] && strchr(full_nm, '/') != NULL)
                snprintf(cf->name, sizeof(cf->name), "%s", full_nm);
            else if (short_nm[0])
                snprintf(cf->name, sizeof(cf->name), "%s", short_nm);
            else if (full_nm[0])
                snprintf(cf->name, sizeof(cf->name), "%s", full_nm);
            double sz = 0;
            if (json_get_num(sub, "size", &sz) && sz > 0) cf->size = (uint64_t)sz;
            if (!cf->name[0]) snprintf(cf->name, sizeof(cf->name), "file_%s.bin", cf->id);
            cnt++;
        }
        free(sub);
        p = end + 1;
    }
    return cnt;
}

/* Parse JSON string array ["url1", "url2", ...] */
static size_t parse_string_array(const char *json, const char *key, cloud_file_t *out, size_t max_out) {
    const char *ap = json_find_key(json, key);
    if (!ap || *ap != '[') return 0;
    size_t cnt = 0;
    const char *p = ap + 1;
    while (*p && *p != ']' && cnt < max_out) {
        while (*p && *p != '"' && *p != ']') p++;
        if (*p != '"') break;
        p++;
        size_t w = 0;
        cloud_file_t *cf = &out[cnt];
        memset(cf, 0, sizeof(*cf));
        while (*p && *p != '"' && w + 1 < sizeof(cf->dl_url)) {
            if (*p == '\\' && p[1]) { p++; cf->dl_url[w++] = *p++; }
            else cf->dl_url[w++] = *p++;
        }
        cf->dl_url[w] = '\0';
        if (*p == '"') p++;
        if (cf->dl_url[0]) cnt++;
    }
    return cnt;
}

/* Poll cloud status; returns: 0=still downloading in cloud, 1=ready with files[], -1=error */
static int poll_cloud_task(debrid_task_t *t, const char *key, cloud_file_t *files, size_t *nfiles, char *err, size_t esz) {
    *nfiles = 0;
    const char *base = prov_base_url(t->prov);
    char url[640], hdr[384] = "";
    bool is_nzb = (strcmp(t->kind, "nzb") == 0);
    bool is_web = (strcmp(t->kind, "url") == 0);
    dhttp_resp_t r;

    if (t->prov == PROV_TORBOX) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        const char *tb_ep = is_nzb ? "usenet" : (is_web ? "webdl" : "torrents");
        snprintf(url, sizeof(url), "%s/%s/mylist?id=%s&bypass_cache=true",
                 base, tb_ep, t->cloud_id);
        if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 2 * 1024 * 1024, &r)) {
            snprintf(err, esz, "%s", r.error); dhttp_resp_free(&r); return 0; /* transient */
        }
        if (r.status < 200 || r.status >= 300 || !r.body) {
            snprintf(err, esz, "poll_http_%d", r.status); dhttp_resp_free(&r); return 0;
        }
        char nm[256] = "", dst[160] = "", thash[64] = "";
        double prog = 0, sz = 0;
        bool dl_present = false, dl_fin = false;
        if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0] &&
            (!is_generic_dl_name(nm) || is_generic_dl_name(t->name))) {
            snprintf(t->name, sizeof(t->name), "%s", nm);
        }
        if (!is_nzb && !is_web && json_get_str(r.body, "hash", thash, sizeof(thash)) &&
            strlen(thash) == 40 && is_hex_str(thash, 40)) {
            memcpy(t->extra_btih, "btih:", 5);
            for (int hi = 0; hi < 40; hi++) t->extra_btih[5 + hi] = (char)tolower((unsigned char)thash[hi]);
            t->extra_btih[45] = '\0';
        }
        if (json_get_str(r.body, "download_state", dst, sizeof(dst))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", dst);
        if (json_get_num(r.body, "progress", &prog)) {
            if (prog <= 1.0 && prog >= 0.0) prog *= 100.0;
            t->cloud_pct = (int)(prog + 0.5);
            if (t->cloud_pct > 100) t->cloud_pct = 100;
        }
        if (json_get_num(r.body, "size", &sz) && sz > 0) t->total_bytes = (uint64_t)sz;
        (void)json_get_bool(r.body, "download_present", &dl_present);
        (void)json_get_bool(r.body, "download_finished", &dl_fin);

        if (strncasecmp(dst, "error", 5) == 0 || strncasecmp(dst, "failed", 6) == 0) {
            dhttp_resp_free(&r);
            if (strchr(dst, '(') == NULL && !g_stop) {
                for (int w = 0; w < 20 && !g_stop; w++) usleep(100000);
                if (!g_stop) {
                    dhttp_resp_t r2;
                    if (dhttp_request("GET", url, hdr, NULL, NULL, 0, 2 * 1024 * 1024, &r2)) {
                        if (r2.status >= 200 && r2.status < 300 && r2.body) {
                            char dst2[160] = "";
                            if (json_get_str(r2.body, "download_state", dst2, sizeof(dst2)) &&
                                dst2[0] && (strchr(dst2, '(') != NULL || strlen(dst2) > strlen(dst))) {
                                snprintf(dst, sizeof(dst), "%s", dst2);
                                snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", dst2);
                            }
                        }
                        dhttp_resp_free(&r2);
                    }
                }
            }
            const char *open_p = NULL;
            if (strncasecmp(dst, "failed (", 8) == 0) open_p = dst + 8;
            else if (strncasecmp(dst, "error (", 7) == 0) open_p = dst + 7;
            if (open_p) {
                char inner[160];
                snprintf(inner, sizeof(inner), "%s", open_p);
                size_t il = strlen(inner);
                while (il > 0 && (inner[il - 1] == ' ' || inner[il - 1] == '\t')) inner[--il] = '\0';
                if (il > 0 && inner[il - 1] == ')') inner[--il] = '\0';
                snprintf(err, esz, "%.159s", inner[0] ? inner : dst);
            } else if (strcasecmp(dst, "failed") == 0 && is_nzb) {
                snprintf(err, esz, "Usenet download failed on TorBox (incomplete / DMCA / unpack error)");
            } else {
                snprintf(err, esz, "%.159s", dst);
            }
            return -1;
        }
        if (dl_present || dl_fin || t->cloud_pct >= 100 || strcasecmp(dst, "cached") == 0 || strcasecmp(dst, "completed") == 0) {
            size_t cnt = parse_torbox_files(r.body, files, MAX_CLOUD_FILES);
            dhttp_resp_free(&r);
            if (!dl_present || cnt == 0) {
                /* TorBox marks download_finished=true slightly before CDN sync populates download_present & files[] */
                snprintf(t->cloud_state, sizeof(t->cloud_state), "finalizing");
                return 0;
            }
            /* Resolve TorBox CDN URLs lazily per file inside download_cloud_files() */
            if (is_generic_dl_name(t->name)) {
                int best = -1;
                uint64_t best_sz = 0;
                bool best_ng = false;
                for (size_t fi = 0; fi < cnt; fi++) {
                    const char *leaf = strrchr(files[fi].name, '/');
                    leaf = leaf ? (leaf + 1) : files[fi].name;
                    if (!leaf[0]) continue;
                    bool ng = !is_generic_dl_name(leaf);
                    if (best < 0 || (ng && !best_ng) || (ng == best_ng && files[fi].size > best_sz)) {
                        best = (int)fi;
                        best_sz = files[fi].size;
                        best_ng = ng;
                    }
                }
                if (best >= 0) {
                    const char *leaf = strrchr(files[best].name, '/');
                    leaf = leaf ? (leaf + 1) : files[best].name;
                    if (leaf[0]) snprintf(t->name, sizeof(t->name), "%.255s", leaf);
                }
            }
            *nfiles = cnt;
            return 1;
        }
        dhttp_resp_free(&r);
        return 0;
    }

    if (t->prov == PROV_REALDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (strcmp(t->cloud_id, "instant_url") == 0) {
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "link=%s", enc);
            snprintf(url, sizeof(url), "%s/unrestrict/link", base);
            if (fl <= 0 || !dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 32768, &r)) {
                snprintf(err, esz, "rd_unrestrict_net_err"); dhttp_resp_free(&r); return -1;
            }
            bool ok = (r.status >= 200 && r.status < 300 && r.body &&
                       json_get_str(r.body, "download", files[0].dl_url, sizeof(files[0].dl_url)) &&
                       files[0].dl_url[0]);
            if (ok) {
                (void)json_get_str(r.body, "filename", files[0].name, sizeof(files[0].name));
                if (files[0].name[0]) snprintf(t->name, sizeof(t->name), "%.255s", files[0].name);
                double fsz = 0;
                if (json_get_num(r.body, "filesize", &fsz) && fsz > 0) files[0].size = (uint64_t)fsz;
                if (!files[0].name[0]) snprintf(files[0].name, sizeof(files[0].name), "file_1.bin");
                dhttp_resp_free(&r);
                *nfiles = 1;
                return 1;
            }
            snprintf(err, esz, "rd_unrestrict_http_%d", r.status);
            dhttp_resp_free(&r);
            return -1;
        }
        snprintf(url, sizeof(url), "%s/torrents/info/%s", base, t->cloud_id);
        if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 262144, &r)) { dhttp_resp_free(&r); return 0; }
        if (r.status < 200 || r.status >= 300 || !r.body) { dhttp_resp_free(&r); return 0; }
        char nm[256] = "", st[64] = "";
        double prog = 0, sz = 0;
        if (json_get_str(r.body, "filename", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
        if (json_get_str(r.body, "status", st, sizeof(st))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", st);
        if (json_get_num(r.body, "progress", &prog)) t->cloud_pct = (int)(prog + 0.5);
        if (json_get_num(r.body, "bytes", &sz) && sz > 0) t->total_bytes = (uint64_t)sz;
        if (strcmp(st, "error") == 0 || strcmp(st, "magnet_error") == 0 || strcmp(st, "dead") == 0 || strcmp(st, "virus") == 0) {
            snprintf(err, esz, "rd_%s", st); dhttp_resp_free(&r); return -1;
        }
        if (strcmp(st, "downloaded") == 0) {
            cloud_file_t *links = calloc(MAX_CLOUD_FILES, sizeof(cloud_file_t));
            if (!links) { dhttp_resp_free(&r); snprintf(err, esz, "oom"); return -1; }
            size_t lcnt = parse_string_array(r.body, "links", links, MAX_CLOUD_FILES);
            dhttp_resp_free(&r);
            size_t ready_cnt = 0;
            for (size_t i = 0; i < lcnt; i++) {
                char enc[1200], form[1300], uurl[512];
                dhttp_url_encode(links[i].dl_url, enc, sizeof(enc));
                int fl = snprintf(form, sizeof(form), "link=%s", enc);
                snprintf(uurl, sizeof(uurl), "%s/unrestrict/link", base);
                dhttp_resp_t ur;
                if (fl > 0 && dhttp_request("POST", uurl, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 32768, &ur)) {
                    if (ur.status >= 200 && ur.status < 300 && ur.body &&
                        json_get_str(ur.body, "download", files[ready_cnt].dl_url, sizeof(files[ready_cnt].dl_url))) {
                        (void)json_get_str(ur.body, "filename", files[ready_cnt].name, sizeof(files[ready_cnt].name));
                        double fsz = 0;
                        if (json_get_num(ur.body, "filesize", &fsz) && fsz > 0) files[ready_cnt].size = (uint64_t)fsz;
                        if (!files[ready_cnt].name[0]) snprintf(files[ready_cnt].name, sizeof(files[ready_cnt].name), "file_%zu.bin", ready_cnt + 1);
                        ready_cnt++;
                    }
                    dhttp_resp_free(&ur);
                }
            }
            free(links);
            if (ready_cnt == 0) { snprintf(err, esz, "rd_unrestrict_failed"); return -1; }
            *nfiles = ready_cnt;
            return 1;
        }
        dhttp_resp_free(&r);
        return 0;
    }

    if (t->prov == PROV_ALLDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (strcmp(t->cloud_id, "instant_url") == 0) {
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "link=%s", enc);
            snprintf(url, sizeof(url), "%s/link/unlock?agent=KorraOS", base);
            if (fl <= 0 || !dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 32768, &r)) {
                snprintf(err, esz, "ad_unlock_net_err"); dhttp_resp_free(&r); return -1;
            }
            bool ok = (r.status >= 200 && r.status < 300 && r.body &&
                       json_get_str(r.body, "link", files[0].dl_url, sizeof(files[0].dl_url)) &&
                       files[0].dl_url[0]);
            if (ok) {
                (void)json_get_str(r.body, "filename", files[0].name, sizeof(files[0].name));
                if (files[0].name[0]) snprintf(t->name, sizeof(t->name), "%.255s", files[0].name);
                double fsz = 0;
                if (json_get_num(r.body, "filesize", &fsz) && fsz > 0) files[0].size = (uint64_t)fsz;
                if (!files[0].name[0]) snprintf(files[0].name, sizeof(files[0].name), "file_1.bin");
                dhttp_resp_free(&r);
                *nfiles = 1;
                return 1;
            }
            snprintf(err, esz, "ad_unlock_http_%d", r.status);
            dhttp_resp_free(&r);
            return -1;
        }
        snprintf(url, sizeof(url), "%s/magnet/status?agent=KorraOS&id=%s", base, t->cloud_id);
        if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 262144, &r)) { dhttp_resp_free(&r); return 0; }
        if (r.status < 200 || r.status >= 300 || !r.body) { dhttp_resp_free(&r); return 0; }
        char nm[256] = "", st[64] = "";
        double sc = 0, dl = 0, sz = 0;
        if (json_get_str(r.body, "filename", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
        if (json_get_str(r.body, "status", st, sizeof(st))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", st);
        (void)json_get_num(r.body, "statusCode", &sc);
        if (json_get_num(r.body, "size", &sz) && sz > 0) t->total_bytes = (uint64_t)sz;
        if (json_get_num(r.body, "downloaded", &dl) && sz > 0) t->cloud_pct = (int)((dl * 100.0) / sz);
        if ((int)sc >= 5) { snprintf(err, esz, "ad_status_%d", (int)sc); dhttp_resp_free(&r); return -1; }
        if ((int)sc == 4) {
            /* Extract link fields inside "links":[{ "link":"...", "filename":"...", "size":... }] */
            const char *lp = json_find_key(r.body, "links");
            size_t ready_cnt = 0;
            if (lp && *lp == '[') {
                const char *p = lp + 1;
                while (*p && *p != ']' && ready_cnt < MAX_CLOUD_FILES) {
                    const char *o = strchr(p, '{'), *e = o ? strchr(o, '}') : NULL;
                    if (!o || !e) break;
                    size_t ol = (size_t)(e - o) + 1;
                    char *sub = malloc(ol + 1);
                    if (!sub) break;
                    memcpy(sub, o, ol); sub[ol] = '\0';
                    char raw_link[1024] = "";
                    if (json_get_str(sub, "link", raw_link, sizeof(raw_link)) && raw_link[0]) {
                        char enc[1200], uurl[1600];
                        dhttp_url_encode(raw_link, enc, sizeof(enc));
                        snprintf(uurl, sizeof(uurl), "%s/link/unlock?agent=KorraOS&link=%s", base, enc);
                        dhttp_resp_t ur;
                        if (dhttp_request("GET", uurl, hdr, NULL, NULL, 0, 32768, &ur)) {
                            if (ur.status >= 200 && ur.status < 300 && ur.body &&
                                json_get_str(ur.body, "link", files[ready_cnt].dl_url, sizeof(files[ready_cnt].dl_url))) {
                                (void)json_get_str(ur.body, "filename", files[ready_cnt].name, sizeof(files[ready_cnt].name));
                                double fsz = 0;
                                if (json_get_num(ur.body, "filesize", &fsz) && fsz > 0) files[ready_cnt].size = (uint64_t)fsz;
                                ready_cnt++;
                            }
                            dhttp_resp_free(&ur);
                        }
                    }
                    free(sub);
                    p = e + 1;
                }
            }
            dhttp_resp_free(&r);
            if (ready_cnt == 0) { snprintf(err, esz, "ad_unlock_failed"); return -1; }
            *nfiles = ready_cnt;
            return 1;
        }
        dhttp_resp_free(&r);
        return 0;
    }

    if (t->prov == PROV_PREMIUMIZE) {
        char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
        snprintf(url, sizeof(url), "%s/transfer/list?apikey=%s", base, ek);
        if (!dhttp_request("GET", url, NULL, NULL, NULL, 0, 262144, &r)) { dhttp_resp_free(&r); return 0; }
        if (r.status < 200 || r.status >= 300 || !r.body) { dhttp_resp_free(&r); return 0; }
        char pat[160];
        snprintf(pat, sizeof(pat), "\"%s\"", t->cloud_id);
        const char *hit = strstr(r.body, pat);
        if (!hit) { dhttp_resp_free(&r); return 0; }
        const char *obj = hit;
        while (obj > r.body && *obj != '{') obj--;
        const char *end = strchr(hit, '}');
        if (!end) { dhttp_resp_free(&r); return 0; }
        size_t ol = (size_t)(end - obj) + 1;
        char *sub = malloc(ol + 1);
        if (!sub) { dhttp_resp_free(&r); return 0; }
        memcpy(sub, obj, ol); sub[ol] = '\0';
        char st[64] = "", fid[128] = "", file_id[128] = "", nm[256] = "";
        double prog = 0;
        if (json_get_str(sub, "name", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
        if (json_get_str(sub, "status", st, sizeof(st))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", st);
        if (json_get_num(sub, "progress", &prog)) t->cloud_pct = (int)((prog <= 1.0 ? prog * 100.0 : prog) + 0.5);
        (void)json_get_str(sub, "folder_id", fid, sizeof(fid));
        (void)json_get_str(sub, "file_id", file_id, sizeof(file_id));
        free(sub);
        dhttp_resp_free(&r);
        if (strcmp(st, "error") == 0 || strcmp(st, "deleted") == 0) { snprintf(err, esz, "pm_%s", st); return -1; }
        if (strcmp(st, "finished") == 0) {
            size_t ready_cnt = 0;
            if (file_id[0]) {
                snprintf(url, sizeof(url), "%s/item/details?apikey=%s&id=%s", base, ek, file_id);
                if (dhttp_request("GET", url, NULL, NULL, NULL, 0, 32768, &r)) {
                    if (r.body && json_get_str(r.body, "link", files[0].dl_url, sizeof(files[0].dl_url))) {
                        (void)json_get_str(r.body, "name", files[0].name, sizeof(files[0].name));
                        double fsz = 0; if (json_get_num(r.body, "size", &fsz)) files[0].size = (uint64_t)fsz;
                        ready_cnt = 1;
                    }
                    dhttp_resp_free(&r);
                }
            } else if (fid[0]) {
                snprintf(url, sizeof(url), "%s/folder/list?apikey=%s&id=%s", base, ek, fid);
                if (dhttp_request("GET", url, NULL, NULL, NULL, 0, 262144, &r)) {
                    const char *cp = r.body ? json_find_key(r.body, "content") : NULL;
                    if (cp && *cp == '[') {
                        const char *p = cp + 1;
                        while (*p && *p != ']' && ready_cnt < MAX_CLOUD_FILES) {
                            const char *o = strchr(p, '{'), *e = o ? strchr(o, '}') : NULL;
                            if (!o || !e) break;
                            size_t cl = (size_t)(e - o) + 1;
                            char *s2 = malloc(cl + 1);
                            if (!s2) break;
                            memcpy(s2, o, cl); s2[cl] = '\0';
                            if (json_get_str(s2, "link", files[ready_cnt].dl_url, sizeof(files[ready_cnt].dl_url)) &&
                                files[ready_cnt].dl_url[0]) {
                                (void)json_get_str(s2, "name", files[ready_cnt].name, sizeof(files[ready_cnt].name));
                                double fsz = 0; if (json_get_num(s2, "size", &fsz)) files[ready_cnt].size = (uint64_t)fsz;
                                ready_cnt++;
                            }
                            free(s2);
                            p = e + 1;
                        }
                    }
                    dhttp_resp_free(&r);
                }
            }
            if (ready_cnt == 0) { snprintf(err, esz, "pm_no_links"); return -1; }
            *nfiles = ready_cnt;
            return 1;
        }
        return 0;
    }

    if (t->prov == PROV_DEBRIDLINK) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        if (strcmp(t->cloud_id, "instant_url") == 0) {
            char enc[2048], form[2100];
            dhttp_url_encode(t->source, enc, sizeof(enc));
            int fl = snprintf(form, sizeof(form), "url=%s", enc);
            snprintf(url, sizeof(url), "%s/downloader/add", base);
            if (fl <= 0 || !dhttp_request("POST", url, hdr, "application/x-www-form-urlencoded", form, (size_t)fl, 32768, &r)) {
                snprintf(err, esz, "dl_unrestrict_net_err"); dhttp_resp_free(&r); return -1;
            }
            bool ok = (r.status >= 200 && r.status < 300 && r.body &&
                       json_get_str(r.body, "downloadUrl", files[0].dl_url, sizeof(files[0].dl_url)) &&
                       files[0].dl_url[0]);
            if (ok) {
                (void)json_get_str(r.body, "name", files[0].name, sizeof(files[0].name));
                if (files[0].name[0]) snprintf(t->name, sizeof(t->name), "%.255s", files[0].name);
                double fsz = 0;
                if (json_get_num(r.body, "size", &fsz) && fsz > 0) files[0].size = (uint64_t)fsz;
                if (!files[0].name[0]) snprintf(files[0].name, sizeof(files[0].name), "file_1.bin");
                dhttp_resp_free(&r);
                *nfiles = 1;
                return 1;
            }
            snprintf(err, esz, "dl_unrestrict_http_%d", r.status);
            dhttp_resp_free(&r);
            return -1;
        }
        snprintf(url, sizeof(url), "%s/seedbox/list?ids=%s", base, t->cloud_id);
        if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 262144, &r)) { dhttp_resp_free(&r); return 0; }
        if (r.status < 200 || r.status >= 300 || !r.body) { dhttp_resp_free(&r); return 0; }
        double pct = 0;
        if (json_get_num(r.body, "downloadPercent", &pct)) t->cloud_pct = (int)(pct + 0.5);
        char nm[256] = "";
        if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0] &&
            (!is_generic_dl_name(nm) || is_generic_dl_name(t->name))) {
            snprintf(t->name, sizeof(t->name), "%s", nm);
        }
        if (t->cloud_pct >= 100) {
            const char *fp = json_find_key(r.body, "files");
            size_t ready_cnt = 0;
            if (fp && *fp == '[') {
                const char *p = fp + 1;
                while (*p && *p != ']' && ready_cnt < MAX_CLOUD_FILES) {
                    const char *o = strchr(p, '{'), *e = o ? strchr(o, '}') : NULL;
                    if (!o || !e) break;
                    size_t cl = (size_t)(e - o) + 1;
                    char *s2 = malloc(cl + 1);
                    if (!s2) break;
                    memcpy(s2, o, cl); s2[cl] = '\0';
                    if (json_get_str(s2, "downloadUrl", files[ready_cnt].dl_url, sizeof(files[ready_cnt].dl_url)) &&
                        files[ready_cnt].dl_url[0]) {
                        (void)json_get_str(s2, "name", files[ready_cnt].name, sizeof(files[ready_cnt].name));
                        double fsz = 0; if (json_get_num(s2, "size", &fsz)) files[ready_cnt].size = (uint64_t)fsz;
                        ready_cnt++;
                    }
                    free(s2);
                    p = e + 1;
                }
            }
            dhttp_resp_free(&r);
            if (ready_cnt == 0) { snprintf(err, esz, "dl_no_files"); return -1; }
            *nfiles = ready_cnt;
            return 1;
        }
        dhttp_resp_free(&r);
        return 0;
    }

    if (t->prov == PROV_OFFCLOUD) {
        char ek[320]; dhttp_url_encode(key, ek, sizeof(ek));
        snprintf(url, sizeof(url), "%s/cloud/status?key=%s", base, ek);
        char form[256];
        int fl = snprintf(form, sizeof(form), "requestIds[]=%s", t->cloud_id);
        if (fl <= 0 || !dhttp_request("POST", url, NULL, "application/x-www-form-urlencoded", form, (size_t)fl, 65536, &r)) {
            dhttp_resp_free(&r); return 0;
        }
        char st[64] = "";
        if (r.body && json_get_str(r.body, "status", st, sizeof(st))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", st);
        if (strcmp(st, "error") == 0) { snprintf(err, esz, "offcloud_error"); dhttp_resp_free(&r); return -1; }
        if (strcmp(st, "downloaded") == 0 && r.body) {
            if (json_get_str(r.body, "url", files[0].dl_url, sizeof(files[0].dl_url)) && files[0].dl_url[0]) {
                (void)json_get_str(r.body, "fileName", files[0].name, sizeof(files[0].name));
                if (!files[0].name[0]) snprintf(files[0].name, sizeof(files[0].name), "%s", t->name[0] ? t->name : "download.bin");
                *nfiles = 1;
                dhttp_resp_free(&r);
                return 1;
            }
        }
        dhttp_resp_free(&r);
        return 0;
    }

    if (t->prov == PROV_EASYDEBRID) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        snprintf(url, sizeof(url), "%s/link/generate", base);
        char esrc[2048], jbody[2200];
        json_esc(t->source, esrc, sizeof(esrc));
        int jl = snprintf(jbody, sizeof(jbody), "{\"url\":\"%s\"}", esrc);
        if (jl <= 0 || !dhttp_request("POST", url, hdr, "application/json", jbody, (size_t)jl, 131072, &r)) {
            dhttp_resp_free(&r); return -1;
        }
        size_t ready_cnt = 0;
        const char *fp = r.body ? json_find_key(r.body, "files") : NULL;
        if (fp && *fp == '[') {
            const char *p = fp + 1;
            while (*p && *p != ']' && ready_cnt < MAX_CLOUD_FILES) {
                const char *o = strchr(p, '{'), *e = o ? strchr(o, '}') : NULL;
                if (!o || !e) break;
                size_t cl = (size_t)(e - o) + 1;
                char *s2 = malloc(cl + 1);
                if (!s2) break;
                memcpy(s2, o, cl); s2[cl] = '\0';
                if (json_get_str(s2, "url", files[ready_cnt].dl_url, sizeof(files[ready_cnt].dl_url)) && files[ready_cnt].dl_url[0]) {
                    (void)json_get_str(s2, "filename", files[ready_cnt].name, sizeof(files[ready_cnt].name));
                    double fsz = 0; if (json_get_num(s2, "size", &fsz)) files[ready_cnt].size = (uint64_t)fsz;
                    ready_cnt++;
                }
                free(s2);
                p = e + 1;
            }
        }
        dhttp_resp_free(&r);
        if (ready_cnt == 0) { snprintf(err, esz, "easydebrid_no_files"); return -1; }
        *nfiles = ready_cnt;
        return 1;
    }

    if (t->prov == PROV_PUTIO) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s\r\n", key);
        snprintf(url, sizeof(url), "%s/transfers/%s", base, t->cloud_id);
        if (!dhttp_request("GET", url, hdr, NULL, NULL, 0, 65536, &r)) { dhttp_resp_free(&r); return 0; }
        char st[64] = "", fid[64] = "", nm[256] = "";
        double pct = 0;
        if (r.body) {
            if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0] &&
            (!is_generic_dl_name(nm) || is_generic_dl_name(t->name))) {
            snprintf(t->name, sizeof(t->name), "%s", nm);
        }
            if (json_get_str(r.body, "status", st, sizeof(st))) snprintf(t->cloud_state, sizeof(t->cloud_state), "%s", st);
            if (json_get_num(r.body, "percent_done", &pct)) t->cloud_pct = (int)(pct + 0.5);
            (void)json_get_id_str(r.body, "file_id", fid, sizeof(fid));
        }
        dhttp_resp_free(&r);
        if (strcmp(st, "ERROR") == 0) { snprintf(err, esz, "putio_error"); return -1; }
        if ((strcmp(st, "COMPLETED") == 0 || strcmp(st, "SEEDING") == 0) && fid[0]) {
            snprintf(url, sizeof(url), "%s/files/%s/url", base, fid);
            if (dhttp_request("GET", url, hdr, NULL, NULL, 0, 16384, &r)) {
                if (r.body && json_get_str(r.body, "url", files[0].dl_url, sizeof(files[0].dl_url)) && files[0].dl_url[0]) {
                    snprintf(files[0].name, sizeof(files[0].name), "%s", t->name[0] ? t->name : "download.bin");
                    *nfiles = 1;
                    dhttp_resp_free(&r);
                    return 1;
                }
                dhttp_resp_free(&r);
            }
            snprintf(err, esz, "putio_url_failed");
            return -1;
        }
        return 0;
    }

    snprintf(err, esz, "unsupported_provider");
    return -1;
}

/* ---- Local Streaming Download Worker ---- */

typedef struct {
    int      task_id;
    uint64_t base_done;
    uint64_t total_all;
} prog_ctx_t;

static bool on_dl_progress(uint64_t done, uint64_t file_total, uint32_t speed, void *vctx) {
    prog_ctx_t *pc = (prog_ctx_t *)vctx;
    bool cont = !g_stop;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (g_tasks[i].used && g_tasks[i].id == pc->task_id) {
            if (g_tasks[i].cancel_req) { cont = false; break; }
            g_tasks[i].done_bytes = pc->base_done + done;
            if (pc->total_all > 0) g_tasks[i].total_bytes = pc->total_all;
            else if (file_total > 0) g_tasks[i].total_bytes = pc->base_done + file_total;
            g_tasks[i].speed_bps = speed;
            g_tasks[i].updated_at = time(NULL);
            break;
        }
    }
    pthread_mutex_unlock(&g_mu);
    return cont;
}

static void sanitize_rel_path(const char *in, char *out, size_t osz, char *base_out, size_t bsz) {
    char tmp[384];
    snprintf(tmp, sizeof(tmp), "%s", in ? in : "file.bin");
    out[0] = '\0';
    base_out[0] = '\0';
    size_t w = 0;
    char *save = NULL;
    for (char *tok = strtok_r(tmp, "/\\", &save); tok; tok = strtok_r(NULL, "/\\", &save)) {
        if (tok[0] == '\0' || strcmp(tok, ".") == 0 || strcmp(tok, "..") == 0) continue;
        char seg[200];
        sanitize_filename(tok, seg, sizeof(seg));
        if (!seg[0] || strcmp(seg, ".") == 0 || strcmp(seg, "..") == 0) continue;
        size_t sl = strlen(seg);
        if (w + sl + 2 >= osz) break;
        if (w > 0) out[w++] = '/';
        memcpy(out + w, seg, sl);
        w += sl;
        out[w] = '\0';
        snprintf(base_out, bsz, "%s", seg);
    }
    if (!out[0]) {
        snprintf(out, osz, "file.bin");
        snprintf(base_out, bsz, "file.bin");
    }
}

static bool resolve_torbox_dl_url(prov_id_t prov, const char *kind, const char *key,
                                  const char *cloud_id, const char *file_id,
                                  char *url_out, size_t usz, char *err, size_t esz) {
    url_out[0] = '\0';
    const char *base = prov_base_url(prov);
    bool is_nzb = (strcmp(kind, "nzb") == 0);
    bool is_web = (strcmp(kind, "url") == 0);
    const char *tb_ep = is_nzb ? "usenet" : (is_web ? "webdl" : "torrents");
    const char *id_k  = is_nzb ? "usenet_id" : (is_web ? "web_id" : "torrent_id");
    char ek[320], rurl[768];
    dhttp_url_encode(key, ek, sizeof(ek));
    snprintf(rurl, sizeof(rurl), "%s/%s/requestdl?token=%s&%s=%s&file_id=%s&zip_link=false",
             base, tb_ep, ek, id_k, cloud_id, file_id);
    dhttp_resp_t dr;
    if (!dhttp_request("GET", rurl, NULL, NULL, NULL, 0, 16384, &dr)) {
        snprintf(err, esz, "%s", dr.error[0] ? dr.error : "requestdl_net_err");
        dhttp_resp_free(&dr);
        return false;
    }
    bool ok = (dr.status >= 200 && dr.status < 300 && dr.body &&
               json_get_str(dr.body, "data", url_out, usz) && url_out[0]);
    if (!ok) snprintf(err, esz, "requestdl_http_%d", dr.status);
    dhttp_resp_free(&dr);
    return ok;
}

/* Adopt an interrupted .part file from a previous daemon run (different task_id) for HTTP Range resume */
static void adopt_existing_part(const char *inc_dir, size_t file_idx, const char *base_fn,
                                uint64_t expected_sz, const char *part_path) {
    struct stat st;
    if (stat(part_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) return;

    char suffix[240];
    snprintf(suffix, sizeof(suffix), "_%zu_%.180s.part", file_idx, base_fn);
    size_t slen = strlen(suffix);

    DIR *d = opendir(inc_dir);
    if (!d) return;
    char best_path[920] = "";
    uint64_t best_sz = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        if (nm[0] != 'd' || !isdigit((unsigned char)nm[1])) continue;
        size_t nlen = strlen(nm);
        if (nlen <= slen || strcmp(nm + nlen - slen, suffix) != 0) continue;
        char cand[920];
        snprintf(cand, sizeof(cand), "%.540s/%.350s", inc_dir, nm);
        if (strcmp(cand, part_path) == 0) continue;
        if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            uint64_t csz = (uint64_t)st.st_size;
            if (expected_sz > 0 && csz > expected_sz) continue;
            if (csz > best_sz) {
                best_sz = csz;
                snprintf(best_path, sizeof(best_path), "%s", cand);
            }
        }
    }
    closedir(d);

    if (best_path[0] && rename(best_path, part_path) == 0) {
        dlog("Resuming partial file from previous session: %s (%llu B)", base_fn, (unsigned long long)best_sz);
    }
}

static void download_cloud_files(int task_idx, const char *key, cloud_file_t *files, size_t nfiles) {
    char dest_dir[512], inc_dir[540], rel_name[256], cloud_id[128], kind[16];
    char dedup_key[80], extra_btih[48];
    int task_id;
    prov_id_t prov;
    bool force = false;
    pthread_mutex_lock(&g_mu);
    task_id = g_tasks[task_idx].id;
    prov = g_tasks[task_idx].prov;
    force = g_tasks[task_idx].force;
    snprintf(dest_dir, sizeof(dest_dir), "%s", g_tasks[task_idx].dest_dir);
    snprintf(inc_dir, sizeof(inc_dir), "%s", g_cfg.incomplete_dir);
    snprintf(rel_name, sizeof(rel_name), "%s", g_tasks[task_idx].name);
    snprintf(cloud_id, sizeof(cloud_id), "%s", g_tasks[task_idx].cloud_id);
    snprintf(kind, sizeof(kind), "%s", g_tasks[task_idx].kind);
    snprintf(dedup_key, sizeof(dedup_key), "%s", g_tasks[task_idx].dedup_key);
    snprintf(extra_btih, sizeof(extra_btih), "%s", g_tasks[task_idx].extra_btih);
    g_tasks[task_idx].state = DT_DOWNLOADING;
    g_tasks[task_idx].files_total = (int)nfiles;
    g_tasks[task_idx].files_done = 0;
    g_tasks[task_idx].skipped_all = false;
    uint64_t sum_sz = 0;
    for (size_t i = 0; i < nfiles; i++) sum_sz += files[i].size;
    if (sum_sz > 0) g_tasks[task_idx].total_bytes = sum_sz;
    g_tasks[task_idx].done_bytes = 0;
    g_tasks[task_idx].updated_at = time(NULL);
    pthread_mutex_unlock(&g_mu);

    mkdir_p(dest_dir, 0755);
    mkdir_p(inc_dir, 0755);

    bool has_subdirs = false;
    if (nfiles > 1) {
        for (size_t i = 0; i < nfiles; i++) {
            if (strchr(files[i].name, '/') != NULL) { has_subdirs = true; break; }
        }
    }

    char sub_dir[640];
    if (nfiles > 1 && !has_subdirs && rel_name[0]) {
        char safe_rel[180];
        sanitize_filename(rel_name, safe_rel, sizeof(safe_rel));
        snprintf(sub_dir, sizeof(sub_dir), "%.440s/%.180s", dest_dir, safe_rel);
        mkdir_p(sub_dir, 0755);
    } else {
        snprintf(sub_dir, sizeof(sub_dir), "%s", dest_dir);
    }

    uint64_t base_done = 0;
    size_t skipped_cnt = 0;
    char first_saved[1040] = "";
    bool all_ok = true;
    char last_err[160] = "";

    for (size_t i = 0; i < nfiles && !g_stop; i++) {
        bool cancelled = false;
        pthread_mutex_lock(&g_mu);
        if (!g_tasks[task_idx].used || g_tasks[task_idx].cancel_req) cancelled = true;
        pthread_mutex_unlock(&g_mu);
        if (cancelled) { all_ok = false; snprintf(last_err, sizeof(last_err), "cancelled"); break; }

        char rel_clean[384], base_fn[200];
        if (has_subdirs) {
            sanitize_rel_path(files[i].name, rel_clean, sizeof(rel_clean), base_fn, sizeof(base_fn));
        } else {
            const char *leaf = strrchr(files[i].name, '/');
            leaf = leaf ? (leaf + 1) : files[i].name;
            sanitize_filename(leaf[0] ? leaf : "file.bin", base_fn, sizeof(base_fn));
            snprintf(rel_clean, sizeof(rel_clean), "%s", base_fn);
        }
        pthread_mutex_lock(&g_mu);
        if (g_tasks[task_idx].used) {
            snprintf(g_tasks[task_idx].current_file, sizeof(g_tasks[task_idx].current_file), "%.255s", rel_clean);
        }
        pthread_mutex_unlock(&g_mu);
        char final_path[1040], part_path[920];
        snprintf(final_path, sizeof(final_path), "%.640s/%.380s", sub_dir, rel_clean);
        snprintf(part_path, sizeof(part_path), "%.540s/d%d_%zu_%.180s.part", inc_dir, task_id, i, base_fn);

        /* Skip if exact file already exists on SSD (unless forced re-download) */
        struct stat st;
        if (!force && stat(final_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
            (files[i].size == 0 || (uint64_t)st.st_size == files[i].size)) {
            dlog("Skipped already downloaded file: %s", final_path);
            if (!first_saved[0]) snprintf(first_saved, sizeof(first_saved), "%s", final_path);
            skipped_cnt++;
            base_done += (uint64_t)st.st_size;
            pthread_mutex_lock(&g_mu);
            g_tasks[task_idx].files_done = (int)(i + 1);
            g_tasks[task_idx].done_bytes = base_done;
            pthread_mutex_unlock(&g_mu);
            continue;
        }

        if (force) {
            unlink(part_path);
        } else {
            adopt_existing_part(inc_dir, i, base_fn, files[i].size, part_path);
        }

        bool file_ok = false;
        char cd_fn[200] = "";
        for (int attempt = 1; attempt <= MAX_RETRIES && !g_stop; attempt++) {
            if (!files[i].dl_url[0] && prov == PROV_TORBOX) {
                if (!resolve_torbox_dl_url(prov, kind, key, cloud_id, files[i].id,
                                           files[i].dl_url, sizeof(files[i].dl_url), last_err, sizeof(last_err))) {
                    dlog("TorBox requestdl %s attempt %d/%d failed (%s)", base_fn, attempt, MAX_RETRIES, last_err);
                    sleep(2);
                    continue;
                }
            }
            mkdir_p(inc_dir, 0755);
            prog_ctx_t pc = { .task_id = task_id, .base_done = base_done, .total_all = sum_sz };
            if (dhttp_download_file(files[i].dl_url, NULL, part_path, on_dl_progress, &pc,
                                    cd_fn, sizeof(cd_fn), last_err, sizeof(last_err))) {
                file_ok = true;
                break;
            }
            if (strcmp(last_err, "cancelled") == 0) break;
            if (prov == PROV_TORBOX) files[i].dl_url[0] = '\0'; /* refresh CDN URL on retry */
            dlog("Debrid file %s attempt %d/%d failed (%s)", base_fn, attempt, MAX_RETRIES, last_err);
            sleep(3);
        }

        if (!file_ok) { all_ok = false; break; }

        /* Re-check if destination directory was changed while file was downloading */
        char cur_dest[512] = "";
        pthread_mutex_lock(&g_mu);
        if (g_tasks[task_idx].used) snprintf(cur_dest, sizeof(cur_dest), "%s", g_tasks[task_idx].dest_dir);
        pthread_mutex_unlock(&g_mu);
        if (cur_dest[0] && strcmp(cur_dest, dest_dir) != 0) {
            snprintf(dest_dir, sizeof(dest_dir), "%s", cur_dest);
            mkdir_p(dest_dir, 0755);
            if (nfiles > 1 && !has_subdirs && rel_name[0]) {
                char safe_rel[180];
                sanitize_filename(rel_name, safe_rel, sizeof(safe_rel));
                snprintf(sub_dir, sizeof(sub_dir), "%.440s/%.180s", dest_dir, safe_rel);
                mkdir_p(sub_dir, 0755);
            } else {
                snprintf(sub_dir, sizeof(sub_dir), "%s", dest_dir);
            }
            snprintf(final_path, sizeof(final_path), "%.640s/%.380s", sub_dir, rel_clean);
        }

        if (!has_subdirs && cd_fn[0] && (!files[i].name[0] || strncmp(files[i].name, "file_", 5) == 0)) {
            char safe_cd[200];
            sanitize_filename(cd_fn, safe_cd, sizeof(safe_cd));
            snprintf(final_path, sizeof(final_path), "%.640s/%.200s", sub_dir, safe_cd);
        }
        /* Ensure parent directory of final_path exists */
        char parent_dir[1040];
        snprintf(parent_dir, sizeof(parent_dir), "%s", final_path);
        char *slash = strrchr(parent_dir, '/');
        if (slash && slash > parent_dir) { *slash = '\0'; mkdir_p(parent_dir, 0755); }
        if (!move_file_atomic(part_path, final_path)) {
            all_ok = false;
            int err = errno;
            snprintf(last_err, sizeof(last_err), "%s", err == EACCES || err == EPERM || err == EROFS ? "dest_not_writable" : "rename_failed");
            dlog("Atomic move failed (%s): %s -> %s", strerror(err), part_path, final_path);
            break;
        }
        if (!first_saved[0]) snprintf(first_saved, sizeof(first_saved), "%s", final_path);
        if (stat(final_path, &st) == 0) base_done += (uint64_t)st.st_size;
        if (nfiles <= 8 || i + 1 == nfiles) {
            dlog("Downloaded: %s (%llu B)", final_path, (unsigned long long)st.st_size);
        }
        pthread_mutex_lock(&g_mu);
        g_tasks[task_idx].files_done = (int)(i + 1);
        g_tasks[task_idx].done_bytes = base_done;
        pthread_mutex_unlock(&g_mu);
    }

    char saved_path[1040] = "";
    if (all_ok) {
        if (nfiles > 1 && !has_subdirs && strcmp(sub_dir, dest_dir) != 0) {
            snprintf(saved_path, sizeof(saved_path), "%s", sub_dir);
        } else if (nfiles > 1 && has_subdirs && first_saved[0]) {
            size_t dlen = strlen(dest_dir);
            if (strncmp(first_saved, dest_dir, dlen) == 0 && first_saved[dlen] == '/') {
                const char *rest = first_saved + dlen + 1;
                const char *sl = strchr(rest, '/');
                if (sl) {
                    size_t seglen = (size_t)(sl - rest);
                    if (dlen + 1 + seglen < sizeof(saved_path)) {
                        memcpy(saved_path, first_saved, dlen + 1 + seglen);
                        saved_path[dlen + 1 + seglen] = '\0';
                        struct stat dst_st;
                        if (stat(saved_path, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode))
                            saved_path[0] = '\0';
                    }
                }
            }
            if (!saved_path[0]) snprintf(saved_path, sizeof(saved_path), "%s", first_saved);
        } else if (first_saved[0]) {
            snprintf(saved_path, sizeof(saved_path), "%s", first_saved);
        }
    }

    bool all_skipped = (all_ok && nfiles > 0 && skipped_cnt == nfiles);
    bool stop_keep = false;
    pthread_mutex_lock(&g_mu);
    if (g_tasks[task_idx].used) {
        g_tasks[task_idx].speed_bps = 0;
        g_tasks[task_idx].updated_at = time(NULL);
        if (g_tasks[task_idx].cancel_req || (!g_stop && strcmp(last_err, "cancelled") == 0)) {
            g_tasks[task_idx].state = DT_CANCELLED;
            snprintf(g_tasks[task_idx].error, sizeof(g_tasks[task_idx].error), "cancelled");
        } else if (g_stop) {
            stop_keep = true;
        } else if (all_ok) {
            g_tasks[task_idx].state = DT_COMPLETED;
            g_tasks[task_idx].cloud_pct = 100;
            g_tasks[task_idx].skipped_all = all_skipped;
            if (all_skipped) snprintf(g_tasks[task_idx].cloud_state, sizeof(g_tasks[task_idx].cloud_state), "already_on_ssd");
            if (saved_path[0]) snprintf(g_tasks[task_idx].saved_path, sizeof(g_tasks[task_idx].saved_path), "%s", saved_path);
            g_tasks[task_idx].error[0] = '\0';
        } else {
            g_tasks[task_idx].state = DT_FAILED;
            snprintf(g_tasks[task_idx].error, sizeof(g_tasks[task_idx].error), "%s", last_err[0] ? last_err : "download_failed");
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (!stop_keep && !g_stop) queue_save();

    if (all_ok && saved_path[0]) {
        char csig[160];
        make_cloud_sig(prov, kind, cloud_id, csig, sizeof(csig));
        if (dedup_key[0]) history_record(dedup_key, dest_dir, rel_name, saved_path, csig);
        if (extra_btih[0] && strcmp(extra_btih, dedup_key) != 0) {
            history_record(extra_btih, dest_dir, rel_name, saved_path, csig);
        }
    }
}

static bool is_on_battery_power(void) {
    FILE *f = fopen("/run/korra-hwd.json", "r");
    if (!f) return false;
    char buf[512];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    if (!strstr(buf, "\"battery_percent\":")) return false;
    if (strstr(buf, "\"battery_percent\":-")) return false;
    if (strstr(buf, "\"charging\":true") || strstr(buf, "\"ac_present\":true")) {
        return false;
    }
    return true;
}

static void *cloud_worker(void *arg) {
    (void)arg;
    /* Reusable poll scratch buffer avoids 1.48 MiB calloc/free churn on every 4s poll */
    cloud_file_t *poll_buf = NULL;
    while (!g_stop) {
        time_t now = time(NULL);
        int work_idx = -1;
        time_t soonest_poll = 0;
        debrid_task_t snap;
        char key[256] = "";

        pthread_mutex_lock(&g_mu);
        int best_prio = 0x7fffffff;
        /* Prefer submitting newly queued tasks immediately, then poll cloud tasks whose timer elapsed */
        for (int pass = 0; pass < 2 && work_idx < 0; pass++) {
            for (int i = 0; i < MAX_TASKS; i++) {
                if (!g_tasks[i].used) continue;
                if ((g_tasks[i].state == DT_CLOUD || g_tasks[i].state == DT_QUEUED) &&
                    g_tasks[i].next_poll_at > now) {
                    if (soonest_poll == 0 || g_tasks[i].next_poll_at < soonest_poll)
                        soonest_poll = g_tasks[i].next_poll_at;
                    continue;
                }
                bool match = (pass == 0)
                    ? (g_tasks[i].state == DT_QUEUED)
                    : (g_tasks[i].state == DT_CLOUD && now >= g_tasks[i].next_poll_at);
                if (match && g_tasks[i].priority < best_prio) {
                    best_prio = g_tasks[i].priority;
                    work_idx = i;
                }
            }
        }
        if (work_idx >= 0) {
            snap = g_tasks[work_idx];
            snap.ready_files = NULL;
            snap.ready_nfiles = 0;
            snprintf(key, sizeof(key), "%s", g_cfg.keys[snap.prov]);
            if (g_tasks[work_idx].state == DT_QUEUED) {
                g_tasks[work_idx].state = DT_SUBMITTING;
                g_tasks[work_idx].error[0] = '\0';
            }
            pthread_mutex_unlock(&g_mu);
        } else {
            if (!g_stop) {
                if (soonest_poll > 0) {
                    struct timespec ts = { .tv_sec = soonest_poll, .tv_nsec = 0 };
                    pthread_cond_timedwait(&g_cloud_cv, &g_mu, &ts);
                } else {
                    free(poll_buf);
                    poll_buf = NULL;
                    pthread_cond_wait(&g_cloud_cv, &g_mu);
                }
            }
            pthread_mutex_unlock(&g_mu);
            continue;
        }

        if (!key[0]) {
            pthread_mutex_lock(&g_mu);
            g_tasks[work_idx].state = DT_FAILED;
            snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "api_key_not_configured");
            g_tasks[work_idx].updated_at = time(NULL);
            pthread_mutex_unlock(&g_mu);
            dlog("Task #%d failed: no API key for %s", snap.id, g_provs[snap.prov].name);
            continue;
        }

        if (snap.state == DT_QUEUED) {
            char err[160] = "";
            dlog("Submitting task #%d (%s/%s) to %s...", snap.id, snap.kind, snap.name, g_provs[snap.prov].name);
            int delay = 0;
            unsigned rmax = 3;
            if (submit_task_to_cloud(&snap, key, err, sizeof(err), &delay, &rmax)) {
                char csig[160];
                make_cloud_sig(snap.prov, snap.kind, snap.cloud_id, csig, sizeof(csig));
                int dup_active_id = 0;
                pthread_mutex_lock(&g_mu);
                if (csig[0]) {
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (i == work_idx || !g_tasks[i].used || !task_is_active(g_tasks[i].state)) continue;
                        char other_sig[160];
                        make_cloud_sig(g_tasks[i].prov, g_tasks[i].kind, g_tasks[i].cloud_id, other_sig, sizeof(other_sig));
                        if (other_sig[0] && strcmp(other_sig, csig) == 0) {
                            dup_active_id = g_tasks[i].id;
                            break;
                        }
                    }
                }
                if (dup_active_id > 0) {
                    if (g_tasks[work_idx].used) {
                        g_tasks[work_idx].state = DT_CANCELLED;
                        snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "duplicate_in_queue");
                        g_tasks[work_idx].updated_at = time(NULL);
                    }
                    pthread_mutex_unlock(&g_mu);
                    queue_save();
                    dlog("Task #%d cancelled: duplicate of active task #%d (cloud_id=%s)", snap.id, dup_active_id, snap.cloud_id);
                    continue;
                }
                pthread_mutex_unlock(&g_mu);

                char hnm[256] = "", hdst[512] = "", hpath[1040] = "";
                if (!snap.force && csig[0] &&
                    history_find(NULL, NULL, csig, hnm, sizeof(hnm), hdst, sizeof(hdst), hpath, sizeof(hpath), NULL)) {
                    pthread_mutex_lock(&g_mu);
                    if (g_tasks[work_idx].used) {
                        g_tasks[work_idx].state = DT_CANCELLED;
                        snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "already_downloaded");
                        g_tasks[work_idx].updated_at = time(NULL);
                    }
                    pthread_mutex_unlock(&g_mu);
                    queue_save();
                    dlog("Task #%d skipped: already downloaded (%s -> %s)", snap.id, hnm[0] ? hnm : snap.name, hpath);
                    continue;
                }

                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].cancel_req) {
                    g_tasks[work_idx].state = DT_CANCELLED;
                    strcpy(g_tasks[work_idx].error, "cancelled");
                } else if (g_tasks[work_idx].used) {
                    snprintf(g_tasks[work_idx].cloud_id, sizeof(g_tasks[work_idx].cloud_id), "%s", snap.cloud_id);
                    if (snap.name[0]) snprintf(g_tasks[work_idx].name, sizeof(g_tasks[work_idx].name), "%s", snap.name);
                    if (snap.orig_file[0]) snprintf(g_tasks[work_idx].orig_file, sizeof(g_tasks[work_idx].orig_file), "%s", snap.orig_file);
                    g_tasks[work_idx].state = DT_CLOUD;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "queued");
                    g_tasks[work_idx].error[0] = '\0';
                    g_tasks[work_idx].retries = 0;
                    g_tasks[work_idx].retry_max = 0;
                    g_tasks[work_idx].next_poll_at = time(NULL);
                    g_tasks[work_idx].updated_at = time(NULL);
                }
                pthread_mutex_unlock(&g_mu);
                queue_save();
                dlog("Task #%d submitted to %s (cloud_id=%s)", snap.id, g_provs[snap.prov].name, snap.cloud_id);
            } else {
                bool saved_fail = false;
                pthread_mutex_lock(&g_mu);
                debrid_task_t *t = &g_tasks[work_idx];
                t->updated_at = time(NULL);
                if (t->cancel_req) {
                    snprintf(t->error, sizeof(t->error), "cancelled");
                    t->state = DT_CANCELLED;
                    if (delay) discard_upload(t);
                    delay = 0;
                    saved_fail = true;
                } else if (g_stop) {
                    t->state = DT_QUEUED;
                    delay = 0;
                } else if (delay) {
                    snprintf(t->error, sizeof(t->error), "%s", err);
                    t->state = DT_QUEUED;
                    t->next_poll_at = t->updated_at + delay;
                    t->retry_max = rmax ? rmax : 3;
                    t->retries++;
                } else {
                    snprintf(t->error, sizeof(t->error), "%s", err);
                    t->state = DT_FAILED;
                    saved_fail = true;
                }
                pthread_mutex_unlock(&g_mu);
                if (saved_fail && !g_stop) queue_save();
                if (delay) dlog("Task #%d: %s, retry %u/%u in %ds", snap.id, err, snap.retries+1, rmax ? rmax : 3, delay);
                else if (!g_stop) dlog("Task #%d submit failed (%s): %s", snap.id, g_provs[snap.prov].name, err);
            }
        } else if (snap.state == DT_CLOUD) {
            if (!poll_buf) poll_buf = calloc(MAX_CLOUD_FILES, sizeof(cloud_file_t));
            size_t nfiles = 0;
            char err[160] = "";
            int prc = poll_buf ? poll_cloud_task(&snap, key, poll_buf, &nfiles, err, sizeof(err)) : -1;
            if (prc == 1 && nfiles > 0) {
                cloud_file_t *files = malloc(nfiles * sizeof(cloud_file_t));
                if (files) memcpy(files, poll_buf, nfiles * sizeof(cloud_file_t));
                uint64_t sum_sz = 0;
                for (size_t i = 0; i < nfiles; i++) sum_sz += poll_buf[i].size;
                memset(poll_buf, 0, nfiles * sizeof(cloud_file_t));
                bool handed_off = false;
                pthread_mutex_lock(&g_mu);
                if (files && g_tasks[work_idx].used && !g_tasks[work_idx].cancel_req) {
                    task_free_files(&g_tasks[work_idx]);
                    if (snap.name[0]) snprintf(g_tasks[work_idx].name, sizeof(g_tasks[work_idx].name), "%s", snap.name);
                    if (snap.extra_btih[0]) snprintf(g_tasks[work_idx].extra_btih, sizeof(g_tasks[work_idx].extra_btih), "%s", snap.extra_btih);
                    g_tasks[work_idx].cloud_pct = 100;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "ready");
                    if (sum_sz > 0) g_tasks[work_idx].total_bytes = sum_sz;
                    g_tasks[work_idx].files_total = (int)nfiles;
                    g_tasks[work_idx].ready_files = files;
                    g_tasks[work_idx].ready_nfiles = nfiles;
                    g_tasks[work_idx].state = DT_READY;
                    g_tasks[work_idx].updated_at = time(NULL);
                    handed_off = true;
                    pthread_cond_signal(&g_dl_cv);
                }
                pthread_mutex_unlock(&g_mu);
                if (handed_off) {
                    dlog("Task #%d ready on %s (%zu file(s)) -> queued for SSD (%s)", snap.id, g_provs[snap.prov].name, nfiles, snap.dest_dir);
                } else {
                    free(files);
                }
            } else if (prc < 0) {
                bool failed_perm = false;
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used && (!g_stop || g_tasks[work_idx].cancel_req)) {
                    g_tasks[work_idx].state = g_tasks[work_idx].cancel_req ? DT_CANCELLED : DT_FAILED;
                    snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "%s", err[0] ? err : "cloud_failed");
                    g_tasks[work_idx].updated_at = time(NULL);
                    failed_perm = true;
                }
                pthread_mutex_unlock(&g_mu);
                if (failed_perm && !g_stop) queue_save();
                if (failed_perm) dlog("Task #%d failed on %s: %s", snap.id, g_provs[snap.prov].name, err);
            } else {
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used) {
                    if (snap.name[0]) snprintf(g_tasks[work_idx].name, sizeof(g_tasks[work_idx].name), "%s", snap.name);
                    if (snap.extra_btih[0]) snprintf(g_tasks[work_idx].extra_btih, sizeof(g_tasks[work_idx].extra_btih), "%s", snap.extra_btih);
                    g_tasks[work_idx].cloud_pct = snap.cloud_pct;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "%s", snap.cloud_state);
                    if (snap.total_bytes > 0) g_tasks[work_idx].total_bytes = snap.total_bytes;
                    g_tasks[work_idx].next_poll_at = time(NULL) + 4;
                    g_tasks[work_idx].updated_at = time(NULL);
                }
                pthread_mutex_unlock(&g_mu);
            }
        }
    }
    free(poll_buf);
    return NULL;
}

static void *dl_worker(void *arg) {
    (void)arg;
    while (!g_stop) {
        int work_idx = -1;
        cloud_file_t *files = NULL;
        size_t nfiles = 0;
        char key[256] = "";
        int tid = 0;
        prov_id_t prov = PROV_TORBOX;
        char dest_dir[512] = "";

        pthread_mutex_lock(&g_mu);
        int best_prio = 0x7fffffff;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && g_tasks[i].state == DT_READY && g_tasks[i].ready_files && g_tasks[i].priority < best_prio) {
                best_prio = g_tasks[i].priority;
                work_idx = i;
            }
        }
        bool bat_pause = work_idx >= 0 && (!access("/run/korra-pause-low", F_OK) ||
                           (g_cfg.pause_on_battery && is_on_battery_power()));
        if (work_idx >= 0 && !bat_pause) {
            files = g_tasks[work_idx].ready_files;
            nfiles = g_tasks[work_idx].ready_nfiles;
            g_tasks[work_idx].ready_files = NULL;
            g_tasks[work_idx].ready_nfiles = 0;
            g_tasks[work_idx].state = DT_DOWNLOADING;
            tid = g_tasks[work_idx].id;
            prov = g_tasks[work_idx].prov;
            snprintf(key, sizeof(key), "%s", g_cfg.keys[prov]);
            snprintf(dest_dir, sizeof(dest_dir), "%s", g_tasks[work_idx].dest_dir);
            pthread_mutex_unlock(&g_mu);
        } else {
            if (!g_stop) {
                if (bat_pause) {
                    struct timespec ts = { .tv_sec = time(NULL) + 15, .tv_nsec = 0 };
                    pthread_cond_timedwait(&g_dl_cv, &g_mu, &ts);
                } else {
                    pthread_cond_wait(&g_dl_cv, &g_mu);
                }
            }
            pthread_mutex_unlock(&g_mu);
            continue;
        }
        dlog("Starting SSD download for task #%d (%s, %zu file(s)) -> %s", tid, g_provs[prov].name, nfiles, dest_dir);
        download_cloud_files(work_idx, key, files, nfiles);
        free(files);
    }
    return NULL;
}

/* ---- Control Socket IPC ---- */

static const char *task_state_str(task_state_t s) {
    switch (s) {
        case DT_QUEUED:      return "queued";
        case DT_SUBMITTING:  return "submitting";
        case DT_CLOUD:       return "cloud";
        case DT_READY:       return "ready";
        case DT_DOWNLOADING: return "downloading";
        case DT_COMPLETED:   return "completed";
        case DT_FAILED:      return "failed";
        case DT_CANCELLED:   return "cancelled";
    }
    return "unknown";
}

static void sb_add(char **b, size_t *len, size_t *cap, const char *s) {
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 4096;
        while (nc < *len + sl + 1) nc *= 2;
        char *nb = realloc(*b, nc);
        if (!nb) return;
        *b = nb; *cap = nc;
    }
    memcpy(*b + *len, s, sl);
    *len += sl;
    (*b)[*len] = '\0';
}

static void handle_cmd(int cfd, char *cmd) {
    size_t n = strlen(cmd);
    while (n > 0 && (cmd[n - 1] == '\n' || cmd[n - 1] == '\r')) cmd[--n] = '\0';

    char *out = NULL;
    size_t olen = 0, ocap = 0;

    if (strcmp(cmd, "status") == 0) {
        pthread_mutex_lock(&g_mu);
        char edl[600], einc[620], buf[8192], ru_info[144], jac_info[5120];
        cache_status(&ru,ru_info,sizeof(ru_info));
        cache_status(&jac,jac_info,sizeof(jac_info));
        json_esc(g_cfg.download_dir, edl, sizeof(edl));
        json_esc(g_cfg.incomplete_dir, einc, sizeof(einc));
        int active_cnt = 0;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && (g_tasks[i].state == DT_QUEUED || g_tasks[i].state == DT_SUBMITTING ||
                g_tasks[i].state == DT_CLOUD || g_tasks[i].state == DT_READY || g_tasks[i].state == DT_DOWNLOADING)) active_cnt++;
        }
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"active\":\"%s\",\"download_dir\":\"%s\",\"incomplete_dir\":\"%s\","
            "\"pause_on_battery\":%s,\"active_tasks\":%d,\"rss_kb\":%llu,%s,%s,\"providers\":[",
            g_cfg.active_prov, edl, einc,
            g_cfg.pause_on_battery ? "true" : "false", active_cnt,
            (unsigned long long)read_rss_kb(), ru_info, jac_info);
        sb_add(&out, &olen, &ocap, buf);
        for (int i = 0; i < PROV_COUNT; i++) {
            snprintf(buf, sizeof(buf),
                "%s{\"id\":\"%s\",\"name\":\"%s\",\"torrent\":%s,\"magnet\":%s,\"nzb\":%s,\"has_key\":%s}",
                i ? "," : "", g_provs[i].id, g_provs[i].name,
                g_provs[i].torrent ? "true" : "false",
                g_provs[i].magnet ? "true" : "false",
                g_provs[i].nzb ? "true" : "false",
                g_cfg.keys[i][0] ? "true" : "false");
            sb_add(&out, &olen, &ocap, buf);
        }
        sb_add(&out, &olen, &ocap, "]}\n");
        pthread_mutex_unlock(&g_mu);
    } else if (strncmp(cmd, "verify ", 7) == 0) {
        int pi = find_prov(cmd + 7);
        if (pi < 0) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"unknown_provider\"}\n");
        } else {
            char info[256] = "", err[160] = "", ei[384], ee[240], buf[768];
            bool ok = verify_provider_account((prov_id_t)pi, info, sizeof(info), err, sizeof(err));
            json_esc(info, ei, sizeof(ei));
            json_esc(err, ee, sizeof(ee));
            snprintf(buf, sizeof(buf), "{\"ok\":%s,\"provider\":\"%s\",\"info\":\"%s\",\"error\":\"%s\"}\n",
                     ok ? "true" : "false", g_provs[pi].id, ei, ee);
            sb_add(&out, &olen, &ocap, buf);
        }
    } else if (strcmp(cmd, "tasks") == 0) {
        pthread_mutex_lock(&g_mu);
        time_t now_t = time(NULL);
        sb_add(&out, &olen, &ocap, "{\"ok\":true,\"tasks\":[");
        bool first = true;
        for (int i = 0; i < MAX_TASKS; i++) {
            const debrid_task_t *t = &g_tasks[i];
            if (!t->used) continue;
            int qpos = 0;
            if (task_is_pending(t->state)) {
                qpos = 1;
                for (int j = 0; j < MAX_TASKS; j++) {
                    if (g_tasks[j].used && task_is_pending(g_tasks[j].state) && g_tasks[j].priority < t->priority) qpos++;
                }
            }
            int retry_in = (t->state == DT_QUEUED && t->retries > 0 && t->next_poll_at > now_t)
                ? (int)(t->next_poll_at - now_t) : 0;
            unsigned rmax = t->retry_max ? t->retry_max : 3;
            char en[520], ed[600], ec[320], ee[320], ef[520], row[3072];
            json_esc(t->name, en, sizeof(en));
            json_esc(t->dest_dir, ed, sizeof(ed));
            json_esc(t->cloud_state, ec, sizeof(ec));
            json_esc(t->error, ee, sizeof(ee));
            json_esc(t->current_file, ef, sizeof(ef));
            snprintf(row, sizeof(row),
                "%s{\"id\":%d,\"priority\":%d,\"provider\":\"%s\",\"provider_name\":\"%s\",\"kind\":\"%s\","
                "\"name\":\"%s\",\"dest_dir\":\"%s\",\"current_file\":\"%s\",\"cloud_id\":\"%s\",\"cloud_state\":\"%s\","
                "\"cloud_pct\":%d,\"queue_pos\":%d,\"retries\":%u,\"max_retries\":%u,\"retry_in\":%d,\"size\":%llu,\"done\":%llu,\"speed\":%u,"
                "\"files_done\":%d,\"files_total\":%d,\"already_on_ssd\":%s,\"state\":\"%s\",\"error\":\"%s\"}",
                first ? "" : ",", t->id, t->priority, g_provs[t->prov].id, g_provs[t->prov].name, t->kind,
                en, ed, ef, t->cloud_id, ec, t->cloud_pct, qpos, t->retries, rmax, retry_in,
                (unsigned long long)t->total_bytes, (unsigned long long)t->done_bytes, t->speed_bps,
                t->files_done, t->files_total, t->skipped_all ? "true" : "false", task_state_str(t->state), ee);
            first = false;
            sb_add(&out, &olen, &ocap, row);
        }
        sb_add(&out, &olen, &ocap, "]}\n");
        pthread_mutex_unlock(&g_mu);
    } else if (strncmp(cmd, "add ", 4) == 0) {
        /* Format: add <prov>\t<kind>\t<dest_dir>\t<source>\t<orig_name>[\t<force>] */
        char *p1 = cmd + 4;
        char *t1 = strchr(p1, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        char *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
        char *t4 = t3 ? strchr(t3 + 1, '\t') : NULL;
        char *t5 = t4 ? strchr(t4 + 1, '\t') : NULL;
        if (!t1 || !t2 || !t3) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"bad_args\"}\n");
        } else {
            *t1 = '\0'; *t2 = '\0'; *t3 = '\0';
            if (t4) *t4 = '\0';
            if (t5) *t5 = '\0';
            const char *prov_s = p1, *kind = t1 + 1, *dest = t2 + 1, *src = t3 + 1;
            const char *orig = t4 ? (t4 + 1) : "";
            bool force = (t5 && (strcmp(t5 + 1, "1") == 0 || strcasecmp(t5 + 1, "true") == 0));
            int pi = prov_s[0] ? find_prov(prov_s) : find_prov(g_cfg.active_prov);
            if (pi < 0 || !src[0]) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"invalid_provider_or_source\"}\n");
            } else if (strcmp(kind, "nzb") == 0 && !g_provs[pi].nzb) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"nzb_not_supported_by_provider\"}\n");
            } else if (!dest_writable(*dest ? dest : g_cfg.download_dir)) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"dest_not_writable\"}\n");
            } else {
                const char *eff_kind = kind[0] ? kind : "magnet";
                char dkey[80] = "";
                compute_dedup_key(eff_kind, src, dkey);

                /* Check persistent SSD history outside g_mu (unless force=1) */
                char h_name[256] = "", h_dest[512] = "", h_path[1040] = "";
                bool in_history = false;
                if (!force && dkey[0]) {
                    in_history = history_find(dkey, NULL, NULL, h_name, sizeof(h_name),
                                              h_dest, sizeof(h_dest), h_path, sizeof(h_path), NULL);
                }

                bool dup_active = false, dup_done = false;
                int ex_id = 0;
                char ex_state[32] = "", ex_name[256] = "", ex_dest[512] = "", ex_path[1040] = "";

                pthread_mutex_lock(&g_mu);
                /* 1. Reject duplicates currently in active queue (always, even if force=1) */
                if (dkey[0]) {
                    for (int i = 0; i < MAX_TASKS; i++) {
                        const debrid_task_t *t = &g_tasks[i];
                        if (!t->used || !task_is_active(t->state)) continue;
                        if ((t->dedup_key[0] && strcmp(t->dedup_key, dkey) == 0) ||
                            (t->extra_btih[0] && strcmp(t->extra_btih, dkey) == 0)) {
                            dup_active = true;
                            ex_id = t->id;
                            snprintf(ex_state, sizeof(ex_state), "%s", task_state_str(t->state));
                            snprintf(ex_name, sizeof(ex_name), "%s", t->name);
                            snprintf(ex_dest, sizeof(ex_dest), "%s", t->dest_dir);
                            break;
                        }
                    }
                }
                /* 2. Check completed in-memory tasks (unless force=1) */
                if (!dup_active && !force && dkey[0]) {
                    for (int i = 0; i < MAX_TASKS; i++) {
                        const debrid_task_t *t = &g_tasks[i];
                        if (!t->used || t->state != DT_COMPLETED) continue;
                        if ((t->dedup_key[0] && strcmp(t->dedup_key, dkey) == 0) ||
                            (t->extra_btih[0] && strcmp(t->extra_btih, dkey) == 0)) {
                            struct stat st;
                            if (t->saved_path[0] && stat(t->saved_path, &st) == 0) {
                                dup_done = true;
                                ex_id = t->id;
                                snprintf(ex_name, sizeof(ex_name), "%s", t->name);
                                snprintf(ex_dest, sizeof(ex_dest), "%s", t->dest_dir);
                                snprintf(ex_path, sizeof(ex_path), "%s", t->saved_path);
                                break;
                            }
                        }
                    }
                }
                if (!dup_active && !dup_done && in_history) {
                    dup_done = true;
                    snprintf(ex_name, sizeof(ex_name), "%s", h_name);
                    snprintf(ex_dest, sizeof(ex_dest), "%s", h_dest);
                    snprintf(ex_path, sizeof(ex_path), "%s", h_path);
                }

                if (dup_active) {
                    pthread_mutex_unlock(&g_mu);
                    char en[520], ed[600], buf[1400];
                    json_esc(ex_name, en, sizeof(en));
                    json_esc(ex_dest, ed, sizeof(ed));
                    snprintf(buf, sizeof(buf),
                        "{\"ok\":false,\"error\":\"duplicate_in_queue\",\"existing_id\":%d,"
                        "\"existing_state\":\"%s\",\"existing_name\":\"%s\",\"existing_dest\":\"%s\"}\n",
                        ex_id, ex_state, en, ed);
                    sb_add(&out, &olen, &ocap, buf);
                } else if (dup_done) {
                    pthread_mutex_unlock(&g_mu);
                    char en[520], ed[600], ep[1200], buf[2600];
                    json_esc(ex_name, en, sizeof(en));
                    json_esc(ex_dest, ed, sizeof(ed));
                    json_esc(ex_path, ep, sizeof(ep));
                    snprintf(buf, sizeof(buf),
                        "{\"ok\":false,\"error\":\"already_downloaded\",\"existing_id\":%d,"
                        "\"existing_name\":\"%s\",\"existing_dest\":\"%s\",\"existing_path\":\"%s\"}\n",
                        ex_id, en, ed, ep);
                    sb_add(&out, &olen, &ocap, buf);
                } else {
                    debrid_task_t *slot = NULL;
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (!g_tasks[i].used) { slot = &g_tasks[i]; break; }
                    }
                    if (!slot) {
                        pthread_mutex_unlock(&g_mu);
                        sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"queue_full\"}\n");
                    } else {
                        memset(slot, 0, sizeof(*slot));
                        slot->used = true;
                        slot->id = g_next_task_id++;
                        slot->priority = g_next_prio++;
                        slot->prov = (prov_id_t)pi;
                        slot->force = force;
                        snprintf(slot->kind, sizeof(slot->kind), "%.15s", eff_kind);
                        snprintf(slot->source, sizeof(slot->source), "%.4095s", src);
                        snprintf(slot->orig_file, sizeof(slot->orig_file), "%.255s", orig);
                        snprintf(slot->dest_dir, sizeof(slot->dest_dir), "%.511s", dest[0] ? dest : g_cfg.download_dir);
                        snprintf(slot->dedup_key, sizeof(slot->dedup_key), "%s", dkey);
                        if (orig[0]) snprintf(slot->name, sizeof(slot->name), "%.255s", orig);
                        else if (!strcmp(eff_kind, "nzb")) snprintf(slot->name, sizeof(slot->name), "NZB #%d", slot->id);
                        else {
                            /* Extract dn= display name from magnet if present */
                            const char *dn = strstr(src, "dn=");
                            if (dn) {
                                dn += 3;
                                size_t w = 0;
                                while (*dn && *dn != '&' && w + 1 < sizeof(slot->name)) {
                                    if (*dn == '+') { slot->name[w++] = ' '; dn++; }
                                    else if (*dn == '%' && isxdigit((unsigned char)dn[1]) && isxdigit((unsigned char)dn[2])) {
                                        char hx[3] = { dn[1], dn[2], 0 };
                                        slot->name[w++] = (char)strtol(hx, NULL, 16);
                                        dn += 3;
                                    } else slot->name[w++] = *dn++;
                                }
                                slot->name[w] = '\0';
                            } else {
                                snprintf(slot->name, sizeof(slot->name), "%.80s", src);
                            }
                        }
                        slot->state = DT_QUEUED;
                        slot->created_at = time(NULL);
                        slot->updated_at = slot->created_at;
                        int tid = slot->id;
                        pthread_cond_signal(&g_cloud_cv);
                        pthread_mutex_unlock(&g_mu);
                        queue_save();
                        char buf[96];
                        snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d}\n", tid);
                        sb_add(&out, &olen, &ocap, buf);
                    }
                }
            }
        }
    } else if (strncmp(cmd, "cancel ", 7) == 0) {
        int id = atoi(cmd + 7);
        bool found = false;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && g_tasks[i].id == id) {
                found = true;
                if (g_tasks[i].state == DT_COMPLETED || g_tasks[i].state == DT_FAILED || g_tasks[i].state == DT_CANCELLED) {
                    task_free_files(&g_tasks[i]);
                    g_tasks[i].used = false;
                } else {
                    g_tasks[i].cancel_req = true;
                    if (g_tasks[i].state == DT_QUEUED) discard_upload(&g_tasks[i]);
                    if (g_tasks[i].state == DT_QUEUED || g_tasks[i].state == DT_CLOUD || g_tasks[i].state == DT_READY) {
                        task_free_files(&g_tasks[i]);
                        g_tasks[i].state = DT_CANCELLED;
                        snprintf(g_tasks[i].error, sizeof(g_tasks[i].error), "cancelled");
                    }
                }
                break;
            }
        }
        pthread_mutex_unlock(&g_mu);
        if (found) queue_save();
        sb_add(&out, &olen, &ocap, found ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_found\"}\n");
    } else if (strncmp(cmd, "move ", 5) == 0) {
        int id = 0;
        char dir[16] = "";
        if (sscanf(cmd + 5, "%d %15s", &id, dir) != 2 || id <= 0 ||
            (strcmp(dir, "up") != 0 && strcmp(dir, "down") != 0 && strcmp(dir, "top") != 0)) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"bad_move_args\"}\n");
        } else {
            bool ok = false;
            pthread_mutex_lock(&g_mu);
            int idx = -1;
            for (int i = 0; i < MAX_TASKS; i++) {
                if (g_tasks[i].used && g_tasks[i].id == id) { idx = i; break; }
            }
            if (idx >= 0 && task_is_pending(g_tasks[idx].state)) {
                int cur_p = g_tasks[idx].priority;
                if (strcmp(dir, "top") == 0) {
                    int min_p = cur_p;
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (g_tasks[i].used && task_is_pending(g_tasks[i].state) && g_tasks[i].priority < min_p)
                            min_p = g_tasks[i].priority;
                    }
                    if (min_p < cur_p) g_tasks[idx].priority = min_p - 1;
                    ok = true;
                } else if (strcmp(dir, "up") == 0) {
                    int swap_idx = -1, best_p = -0x7fffffff;
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (i != idx && g_tasks[i].used && task_is_pending(g_tasks[i].state) &&
                            g_tasks[i].priority < cur_p && g_tasks[i].priority > best_p) {
                            best_p = g_tasks[i].priority;
                            swap_idx = i;
                        }
                    }
                    if (swap_idx >= 0) {
                        g_tasks[idx].priority = g_tasks[swap_idx].priority;
                        g_tasks[swap_idx].priority = cur_p;
                    }
                    ok = true;
                } else if (strcmp(dir, "down") == 0) {
                    int swap_idx = -1, best_p = 0x7fffffff;
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (i != idx && g_tasks[i].used && task_is_pending(g_tasks[i].state) &&
                            g_tasks[i].priority > cur_p && g_tasks[i].priority < best_p) {
                            best_p = g_tasks[i].priority;
                            swap_idx = i;
                        }
                    }
                    if (swap_idx >= 0) {
                        g_tasks[idx].priority = g_tasks[swap_idx].priority;
                        g_tasks[swap_idx].priority = cur_p;
                    }
                    ok = true;
                }
            }
            pthread_mutex_unlock(&g_mu);
            if (ok) queue_save();
            sb_add(&out, &olen, &ocap, ok ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_movable\"}\n");
        }
    } else if (strncmp(cmd, "dest ", 5) == 0) {
        char *p1 = cmd + 5;
        char *tab = strchr(p1, '\t');
        int id = tab ? atoi(p1) : 0;
        const char *raw_dest = tab ? (tab + 1) : "";
        char new_dest[512] = "";
        snprintf(new_dest, sizeof(new_dest), "%.511s", raw_dest);
        size_t dlen = strlen(new_dest);
        while (dlen > 1 && new_dest[dlen - 1] == '/') new_dest[--dlen] = '\0';

        if (id <= 0 || new_dest[0] != '/' || strstr(new_dest, "..") != NULL) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"invalid_dest_dir\"}\n");
        } else if (!dest_writable(new_dest)) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"dest_not_writable\"}\n");
        } else {
            bool found = false, need_move = false, same = false;
            char saved[1040] = "", dkey[80] = "", ebtih[48] = "", tname[256] = "", cid[128] = "", kind[16] = "";
            prov_id_t prov = PROV_TORBOX;

            pthread_mutex_lock(&g_mu);
            int idx = -1;
            for (int i = 0; i < MAX_TASKS; i++) {
                if (g_tasks[i].used && g_tasks[i].id == id) { idx = i; break; }
            }
            if (idx >= 0) {
                found = true;
                char cur_clean[512];
                snprintf(cur_clean, sizeof(cur_clean), "%s", g_tasks[idx].dest_dir);
                size_t cl = strlen(cur_clean);
                while (cl > 1 && cur_clean[cl - 1] == '/') cur_clean[--cl] = '\0';
                if (strcmp(cur_clean, new_dest) == 0) {
                    snprintf(g_tasks[idx].dest_dir, sizeof(g_tasks[idx].dest_dir), "%s", new_dest);
                    same = true;
                } else if (g_tasks[idx].state == DT_COMPLETED && g_tasks[idx].saved_path[0]) {
                    need_move = true;
                    snprintf(saved, sizeof(saved), "%s", g_tasks[idx].saved_path);
                    snprintf(dkey, sizeof(dkey), "%s", g_tasks[idx].dedup_key);
                    snprintf(ebtih, sizeof(ebtih), "%s", g_tasks[idx].extra_btih);
                    snprintf(tname, sizeof(tname), "%s", g_tasks[idx].name);
                    snprintf(cid, sizeof(cid), "%s", g_tasks[idx].cloud_id);
                    snprintf(kind, sizeof(kind), "%s", g_tasks[idx].kind);
                    prov = g_tasks[idx].prov;
                } else {
                    snprintf(g_tasks[idx].dest_dir, sizeof(g_tasks[idx].dest_dir), "%s", new_dest);
                    g_tasks[idx].updated_at = time(NULL);
                }
            }
            pthread_mutex_unlock(&g_mu);

            if (!found) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"not_found\"}\n");
            } else if (same) {
                char ed[600], buf[720];
                json_esc(new_dest, ed, sizeof(ed));
                snprintf(buf, sizeof(buf), "{\"ok\":true,\"moved\":false,\"dest_dir\":\"%s\"}\n", ed);
                sb_add(&out, &olen, &ocap, buf);
            } else if (!need_move) {
                queue_save();
                dlog("Changed destination for task #%d -> %s", id, new_dest);
                char ed[600], buf[720];
                json_esc(new_dest, ed, sizeof(ed));
                snprintf(buf, sizeof(buf), "{\"ok\":true,\"moved\":false,\"dest_dir\":\"%s\"}\n", ed);
                sb_add(&out, &olen, &ocap, buf);
            } else {
                struct stat st;
                if (stat(saved, &st) != 0) {
                    pthread_mutex_lock(&g_mu);
                    for (int i = 0; i < MAX_TASKS; i++) {
                        if (g_tasks[i].used && g_tasks[i].id == id) {
                            snprintf(g_tasks[i].dest_dir, sizeof(g_tasks[i].dest_dir), "%s", new_dest);
                            g_tasks[i].updated_at = time(NULL);
                            break;
                        }
                    }
                    pthread_mutex_unlock(&g_mu);
                    char ed[600], buf[720];
                    json_esc(new_dest, ed, sizeof(ed));
                    snprintf(buf, sizeof(buf), "{\"ok\":true,\"moved\":false,\"dest_dir\":\"%s\"}\n", ed);
                    sb_add(&out, &olen, &ocap, buf);
                } else {
                    const char *leaf = strrchr(saved, '/');
                    leaf = (leaf && leaf[1]) ? (leaf + 1) : saved;
                    char new_path[1040];
                    snprintf(new_path, sizeof(new_path), "%.511s/%.500s", new_dest, leaf);
                    struct stat st2;
                    if (strcmp(saved, new_path) != 0 && stat(new_path, &st2) == 0) {
                        sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"target_exists\"}\n");
                    } else {
                        mkdir_p(new_dest, 0755);
                        bool ok = (strcmp(saved, new_path) == 0);
                        if (!ok) {
                            if (rename(saved, new_path) == 0) ok = true;
                            else if (S_ISREG(st.st_mode) && move_file_atomic(saved, new_path)) ok = true;
                        }
                        if (!ok) {
                            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"move_failed\"}\n");
                        } else {
                            pthread_mutex_lock(&g_mu);
                            for (int i = 0; i < MAX_TASKS; i++) {
                                if (g_tasks[i].used && g_tasks[i].id == id) {
                                    snprintf(g_tasks[i].dest_dir, sizeof(g_tasks[i].dest_dir), "%s", new_dest);
                                    snprintf(g_tasks[i].saved_path, sizeof(g_tasks[i].saved_path), "%s", new_path);
                                    g_tasks[i].updated_at = time(NULL);
                                    break;
                                }
                            }
                            pthread_mutex_unlock(&g_mu);
                            char csig[160];
                            make_cloud_sig(prov, kind, cid, csig, sizeof(csig));
                            if (dkey[0]) history_record(dkey, new_dest, tname, new_path, csig);
                            if (ebtih[0] && strcmp(ebtih, dkey) != 0) history_record(ebtih, new_dest, tname, new_path, csig);
                            dlog("Moved completed task #%d: %s -> %s", id, saved, new_path);
                            char ed[600], buf[720];
                            json_esc(new_dest, ed, sizeof(ed));
                            snprintf(buf, sizeof(buf), "{\"ok\":true,\"moved\":true,\"dest_dir\":\"%s\"}\n", ed);
                            sb_add(&out, &olen, &ocap, buf);
                        }
                    }
                }
            }
        }
    } else if (strncmp(cmd, "retry ", 6) == 0) {
        int id = atoi(cmd + 6);
        bool found = false, dup_active = false;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && g_tasks[i].id == id &&
                (g_tasks[i].state == DT_FAILED || g_tasks[i].state == DT_CANCELLED)) {
                found = true;
                if (g_tasks[i].dedup_key[0]) {
                    for (int j = 0; j < MAX_TASKS; j++) {
                        if (j != i && g_tasks[j].used && task_is_active(g_tasks[j].state) &&
                            strcmp(g_tasks[j].dedup_key, g_tasks[i].dedup_key) == 0) {
                            dup_active = true;
                            break;
                        }
                    }
                }
                if (!dup_active) {
                    if (strcmp(g_tasks[i].error, "already_downloaded") == 0) g_tasks[i].force = true;
                    g_tasks[i].cancel_req = false;
                    g_tasks[i].retries = 0;
                    g_tasks[i].retry_max = 0;
                    g_tasks[i].error[0] = '\0';
                    g_tasks[i].state = g_tasks[i].cloud_id[0] ? DT_CLOUD : DT_QUEUED;
                    g_tasks[i].next_poll_at = time(NULL);
                    g_tasks[i].updated_at = time(NULL);
                }
                break;
            }
        }
        pthread_mutex_unlock(&g_mu);
        if (dup_active) sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"duplicate_in_queue\"}\n");
        else {
            if (found) queue_save();
            sb_add(&out, &olen, &ocap, found ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_found\"}\n");
        }
    } else if (strcmp(cmd, "clear") == 0 || strncmp(cmd, "clear ", 6) == 0) {
        bool failed_only = (cmd[5] == ' ' && strcmp(cmd + 6, "failed") == 0);
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < MAX_TASKS; i++) {
            if (!g_tasks[i].used) continue;
            bool match = failed_only
                ? (g_tasks[i].state == DT_FAILED || g_tasks[i].state == DT_CANCELLED)
                : (g_tasks[i].state == DT_COMPLETED);
            if (match) { task_free_files(&g_tasks[i]); g_tasks[i].used = false; }
        }
        pthread_mutex_unlock(&g_mu);
        sb_add(&out, &olen, &ocap, "{\"ok\":true}\n");
    } else if (strncmp(cmd, "search-auth ", 9) == 0) {
        /* Called only by korra-webd after authenticating the UI session; key never crosses the privileged API boundary. */
        bool ok = g_search && search_authorize(g_search, cmd + 9, 0);
        sb_add(&out, &olen, &ocap, ok ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"search_disabled\"}\n");
    } else if (strcmp(cmd, "logs") == 0) {
        pthread_mutex_lock(&g_mu);
        sb_add(&out, &olen, &ocap, "{\"ok\":true,\"lines\":[");
        for (size_t i = 0; i < g_log_cnt; i++) {
            const log_entry_t *l = &g_logs[(g_log_head + i) % MAX_LOG_LINES];
            char em[480], row[560];
            json_esc(l->msg, em, sizeof(em));
            snprintf(row, sizeof(row), "%s{\"ts\":%lld,\"msg\":\"%s\"}", i ? "," : "", (long long)l->ts, em);
            sb_add(&out, &olen, &ocap, row);
        }
        sb_add(&out, &olen, &ocap, "]}\n");
        pthread_mutex_unlock(&g_mu);
    } else if (strcmp(cmd, "logs_clear") == 0) {
        pthread_mutex_lock(&g_mu);
        g_log_head = 0; g_log_cnt = 0;
        pthread_mutex_unlock(&g_mu);
        sb_add(&out, &olen, &ocap, "{\"ok\":true}\n");
    } else if (strcmp(cmd, "reload") == 0) {
        cfg_load();
        if (g_search) search_reload(g_search);
        pthread_mutex_lock(&g_mu);
        pthread_cond_broadcast(&g_cloud_cv);
        pthread_cond_broadcast(&g_dl_cv);
        pthread_mutex_unlock(&g_mu);
        sb_add(&out, &olen, &ocap, "{\"ok\":true}\n");
    } else {
        sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"unknown_cmd\"}\n");
    }

    if (out && olen > 0) {
        size_t sent = 0;
        while (sent < olen) {
            ssize_t w = write(cfd, out + sent, olen - sent);
            if (w <= 0) break;
            sent += (size_t)w;
        }
    }
    free(out);
}

static int open_ctrl_sock(const char *path) {
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }
    chmod(path, 0600);
    return fd;
}

static int run_cli_cmd(const char *sock_path, const char *cmd) {
    signal(SIGPIPE, SIG_IGN);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return 1;
    struct timeval tv = { 20, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(fd); return 1; }
    size_t cl = strlen(cmd);
    char *line = malloc(cl + 2);
    if (!line) { close(fd); return 1; }
    memcpy(line, cmd, cl);
    line[cl] = '\n';
    line[cl + 1] = '\0';
    ssize_t w = write(fd, line, cl + 1);
    free(line);
    if (w != (ssize_t)(cl + 1)) { close(fd); return 1; }
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (write(STDOUT_FILENO, buf, (size_t)n) < 0) break;
    }
    close(fd);
    return 0;
}

static bool drop_privileges(const char *user, const char *sock_path) {
    if (!user || !user[0]) return true;
    struct passwd *pw = getpwnam(user);
    if (!pw) {
        fprintf(stderr, "[korra-debridd] ERROR: unknown --user '%s'\n", user);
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
        fprintf(stderr, "[korra-debridd] ERROR: privilege drop was not irreversible\n");
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    cfg_defaults();
    const char *cli_cmd = NULL;
    const char *drop_user = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
            snprintf(g_cfg.cfg_path, sizeof(g_cfg.cfg_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc)
            snprintf(g_cfg.sock_path, sizeof(g_cfg.sock_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--api-base") == 0 && i + 1 < argc)
            snprintf(g_cfg.api_override, sizeof(g_cfg.api_override), "%s", argv[++i]);
        else if (strcmp(argv[i], "--user") == 0 && i + 1 < argc)
            drop_user = argv[++i];
        else if (strcmp(argv[i], "--cmd") == 0 && i + 1 < argc)
            cli_cmd = argv[++i];
    }
    if (cli_cmd) return run_cli_cmd(g_cfg.sock_path, cli_cmd);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    g_ctrl_fd = open_ctrl_sock(g_cfg.sock_path);
    if (g_ctrl_fd < 0) {
        perror("open_ctrl_sock");
        return 1;
    }
    struct stat ctrl_st;
    bool ctrl_st_ok = (lstat(g_cfg.sock_path, &ctrl_st) == 0);
    if (!drop_privileges(drop_user, g_cfg.sock_path)) {
        close(g_ctrl_fd);
        return 1;
    }
    if ((drop_user && drop_user[0]) || strncmp(g_cfg.cfg_path, "/config/", 8) == 0) {
        g_enforce_data_jail = true;
    }
    const char *ssrf_env = getenv("KORRA_STRICT_SSRF");
    if (ssrf_env) dhttp_set_strict_ssrf(atoi(ssrf_env) != 0);
    else if (g_enforce_data_jail && !g_cfg.api_override[0]) dhttp_set_strict_ssrf(true);

    /* Lazy GnuTLS CA bundle init inside conn_open() saves ~2-3 MiB RSS when Debrid is unused */
    cfg_load();
    queue_load();
    g_search = search_create(g_cfg.cfg_path);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    pthread_t ctid, dtid;
    if (pthread_create(&ctid, &attr, cloud_worker, NULL) != 0) {
        perror("pthread_create cloud_worker");
        close(g_ctrl_fd);
        return 1;
    }
    if (pthread_create(&dtid, &attr, dl_worker, NULL) != 0) {
        perror("pthread_create dl_worker");
        pthread_mutex_lock(&g_mu);
        g_stop = 1;
        pthread_cond_broadcast(&g_cloud_cv);
        pthread_mutex_unlock(&g_mu);
        pthread_join(ctid, NULL);
        close(g_ctrl_fd);
        return 1;
    }
    pthread_attr_destroy(&attr);
    if (!g_search || search_start(g_search) != 0) dlog("search_start failed: %s", g_search ? strerror(errno) : "alloc");

    dlog("Started korra-debridd (active=%s, dir=%s)", g_cfg.active_prov, g_cfg.download_dir);

    while (!g_stop) {
        if (g_reload) {
            g_reload = 0;
            cfg_load();
            if (g_search) search_reload(g_search);
            pthread_mutex_lock(&g_mu);
            pthread_cond_broadcast(&g_cloud_cv);
            pthread_cond_broadcast(&g_dl_cv);
            pthread_mutex_unlock(&g_mu);
            dlog("Reloaded config (active=%s, dir=%s)", g_cfg.active_prov, g_cfg.download_dir);
        }
        struct pollfd pf = { .fd = g_ctrl_fd, .events = POLLIN };
        int rc = poll(&pf, 1, caches_tick(g_search,false));
        if (rc > 0 && (pf.revents & POLLIN)) {
            int cfd = accept(g_ctrl_fd, NULL, NULL);
            if (cfd >= 0) {
                struct timeval tv = { 5, 0 };
                setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                char cbuf[5120];
                ssize_t n = read(cfd, cbuf, sizeof(cbuf) - 1);
                if (n > 0) {
                    cbuf[n] = '\0';
                    handle_cmd(cfd, cbuf);
                }
                close(cfd);
            }
        }
    }

    pthread_mutex_lock(&g_mu);
    pthread_cond_broadcast(&g_cloud_cv);
    pthread_cond_broadcast(&g_dl_cv);
    pthread_mutex_unlock(&g_mu);
    caches_tick(g_search,true);
    pthread_join(ctid, NULL);
    pthread_join(dtid, NULL);
    queue_save();
    for (int i = 0; i < MAX_TASKS; i++) task_free_files(&g_tasks[i]);
    close(g_ctrl_fd);
    {
        struct stat cur_st;
        if (!ctrl_st_ok || (lstat(g_cfg.sock_path, &cur_st) == 0 &&
            cur_st.st_dev == ctrl_st.st_dev && cur_st.st_ino == ctrl_st.st_ino)) {
            unlink(g_cfg.sock_path);
        }
    }
    search_stop(g_search); search_destroy(g_search); g_search = NULL;
    dhttp_global_cleanup();
    return 0;
}
