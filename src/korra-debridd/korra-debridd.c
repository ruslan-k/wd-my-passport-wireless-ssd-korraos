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

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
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

#define MAX_TASKS       64
#define MAX_CLOUD_FILES 1024
#define MAX_LOG_LINES   128
#define MAX_RETRIES     3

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
    char         cloud_id[128];
    char         cloud_state[64];
    char         current_file[256];
    int          cloud_pct;     /* 0..100 */
    uint64_t     total_bytes;
    uint64_t     done_bytes;
    uint32_t     speed_bps;
    int          files_total;
    int          files_done;
    task_state_t state;
    bool         cancel_req;
    char         error[160];
    time_t       created_at;
    time_t       updated_at;
    time_t       next_poll_at;
    cloud_file_t *ready_files;
    size_t       ready_nfiles;
} debrid_task_t;

static bool task_is_pending(task_state_t s) {
    return (s == DT_QUEUED || s == DT_SUBMITTING || s == DT_CLOUD || s == DT_READY);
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
static pthread_mutex_t       g_mu = PTHREAD_MUTEX_INITIALIZER;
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

static void dlog(const char *fmt, ...) {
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
    FILE *f = fopen(g_cfg.cfg_path, "r");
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
            } else if (strcmp(k, "DEBRID_API_BASE") == 0 && v[0]) {
                snprintf(g_cfg.api_override, sizeof(g_cfg.api_override), "%.255s", v);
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
    if (!g_cfg.incomplete_explicit) {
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

static bool submit_task_to_cloud(debrid_task_t *t, const char *key, char *err, size_t esz) {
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
            dhttp_form_field_t flds[2] = { { "post_processing", "-1" }, { "link", t->source } };
            size_t mlen = 0;
            uint8_t *mp = is_file
                ? dhttp_build_multipart(bnd, flds, 1, "file", t->orig_file[0] ? t->orig_file : "upload.nzb", fdata, flen, &mlen)
                : dhttp_build_multipart(bnd, flds, 2, NULL, NULL, NULL, 0, &mlen);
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
    if (is_file && t->source[0] == '/') unlink(t->source);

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
        char nm[256] = "", dst[64] = "";
        double prog = 0, sz = 0;
        bool dl_present = false, dl_fin = false;
        if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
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
            snprintf(err, esz, "%.159s", dst);
            dhttp_resp_free(&r);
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
        if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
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
            if (json_get_str(r.body, "name", nm, sizeof(nm)) && nm[0]) snprintf(t->name, sizeof(t->name), "%s", nm);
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

static void download_cloud_files(int task_idx, const char *key, cloud_file_t *files, size_t nfiles) {
    char dest_dir[512], inc_dir[540], rel_name[256], cloud_id[128], kind[16];
    int task_id;
    prov_id_t prov;
    pthread_mutex_lock(&g_mu);
    task_id = g_tasks[task_idx].id;
    prov = g_tasks[task_idx].prov;
    snprintf(dest_dir, sizeof(dest_dir), "%s", g_tasks[task_idx].dest_dir);
    snprintf(inc_dir, sizeof(inc_dir), "%s", g_cfg.incomplete_dir);
    snprintf(rel_name, sizeof(rel_name), "%s", g_tasks[task_idx].name);
    snprintf(cloud_id, sizeof(cloud_id), "%s", g_tasks[task_idx].cloud_id);
    snprintf(kind, sizeof(kind), "%s", g_tasks[task_idx].kind);
    g_tasks[task_idx].state = DT_DOWNLOADING;
    g_tasks[task_idx].files_total = (int)nfiles;
    g_tasks[task_idx].files_done = 0;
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

        /* Skip if exact file already exists on SSD */
        struct stat st;
        if (stat(final_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
            (files[i].size == 0 || (uint64_t)st.st_size == files[i].size)) {
            dlog("Skipped already downloaded file: %s", final_path);
            base_done += (uint64_t)st.st_size;
            pthread_mutex_lock(&g_mu);
            g_tasks[task_idx].files_done = (int)(i + 1);
            g_tasks[task_idx].done_bytes = base_done;
            pthread_mutex_unlock(&g_mu);
            continue;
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
            snprintf(last_err, sizeof(last_err), "rename_failed");
            dlog("Atomic move failed: %s -> %s", part_path, final_path);
            break;
        }
        if (stat(final_path, &st) == 0) base_done += (uint64_t)st.st_size;
        if (nfiles <= 8 || i + 1 == nfiles) {
            dlog("Downloaded: %s (%llu B)", final_path, (unsigned long long)st.st_size);
        }
        pthread_mutex_lock(&g_mu);
        g_tasks[task_idx].files_done = (int)(i + 1);
        g_tasks[task_idx].done_bytes = base_done;
        pthread_mutex_unlock(&g_mu);
    }

    pthread_mutex_lock(&g_mu);
    if (g_tasks[task_idx].used) {
        g_tasks[task_idx].speed_bps = 0;
        g_tasks[task_idx].updated_at = time(NULL);
        if (g_tasks[task_idx].cancel_req || strcmp(last_err, "cancelled") == 0) {
            g_tasks[task_idx].state = DT_CANCELLED;
            snprintf(g_tasks[task_idx].error, sizeof(g_tasks[task_idx].error), "cancelled");
        } else if (all_ok) {
            g_tasks[task_idx].state = DT_COMPLETED;
            g_tasks[task_idx].cloud_pct = 100;
            g_tasks[task_idx].error[0] = '\0';
        } else {
            g_tasks[task_idx].state = DT_FAILED;
            snprintf(g_tasks[task_idx].error, sizeof(g_tasks[task_idx].error), "%s", last_err[0] ? last_err : "download_failed");
        }
    }
    pthread_mutex_unlock(&g_mu);
}

static void *cloud_worker(void *arg) {
    (void)arg;
    while (!g_stop) {
        time_t now = time(NULL);
        int work_idx = -1;
        debrid_task_t snap;
        char key[256] = "";

        pthread_mutex_lock(&g_mu);
        int best_prio = 0x7fffffff;
        /* Prefer submitting newly queued tasks immediately, then poll cloud tasks whose timer elapsed */
        for (int pass = 0; pass < 2 && work_idx < 0; pass++) {
            for (int i = 0; i < MAX_TASKS; i++) {
                if (!g_tasks[i].used) continue;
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
            if (g_tasks[work_idx].state == DT_QUEUED) g_tasks[work_idx].state = DT_SUBMITTING;
        }
        pthread_mutex_unlock(&g_mu);

        if (work_idx < 0) {
            usleep(300000);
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
            if (submit_task_to_cloud(&snap, key, err, sizeof(err))) {
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used && !g_tasks[work_idx].cancel_req) {
                    snprintf(g_tasks[work_idx].cloud_id, sizeof(g_tasks[work_idx].cloud_id), "%s", snap.cloud_id);
                    g_tasks[work_idx].state = DT_CLOUD;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "queued");
                    g_tasks[work_idx].next_poll_at = time(NULL);
                    g_tasks[work_idx].updated_at = time(NULL);
                }
                pthread_mutex_unlock(&g_mu);
                dlog("Task #%d submitted to %s (cloud_id=%s)", snap.id, g_provs[snap.prov].name, snap.cloud_id);
            } else {
                pthread_mutex_lock(&g_mu);
                g_tasks[work_idx].state = DT_FAILED;
                snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "%s", err);
                g_tasks[work_idx].updated_at = time(NULL);
                pthread_mutex_unlock(&g_mu);
                dlog("Task #%d submit failed (%s): %s", snap.id, g_provs[snap.prov].name, err);
            }
        } else if (snap.state == DT_CLOUD) {
            cloud_file_t *files = calloc(MAX_CLOUD_FILES, sizeof(cloud_file_t));
            size_t nfiles = 0;
            char err[160] = "";
            int prc = files ? poll_cloud_task(&snap, key, files, &nfiles, err, sizeof(err)) : -1;
            if (prc == 1 && nfiles > 0) {
                /* Shrink heap buffer to exact file count while waiting for SSD download slot */
                cloud_file_t *shrunk = realloc(files, nfiles * sizeof(cloud_file_t));
                if (shrunk) files = shrunk;
                uint64_t sum_sz = 0;
                for (size_t i = 0; i < nfiles; i++) sum_sz += files[i].size;
                bool handed_off = false;
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used && !g_tasks[work_idx].cancel_req) {
                    task_free_files(&g_tasks[work_idx]);
                    if (snap.name[0]) snprintf(g_tasks[work_idx].name, sizeof(g_tasks[work_idx].name), "%s", snap.name);
                    g_tasks[work_idx].cloud_pct = 100;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "ready");
                    if (sum_sz > 0) g_tasks[work_idx].total_bytes = sum_sz;
                    g_tasks[work_idx].files_total = (int)nfiles;
                    g_tasks[work_idx].ready_files = files;
                    g_tasks[work_idx].ready_nfiles = nfiles;
                    g_tasks[work_idx].state = DT_READY;
                    g_tasks[work_idx].updated_at = time(NULL);
                    handed_off = true;
                }
                pthread_mutex_unlock(&g_mu);
                if (handed_off) {
                    dlog("Task #%d ready on %s (%zu file(s)) -> queued for SSD (%s)", snap.id, g_provs[snap.prov].name, nfiles, snap.dest_dir);
                    files = NULL;
                }
            } else if (prc < 0) {
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used) {
                    g_tasks[work_idx].state = DT_FAILED;
                    snprintf(g_tasks[work_idx].error, sizeof(g_tasks[work_idx].error), "%s", err[0] ? err : "cloud_failed");
                    g_tasks[work_idx].updated_at = time(NULL);
                }
                pthread_mutex_unlock(&g_mu);
                dlog("Task #%d failed on %s: %s", snap.id, g_provs[snap.prov].name, err);
            } else {
                pthread_mutex_lock(&g_mu);
                if (g_tasks[work_idx].used) {
                    if (snap.name[0]) snprintf(g_tasks[work_idx].name, sizeof(g_tasks[work_idx].name), "%s", snap.name);
                    g_tasks[work_idx].cloud_pct = snap.cloud_pct;
                    snprintf(g_tasks[work_idx].cloud_state, sizeof(g_tasks[work_idx].cloud_state), "%s", snap.cloud_state);
                    if (snap.total_bytes > 0) g_tasks[work_idx].total_bytes = snap.total_bytes;
                    g_tasks[work_idx].next_poll_at = time(NULL) + 4;
                    g_tasks[work_idx].updated_at = time(NULL);
                }
                pthread_mutex_unlock(&g_mu);
            }
            free(files);
        }
    }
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
        if (work_idx >= 0) {
            files = g_tasks[work_idx].ready_files;
            nfiles = g_tasks[work_idx].ready_nfiles;
            g_tasks[work_idx].ready_files = NULL;
            g_tasks[work_idx].ready_nfiles = 0;
            g_tasks[work_idx].state = DT_DOWNLOADING;
            tid = g_tasks[work_idx].id;
            prov = g_tasks[work_idx].prov;
            snprintf(key, sizeof(key), "%s", g_cfg.keys[prov]);
            snprintf(dest_dir, sizeof(dest_dir), "%s", g_tasks[work_idx].dest_dir);
        }
        pthread_mutex_unlock(&g_mu);

        if (work_idx < 0 || !files) {
            usleep(300000);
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
        char edl[600], einc[620], buf[1600];
        json_esc(g_cfg.download_dir, edl, sizeof(edl));
        json_esc(g_cfg.incomplete_dir, einc, sizeof(einc));
        int active_cnt = 0;
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && (g_tasks[i].state == DT_QUEUED || g_tasks[i].state == DT_SUBMITTING ||
                g_tasks[i].state == DT_CLOUD || g_tasks[i].state == DT_READY || g_tasks[i].state == DT_DOWNLOADING)) active_cnt++;
        }
        snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"active\":\"%s\",\"download_dir\":\"%s\",\"incomplete_dir\":\"%s\","
            "\"pause_on_battery\":%s,\"active_tasks\":%d,\"rss_kb\":%llu,\"providers\":[",
            g_cfg.active_prov, edl, einc,
            g_cfg.pause_on_battery ? "true" : "false", active_cnt,
            (unsigned long long)read_rss_kb());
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
            char en[520], ed[600], ec[128], ee[320], ef[520], row[2600];
            json_esc(t->name, en, sizeof(en));
            json_esc(t->dest_dir, ed, sizeof(ed));
            json_esc(t->cloud_state, ec, sizeof(ec));
            json_esc(t->error, ee, sizeof(ee));
            json_esc(t->current_file, ef, sizeof(ef));
            snprintf(row, sizeof(row),
                "%s{\"id\":%d,\"priority\":%d,\"provider\":\"%s\",\"provider_name\":\"%s\",\"kind\":\"%s\","
                "\"name\":\"%s\",\"dest_dir\":\"%s\",\"current_file\":\"%s\",\"cloud_id\":\"%s\",\"cloud_state\":\"%s\","
                "\"cloud_pct\":%d,\"queue_pos\":%d,\"size\":%llu,\"done\":%llu,\"speed\":%u,"
                "\"files_done\":%d,\"files_total\":%d,\"state\":\"%s\",\"error\":\"%s\"}",
                first ? "" : ",", t->id, t->priority, g_provs[t->prov].id, g_provs[t->prov].name, t->kind,
                en, ed, ef, t->cloud_id, ec, t->cloud_pct, qpos,
                (unsigned long long)t->total_bytes, (unsigned long long)t->done_bytes, t->speed_bps,
                t->files_done, t->files_total, task_state_str(t->state), ee);
            first = false;
            sb_add(&out, &olen, &ocap, row);
        }
        sb_add(&out, &olen, &ocap, "]}\n");
        pthread_mutex_unlock(&g_mu);
    } else if (strncmp(cmd, "add ", 4) == 0) {
        /* Format: add <prov>\t<kind>\t<dest_dir>\t<source>\t<orig_name> */
        char *p1 = cmd + 4;
        char *t1 = strchr(p1, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        char *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
        char *t4 = t3 ? strchr(t3 + 1, '\t') : NULL;
        if (!t1 || !t2 || !t3) {
            sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"bad_args\"}\n");
        } else {
            *t1 = '\0'; *t2 = '\0'; *t3 = '\0';
            if (t4) *t4 = '\0';
            const char *prov_s = p1, *kind = t1 + 1, *dest = t2 + 1, *src = t3 + 1;
            const char *orig = t4 ? (t4 + 1) : "";
            int pi = prov_s[0] ? find_prov(prov_s) : find_prov(g_cfg.active_prov);
            if (pi < 0 || !src[0]) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"invalid_provider_or_source\"}\n");
            } else if (strcmp(kind, "nzb") == 0 && !g_provs[pi].nzb) {
                sb_add(&out, &olen, &ocap, "{\"ok\":false,\"error\":\"nzb_not_supported_by_provider\"}\n");
            } else {
                pthread_mutex_lock(&g_mu);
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
                    snprintf(slot->kind, sizeof(slot->kind), "%.15s", kind[0] ? kind : "magnet");
                    snprintf(slot->source, sizeof(slot->source), "%.4095s", src);
                    snprintf(slot->orig_file, sizeof(slot->orig_file), "%.255s", orig);
                    snprintf(slot->dest_dir, sizeof(slot->dest_dir), "%.511s", dest[0] ? dest : g_cfg.download_dir);
                    if (orig[0]) snprintf(slot->name, sizeof(slot->name), "%.255s", orig);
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
                    pthread_mutex_unlock(&g_mu);
                    char buf[96];
                    snprintf(buf, sizeof(buf), "{\"ok\":true,\"id\":%d}\n", tid);
                    sb_add(&out, &olen, &ocap, buf);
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
            sb_add(&out, &olen, &ocap, ok ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_movable\"}\n");
        }
    } else if (strncmp(cmd, "retry ", 6) == 0) {
        int id = atoi(cmd + 6);
        bool found = false;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < MAX_TASKS; i++) {
            if (g_tasks[i].used && g_tasks[i].id == id &&
                (g_tasks[i].state == DT_FAILED || g_tasks[i].state == DT_CANCELLED)) {
                found = true;
                g_tasks[i].cancel_req = false;
                g_tasks[i].error[0] = '\0';
                g_tasks[i].state = g_tasks[i].cloud_id[0] ? DT_CLOUD : DT_QUEUED;
                g_tasks[i].next_poll_at = time(NULL);
                g_tasks[i].updated_at = time(NULL);
                break;
            }
        }
        pthread_mutex_unlock(&g_mu);
        sb_add(&out, &olen, &ocap, found ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"not_found\"}\n");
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

int main(int argc, char **argv) {
    cfg_defaults();
    const char *cli_cmd = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
            snprintf(g_cfg.cfg_path, sizeof(g_cfg.cfg_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc)
            snprintf(g_cfg.sock_path, sizeof(g_cfg.sock_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "--api-base") == 0 && i + 1 < argc)
            snprintf(g_cfg.api_override, sizeof(g_cfg.api_override), "%s", argv[++i]);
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

    (void)dhttp_global_init();
    cfg_load();

    g_ctrl_fd = open_ctrl_sock(g_cfg.sock_path);
    if (g_ctrl_fd < 0) {
        perror("open_ctrl_sock");
        return 1;
    }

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
        g_stop = 1;
        pthread_join(ctid, NULL);
        close(g_ctrl_fd);
        return 1;
    }
    pthread_attr_destroy(&attr);

    dlog("Started korra-debridd (active=%s, dir=%s)", g_cfg.active_prov, g_cfg.download_dir);

    while (!g_stop) {
        if (g_reload) {
            g_reload = 0;
            cfg_load();
            dlog("Reloaded config (active=%s, dir=%s)", g_cfg.active_prov, g_cfg.download_dir);
        }
        struct pollfd pf = { .fd = g_ctrl_fd, .events = POLLIN };
        int rc = poll(&pf, 1, 500);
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

    pthread_join(ctid, NULL);
    pthread_join(dtid, NULL);
    for (int i = 0; i < MAX_TASKS; i++) task_free_files(&g_tasks[i]);
    close(g_ctrl_fd);
    unlink(g_cfg.sock_path);
    dhttp_global_cleanup();
    return 0;
}
