/*
 * korra_remote.inc — Remote Access (Tailscale + Cloudflare Quick Tunnel),
 * Telegram Notification IPC, Interactive Bot Control Socket, and Telegram 2FA
 * with Offline Backup Recovery Codes and Trusted Devices.
 *
 * Included by korra-webd.c.
 */

#include <grp.h>
#include <sys/un.h>

#define MAX_PENDING_2FA     16
#define MAX_BACKUP_CODES    8
#define MAX_TRUSTED_DEVS    8
#define TFA_TTL_S           120
#define TFA_MAX_ATTEMPTS    5

typedef enum {
    TFA_POL_REMOTE_ONLY = 0,
    TFA_POL_ALWAYS      = 1
} tfa_policy_t;

typedef enum {
    TFA_ST_PENDING  = 0,
    TFA_ST_APPROVED = 1,
    TFA_ST_DENIED   = 2,
    TFA_ST_CONSUMED = 3
} tfa_state_t;

typedef struct {
    bool         enabled;
    tfa_policy_t policy;
    int          trust_days;
    char         backup_hashes[MAX_BACKUP_CODES][104]; /* "<16hex_salt>:<64hex_sha256>" */
    int          backup_count;
} tfa_cfg_t;

typedef struct {
    char   id[17];        /* 16 hex id for UI revoke */
    char   hash[65];      /* sha256(token) hex */
    char   label[80];     /* UA / source summary */
    char   ip[64];
    time_t created_at;
    time_t expires_at;
} trusted_dev_t;

typedef struct {
    char          challenge_id[65];
    char          code[7];
    uint32_t      peer_ip;
    char          ip_str[64];
    char          ua_short[96];
    char          source[48];
    char          ts_user[128];
    time_t        created_at;
    time_t        expires_at;
    int           attempts;
    tfa_state_t   state;
    bool          is_setup; /* true for /api/2fa/setup/begin verification */
    bool          tg_sent;
} pending_2fa_t;

typedef struct {
    uint32_t ip;
    time_t   last_send;
} tfa_send_rl_t;

typedef struct {
    bool   allow_webdav;
    bool   allow_media;
    bool   allow_admin_ops;
    time_t mtime;
    time_t last_check;
} remote_policy_cache_t;

static char g_ts_tunnel_sock[108] = "/run/korra-webd-tunnel.sock";
static char g_ctl_sock[108]       = "/run/korra-webd-ctl.sock";
static char g_tgd_sock[108]       = "/run/korra-tgd.sock";
static char g_ts_host_file[256]   = "/run/korra-tailscale-host";
static char g_cf_host_file[256]   = "/run/korra-cf-host";
static int  g_cf_port             = 8088;
static int  g_ts_tunnel_sfd       = -1;
static int  g_cf_tunnel_sfd       = -1;
static int  g_ctl_sfd             = -1;

static pending_2fa_t g_pending_2fa[MAX_PENDING_2FA];
static tfa_send_rl_t g_tfa_rl[16];
static time_t        g_tfa_global_win = 0;
static int           g_tfa_global_cnt = 0;
static remote_policy_cache_t g_ts_pol_cache = { true, true, false, 0, 0 };
static remote_policy_cache_t g_cf_pol_cache = { true, true, false, 0, 0 };

static const char *remote_ts_mgr(void) {
    const char *e = getenv("KORRA_TS_MGR");
    return (e && e[0]) ? e : "/usr/sbin/korra-tailscale";
}

static const char *remote_cf_mgr(void) {
    const char *e = getenv("KORRA_CF_MGR");
    return (e && e[0]) ? e : "/usr/sbin/korra-cloudflared";
}

static const char *remote_tgd_init(void) {
    const char *e = getenv("KORRA_TGD_INIT");
    return (e && e[0]) ? e : "/etc/init.d/S69korra-tgd";
}

static void bytes_to_hex_lower(const uint8_t *in, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2]     = hx[in[i] >> 4];
        out[i * 2 + 1] = hx[in[i] & 0xF];
    }
    out[n * 2] = '\0';
}

static uint32_t fnv1a_u32(const char *s) {
    uint32_t h = 2166136261U;
    for (; s && *s; s++) {
        h ^= (uint8_t)*s;
        h *= 16777619U;
    }
    return h | 0x80000000U;
}

static bool remote_json_get_bool(const char *json, const char *key, bool *out) {
    if (!json || !key || !out) return false;
    return book_json_get_bool(json, key, out);
}

/* ---- Local Unix Socket Helper to korra-tgd ---- */

static bool tgd_ipc_call(const char *req_json, char *resp, size_t resp_sz, int timeout_ms) {
    if (resp && resp_sz > 0) resp[0] = '\0';
    if (!g_tgd_sock[0]) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;

    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    if (tv.tv_sec == 0 && tv.tv_usec < 100000) tv.tv_usec = 100000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un su;
    memset(&su, 0, sizeof(su));
    su.sun_family = AF_UNIX;
    snprintf(su.sun_path, sizeof(su.sun_path), "%.107s", g_tgd_sock);
    while (connect(fd, (struct sockaddr *)&su, sizeof(su)) != 0) {
        if (errno == EINTR && g_running) continue;
        close(fd);
        return false;
    }
    size_t len = strlen(req_json);
    bool wok = (write_all(fd, req_json, len) == (ssize_t)len);
    if (wok && (len == 0 || req_json[len - 1] != '\n')) {
        wok = (write_all(fd, "\n", 1) == 1);
    }
    if (!wok) { close(fd); return false; }
    shutdown(fd, SHUT_WR);

    if (resp && resp_sz > 1) {
        size_t got = 0;
        while (got + 1 < resp_sz) {
            ssize_t n = read(fd, resp + got, resp_sz - 1 - got);
            if (n < 0 && errno == EINTR && g_running) continue;
            if (n <= 0) break;
            got += (size_t)n;
        }
        resp[got] = '\0';
        close(fd);
        return got > 0;
    }
    close(fd);
    return true;
}

static void remote_notify_async(const char *category, const char *severity,
                                const char *dedup_key, int cooldown_s, const char *text) {
    if (!text || !text[0] || !g_tgd_sock[0]) return;
    char et[1024], ed[128];
    json_escape(text, et, sizeof(et));
    json_escape(dedup_key ? dedup_key : "", ed, sizeof(ed));
    char payload[1536];
    snprintf(payload, sizeof(payload),
             "{\"op\":\"notify\",\"category\":\"%s\",\"severity\":\"%s\","
             "\"dedup_key\":\"%s\",\"cooldown\":%d,\"text\":\"%s\"}\n",
             category ? category : "security",
             severity ? severity : "info",
             ed, cooldown_s, et);
    char dummy[128];
    (void)tgd_ipc_call(payload, dummy, sizeof(dummy), 250);
}

/* ---- Tunnel Host Allowlist, Policy & Peer IP Extraction ---- */

static bool remote_file_contains_host(const char *path, const char *host) {
    if (!path || !path[0] || !host || !host[0]) return false;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    char *p = buf;
    while (*p) {
        char *eol = strpbrk(p, "\r\n");
        if (eol) *eol = '\0';
        while (*p == ' ' || *p == '\t') p++;
        if (*p && strcasecmp(p, host) == 0) return true;
        if (!eol) break;
        p = eol + 1;
    }
    return false;
}

static bool remote_cf_is_active_host(void) {
    struct stat st;
    return (g_cf_host_file[0] && lstat(g_cf_host_file, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 4);
}

static bool remote_cf_provider_is_pinggy(void) {
    const char *st_path = getenv("KORRA_CF_STATE");
    if (!st_path || !st_path[0]) st_path = "/run/korra-cf-state";
    int fd = open(st_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return (strstr(buf, "provider=pinggy") != NULL || strstr(buf, "PROVIDER=pinggy") != NULL);
}

static bool remote_file_nonempty(const char *path) {
    struct stat st;
    return (path && path[0] && lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0);
}

static bool remote_host_allowed(const char *hbuf) {
    if (!hbuf || !hbuf[0]) return false;
    if (g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE) {
        return remote_file_contains_host(g_cf_host_file, hbuf);
    }
    if (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE) {
        if (remote_file_contains_host(g_ts_host_file, hbuf)) return true;
        /* Only fall back to *.ts.net before korra-tailscale has populated g_ts_host_file */
        if (!remote_file_nonempty(g_ts_host_file)) {
            size_t alen = strlen(hbuf);
            if (alen > 7 && strcasecmp(hbuf + alen - 7, ".ts.net") == 0) return true;
        }
        return false;
    }
    return false;
}

static void remote_load_policy(tunnel_kind_t kind, bool *allow_webdav, bool *allow_media, bool *allow_admin_ops) {
    remote_policy_cache_t *c = (kind == TUNNEL_CLOUDFLARE) ? &g_cf_pol_cache : &g_ts_pol_cache;
    time_t now = time(NULL);
    if (now - c->last_check >= 2) {
        c->last_check = now;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", g_cfg_dir,
                 kind == TUNNEL_CLOUDFLARE ? "cloudflare.conf" : "tailscale.conf");
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            if (st.st_mtime != c->mtime) {
                c->mtime = st.st_mtime;
                c->allow_webdav = true;
                c->allow_media = true;
                c->allow_admin_ops = false;
                FILE *f = fopen(path, "r");
                if (f) {
                    char line[128];
                    while (fgets(line, sizeof(line), f)) {
                        if (strncmp(line, "ALLOW_WEBDAV=0", 14) == 0) c->allow_webdav = false;
                        else if (strncmp(line, "ALLOW_WEBDAV=1", 14) == 0) c->allow_webdav = true;
                        else if (strncmp(line, "ALLOW_MEDIA=0", 13) == 0) c->allow_media = false;
                        else if (strncmp(line, "ALLOW_MEDIA=1", 13) == 0) c->allow_media = true;
                        else if (strncmp(line, "ALLOW_ADMIN_OPS=0", 17) == 0) c->allow_admin_ops = false;
                        else if (strncmp(line, "ALLOW_ADMIN_OPS=1", 17) == 0) c->allow_admin_ops = true;
                    }
                    fclose(f);
                }
            }
        } else {
            c->mtime = 0;
            c->allow_webdav = true;
            c->allow_media = true;
            c->allow_admin_ops = false;
        }
    }
    if (allow_webdav) *allow_webdav = c->allow_webdav;
    if (allow_media) *allow_media = c->allow_media;
    if (allow_admin_ops) *allow_admin_ops = c->allow_admin_ops;
}

static bool parse_ip_str_to_u32(const char *ip, uint32_t *out_u32) {
    if (!ip || !ip[0]) return false;
    char clean[64];
    size_t i = 0;
    while (*ip == ' ' || *ip == '\t') ip++;
    while (ip[i] && ip[i] != ',' && ip[i] != ' ' && ip[i] != '\t' && i + 1 < sizeof(clean)) {
        clean[i] = ip[i];
        i++;
    }
    clean[i] = '\0';
    struct in_addr v4;
    if (inet_pton(AF_INET, clean, &v4) == 1) {
        *out_u32 = v4.s_addr;
        return true;
    }
    struct in6_addr v6;
    if (inet_pton(AF_INET6, clean, &v6) == 1) {
        *out_u32 = fnv1a_u32(clean);
        return true;
    }
    return false;
}

static bool extract_rightmost_ip(const char *val, char *out, size_t out_sz) {
    if (!val || !val[0] || !out || out_sz < 2) return false;
    size_t len = strlen(val);
    while (len > 0 && (val[len - 1] == ' ' || val[len - 1] == '\t' || val[len - 1] == ',')) len--;
    if (len == 0) return false;
    size_t start = len;
    while (start > 0 && val[start - 1] != ',') start--;
    while (start < len && (val[start] == ' ' || val[start] == '\t')) start++;
    while (len > start && (val[len - 1] == ' ' || val[len - 1] == '\t')) len--;
    size_t n = len - start;
    if (n == 0 || n >= out_sz) return false;
    memcpy(out, val + start, n);
    out[n] = '\0';
    return true;
}

static void remote_resolve_peer(const char *hdrs, uint32_t *peer_ip) {
    g_client_conn.client_ip_str[0] = '\0';
    g_client_conn.ts_user[0] = '\0';
    g_client_conn.is_funnel = false;

    if (g_client_conn.tunnel_kind == TUNNEL_NONE) {
        struct in_addr a;
        a.s_addr = *peer_ip;
        (void)inet_ntop(AF_INET, &a, g_client_conn.client_ip_str, sizeof(g_client_conn.client_ip_str));
        return;
    }

    char ip_hdr[256] = "";
    bool take_rightmost = true;
    if (g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE) {
        bool is_pinggy = remote_cf_provider_is_pinggy();
        if (!is_pinggy && extract_header_val(hdrs, "CF-Connecting-IP", ip_hdr, sizeof(ip_hdr)) && ip_hdr[0]) {
            take_rightmost = false;
        } else {
            ip_hdr[0] = '\0';
            (void)extract_header_val(hdrs, "X-Forwarded-For", ip_hdr, sizeof(ip_hdr));
        }
    } else if (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE) {
        char funnel_hdr[32] = "";
        if (extract_header_val(hdrs, "Tailscale-Funnel-Request", funnel_hdr, sizeof(funnel_hdr)) && funnel_hdr[0]) {
            g_client_conn.is_funnel = true;
            g_client_conn.ts_user[0] = '\0';
        } else {
            (void)extract_header_val(hdrs, "Tailscale-User-Login", g_client_conn.ts_user, sizeof(g_client_conn.ts_user));
        }
        (void)extract_header_val(hdrs, "X-Forwarded-For", ip_hdr, sizeof(ip_hdr));
    }

    if (ip_hdr[0]) {
        char picked[64] = "";
        bool have = false;
        if (take_rightmost) {
            /* Reverse proxies (tailscaled, Pinggy) append the true peer IP to the right of X-Forwarded-For */
            have = extract_rightmost_ip(ip_hdr, picked, sizeof(picked));
        } else {
            char *p = ip_hdr;
            while (*p == ' ' || *p == '\t') p++;
            size_t l = strlen(p);
            while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) l--;
            if (l > 0 && l < sizeof(picked) && memchr(p, ',', l) == NULL) {
                memcpy(picked, p, l);
                picked[l] = '\0';
                have = true;
            }
        }
        uint32_t parsed = 0;
        if (have && parse_ip_str_to_u32(picked, &parsed)) {
            *peer_ip = parsed;
            snprintf(g_client_conn.client_ip_str, sizeof(g_client_conn.client_ip_str), "%.63s", picked);
            return;
        }
    }
    snprintf(g_client_conn.client_ip_str, sizeof(g_client_conn.client_ip_str), "%s",
             g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "cloudflare" :
             g_client_conn.is_funnel ? "tailscale-funnel" : "tailscale");
}

static void summarize_user_agent(const char *hdrs, char *out, size_t out_sz) {
    char ua[256] = "";
    if (!extract_header_val(hdrs, "User-Agent", ua, sizeof(ua)) || !ua[0]) {
        snprintf(out, out_sz, "Browser");
        return;
    }
    const char *br = "Browser";
    if (strstr(ua, "Edg/")) br = "Edge";
    else if (strstr(ua, "OPR/") || strstr(ua, "Opera")) br = "Opera";
    else if (strstr(ua, "Firefox/")) br = "Firefox";
    else if (strstr(ua, "Chrome/") || strstr(ua, "CriOS/")) br = "Chrome";
    else if (strstr(ua, "Safari/")) br = "Safari";
    else if (strstr(ua, "curl/")) br = "curl";

    const char *os = "";
    if (strstr(ua, "iPhone") || strstr(ua, "iPad")) os = "iOS";
    else if (strstr(ua, "Android")) os = "Android";
    else if (strstr(ua, "Mac OS X") || strstr(ua, "Macintosh")) os = "macOS";
    else if (strstr(ua, "Windows")) os = "Windows";
    else if (strstr(ua, "Linux")) os = "Linux";

    if (os[0]) snprintf(out, out_sz, "%s · %s", br, os);
    else snprintf(out, out_sz, "%s", br);
}

static bool remote_is_admin_op(const char *method, const char *target) {
    if (strcmp(target, "/api/system/backup") == 0) return true;
    if (strcmp(target, "/api/system/logs") == 0) return true;
    if (strcmp(target, "/api/cloud/recovery-config") == 0) return true;
    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0 || strcmp(method, "OPTIONS") == 0)
        return false;
    if (strcmp(target, "/api/system/ota") == 0 ||
        strcmp(target, "/api/system/power") == 0 ||
        strcmp(target, "/api/system/firewall") == 0 ||
        strcmp(target, "/api/system/tls") == 0 ||
        strcmp(target, "/api/system/smb") == 0 ||
        strcmp(target, "/api/system/webdav") == 0 ||
        strcmp(target, "/api/system/time") == 0 ||
        strcmp(target, "/api/system/battery-protect") == 0 ||
        strcmp(target, "/api/system/idle-poweroff") == 0 ||
        strcmp(target, "/api/system/resources") == 0 ||
        strcmp(target, "/api/system/lang") == 0 ||
        strncmp(target, "/api/system/app-passwords", 25) == 0 ||
        strncmp(target, "/api/system/ssh", 15) == 0 ||
        strncmp(target, "/api/ssh", 8) == 0 ||
        strncmp(target, "/api/memory/", 12) == 0 ||
        strcmp(target, "/api/storage/trim") == 0 ||
        strcmp(target, "/api/storage/fsck") == 0 ||
        strncmp(target, "/api/network/", 13) == 0 ||
        strcmp(target, "/api/auth/password") == 0 ||
        strncmp(target, "/api/2fa/", 9) == 0 ||
        strncmp(target, "/api/telegram/", 14) == 0 ||
        strncmp(target, "/api/remote/", 12) == 0 ||
        strncmp(target, "/api/cloud/", 11) == 0 ||
        strncmp(target, "/api/sync/", 10) == 0 ||
        strcmp(target, "/api/slsk/config") == 0 ||
        strcmp(target, "/api/debrid/config") == 0 ||
        strcmp(target, "/api/knowledge/download") == 0 ||
        strcmp(target, "/api/knowledge/config") == 0 ||
        strcmp(target, "/api/music/scrobble/config") == 0 ||
        strncmp(target, "/api/music/scrobble/lastfm/", 27) == 0 ||
        strncmp(target, "/api/sd/", 8) == 0 ||
        strncmp(target, "/api/import/", 12) == 0 ||
        strcmp(target, "/api/vault/restore") == 0) {
        return true;
    }
    return false;
}

static bool remote_check_policy(int cfd, const char *method, const char *target) {
    if (g_client_conn.tunnel_kind == TUNNEL_NONE) return true;

    bool allow_webdav = true, allow_media = true, allow_admin = false;
    remote_load_policy(g_client_conn.tunnel_kind, &allow_webdav, &allow_media, &allow_admin);

    if (!allow_webdav && (strcmp(target, "/dav") == 0 || strncmp(target, "/dav/", 5) == 0)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"remote_webdav_disabled\"}");
        return false;
    }
    if (!allow_media && (
            sub_is_route(target) || abs_is_route(target) ||
            strcmp(target, "/opds") == 0 || strncmp(target, "/opds/", 6) == 0 ||
            strncmp(target, "/koreader/", 10) == 0 ||
            strncmp(target, "/api/v1/", 8) == 0 || strncmp(target, "/api/v2/", 8) == 0)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"remote_media_disabled\"}");
        return false;
    }
    if (!allow_admin && remote_is_admin_op(method, target)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"remote_admin_ops_disabled\"}");
        return false;
    }
    return true;
}

/* ---- Telegram 2FA Config, Backup Codes & Trusted Devices ---- */

static void tfa_cfg_load(tfa_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->enabled = false;
    c->policy = TFA_POL_REMOTE_ONLY;
    c->trust_days = 7;

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/2fa.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return; }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "ENABLED")) c->enabled = (atoi(v) != 0);
        else if (!strcmp(k, "POLICY")) c->policy = (!strcmp(v, "always")) ? TFA_POL_ALWAYS : TFA_POL_REMOTE_ONLY;
        else if (!strcmp(k, "TRUST_DAYS")) c->trust_days = atoi(v);
        else if (!strcmp(k, "BACKUP") && c->backup_count < MAX_BACKUP_CODES && strlen(v) == 81 && v[16] == ':') {
            snprintf(c->backup_hashes[c->backup_count++], 104, "%s", v);
        }
    }
    fclose(f);
    if (c->trust_days < 0) c->trust_days = 0;
    if (c->trust_days > 90) c->trust_days = 90;
}

static bool tfa_cfg_save(const tfa_cfg_t *c) {
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/2fa.conf", g_cfg_dir);
    snprintf(tmp, sizeof(tmp), "%s/.2fa.conf.tmp", g_cfg_dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    char buf[2048];
    size_t pos = (size_t)snprintf(buf, sizeof(buf),
        "ENABLED=%d\nPOLICY=%s\nTRUST_DAYS=%d\n",
        c->enabled ? 1 : 0,
        c->policy == TFA_POL_ALWAYS ? "always" : "remote_only",
        c->trust_days);
    for (int i = 0; i < c->backup_count && i < MAX_BACKUP_CODES && pos + 120 < sizeof(buf); i++) {
        if (c->backup_hashes[i][0])
            pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "BACKUP=%s\n", c->backup_hashes[i]);
    }
    bool ok = (write_all(fd, buf, pos) == (ssize_t)pos);
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static bool tfa_hash_backup_code(const char *salt_hex16, const char *norm_code, char out[104]) {
    char msg[128];
    int n = snprintf(msg, sizeof(msg), "korra-2fa:%s:%s", salt_hex16, norm_code);
    if (n <= 0 || (size_t)n >= sizeof(msg)) return false;
    uint8_t dig[32];
    if (!sha256_compute((const uint8_t *)msg, (size_t)n, dig)) return false;
    secure_zero(msg, sizeof(msg));
    char hhex[65];
    bytes_to_hex_lower(dig, 32, hhex);
    secure_zero(dig, sizeof(dig));
    snprintf(out, 104, "%.16s:%s", salt_hex16, hhex);
    return true;
}

static void tfa_normalize_backup_code(const char *in, char *out, size_t out_sz) {
    size_t j = 0;
    for (size_t i = 0; in && in[i] && j + 1 < out_sz; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c)) out[j++] = (char)toupper(c);
    }
    out[j] = '\0';
}

static bool tfa_generate_backup_codes(tfa_cfg_t *c, char plain_codes[MAX_BACKUP_CODES][16]) {
    /* Unambiguous Crockford-like alphabet (no 0/O/1/I/L) */
    static const char alpha[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
    c->backup_count = 0;
    for (int k = 0; k < MAX_BACKUP_CODES; k++) {
        uint8_t rnd[20];
        if (!read_urandom(rnd, sizeof(rnd))) return false;
        char raw[13];
        for (int i = 0; i < 12; i++) raw[i] = alpha[rnd[i] % (sizeof(alpha) - 1)];
        raw[12] = '\0';
        snprintf(plain_codes[k], 16, "%.4s-%.4s-%.4s", raw, raw + 4, raw + 8);
        char salt[17];
        bytes_to_hex_lower(rnd + 12, 8, salt);
        secure_zero(rnd, sizeof(rnd));
        if (!tfa_hash_backup_code(salt, raw, c->backup_hashes[c->backup_count])) return false;
        secure_zero(raw, sizeof(raw));
        c->backup_count++;
    }
    return true;
}

static bool tfa_consume_backup_code(const char *input_code, int *remaining_out) {
    char norm[32];
    tfa_normalize_backup_code(input_code, norm, sizeof(norm));
    if (strlen(norm) != 12) return false;

    tfa_cfg_t c;
    tfa_cfg_load(&c);
    int matched = -1;
    for (int i = 0; i < c.backup_count; i++) {
        if (strlen(c.backup_hashes[i]) != 81 || c.backup_hashes[i][16] != ':') continue;
        char salt[17];
        memcpy(salt, c.backup_hashes[i], 16);
        salt[16] = '\0';
        char cand[104];
        if (tfa_hash_backup_code(salt, norm, cand) && ct_streq(cand, c.backup_hashes[i])) {
            matched = i;
        }
        secure_zero(cand, sizeof(cand));
    }
    secure_zero(norm, sizeof(norm));
    if (matched < 0) return false;

    for (int i = matched; i + 1 < c.backup_count; i++) {
        memcpy(c.backup_hashes[i], c.backup_hashes[i + 1], sizeof(c.backup_hashes[0]));
    }
    c.backup_count--;
    c.backup_hashes[c.backup_count][0] = '\0';
    if (!tfa_cfg_save(&c)) return false;
    if (remaining_out) *remaining_out = c.backup_count;
    return true;
}

static int trusted_devs_load(trusted_dev_t out[MAX_TRUSTED_DEVS]) {
    memset(out, 0, MAX_TRUSTED_DEVS * sizeof(trusted_dev_t));
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/2fa_trusted.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    time_t now = time(NULL);
    int cnt = 0;
    char line[320];
    while (fgets(line, sizeof(line), f) && cnt < MAX_TRUSTED_DEVS) {
        line[strcspn(line, "\r\n")] = '\0';
        /* Format: id|hash|created|expires|ip|label */
        char *p1 = strchr(line, '|'); if (!p1) continue; *p1++ = '\0';
        char *p2 = strchr(p1, '|');   if (!p2) continue; *p2++ = '\0';
        char *p3 = strchr(p2, '|');   if (!p3) continue; *p3++ = '\0';
        char *p4 = strchr(p3, '|');   if (!p4) continue; *p4++ = '\0';
        char *p5 = strchr(p4, '|');   if (!p5) continue; *p5++ = '\0';
        time_t exp = (time_t)strtoll(p3, NULL, 10);
        if (exp <= now || strlen(line) != 16 || strlen(p1) != 64) continue;
        snprintf(out[cnt].id, sizeof(out[cnt].id), "%.16s", line);
        snprintf(out[cnt].hash, sizeof(out[cnt].hash), "%.64s", p1);
        out[cnt].created_at = (time_t)strtoll(p2, NULL, 10);
        out[cnt].expires_at = exp;
        snprintf(out[cnt].ip, sizeof(out[cnt].ip), "%.63s", p4);
        snprintf(out[cnt].label, sizeof(out[cnt].label), "%.79s", p5);
        cnt++;
    }
    fclose(f);
    return cnt;
}

static bool trusted_devs_save(const trusted_dev_t arr[MAX_TRUSTED_DEVS], int cnt) {
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/2fa_trusted.conf", g_cfg_dir);
    snprintf(tmp, sizeof(tmp), "%s/.2fa_trusted.conf.tmp", g_cfg_dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (int i = 0; i < cnt && i < MAX_TRUSTED_DEVS; i++) {
        char line[320];
        int n = snprintf(line, sizeof(line), "%s|%s|%lld|%lld|%s|%s\n",
                         arr[i].id, arr[i].hash,
                         (long long)arr[i].created_at, (long long)arr[i].expires_at,
                         arr[i].ip, arr[i].label);
        if (n > 0 && write_all(fd, line, (size_t)n) != (ssize_t)n) { ok = false; break; }
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static int trusted_devs_clear_all(void) {
    trusted_dev_t arr[MAX_TRUSTED_DEVS];
    int cnt = trusted_devs_load(arr);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/2fa_trusted.conf", g_cfg_dir);
    unlink(path);
    return cnt;
}

static bool extract_cookie_named(const char *hdrs, const char *cname, char out[65]) {
    size_t clen = strlen(cname);
    const char *p = hdrs;
    while ((p = strcasestr(p, "\r\nCookie:")) != NULL) {
        p += 9;
        const char *eol = strstr(p, "\r\n");
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        const char *q = p, *end = p + line_len;
        while (q + clen + 1 < end) {
            const char *tok = strstr(q, cname);
            if (!tok || tok >= end) break;
            if ((tok == p || tok[-1] == ' ' || tok[-1] == ';' || tok[-1] == '\t') &&
                tok + clen < end && tok[clen] == '=') {
                tok += clen + 1;
                size_t i = 0;
                while (i < 64 && tok + i < end && isxdigit((unsigned char)tok[i])) {
                    out[i] = tok[i];
                    i++;
                }
                if (i == 64 && (tok + i == end || tok[i] == ';' || tok[i] == ' ' || tok[i] == '\t')) {
                    out[64] = '\0';
                    return true;
                }
            }
            q = tok + 1;
        }
    }
    return false;
}

static bool tfa_check_trusted_cookie(const char *hdrs) {
    char tok[65];
    if (!extract_cookie_named(hdrs, "korra_trust", tok)) return false;
    uint8_t dig[32];
    bool hok = sha256_compute((const uint8_t *)tok, 64, dig);
    secure_zero(tok, sizeof(tok));
    if (!hok) return false;
    char hhex[65];
    bytes_to_hex_lower(dig, 32, hhex);
    secure_zero(dig, sizeof(dig));

    trusted_dev_t arr[MAX_TRUSTED_DEVS];
    int cnt = trusted_devs_load(arr);
    bool match = false;
    for (int i = 0; i < cnt; i++) {
        if (ct_streq(arr[i].hash, hhex)) match = true;
    }
    secure_zero(hhex, sizeof(hhex));
    return match;
}

static bool tfa_mint_trusted_cookie(int trust_days, const char *ip_str, const char *label, char tok_out[65]) {
    if (trust_days <= 0) return false;
    if (!gen_token(tok_out)) return false;
    uint8_t dig[32];
    if (!sha256_compute((const uint8_t *)tok_out, 64, dig)) {
        secure_zero(tok_out, 65);
        return false;
    }
    char hhex[65];
    bytes_to_hex_lower(dig, 32, hhex);
    secure_zero(dig, sizeof(dig));

    uint8_t idrnd[8];
    if (!read_urandom(idrnd, sizeof(idrnd))) {
        secure_zero(tok_out, 65);
        return false;
    }
    trusted_dev_t arr[MAX_TRUSTED_DEVS];
    int cnt = trusted_devs_load(arr);
    if (cnt >= MAX_TRUSTED_DEVS) {
        memmove(&arr[0], &arr[1], (MAX_TRUSTED_DEVS - 1) * sizeof(trusted_dev_t));
        cnt = MAX_TRUSTED_DEVS - 1;
    }
    trusted_dev_t *d = &arr[cnt++];
    memset(d, 0, sizeof(*d));
    bytes_to_hex_lower(idrnd, 8, d->id);
    snprintf(d->hash, sizeof(d->hash), "%s", hhex);
    d->created_at = time(NULL);
    d->expires_at = d->created_at + (time_t)trust_days * 86400;
    snprintf(d->ip, sizeof(d->ip), "%.63s", ip_str && ip_str[0] ? ip_str : "unknown");
    /* Strip delimiter '|' from label */
    size_t j = 0;
    for (size_t i = 0; label && label[i] && j + 1 < sizeof(d->label); i++) {
        char ch = label[i];
        if (ch == '|' || ch == '\r' || ch == '\n') ch = ' ';
        d->label[j++] = ch;
    }
    d->label[j] = '\0';
    secure_zero(hhex, sizeof(hhex));
    return trusted_devs_save(arr, cnt);
}

static bool tfa_gen_6digit(char out[7]) {
    /* Rejection sampling for uniform 000000..999999 without modulo bias */
    for (int tries = 0; tries < 64; tries++) {
        uint32_t v = 0;
        if (!read_urandom((uint8_t *)&v, sizeof(v))) return false;
        if (v < 4294000000U) {
            snprintf(out, 7, "%06u", (unsigned)(v % 1000000U));
            return true;
        }
    }
    return false;
}

static bool tfa_check_send_ratelimit(uint32_t ip) {
    time_t now = time(NULL);
    if (now - g_tfa_global_win > 600) {
        g_tfa_global_win = now;
        g_tfa_global_cnt = 0;
    }
    if (g_tfa_global_cnt >= 10) return false;
    int free_i = -1, oldest_i = 0;
    for (int i = 0; i < 16; i++) {
        if (g_tfa_rl[i].ip == ip && g_tfa_rl[i].last_send > 0) {
            if (now - g_tfa_rl[i].last_send < 10) return false;
            g_tfa_rl[i].last_send = now;
            g_tfa_global_cnt++;
            return true;
        }
        if (g_tfa_rl[i].last_send == 0 && free_i < 0) free_i = i;
        if (g_tfa_rl[i].last_send < g_tfa_rl[oldest_i].last_send) oldest_i = i;
    }
    int idx = (free_i >= 0) ? free_i : oldest_i;
    g_tfa_rl[idx].ip = ip;
    g_tfa_rl[idx].last_send = now;
    g_tfa_global_cnt++;
    return true;
}

static bool tfa_is_enabled(void) {
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    bool en = tc.enabled;
    secure_zero(&tc, sizeof(tc));
    return en;
}

static void tfa_clear_pending(void) {
    secure_zero(g_pending_2fa, sizeof(g_pending_2fa));
}

static pending_2fa_t *tfa_alloc_challenge(void) {
    time_t now = time(NULL);
    int pick = 0;
    for (int i = 0; i < MAX_PENDING_2FA; i++) {
        if (!g_pending_2fa[i].challenge_id[0] || g_pending_2fa[i].expires_at <= now ||
            g_pending_2fa[i].state == TFA_ST_CONSUMED) {
            pick = i;
            break;
        }
        if (g_pending_2fa[i].created_at < g_pending_2fa[pick].created_at) pick = i;
    }
    secure_zero(&g_pending_2fa[pick], sizeof(g_pending_2fa[pick]));
    return &g_pending_2fa[pick];
}

static bool tfa_gen_challenge_id(char out[65]) {
    if (!gen_token(out)) return false;
    out[32] = '\0'; /* 16 CSPRNG bytes = 128-bit hex ID so Telegram callback_data <= 44 bytes (limit 64) */
    return true;
}

static pending_2fa_t *tfa_find_challenge(const char *cid) {
    if (!cid || strlen(cid) != 32) return NULL;
    for (int i = 0; i < MAX_PENDING_2FA; i++) {
        if (g_pending_2fa[i].challenge_id[0] && ct_streq(g_pending_2fa[i].challenge_id, cid))
            return &g_pending_2fa[i];
    }
    return NULL;
}

static bool tfa_send_to_tgd(const pending_2fa_t *p) {
    char ecid[140], ecode[24], esrc[96], eip[128], etsu[256], eua[192];
    json_escape(p->challenge_id, ecid, sizeof(ecid));
    json_escape(p->code, ecode, sizeof(ecode));
    json_escape(p->source, esrc, sizeof(esrc));
    json_escape(p->ip_str, eip, sizeof(eip));
    json_escape(p->ts_user, etsu, sizeof(etsu));
    json_escape(p->ua_short, eua, sizeof(eua));

    char req[1400];
    snprintf(req, sizeof(req),
             "{\"op\":\"2fa_send\",\"challenge_id\":\"%s\",\"code\":\"%s\","
             "\"source\":\"%s\",\"ip\":\"%s\",\"ts_user\":\"%s\",\"ua\":\"%s\","
             "\"expires_in\":%d}\n",
             ecid, ecode, esrc, eip, etsu, eua, TFA_TTL_S);
    char resp[256] = "";
    return tgd_ipc_call(req, resp, sizeof(resp), 600) && strstr(resp, "\"ok\":true") != NULL;
}

static void tfa_notify_tgd_resolve(const char *cid, const char *result) {
    char req[256], dummy[128];
    snprintf(req, sizeof(req), "{\"op\":\"2fa_resolve\",\"challenge_id\":\"%.64s\",\"result\":\"%.24s\"}\n", cid, result);
    (void)tgd_ipc_call(req, dummy, sizeof(dummy), 300);
}

static bool tfa_issue_session_response(int fd, bool trust_device, const char *ip_str, const char *label) {
    time_t now = time(NULL);
    int slot = 0;
    time_t oldest = g_sessions[0].expires;
    for (int i = 1; i < MAX_SESSIONS; i++) {
        if (g_sessions[i].expires < oldest) { oldest = g_sessions[i].expires; slot = i; }
    }
    if (!gen_token(g_sessions[slot].token)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return false;
    }
    g_sessions[slot].expires = now + SESSION_TTL_S;

    bool sec_cookie = (g_client_conn.is_tls || g_client_conn.is_tunnel || g_force_https);
    char extra[512];
    int pos = snprintf(extra, sizeof(extra),
        "Set-Cookie: korra_sid=%s; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=%d\r\n",
        g_sessions[slot].token, sec_cookie ? " Secure;" : "", SESSION_TTL_S);

    if (trust_device) {
        tfa_cfg_t tc;
        tfa_cfg_load(&tc);
        if (tc.trust_days > 0) {
            char ttok[65];
            if (tfa_mint_trusted_cookie(tc.trust_days, ip_str, label, ttok)) {
                snprintf(extra + pos, sizeof(extra) - (size_t)pos,
                         "Set-Cookie: korra_trust=%s; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=%d\r\n",
                         ttok, sec_cookie ? " Secure;" : "", tc.trust_days * 86400);
                secure_zero(ttok, sizeof(ttok));
            }
        }
    }

    const char *resp = "{\"ok\":true,\"user\":\"admin\",\"status\":\"approved\"}";
    send_http(fd, 200, "OK", "application/json; charset=utf-8", extra, resp, strlen(resp));
    return true;
}

/* Called from handle_login() after password has been verified.
   Returns true if 2FA challenge was initiated and response sent. */
static bool tfa_maybe_intercept_login(int fd, const char *hdrs, uint32_t peer_ip) {
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    if (!tc.enabled) return false;

    bool is_remote = g_client_conn.is_tunnel;
    if (tc.policy == TFA_POL_REMOTE_ONLY && !is_remote) return false;

    if (tc.trust_days > 0 && tfa_check_trusted_cookie(hdrs)) {
        if (is_remote) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     ui_lang_is_ru()
                         ? "🔓 Вход в KorraOS с доверенного устройства (%s · %s)"
                         : "🔓 KorraOS login from trusted device (%s · %s)",
                     g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "Cloudflare" :
                     g_client_conn.is_funnel ? "Tailscale Funnel" : "Tailscale",
                     g_client_conn.client_ip_str[0] ? g_client_conn.client_ip_str : "remote");
            remote_notify_async("security", "info", "remote_login_trust", 60, msg);
        }
        return false;
    }

    if (!tfa_check_send_ratelimit(peer_ip)) {
        send_json(fd, 429, "Too Many Requests", "{\"ok\":false,\"error\":\"too_many_2fa_requests\"}");
        return true;
    }

    pending_2fa_t *p = tfa_alloc_challenge();
    if (!tfa_gen_challenge_id(p->challenge_id) || !tfa_gen_6digit(p->code)) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return true;
    }
    p->peer_ip = peer_ip;
    snprintf(p->ip_str, sizeof(p->ip_str), "%.63s", g_client_conn.client_ip_str);
    snprintf(p->ts_user, sizeof(p->ts_user), "%.127s", g_client_conn.ts_user);
    summarize_user_agent(hdrs, p->ua_short, sizeof(p->ua_short));
    snprintf(p->source, sizeof(p->source), "%s",
             g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "🌐 Cloudflare Tunnel" :
             (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE && g_client_conn.is_funnel) ? "🌐 Tailscale Funnel (Public)" :
             g_client_conn.tunnel_kind == TUNNEL_TAILSCALE  ? "🔒 Tailscale" : "🏠 Local LAN/AP");
    p->created_at = time(NULL);
    p->expires_at = p->created_at + TFA_TTL_S;
    p->state = TFA_ST_PENDING;
    p->is_setup = false;
    p->tg_sent = tfa_send_to_tgd(p);

    char out[512], esrc[96];
    json_escape(p->source, esrc, sizeof(esrc));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"requires_2fa\":true,\"challenge_id\":\"%s\",\"expires_in\":%d,"
             "\"source\":\"%s\",\"tg_sent\":%s,\"allow_trust\":%s,\"trust_days\":%d}",
             p->challenge_id, TFA_TTL_S, esrc,
             p->tg_sent ? "true" : "false",
             tc.trust_days > 0 ? "true" : "false",
             tc.trust_days);
    send_json(fd, 200, "OK", out);
    return true;
}

static void handle_2fa_login_poll(int fd, const char *body, uint32_t peer_ip) {
    char cid[80] = "";
    bool trust = false;
    if (!json_get_str(body, "challenge_id", cid, sizeof(cid))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_challenge_id\"}");
        return;
    }
    (void)remote_json_get_bool(body, "trust_device", &trust);

    pending_2fa_t *p = tfa_find_challenge(cid);
    if (!p || p->is_setup || p->peer_ip != peer_ip || p->state == TFA_ST_CONSUMED) {
        send_json(fd, 410, "Gone", "{\"ok\":false,\"status\":\"expired\",\"error\":\"challenge_expired\"}");
        return;
    }
    time_t now = time(NULL);
    if (now > p->expires_at) {
        tfa_notify_tgd_resolve(p->challenge_id, "expired");
        secure_zero(p, sizeof(*p));
        send_json(fd, 410, "Gone", "{\"ok\":false,\"status\":\"expired\",\"error\":\"challenge_expired\"}");
        return;
    }
    if (p->state == TFA_ST_DENIED) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"status\":\"denied\",\"error\":\"2fa_denied\"}");
        return;
    }
    if (p->state == TFA_ST_APPROVED) {
        char ip_cp[64], lbl[160];
        snprintf(ip_cp, sizeof(ip_cp), "%s", p->ip_str);
        snprintf(lbl, sizeof(lbl), "%s (%s)", p->ua_short, p->source);
        p->state = TFA_ST_CONSUMED;
        secure_zero(p, sizeof(*p));
        (void)tfa_issue_session_response(fd, trust, ip_cp, lbl);
        return;
    }
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"status\":\"pending\",\"remaining\":%lld}",
             (long long)(p->expires_at - now));
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_login_verify(int fd, const char *body, uint32_t peer_ip) {
    char cid[80] = "", code[40] = "";
    bool trust = false;
    if (!json_get_str(body, "challenge_id", cid, sizeof(cid)) ||
        !json_get_str(body, "code", code, sizeof(code))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_fields\"}");
        return;
    }
    (void)remote_json_get_bool(body, "trust_device", &trust);

    pending_2fa_t *p = tfa_find_challenge(cid);
    if (!p || p->is_setup || p->peer_ip != peer_ip || p->state == TFA_ST_CONSUMED) {
        send_json(fd, 410, "Gone", "{\"ok\":false,\"error\":\"challenge_expired\"}");
        return;
    }
    time_t now = time(NULL);
    if (now > p->expires_at) {
        tfa_notify_tgd_resolve(p->challenge_id, "expired");
        secure_zero(p, sizeof(*p));
        send_json(fd, 410, "Gone", "{\"ok\":false,\"error\":\"challenge_expired\"}");
        return;
    }
    if (p->state == TFA_ST_DENIED) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"2fa_denied\"}");
        return;
    }

    /* Strip spaces/dashes to check 6-digit Telegram OTP */
    char digits[32];
    size_t dj = 0;
    for (size_t i = 0; code[i] && dj + 1 < sizeof(digits); i++) {
        if (isdigit((unsigned char)code[i])) digits[dj++] = code[i];
    }
    digits[dj] = '\0';

    bool code_ok = (dj == 6 && ct_streq(digits, p->code));
    bool backup_ok = false;
    int backup_rem = 0;
    if (!code_ok) {
        backup_ok = tfa_consume_backup_code(code, &backup_rem);
    }
    secure_zero(code, sizeof(code));
    secure_zero(digits, sizeof(digits));

    if (!code_ok && !backup_ok) {
        p->attempts++;
        if (p->attempts >= TFA_MAX_ATTEMPTS) {
            tfa_notify_tgd_resolve(p->challenge_id, "denied");
            login_rate_t *lr = get_login_slot(peer_ip);
            lr->locked_until = now + 300;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     ui_lang_is_ru()
                         ? "🔴 Превышено число неверных кодов 2FA с %s — IP заблокирован на 5 мин"
                         : "🔴 Too many invalid 2FA codes from %s — IP blocked for 5 min",
                     p->ip_str[0] ? p->ip_str : "unknown");
            remote_notify_async("security", "crit", "2fa_bruteforce", 60, msg);
            secure_zero(p, sizeof(*p));
            send_json(fd, 429, "Too Many Requests", "{\"ok\":false,\"error\":\"too_many_2fa_attempts\"}");
            return;
        }
        send_json(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid_2fa_code\"}");
        return;
    }

    char cid_cp[65], ip_cp[64], lbl[160];
    snprintf(cid_cp, sizeof(cid_cp), "%s", p->challenge_id);
    snprintf(ip_cp, sizeof(ip_cp), "%s", p->ip_str);
    snprintf(lbl, sizeof(lbl), "%s (%s)", p->ua_short, p->source);
    p->state = TFA_ST_CONSUMED;
    secure_zero(p, sizeof(*p));

    tfa_notify_tgd_resolve(cid_cp, backup_ok ? "backup_ok" : "code_ok");
    if (backup_ok) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 ui_lang_is_ru()
                     ? "⚠️ Вход в KorraOS выполнен по резервному коду 2FA (%s). Осталось кодов: %d"
                     : "⚠️ KorraOS login completed using a 2FA backup code (%s). Codes remaining: %d",
                 ip_cp, backup_rem);
        remote_notify_async("security", "warn", "2fa_backup_used", 5, msg);
    }
    (void)tfa_issue_session_response(fd, trust, ip_cp, lbl);
}

/* ---- Persistent System / UI / Telegram Language API ---- */

static void handle_system_lang_get(int fd) {
    char lang[8];
    bool saved = false;
    ui_lang_read(lang, &saved);
    char out[96];
    snprintf(out, sizeof(out), "{\"ok\":true,\"lang\":\"%s\",\"saved\":%s}",
             lang, saved ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_system_lang_set(int fd, const char *body) {
    char lang[16] = "";
    if (!json_get_str(body, "lang", lang, sizeof(lang)) ||
        (strcmp(lang, "en") != 0 && strcmp(lang, "ru") != 0)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_lang\"}");
        return;
    }
    mkdir(g_cfg_dir, 0755);
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/lang", g_cfg_dir);
    snprintf(tmp, sizeof(tmp), "%s/.lang.tmp", g_cfg_dir);
    int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (wfd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char buf[8];
    int n = snprintf(buf, sizeof(buf), "%s\n", lang);
    bool ok = (n > 0 && write_all(wfd, buf, (size_t)n) == (ssize_t)n);
    (void)fsync(wfd);
    close(wfd);
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0644);
    char dummy[128];
    (void)tgd_ipc_call("{\"op\":\"reload\"}\n", dummy, sizeof(dummy), 600);
    handle_system_lang_get(fd);
}

/* ---- Telegram Settings & Status API ---- */

typedef struct {
    bool    enabled;
    char    bot_token[160];
    int64_t chat_id;
    int64_t channel_id;
    bool    bot_commands;
    bool    poll_on_battery;
    bool    alert_power;
    bool    alert_thermal;
    bool    alert_storage;
    bool    alert_security;
    bool    alert_services;
    bool    alert_import;
    bool    alert_tasks;
    int     thresh_ssd_temp;
    int     thresh_cpu_temp;
    int     thresh_disk_free_pct;
    int     thresh_bat_low;
} web_tg_cfg_t;

static void web_tg_cfg_load(web_tg_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->enabled = false;
    c->bot_commands = true;
    c->poll_on_battery = false;
    c->alert_power = true;
    c->alert_thermal = true;
    c->alert_storage = true;
    c->alert_security = true;
    c->alert_services = true;
    c->alert_import = true;
    c->alert_tasks = true;
    c->thresh_ssd_temp = 60;
    c->thresh_cpu_temp = 78;
    c->thresh_disk_free_pct = 5;
    c->thresh_bat_low = 15;

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/telegram/telegram.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return; }
    char line[320];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "ENABLED")) c->enabled = (atoi(v) != 0);
        else if (!strcmp(k, "BOT_TOKEN")) snprintf(c->bot_token, sizeof(c->bot_token), "%.159s", v);
        else if (!strcmp(k, "CHAT_ID")) c->chat_id = strtoll(v, NULL, 10);
        else if (!strcmp(k, "CHANNEL_ID")) c->channel_id = strtoll(v, NULL, 10);
        else if (!strcmp(k, "BOT_COMMANDS")) c->bot_commands = (atoi(v) != 0);
        else if (!strcmp(k, "POLL_ON_BATTERY")) c->poll_on_battery = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_POWER")) c->alert_power = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_THERMAL")) c->alert_thermal = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_STORAGE")) c->alert_storage = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_SECURITY")) c->alert_security = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_SERVICES")) c->alert_services = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_IMPORT")) c->alert_import = (atoi(v) != 0);
        else if (!strcmp(k, "ALERT_TASKS")) c->alert_tasks = (atoi(v) != 0);
        else if (!strcmp(k, "THRESH_SSD_TEMP")) c->thresh_ssd_temp = atoi(v);
        else if (!strcmp(k, "THRESH_CPU_TEMP")) c->thresh_cpu_temp = atoi(v);
        else if (!strcmp(k, "THRESH_DISK_FREE_PCT")) c->thresh_disk_free_pct = atoi(v);
        else if (!strcmp(k, "THRESH_BAT_LOW")) c->thresh_bat_low = atoi(v);
    }
    fclose(f);
}

static bool web_tg_valid_token(const char *t) {
    if (!t || !t[0]) return false;
    size_t n = strlen(t);
    if (n < 10 || n >= 150) return false;
    bool colon = false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)t[i];
        if (c == ':') { colon = true; continue; }
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return colon;
}

static bool web_tg_cfg_save(const web_tg_cfg_t *c) {
    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/telegram", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    chown_to_korra_user(dir);

    snprintf(path, sizeof(path), "%.4000s/telegram.conf", dir);
    snprintf(tmp, sizeof(tmp), "%.4000s/.telegram.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    char buf[1024];
    int n = snprintf(buf, sizeof(buf),
        "ENABLED=%d\nBOT_TOKEN=%s\nCHAT_ID=%lld\nCHANNEL_ID=%lld\nBOT_COMMANDS=%d\nPOLL_ON_BATTERY=%d\n"
        "ALERT_POWER=%d\nALERT_THERMAL=%d\nALERT_STORAGE=%d\nALERT_SECURITY=%d\n"
        "ALERT_SERVICES=%d\nALERT_IMPORT=%d\nALERT_TASKS=%d\n"
        "THRESH_SSD_TEMP=%d\nTHRESH_CPU_TEMP=%d\nTHRESH_DISK_FREE_PCT=%d\nTHRESH_BAT_LOW=%d\n",
        c->enabled ? 1 : 0, c->bot_token, (long long)c->chat_id, (long long)c->channel_id,
        c->bot_commands ? 1 : 0, c->poll_on_battery ? 1 : 0,
        c->alert_power ? 1 : 0, c->alert_thermal ? 1 : 0, c->alert_storage ? 1 : 0,
        c->alert_security ? 1 : 0, c->alert_services ? 1 : 0, c->alert_import ? 1 : 0,
        c->alert_tasks ? 1 : 0,
        c->thresh_ssd_temp, c->thresh_cpu_temp, c->thresh_disk_free_pct, c->thresh_bat_low);
    bool ok = (n > 0 && write_all(fd, buf, (size_t)n) == (ssize_t)n);
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    chown_to_korra_user(path);
    return true;
}

static bool web_tg_is_configured(void) {
    web_tg_cfg_t c;
    web_tg_cfg_load(&c);
    bool r = web_tg_valid_token(c.bot_token) && c.chat_id != 0;
    secure_zero(&c, sizeof(c));
    return r;
}

static void handle_telegram_status(int fd) {
    web_tg_cfg_t c;
    web_tg_cfg_load(&c);

    char hint[32] = "";
    size_t tlen = strlen(c.bot_token);
    if (tlen >= 12) {
        snprintf(hint, sizeof(hint), "%.8s...%s", c.bot_token, c.bot_token + tlen - 4);
    }
    bool has_tok = web_tg_valid_token(c.bot_token);

    char daemon_json[4096] = "{\"ok\":true,\"running\":false,\"queue_len\":0,\"sent_total\":0,\"failed_total\":0,\"last_ok_ts\":0,\"last_error\":\"\",\"recent\":[]}";
    char resp[4096] = "";
    if (tgd_ipc_call("{\"op\":\"status\"}\n", resp, sizeof(resp), 600) && resp[0] == '{') {
        resp[strcspn(resp, "\r\n")] = '\0';
        snprintf(daemon_json, sizeof(daemon_json), "%s", resp);
    }

    char out[6144];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"has_token\":%s,\"token_hint\":\"%s\",\"chat_id\":\"%lld\",\"channel_id\":\"%lld\","
        "\"configured\":%s,\"bot_commands\":%s,\"poll_on_battery\":%s,"
        "\"alert_power\":%s,\"alert_thermal\":%s,\"alert_storage\":%s,"
        "\"alert_security\":%s,\"alert_services\":%s,\"alert_import\":%s,\"alert_tasks\":%s,"
        "\"thresh_ssd_temp\":%d,\"thresh_cpu_temp\":%d,\"thresh_disk_free_pct\":%d,\"thresh_bat_low\":%d,"
        "\"daemon\":%s}",
        c.enabled ? "true" : "false",
        has_tok ? "true" : "false", hint, (long long)c.chat_id, (long long)c.channel_id,
        (has_tok && (c.chat_id != 0 || c.channel_id != 0)) ? "true" : "false",
        c.bot_commands ? "true" : "false",
        c.poll_on_battery ? "true" : "false",
        c.alert_power ? "true" : "false",
        c.alert_thermal ? "true" : "false",
        c.alert_storage ? "true" : "false",
        c.alert_security ? "true" : "false",
        c.alert_services ? "true" : "false",
        c.alert_import ? "true" : "false",
        c.alert_tasks ? "true" : "false",
        c.thresh_ssd_temp, c.thresh_cpu_temp, c.thresh_disk_free_pct, c.thresh_bat_low,
        daemon_json);
    secure_zero(&c, sizeof(c));
    send_json(fd, 200, "OK", out);
}

static void handle_telegram_config(int fd, const char *body) {
    web_tg_cfg_t c;
    web_tg_cfg_load(&c);

    bool bv = false;
    long iv = 0;
    char sbuf[200] = "";

    if (remote_json_get_bool(body, "enabled", &bv)) c.enabled = bv;
    if (remote_json_get_bool(body, "bot_commands", &bv)) c.bot_commands = bv;
    if (remote_json_get_bool(body, "poll_on_battery", &bv)) c.poll_on_battery = bv;
    if (remote_json_get_bool(body, "alert_power", &bv)) c.alert_power = bv;
    if (remote_json_get_bool(body, "alert_thermal", &bv)) c.alert_thermal = bv;
    if (remote_json_get_bool(body, "alert_storage", &bv)) c.alert_storage = bv;
    if (remote_json_get_bool(body, "alert_security", &bv)) c.alert_security = bv;
    if (remote_json_get_bool(body, "alert_services", &bv)) c.alert_services = bv;
    if (remote_json_get_bool(body, "alert_import", &bv)) c.alert_import = bv;
    if (remote_json_get_bool(body, "alert_tasks", &bv)) c.alert_tasks = bv;
    if (json_get_int(body, "thresh_ssd_temp", &iv) && iv >= 40 && iv <= 85) c.thresh_ssd_temp = (int)iv;
    if (json_get_int(body, "thresh_cpu_temp", &iv) && iv >= 50 && iv <= 95) c.thresh_cpu_temp = (int)iv;
    if (json_get_int(body, "thresh_disk_free_pct", &iv) && iv >= 1 && iv <= 50) c.thresh_disk_free_pct = (int)iv;
    if (json_get_int(body, "thresh_bat_low", &iv) && iv >= 6 && iv <= 50) c.thresh_bat_low = (int)iv;

    bool clear_tok = false;
    if (remote_json_get_bool(body, "clear_token", &clear_tok) && clear_tok) {
        c.bot_token[0] = '\0';
        c.enabled = false;
    } else if (json_get_str(body, "bot_token", sbuf, sizeof(sbuf)) && sbuf[0]) {
        if (!web_tg_valid_token(sbuf)) {
            secure_zero(&c, sizeof(c));
            secure_zero(sbuf, sizeof(sbuf));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_bot_token\"}");
            return;
        }
        snprintf(c.bot_token, sizeof(c.bot_token), "%.159s", sbuf);
        secure_zero(sbuf, sizeof(sbuf));
    }

    char cid_s[64] = "", chid_s[64] = "";
    if (json_get_str(body, "chat_id", cid_s, sizeof(cid_s))) {
        c.chat_id = cid_s[0] ? strtoll(cid_s, NULL, 10) : 0;
    } else if (json_get_int(body, "chat_id", &iv)) {
        c.chat_id = (int64_t)iv;
    }
    if (json_get_str(body, "channel_id", chid_s, sizeof(chid_s))) {
        c.channel_id = chid_s[0] ? strtoll(chid_s, NULL, 10) : 0;
    } else if (json_get_int(body, "channel_id", &iv)) {
        c.channel_id = (int64_t)iv;
    }

    if (!web_tg_cfg_save(&c)) {
        secure_zero(&c, sizeof(c));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    secure_zero(&c, sizeof(c));

    char dummy[128];
    if (!tgd_ipc_call("{\"op\":\"reload\"}\n", dummy, sizeof(dummy), 600)) {
        const char *init = remote_tgd_init();
        if (access(init, X_OK) == 0) {
            char *argv[] = { (char *)init, "start", NULL };
            (void)run_exec_capture_timeout(argv, dummy, sizeof(dummy), 3000);
        }
    }
    handle_telegram_status(fd);
}

static void handle_telegram_test(int fd, const char *body) {
    char tok[160] = "", cid_s[64] = "";
    (void)json_get_str(body, "bot_token", tok, sizeof(tok));
    (void)json_get_str(body, "chat_id", cid_s, sizeof(cid_s));
    int64_t cid = cid_s[0] ? strtoll(cid_s, NULL, 10) : 0;
    if (cid == 0) { long iv = 0; if (json_get_int(body, "chat_id", &iv)) cid = iv; }
    if (tok[0] && !web_tg_valid_token(tok)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_bot_token\"}");
        return;
    }
    char etok[320] = "";
    if (tok[0]) json_escape(tok, etok, sizeof(etok));
    char req[512];
    snprintf(req, sizeof(req), "{\"op\":\"test\",\"token\":\"%s\",\"chat_id\":%lld}\n", etok, (long long)cid);
    secure_zero(tok, sizeof(tok));
    secure_zero(etok, sizeof(etok));
    char resp[512] = "";
    if (tgd_ipc_call(req, resp, sizeof(resp), 12000) && resp[0] == '{') {
        resp[strcspn(resp, "\r\n")] = '\0';
        send_json(fd, 200, "OK", resp);
    } else {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"tgd_not_running\"}");
    }
}

static void handle_telegram_detect_chat(int fd, const char *body) {
    char tok[160] = "";
    (void)json_get_str(body, "bot_token", tok, sizeof(tok));
    if (tok[0] && !web_tg_valid_token(tok)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_bot_token\"}");
        return;
    }
    char etok[320] = "";
    if (tok[0]) json_escape(tok, etok, sizeof(etok));
    char req[480];
    snprintf(req, sizeof(req), "{\"op\":\"detect_chat\",\"token\":\"%s\"}\n", etok);
    secure_zero(tok, sizeof(tok));
    secure_zero(etok, sizeof(etok));
    char resp[1024] = "";
    if (tgd_ipc_call(req, resp, sizeof(resp), 12000) && resp[0] == '{') {
        resp[strcspn(resp, "\r\n")] = '\0';
        send_json(fd, 200, "OK", resp);
    } else {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"tgd_not_running\"}");
    }
}

/* ---- 2FA Management API ---- */

static void handle_2fa_status(int fd) {
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    trusted_dev_t devs[MAX_TRUSTED_DEVS];
    int dcnt = trusted_devs_load(devs);

    char out[4096];
    size_t pos = (size_t)snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"policy\":\"%s\",\"trust_days\":%d,"
        "\"telegram_ready\":%s,\"backup_remaining\":%d,\"trusted_count\":%d,\"trusted_devices\":[",
        tc.enabled ? "true" : "false",
        tc.policy == TFA_POL_ALWAYS ? "always" : "remote_only",
        tc.trust_days,
        web_tg_is_configured() ? "true" : "false",
        tc.backup_count, dcnt);
    for (int i = 0; i < dcnt && pos + 256 < sizeof(out); i++) {
        char eip[128], elbl[160];
        json_escape(devs[i].ip, eip, sizeof(eip));
        json_escape(devs[i].label, elbl, sizeof(elbl));
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos,
            "%s{\"id\":\"%s\",\"ip\":\"%s\",\"label\":\"%s\",\"created_at\":%lld,\"expires_at\":%lld}",
            i ? "," : "", devs[i].id, eip, elbl,
            (long long)devs[i].created_at, (long long)devs[i].expires_at);
    }
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_setup_begin(int fd, const char *hdrs, uint32_t peer_ip) {
    if (!web_tg_is_configured()) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"telegram_not_configured\"}");
        return;
    }
    pending_2fa_t *p = tfa_alloc_challenge();
    if (!tfa_gen_challenge_id(p->challenge_id) || !tfa_gen_6digit(p->code)) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return;
    }
    p->peer_ip = peer_ip;
    snprintf(p->ip_str, sizeof(p->ip_str), "%.63s", g_client_conn.client_ip_str);
    summarize_user_agent(hdrs, p->ua_short, sizeof(p->ua_short));
    snprintf(p->source, sizeof(p->source), "%s", ui_lang_is_ru() ? "⚙️ Активация 2FA" : "⚙️ 2FA Activation");
    p->created_at = time(NULL);
    p->expires_at = p->created_at + TFA_TTL_S;
    p->state = TFA_ST_PENDING;
    p->is_setup = true;
    p->tg_sent = tfa_send_to_tgd(p);

    if (!p->tg_sent) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"tgd_delivery_failed\"}");
        return;
    }
    char out[256];
    snprintf(out, sizeof(out), "{\"ok\":true,\"challenge_id\":\"%s\",\"expires_in\":%d}",
             p->challenge_id, TFA_TTL_S);
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_setup_poll(int fd, const char *body) {
    char cid[80] = "";
    if (!json_get_str(body, "challenge_id", cid, sizeof(cid))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_challenge_id\"}");
        return;
    }
    pending_2fa_t *p = tfa_find_challenge(cid);
    time_t now = time(NULL);
    if (!p || !p->is_setup || now > p->expires_at || p->state == TFA_ST_CONSUMED) {
        send_json(fd, 410, "Gone", "{\"ok\":false,\"status\":\"expired\"}");
        return;
    }
    if (p->state == TFA_ST_DENIED) {
        secure_zero(p, sizeof(*p));
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"status\":\"denied\"}");
        return;
    }
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"status\":\"%s\",\"remaining\":%lld}",
             p->state == TFA_ST_APPROVED ? "approved" : "pending",
             (long long)(p->expires_at - now));
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_setup_confirm(int fd, const char *body) {
    char cid[80] = "", code[32] = "", pol_s[32] = "remote_only";
    long tdays = 7;
    if (!json_get_str(body, "challenge_id", cid, sizeof(cid))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_challenge_id\"}");
        return;
    }
    (void)json_get_str(body, "code", code, sizeof(code));
    (void)json_get_str(body, "policy", pol_s, sizeof(pol_s));
    (void)json_get_int(body, "trust_days", &tdays);
    if (tdays < 0) tdays = 0;
    if (tdays > 90) tdays = 90;

    pending_2fa_t *p = tfa_find_challenge(cid);
    time_t now = time(NULL);
    if (!p || !p->is_setup || now > p->expires_at || p->state == TFA_ST_CONSUMED) {
        send_json(fd, 410, "Gone", "{\"ok\":false,\"error\":\"challenge_expired\"}");
        return;
    }
    bool ok = (p->state == TFA_ST_APPROVED);
    if (!ok && code[0]) {
        char digits[16];
        size_t dj = 0;
        for (size_t i = 0; code[i] && dj + 1 < sizeof(digits); i++)
            if (isdigit((unsigned char)code[i])) digits[dj++] = code[i];
        digits[dj] = '\0';
        ok = (dj == 6 && ct_streq(digits, p->code));
    }
    if (!ok) {
        p->attempts++;
        if (p->attempts >= TFA_MAX_ATTEMPTS) secure_zero(p, sizeof(*p));
        send_json(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid_2fa_code\"}");
        return;
    }
    char cid_cp[65];
    snprintf(cid_cp, sizeof(cid_cp), "%s", p->challenge_id);
    p->state = TFA_ST_CONSUMED;
    secure_zero(p, sizeof(*p));
    tfa_notify_tgd_resolve(cid_cp, "code_ok");

    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    tc.enabled = true;
    tc.policy = (!strcmp(pol_s, "always")) ? TFA_POL_ALWAYS : TFA_POL_REMOTE_ONLY;
    tc.trust_days = (int)tdays;
    char plain[MAX_BACKUP_CODES][16];
    if (!tfa_generate_backup_codes(&tc, plain) || !tfa_cfg_save(&tc)) {
        secure_zero(plain, sizeof(plain));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    basic_auth_cache_clear();
    remote_notify_async("security", "info", "2fa_enabled", 5,
                        ui_lang_is_ru()
                            ? "🔐 Двухфакторная авторизация (Telegram 2FA) включена в KorraOS"
                            : "🔐 Two-factor authentication (Telegram 2FA) enabled in KorraOS");

    char out[512];
    size_t pos = (size_t)snprintf(out, sizeof(out), "{\"ok\":true,\"enabled\":true,\"backup_codes\":[");
    for (int i = 0; i < MAX_BACKUP_CODES; i++) {
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "%s\"%s\"", i ? "," : "", plain[i]);
    }
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
    secure_zero(plain, sizeof(plain));
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_config(int fd, const char *body) {
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    if (tc.enabled) {
        char pw[128] = "";
        bool pw_ok = json_get_str(body, "current_password", pw, sizeof(pw)) && verify_password(pw);
        secure_zero(pw, sizeof(pw));
        if (!pw_ok) {
            secure_zero(&tc, sizeof(tc));
            send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"wrong_current_password\"}");
            return;
        }
    }
    char pol_s[32] = "";
    long tdays = -1;
    if (json_get_str(body, "policy", pol_s, sizeof(pol_s))) {
        tc.policy = (!strcmp(pol_s, "always")) ? TFA_POL_ALWAYS : TFA_POL_REMOTE_ONLY;
    }
    if (json_get_int(body, "trust_days", &tdays) && tdays >= 0 && tdays <= 90) {
        tc.trust_days = (int)tdays;
    }
    bool saved = tfa_cfg_save(&tc);
    secure_zero(&tc, sizeof(tc));
    if (!saved) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    handle_2fa_status(fd);
}

static void handle_2fa_disable(int fd, const char *body) {
    char pw[128] = "";
    if (!json_get_str(body, "current_password", pw, sizeof(pw))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_password\"}");
        return;
    }
    bool ok = verify_password(pw);
    secure_zero(pw, sizeof(pw));
    if (!ok) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"wrong_current_password\"}");
        return;
    }
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    tc.enabled = false;
    tc.backup_count = 0;
    if (!tfa_cfg_save(&tc)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    (void)trusted_devs_clear_all();
    remote_notify_async("security", "warn", "2fa_disabled", 5,
                        ui_lang_is_ru()
                            ? "⚠️ Двухфакторная авторизация (Telegram 2FA) отключена"
                            : "⚠️ Two-factor authentication (Telegram 2FA) disabled");
    handle_2fa_status(fd);
}

static void handle_2fa_backup_regen(int fd, const char *body) {
    char pw[128] = "";
    if (!json_get_str(body, "current_password", pw, sizeof(pw))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_password\"}");
        return;
    }
    bool ok = verify_password(pw);
    secure_zero(pw, sizeof(pw));
    if (!ok) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"wrong_current_password\"}");
        return;
    }
    tfa_cfg_t tc;
    tfa_cfg_load(&tc);
    char plain[MAX_BACKUP_CODES][16];
    if (!tfa_generate_backup_codes(&tc, plain) || !tfa_cfg_save(&tc)) {
        secure_zero(plain, sizeof(plain));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char out[512];
    size_t pos = (size_t)snprintf(out, sizeof(out), "{\"ok\":true,\"backup_codes\":[");
    for (int i = 0; i < MAX_BACKUP_CODES; i++) {
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "%s\"%s\"", i ? "," : "", plain[i]);
    }
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "]}");
    secure_zero(plain, sizeof(plain));
    send_json(fd, 200, "OK", out);
}

static void handle_2fa_trusted_revoke(int fd, const char *body) {
    bool all = false;
    (void)remote_json_get_bool(body, "all", &all);
    if (all) {
        (void)trusted_devs_clear_all();
        handle_2fa_status(fd);
        return;
    }
    char id[32] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !id[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id\"}");
        return;
    }
    trusted_dev_t arr[MAX_TRUSTED_DEVS];
    int cnt = trusted_devs_load(arr);
    int w = 0;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(arr[i].id, id) != 0) arr[w++] = arr[i];
    }
    (void)trusted_devs_save(arr, w);
    handle_2fa_status(fd);
}

/* ---- Remote Access (Tailscale & Cloudflare Quick Tunnel) HTTP API ---- */

static int run_exec_with_stdin(char *const argv[], const char *stdin_data, char *out, size_t osz, int timeout_ms) {
    int in_p[2], out_p[2];
    if (pipe(in_p) < 0) return -1;
    if (pipe(out_p) < 0) { close(in_p[0]); close(in_p[1]); return -1; }
    pid_t pid = fork();
    if (pid < 0) {
        close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);
        return -1;
    }
    if (pid == 0) {
        (void)setsid();
        close(in_p[1]); close(out_p[0]);
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(in_p[0]); close(out_p[1]);
        close_extra_fds();
        execv(argv[0], argv);
        _exit(127);
    }
    close(in_p[0]); close(out_p[1]);
    if (stdin_data && stdin_data[0]) {
        (void)write_all(in_p[1], stdin_data, strlen(stdin_data));
        (void)write_all(in_p[1], "\n", 1);
    }
    close(in_p[1]);

    int fl = fcntl(out_p[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(out_p[0], F_SETFL, fl | O_NONBLOCK);
    int64_t deadline = mono_now_ms() + (int64_t)timeout_ms;
    size_t total = 0;
    bool timed_out = false;
    while (total + 1 < osz) {
        int64_t rem = deadline - mono_now_ms();
        if (rem <= 0) { timed_out = true; break; }
        struct pollfd p = { .fd = out_p[0], .events = POLLIN };
        int pr = poll(&p, 1, (int)(rem > 500 ? 500 : rem));
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) continue;
        ssize_t n = read(out_p[0], out + total, osz - 1 - total);
        if (n > 0) total += (size_t)n;
        else if (n == 0) break;
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
    }
    out[total] = '\0';
    close(out_p[0]);
    if (timed_out) {
        (void)kill(-pid, SIGTERM);
        usleep(100000);
        (void)kill(-pid, SIGKILL);
        (void)waitpid(pid, NULL, WNOHANG);
        return -2;
    }
    int status = 0;
    for (int i = 0; i < 20; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (r < 0 && errno == ECHILD) return 0;
        usleep(10000);
    }
    (void)kill(-pid, SIGKILL);
    (void)waitpid(pid, NULL, WNOHANG);
    return -2;
}

static void handle_remote_ts_status(int fd) {
    char *argv[] = { (char *)remote_ts_mgr(), "status", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":true,\"installed\":false,\"enabled\":false,\"running\":false,\"backend_state\":\"Stopped\"}", 10000);
}

static void handle_remote_ts_action(int fd, const char *body) {
    char act[32] = "";
    if (!json_get_str(body, "action", act, sizeof(act))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_action\"}");
        return;
    }
    const char *mgr = remote_ts_mgr();
    if (access(mgr, X_OK) != 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"tailscale_not_installed\"}");
        return;
    }
    char out[8192] = "";
    if (!strcmp(act, "enable") || !strcmp(act, "disable") || !strcmp(act, "down") || !strcmp(act, "logout")) {
        char *argv[] = { (char *)mgr, act, NULL };
        if (run_exec_capture_timeout(argv, out, sizeof(out), 15000) == 0 && out[0] == '{')
            send_json(fd, 200, "OK", out);
        else
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"tailscale_action_failed\"}");
        return;
    }
    if (!strcmp(act, "funnel_on")) {
        long ttl = 0;
        if (body && body[0] && json_get_int(body, "ttl_min", &ttl) && ttl >= 0 && ttl <= 1440) {
            /* valid */
        } else {
            ttl = 0;
        }
        char ttl_s[16];
        snprintf(ttl_s, sizeof(ttl_s), "%ld", ttl);
        char *argv[] = { (char *)mgr, "funnel-on", ttl_s, NULL };
        if (run_exec_capture_timeout(argv, out, sizeof(out), 22000) == 0 && out[0] == '{')
            send_json(fd, 200, "OK", out);
        else
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"funnel_action_failed\"}");
        return;
    }
    if (!strcmp(act, "funnel_off")) {
        char *argv[] = { (char *)mgr, "funnel-off", NULL };
        if (run_exec_capture_timeout(argv, out, sizeof(out), 15000) == 0 && out[0] == '{')
            send_json(fd, 200, "OK", out);
        else
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"funnel_action_failed\"}");
        return;
    }
    if (!strcmp(act, "up")) {
        char authkey[256] = "";
        (void)json_get_str(body, "authkey", authkey, sizeof(authkey));
        int rc;
        if (authkey[0]) {
            char *argv[] = { (char *)mgr, "up", "--authkey-stdin", NULL };
            rc = run_exec_with_stdin(argv, authkey, out, sizeof(out), 20000);
            secure_zero(authkey, sizeof(authkey));
        } else {
            char *argv[] = { (char *)mgr, "up", "--interactive", NULL };
            rc = run_exec_capture_timeout(argv, out, sizeof(out), 15000);
        }
        if (rc == 0 && out[0] == '{') send_json(fd, 200, "OK", out);
        else send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"tailscale_up_failed\"}");
        return;
    }
    send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_action\"}");
}

static void handle_remote_ts_config(int fd, const char *body) {
    const char *mgr = remote_ts_mgr();
    if (access(mgr, X_OK) != 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"tailscale_not_installed\"}");
        return;
    }
    char *argv[12];
    char buf_hn[80] = "", buf_bat[32] = "", buf_dav[32] = "", buf_med[32] = "", buf_adm[32] = "";
    int n = 0;
    argv[n++] = (char *)mgr;
    argv[n++] = "config";

    char hn[64] = "";
    if (json_get_str(body, "hostname", hn, sizeof(hn)) && hn[0]) {
        for (size_t i = 0; hn[i]; i++) {
            unsigned char ch = (unsigned char)hn[i];
            if (!(isalnum(ch) || ch == '-')) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_hostname\"}");
                return;
            }
        }
        snprintf(buf_hn, sizeof(buf_hn), "hostname=%s", hn);
        argv[n++] = buf_hn;
    }
    bool bv = false;
    if (remote_json_get_bool(body, "pause_on_battery", &bv)) {
        snprintf(buf_bat, sizeof(buf_bat), "pause_on_battery=%d", bv ? 1 : 0); argv[n++] = buf_bat;
    }
    if (remote_json_get_bool(body, "allow_webdav", &bv)) {
        snprintf(buf_dav, sizeof(buf_dav), "allow_webdav=%d", bv ? 1 : 0); argv[n++] = buf_dav;
    }
    if (remote_json_get_bool(body, "allow_media", &bv)) {
        snprintf(buf_med, sizeof(buf_med), "allow_media=%d", bv ? 1 : 0); argv[n++] = buf_med;
    }
    if (remote_json_get_bool(body, "allow_admin_ops", &bv)) {
        snprintf(buf_adm, sizeof(buf_adm), "allow_admin_ops=%d", bv ? 1 : 0); argv[n++] = buf_adm;
    }
    argv[n] = NULL;
    g_ts_pol_cache.last_check = 0;
    handle_exec_json_timeout(fd, argv, "{\"ok\":false,\"error\":\"config_failed\"}", 10000);
}

static void handle_remote_cf_status(int fd) {
    char *argv[] = { (char *)remote_cf_mgr(), "status", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":true,\"installed\":false,\"running\":false,\"url\":\"\",\"host\":\"\"}", 5000);
}

static void handle_remote_cf_start(int fd, const char *body) {
    const char *mgr = remote_cf_mgr();
    if (access(mgr, X_OK) != 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"cloudflared_not_installed\"}");
        return;
    }
    char ttl_s[16] = "";
    long ttl = -1;
    if (body && body[0] && json_get_int(body, "ttl_min", &ttl) && ttl >= 0 && ttl <= 1440) {
        snprintf(ttl_s, sizeof(ttl_s), "%ld", ttl);
    }
    char *argv[4];
    int n = 0;
    argv[n++] = (char *)mgr;
    argv[n++] = "start";
    if (ttl_s[0]) argv[n++] = ttl_s;
    argv[n] = NULL;
    handle_exec_json_timeout(fd, argv, "{\"ok\":false,\"error\":\"tunnel_start_timeout\"}", 30000);
}

static void handle_remote_cf_stop(int fd) {
    char *argv[] = { (char *)remote_cf_mgr(), "stop", NULL };
    handle_exec_json_timeout(fd, argv, "{\"ok\":false,\"error\":\"tunnel_stop_failed\"}", 8000);
}

static void handle_remote_cf_config(int fd, const char *body) {
    const char *mgr = remote_cf_mgr();
    if (access(mgr, X_OK) != 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"cloudflared_not_installed\"}");
        return;
    }
    char *argv[14];
    char b_ttl[32] = "", b_prv[32] = "", b_pro[32] = "", b_bat[32] = "", b_dav[32] = "", b_med[32] = "", b_adm[32] = "";
    int n = 0;
    argv[n++] = (char *)mgr;
    argv[n++] = "config";
    long lv = 0;
    if (json_get_int(body, "default_ttl_min", &lv) && lv >= 0 && lv <= 1440) {
        snprintf(b_ttl, sizeof(b_ttl), "default_ttl_min=%ld", lv); argv[n++] = b_ttl;
    }
    char prov[20] = "";
    if (json_get_str(body, "provider", prov, sizeof(prov)) &&
        (!strcmp(prov, "auto") || !strcmp(prov, "cloudflare") || !strcmp(prov, "pinggy"))) {
        snprintf(b_prv, sizeof(b_prv), "provider=%s", prov); argv[n++] = b_prv;
    }
    char proto[16] = "";
    if (json_get_str(body, "protocol", proto, sizeof(proto)) &&
        (!strcmp(proto, "http2") || !strcmp(proto, "auto") || !strcmp(proto, "quic"))) {
        snprintf(b_pro, sizeof(b_pro), "protocol=%s", proto); argv[n++] = b_pro;
    }
    bool bv = false;
    if (remote_json_get_bool(body, "pause_on_battery", &bv)) {
        snprintf(b_bat, sizeof(b_bat), "pause_on_battery=%d", bv ? 1 : 0); argv[n++] = b_bat;
    }
    if (remote_json_get_bool(body, "allow_webdav", &bv)) {
        snprintf(b_dav, sizeof(b_dav), "allow_webdav=%d", bv ? 1 : 0); argv[n++] = b_dav;
    }
    if (remote_json_get_bool(body, "allow_media", &bv)) {
        snprintf(b_med, sizeof(b_med), "allow_media=%d", bv ? 1 : 0); argv[n++] = b_med;
    }
    if (remote_json_get_bool(body, "allow_admin_ops", &bv)) {
        snprintf(b_adm, sizeof(b_adm), "allow_admin_ops=%d", bv ? 1 : 0); argv[n++] = b_adm;
    }
    argv[n] = NULL;
    g_cf_pol_cache.last_check = 0;
    handle_exec_json_timeout(fd, argv, "{\"ok\":false,\"error\":\"config_failed\"}", 8000);
}

static void handle_remote_cf_send_tg(int fd) {
    char *argv[] = { (char *)remote_cf_mgr(), "status", NULL };
    char out[2048] = "";
    if (run_exec_capture_timeout(argv, out, sizeof(out), 4000) != 0 || out[0] != '{') {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"status_failed\"}");
        return;
    }
    char url[256] = "";
    long rem = 0;
    (void)json_get_str(out, "url", url, sizeof(url));
    (void)json_get_int(out, "remaining_sec", &rem);
    if (!url[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"tunnel_not_running\"}");
        return;
    }
    char msg[512];
    bool ru = ui_lang_is_ru();
    if (rem > 0) {
        snprintf(msg, sizeof(msg),
                 ru ? "🌐 Временная ссылка KorraOS (осталось %ld мин):\n%s"
                    : "🌐 Temporary KorraOS link (%ld min left):\n%s",
                 (rem + 59) / 60, url);
    } else {
        snprintf(msg, sizeof(msg),
                 ru ? "🌐 Временная ссылка KorraOS:\n%s"
                    : "🌐 Temporary KorraOS link:\n%s",
                 url);
    }
    char esc[1024], req[1280], resp[256] = "";
    json_escape(msg, esc, sizeof(esc));
    snprintf(req, sizeof(req),
             "{\"op\":\"notify\",\"category\":\"test\",\"severity\":\"info\",\"dedup_key\":\"\",\"cooldown\":0,\"text\":\"%s\"}\n",
             esc);
    if (tgd_ipc_call(req, resp, sizeof(resp), 1000) && strstr(resp, "\"queued\":true")) {
        send_json(fd, 200, "OK", "{\"ok\":true}");
    } else {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"telegram_not_ready\"}");
    }
}

/* ---- Control Socket (/run/korra-webd-ctl.sock) Handler for korra-tgd ---- */

static void ctl_reply_and_close(int cfd, const char *s) {
    if (s && s[0]) (void)write_all(cfd, s, strlen(s));
    close(cfd);
}

static void ctl_format_cf_status(const char *json, char *out, size_t osz, const char *prefix) {
    bool ru = ui_lang_is_ru();
    bool ok = false, run = false, def_pw = false;
    char url[256] = "", err[128] = "", detail[200] = "", aprov[32] = "";
    long rem = 0, ttl = 0;
    (void)remote_json_get_bool(json, "ok", &ok);
    (void)remote_json_get_bool(json, "running", &run);
    (void)remote_json_get_bool(json, "default_password_blocked", &def_pw);
    (void)json_get_str(json, "url", url, sizeof(url));
    (void)json_get_str(json, "active_provider", aprov, sizeof(aprov));
    (void)json_get_str(json, "error", err, sizeof(err));
    (void)json_get_str(json, "detail", detail, sizeof(detail));
    (void)json_get_int(json, "remaining_sec", &rem);
    (void)json_get_int(json, "ttl_min", &ttl);

    if (!ok) {
        if (!strcmp(err, "default_password_blocked")) {
            snprintf(out, osz, "%s",
                     ru ? "🔒 Нельзя запустить туннель: сначала смените стандартный пароль «korra» в System → Security."
                        : "🔒 Cannot start tunnel: change the default password \"korra\" first in System → Security.");
        } else if (!strcmp(err, "paused_on_battery")) {
            snprintf(out, osz, "%s",
                     ru ? "🔋 Запуск заблокирован: включена пауза туннеля на батарее."
                        : "🔋 Start blocked: pause tunnel on battery is enabled.");
        } else if (!strcmp(err, "cloudflared_not_installed")) {
            snprintf(out, osz, "%s",
                     ru ? "⚠️ Бинарник cloudflared / dbclient не установлен в прошивке."
                        : "⚠️ cloudflared / dbclient binary is not installed in firmware.");
        } else {
            snprintf(out, osz,
                     ru ? "❌ Ошибка временного туннеля: %s%s%s"
                        : "❌ Temporary tunnel error: %s%s%s",
                     err[0] ? err : "failed",
                     detail[0] ? " — " : "", detail);
        }
        return;
    }
    if (run && url[0]) {
        tfa_cfg_t tc;
        tfa_cfg_load(&tc);
        bool is_pinggy = (strcmp(aprov, "pinggy") == 0 || strstr(url, ".pinggy.") != NULL);
        char ttl_s[96];
        if (rem > 0) snprintf(ttl_s, sizeof(ttl_s), ru ? "таймер: %ld мин" : "timer: %ld min", (rem + 59) / 60);
        else if (ttl > 0) snprintf(ttl_s, sizeof(ttl_s), ru ? "таймер: %ld мин" : "timer: %ld min", ttl);
        else snprintf(ttl_s, sizeof(ttl_s), "%s", ru ? "без авто-отключения" : "no auto-stop");
        const char *tfa_txt = tc.enabled
            ? (ru ? "включён" : "enabled")
            : (ru ? "выключен (рекомендуется включить!)" : "disabled (recommended to enable!)");
        if (is_pinggy) {
            snprintf(out, osz,
                     ru ? "🌐 Временная ссылка активна (Pinggy Free — авто-fallback)\n🔗 %s\n⏱ %s (лимит Pinggy Free: 60 мин; без лимита: /funnel on)\n🔐 2FA: %s"
                        : "🌐 Temporary link active (Pinggy Free — auto-fallback)\n🔗 %s\n⏱ %s (Pinggy Free limit: 60 min; unlimited: /funnel on)\n🔐 2FA: %s",
                     url, ttl_s, tfa_txt);
        } else {
            snprintf(out, osz,
                     "%s\n🔗 %s\n⏱ %s\n🔐 2FA: %s",
                     prefix ? prefix : (ru ? "🌐 Cloudflare Quick Tunnel активен" : "🌐 Cloudflare Quick Tunnel active"),
                     url, ttl_s, tfa_txt);
        }
    } else if (def_pw) {
        snprintf(out, osz, "%s",
                 ru ? "⚪ Временный туннель остановлен (требуется смена пароля «korra» для запуска)."
                    : "⚪ Temporary tunnel stopped (change default password \"korra\" to start).");
    } else {
        snprintf(out, osz, "%s",
                 ru ? "⚪ Временный туннель (Cloudflare/Pinggy) остановлен.\nЗапустить: /cf on 60"
                    : "⚪ Temporary tunnel (Cloudflare/Pinggy) stopped.\nStart: /cf on 60");
    }
}

static void ctl_format_funnel_status(const char *json, char *out, size_t osz, const char *prefix) {
    bool ru = ui_lang_is_ru();
    bool ok = false, run = false, factive = false;
    char state[64] = "", furl[256] = "", auth_url[320] = "", fauth_url[320] = "", err[96] = "", detail[180] = "";
    long rem = 0, ttl = 0;
    (void)remote_json_get_bool(json, "ok", &ok);
    (void)remote_json_get_bool(json, "running", &run);
    (void)remote_json_get_bool(json, "funnel_active", &factive);
    (void)json_get_str(json, "backend_state", state, sizeof(state));
    (void)json_get_str(json, "funnel_url", furl, sizeof(furl));
    (void)json_get_str(json, "auth_url", auth_url, sizeof(auth_url));
    (void)json_get_str(json, "funnel_auth_url", fauth_url, sizeof(fauth_url));
    (void)json_get_str(json, "error", err, sizeof(err));
    (void)json_get_str(json, "detail", detail, sizeof(detail));
    (void)json_get_int(json, "funnel_remaining_sec", &rem);
    (void)json_get_int(json, "funnel_ttl_min", &ttl);

    if (!ok) {
        if (!strcmp(err, "default_password_blocked")) {
            snprintf(out, osz, "%s",
                     ru ? "🔒 Нельзя открыть Funnel: сначала смените стандартный пароль «korra» в System → Security."
                        : "🔒 Cannot open Funnel: change the default password \"korra\" first in System → Security.");
        } else if (!strcmp(err, "paused_on_battery")) {
            snprintf(out, osz, "%s",
                     ru ? "🔋 Запуск заблокирован: включена пауза Tailscale на батарее."
                        : "🔋 Start blocked: pause Tailscale on battery is enabled.");
        } else if (!strcmp(err, "tailscale_needs_login")) {
            if (auth_url[0])
                snprintf(out, osz,
                         ru ? "🔑 Сначала авторизуйте Tailscale в аккаунте:\n%s\nПосле входа повторите /funnel on"
                            : "🔑 Sign in to Tailscale first:\n%s\nThen retry /funnel on",
                         auth_url);
            else
                snprintf(out, osz, "%s",
                         ru ? "🔑 Сначала авторизуйте Tailscale в Web UI: Network → Remote Access → Tailscale."
                            : "🔑 Sign in to Tailscale first in Web UI: Network → Remote Access → Tailscale.");
        } else if (!strcmp(err, "tailscale_not_running")) {
            snprintf(out, osz, "%s",
                     ru ? "⚪ Tailscale не запущен.\nСначала включите: /ts on (или войдите в Network → Remote Access)."
                        : "⚪ Tailscale is not running.\nEnable first: /ts on (or sign in under Network → Remote Access).");
        } else if (!strcmp(err, "magicdns_not_enabled")) {
            snprintf(out, osz, "%s",
                     ru ? "⚠️ В Tailscale Admin Console включите MagicDNS и HTTPS Certificates, затем повторите /funnel on."
                        : "⚠️ Enable MagicDNS and HTTPS Certificates in Tailscale Admin Console, then retry /funnel on.");
        } else if (!strcmp(err, "funnel_needs_enable")) {
            snprintf(out, osz,
                     ru ? "🔑 Разрешите Funnel для этого устройства в Tailscale (один раз):\n%s\nПосле подтверждения повторите /funnel on"
                        : "🔑 Allow Funnel for this device in Tailscale (one-time):\n%s\nThen retry /funnel on",
                     fauth_url[0] ? fauth_url : "https://login.tailscale.com/admin/dns");
        } else {
            snprintf(out, osz,
                     ru ? "❌ Ошибка Tailscale Funnel: %s%s%s"
                        : "❌ Tailscale Funnel error: %s%s%s",
                     err[0] ? err : "failed",
                     detail[0] ? " — " : "", detail);
        }
        return;
    }
    if (run && factive && furl[0]) {
        tfa_cfg_t tc;
        tfa_cfg_load(&tc);
        char ttl_s[64];
        if (rem > 0) snprintf(ttl_s, sizeof(ttl_s), ru ? "таймер: %ld мин" : "timer: %ld min", (rem + 59) / 60);
        else if (ttl > 0) snprintf(ttl_s, sizeof(ttl_s), ru ? "таймер: %ld мин" : "timer: %ld min", ttl);
        else snprintf(ttl_s, sizeof(ttl_s), "%s", ru ? "без таймера (ручная остановка)" : "no timer (manual stop)");
        const char *tfa_txt = tc.enabled
            ? (ru ? "включён" : "enabled")
            : (ru ? "выключен (рекомендуется включить!)" : "disabled (recommended to enable!)");
        snprintf(out, osz,
                 "%s\n🔗 %s\n⏱ %s\n🔐 2FA: %s",
                 prefix ? prefix : (ru ? "🌐 Tailscale Funnel (публичная ссылка)" : "🌐 Tailscale Funnel (public link)"),
                 furl, ttl_s, tfa_txt);
    } else if (fauth_url[0]) {
        snprintf(out, osz,
                 ru ? "🔑 Разрешите Funnel в Tailscale (один раз):\n%s\nПосле подтверждения повторите /funnel on"
                    : "🔑 Allow Funnel in Tailscale (one-time):\n%s\nThen retry /funnel on",
                 fauth_url);
    } else if (run && strcmp(state, "Running") != 0) {
        snprintf(out, osz,
                 ru ? "🟡 Tailscale запущен (%s), требуется авторизация для Funnel."
                    : "🟡 Tailscale running (%s), login required for Funnel.",
                 state[0] ? state : "Starting");
    } else {
        snprintf(out, osz, "%s",
                 ru ? "⚪ Tailscale Funnel выключен.\nОткрыть без таймера: /funnel on"
                    : "⚪ Tailscale Funnel is off.\nOpen without timer: /funnel on");
    }
}

static void ctl_format_ts_status(const char *json, char *out, size_t osz, const char *prefix) {
    bool ru = ui_lang_is_ru();
    bool ok = false, run = false, online = false, factive = false;
    char state[64] = "", url[256] = "", furl[256] = "", ip[64] = "", auth_url[256] = "", err[96] = "";
    (void)remote_json_get_bool(json, "ok", &ok);
    (void)remote_json_get_bool(json, "running", &run);
    (void)remote_json_get_bool(json, "online", &online);
    (void)remote_json_get_bool(json, "funnel_active", &factive);
    (void)json_get_str(json, "backend_state", state, sizeof(state));
    (void)json_get_str(json, "serve_url", url, sizeof(url));
    (void)json_get_str(json, "funnel_url", furl, sizeof(furl));
    (void)json_get_str(json, "ip", ip, sizeof(ip));
    (void)json_get_str(json, "auth_url", auth_url, sizeof(auth_url));
    (void)json_get_str(json, "error", err, sizeof(err));

    if (!ok) {
        if (!strcmp(err, "default_password_blocked"))
            snprintf(out, osz, "%s",
                     ru ? "🔒 Нельзя включить Tailscale: сначала смените стандартный пароль «korra»."
                        : "🔒 Cannot enable Tailscale: change the default password \"korra\" first.");
        else
            snprintf(out, osz, ru ? "❌ Ошибка Tailscale: %s" : "❌ Tailscale error: %s",
                     err[0] ? err : "failed");
        return;
    }
    if (run && !strcmp(state, "Running")) {
        char f_line[300] = "";
        if (factive && furl[0])
            snprintf(f_line, sizeof(f_line), ru ? "\n🌐 Funnel (публичный): %s" : "\n🌐 Funnel (public): %s", furl);
        snprintf(out, osz, "%s\n🟢 State: Running (%s)\n🔗 %s\n📡 IP: %s%s",
                 prefix ? prefix : "🔒 Tailscale",
                 online ? "online" : "connecting",
                 url[0] ? url : (ru ? "(MagicDNS/HTTPS не настроен)" : "(MagicDNS/HTTPS not configured)"),
                 ip[0] ? ip : "—",
                 f_line);
    } else if (run && auth_url[0]) {
        snprintf(out, osz, ru ? "🔑 Tailscale ждёт авторизации:\n%s" : "🔑 Tailscale waiting for login:\n%s", auth_url);
    } else if (run) {
        snprintf(out, osz, ru ? "🟡 Tailscale запущен (%s)" : "🟡 Tailscale running (%s)", state[0] ? state : "Starting");
    } else {
        snprintf(out, osz, "%s",
                 ru ? "⚪ Tailscale остановлен.\nВключить: /ts on"
                    : "⚪ Tailscale stopped.\nEnable: /ts on");
    }
}

static void ctl_spawn_async_reply(int cfd, const char *cmd) {
    /* Non-blocking fork so long-running tunnel start/stop never stalls korra-webd's poll() loop */
    pid_t pid = fork();
    if (pid < 0) {
        ctl_reply_and_close(cfd, "⚠️ Fork failed\n");
        return;
    }
    if (pid > 0) {
        /* Parent closes client fd immediately; track child in g_worker_pids if slot free */
        close(cfd);
        for (int i = 0; i < MAX_STREAM_WORKERS; i++) {
            if (g_worker_pids[i] <= 0) { g_worker_pids[i] = pid; break; }
        }
        return;
    }
    /* Child process */
    if (g_http_sfd >= 0) close(g_http_sfd);
    if (g_tls_sfd >= 0) close(g_tls_sfd);
    if (g_ts_tunnel_sfd >= 0) close(g_ts_tunnel_sfd);
    if (g_cf_tunnel_sfd >= 0) close(g_cf_tunnel_sfd);
    if (g_ctl_sfd >= 0) close(g_ctl_sfd);

    bool ru = ui_lang_is_ru();
    char raw[4096] = "", reply[1536] = "";
    if (strncmp(cmd, "BOT_CF_ON", 9) == 0) {
        char ttl_s[16] = "";
        int ttl_v = -1;
        if (sscanf(cmd + 9, " %d", &ttl_v) == 1 && ttl_v >= 0 && ttl_v <= 1440)
            snprintf(ttl_s, sizeof(ttl_s), "%d", ttl_v);
        char *argv[4];
        int n = 0;
        argv[n++] = (char *)remote_cf_mgr();
        argv[n++] = "start";
        if (ttl_s[0]) argv[n++] = ttl_s;
        argv[n] = NULL;
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 30000) == 0 && raw[0] == '{')
            ctl_format_cf_status(raw, reply, sizeof(reply),
                                 ru ? "🌐 Временный Cloudflare Tunnel запущен!" : "🌐 Temporary Cloudflare Tunnel started!");
        else
            snprintf(reply, sizeof(reply), "%s",
                     ru ? "❌ Не удалось запустить временный туннель (таймаут)"
                        : "❌ Failed to start temporary tunnel (timeout)");
    } else if (strcmp(cmd, "BOT_CF_OFF") == 0) {
        char *argv[] = { (char *)remote_cf_mgr(), "stop", NULL };
        (void)run_exec_capture_timeout(argv, raw, sizeof(raw), 8000);
        snprintf(reply, sizeof(reply), "%s", ru ? "🛑 Временный туннель остановлен." : "🛑 Temporary tunnel stopped.");
    } else if (strcmp(cmd, "BOT_CF_STATUS") == 0) {
        char *argv[] = { (char *)remote_cf_mgr(), "status", NULL };
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 5000) == 0 && raw[0] == '{')
            ctl_format_cf_status(raw, reply, sizeof(reply),
                                 ru ? "🌐 Cloudflare Quick Tunnel активен" : "🌐 Cloudflare Quick Tunnel active");
        else
            snprintf(reply, sizeof(reply), "%s", ru ? "⚪ Временный туннель не запущен" : "⚪ Temporary tunnel is not running");
    } else if (strncmp(cmd, "BOT_FUNNEL_ON", 13) == 0) {
        char ttl_s[16] = "0";
        int ttl_v = 0;
        if (sscanf(cmd + 13, " %d", &ttl_v) == 1 && ttl_v >= 0 && ttl_v <= 1440)
            snprintf(ttl_s, sizeof(ttl_s), "%d", ttl_v);
        char *argv[] = { (char *)remote_ts_mgr(), "funnel-on", ttl_s, NULL };
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 22000) == 0 && raw[0] == '{')
            ctl_format_funnel_status(raw, reply, sizeof(reply),
                                     ru ? "🌐 Публичная ссылка Tailscale Funnel открыта!" : "🌐 Public Tailscale Funnel link opened!");
        else
            snprintf(reply, sizeof(reply), "%s",
                     ru ? "❌ Не удалось открыть Tailscale Funnel (таймаут)"
                        : "❌ Failed to open Tailscale Funnel (timeout)");
    } else if (strcmp(cmd, "BOT_FUNNEL_OFF") == 0) {
        char *argv[] = { (char *)remote_ts_mgr(), "funnel-off", NULL };
        (void)run_exec_capture_timeout(argv, raw, sizeof(raw), 15000);
        snprintf(reply, sizeof(reply), "%s",
                 ru ? "🛑 Публичный доступ Tailscale Funnel закрыт (приватный Tailscale продолжает работать)."
                    : "🛑 Public Tailscale Funnel access closed (private Tailscale remains active).");
    } else if (strcmp(cmd, "BOT_FUNNEL_STATUS") == 0) {
        char *argv[] = { (char *)remote_ts_mgr(), "status", NULL };
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 8000) == 0 && raw[0] == '{')
            ctl_format_funnel_status(raw, reply, sizeof(reply),
                                     ru ? "🌐 Tailscale Funnel (публичная ссылка)" : "🌐 Tailscale Funnel (public link)");
        else
            snprintf(reply, sizeof(reply), "%s", ru ? "⚪ Tailscale Funnel выключен" : "⚪ Tailscale Funnel is off");
    } else if (strcmp(cmd, "BOT_TUNNEL_ON") == 0) {
        char *argv[] = { (char *)remote_ts_mgr(), "enable", NULL };
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 15000) == 0 && raw[0] == '{')
            ctl_format_ts_status(raw, reply, sizeof(reply), ru ? "🔒 Tailscale включён" : "🔒 Tailscale enabled");
        else
            snprintf(reply, sizeof(reply), "%s", ru ? "❌ Не удалось включить Tailscale" : "❌ Failed to enable Tailscale");
    } else if (strcmp(cmd, "BOT_TUNNEL_OFF") == 0) {
        char *argv[] = { (char *)remote_ts_mgr(), "disable", NULL };
        (void)run_exec_capture_timeout(argv, raw, sizeof(raw), 8000);
        snprintf(reply, sizeof(reply), "%s", ru ? "🛑 Tailscale остановлен." : "🛑 Tailscale stopped.");
    } else if (strcmp(cmd, "BOT_TUNNEL_STATUS") == 0) {
        char *argv[] = { (char *)remote_ts_mgr(), "status", NULL };
        if (run_exec_capture_timeout(argv, raw, sizeof(raw), 8000) == 0 && raw[0] == '{')
            ctl_format_ts_status(raw, reply, sizeof(reply), "🔒 Tailscale");
        else
            snprintf(reply, sizeof(reply), "%s", ru ? "⚪ Tailscale не запущен" : "⚪ Tailscale is not running");
    } else if (strcmp(cmd, "BOT_STATUS") == 0) {
        /* Build rich summary inside child so exec/statvfs never blocks webd */
        char hwd[1024] = "";
        int bat = -1, mcu_t = 0, ssd_t = 0;
        bool chg = false, ac_p = false;
        read_file_str(g_hwd_state, hwd, sizeof(hwd), "");
        if (hwd[0]) {
            long lv = 0;
            if (json_get_int(hwd, "battery_percent", &lv)) bat = (int)lv;
            (void)remote_json_get_bool(hwd, "charging", &chg);
            (void)remote_json_get_bool(hwd, "ac_present", &ac_p);
            const char *ta = strstr(hwd, "\"temp_c\":[");
            if (ta) mcu_t = atoi(ta + 10);
        }
        {
            FILE *sf = fopen("/run/korra-smart-history", "r");
            if (sf) {
                char sl[128], last[128] = "";
                while (fgets(sl, sizeof(sl), sf))
                    if (isdigit((unsigned char)sl[0])) snprintf(last, sizeof(last), "%s", sl);
                fclose(sf);
                long long ts = 0;
                int stv = 0;
                if (last[0] && sscanf(last, "%lld %d", &ts, &stv) >= 2 && stv > 0) ssd_t = stv;
            }
        }
        char tbuf[64] = "0";
        read_file_str("/sys/class/thermal/thermal_zone0/temp", tbuf, sizeof(tbuf), "0");
        long cpu_mc = atol(tbuf);
        int cpu_c = (cpu_mc > 1000) ? (int)(cpu_mc / 1000) : (int)cpu_mc;

        char upbuf[64] = "0";
        read_file_str("/proc/uptime", upbuf, sizeof(upbuf), "0");
        long up_s = atol(upbuf);

        unsigned long mem_tot = 0, mem_avail = 0, mem_free = 0, mem_buf = 0, mem_cache = 0;
        bool have_avail = false;
        FILE *mf = fopen("/proc/meminfo", "r");
        if (mf) {
            char ml[128];
            while (fgets(ml, sizeof(ml), mf)) {
                unsigned long kb = 0;
                if (sscanf(ml, "MemTotal: %lu kB", &kb) == 1) mem_tot = kb;
                else if (sscanf(ml, "MemAvailable: %lu kB", &kb) == 1) { mem_avail = kb; have_avail = true; }
                else if (sscanf(ml, "MemFree: %lu kB", &kb) == 1) mem_free = kb;
                else if (sscanf(ml, "Buffers: %lu kB", &kb) == 1) mem_buf = kb;
                else if (sscanf(ml, "Cached: %lu kB", &kb) == 1) mem_cache = kb;
            }
            fclose(mf);
        }
        unsigned long avail_kb = have_avail ? mem_avail : (mem_free + mem_buf + mem_cache);
        double ram_used = (mem_tot > avail_kb) ? (double)(mem_tot - avail_kb) / 1024.0 : 0.0;
        double ram_tot  = (double)mem_tot / 1024.0;

        struct statvfs sv;
        double free_tib = 0.0, tot_tib = 0.0;
        if (statvfs(g_data_root, &sv) == 0 && sv.f_blocks > 0) {
            double fr = (double)(sv.f_frsize ? sv.f_frsize : sv.f_bsize);
            tot_tib  = ((double)sv.f_blocks * fr) / (1024.0 * 1024.0 * 1024.0 * 1024.0);
            free_tib = ((double)sv.f_bavail * fr) / (1024.0 * 1024.0 * 1024.0 * 1024.0);
        }

        char ts_line[320];
        snprintf(ts_line, sizeof(ts_line), "%s", ru ? "Tailscale: выкл" : "Tailscale: off");
        char *ts_av[] = { (char *)remote_ts_mgr(), "status", NULL };
        if (access(ts_av[0], X_OK) == 0 && run_exec_capture_timeout(ts_av, raw, sizeof(raw), 4000) == 0 && raw[0] == '{') {
            bool trun = false, factive = false; char turl[140] = "", furl[140] = "", tst[32] = "";
            (void)remote_json_get_bool(raw, "running", &trun);
            (void)remote_json_get_bool(raw, "funnel_active", &factive);
            (void)json_get_str(raw, "serve_url", turl, sizeof(turl));
            (void)json_get_str(raw, "funnel_url", furl, sizeof(furl));
            (void)json_get_str(raw, "backend_state", tst, sizeof(tst));
            if (trun && factive && furl[0])
                snprintf(ts_line, sizeof(ts_line), "Tailscale: 🟢 %s · Funnel: %s", tst, furl);
            else if (trun)
                snprintf(ts_line, sizeof(ts_line), "Tailscale: 🟢 %s%s%s", tst, turl[0] ? " · " : "", turl);
        }

        char cf_line[220];
        snprintf(cf_line, sizeof(cf_line), "%s", ru ? "Quick Tunnel: выкл" : "Quick Tunnel: off");
        char *cf_av[] = { (char *)remote_cf_mgr(), "status", NULL };
        if (access(cf_av[0], X_OK) == 0 && run_exec_capture_timeout(cf_av, raw, sizeof(raw), 3000) == 0 && raw[0] == '{') {
            bool crun = false; char curl[150] = "", aprov[24] = ""; long rem = 0;
            (void)remote_json_get_bool(raw, "running", &crun);
            (void)json_get_str(raw, "url", curl, sizeof(curl));
            (void)json_get_str(raw, "active_provider", aprov, sizeof(aprov));
            (void)json_get_int(raw, "remaining_sec", &rem);
            if (crun && curl[0]) {
                const char *lbl = (!strcmp(aprov, "pinggy") || strstr(curl, ".pinggy.")) ? "Quick Tunnel (Pinggy)" : "Cloudflare";
                if (rem > 0) snprintf(cf_line, sizeof(cf_line), ru ? "%s: 🟢 %s (%ldм)" : "%s: 🟢 %s (%ldm)", lbl, curl, (rem + 59) / 60);
                else snprintf(cf_line, sizeof(cf_line), "%s: 🟢 %s", lbl, curl);
            }
        }

        char ssd_t_str[32] = "";
        if (ssd_t > 0) snprintf(ssd_t_str, sizeof(ssd_t_str), " · SSD: %d°C", ssd_t);

        char up_str[48];
        {
            long t = up_s > 0 ? up_s : 0;
            long d = t / 86400, h = (t % 86400) / 3600, m = (t % 3600) / 60;
            size_t uw = 0;
            if (d > 0) uw += (size_t)snprintf(up_str + uw, sizeof(up_str) - uw, ru ? "%ldд" : "%ldd", d);
            if (h > 0) uw += (size_t)snprintf(up_str + uw, sizeof(up_str) - uw, "%s%ld%s", uw ? " " : "", h, ru ? "ч" : "h");
            if (m > 0 || !uw) (void)snprintf(up_str + uw, sizeof(up_str) - uw, "%s%ld%s", uw ? " " : "", m, ru ? "м" : "m");
        }
        bool on_usb = (chg || ac_p || access("/run/korra-on-battery", F_OK) != 0);
        snprintf(reply, sizeof(reply),
                 ru ? "📊 KorraOS Status\n"
                      "⏱ Uptime: %s\n"
                      "🔋 Батарея: %d%% (%s)\n"
                      "🌡 CPU: %d°C%s · Плата: %d°C\n"
                      "🧠 RAM: %.0f / %.0f MiB\n"
                      "💾 SSD: %.2f / %.2f TiB свободно\n"
                      "🔒 %s\n"
                      "🌐 %s"
                    : "📊 KorraOS Status\n"
                      "⏱ Uptime: %s\n"
                      "🔋 Battery: %d%% (%s)\n"
                      "🌡 CPU: %d°C%s · Board: %d°C\n"
                      "🧠 RAM: %.0f / %.0f MiB\n"
                      "💾 SSD: %.2f / %.2f TiB free\n"
                      "🔒 %s\n"
                      "🌐 %s",
                 up_str,
                 bat, on_usb ? "USB" : (ru ? "Батарея" : "Battery"),
                 cpu_c, ssd_t_str, mcu_t,
                 ram_used, ram_tot,
                 free_tib, tot_tib,
                 ts_line, cf_line);
    }

    ctl_reply_and_close(cfd, reply);
    _exit(0);
}

static bool cfg_kv_is_one(const char *rel_path, const char *key) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", g_cfg_dir, rel_path);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t klen = strlen(key);
    char line[160];
    bool res = false;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
            res = (atoi(line + klen + 1) != 0);
            break;
        }
    }
    fclose(f);
    return res;
}

static void handle_ctl_connection(int cfd) {
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char buf[512] = "";
    ssize_t n = read(cfd, buf, sizeof(buf) - 1);
    if (n <= 0) { close(cfd); return; }
    buf[n] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';

    if (strncmp(buf, "2FA_DECISION ", 13) == 0) {
        char cid[80] = "", dec[16] = "";
        if (sscanf(buf + 13, "%79s %15s", cid, dec) == 2) {
            pending_2fa_t *p = tfa_find_challenge(cid);
            time_t now = time(NULL);
            if (p && p->state == TFA_ST_PENDING && now <= p->expires_at) {
                if (!strcmp(dec, "approve")) {
                    p->state = TFA_ST_APPROVED;
                    ctl_reply_and_close(cfd, "OK\n");
                    return;
                } else if (!strcmp(dec, "deny")) {
                    p->state = TFA_ST_DENIED;
                    if (!p->is_setup) {
                        login_rate_t *lr = get_login_slot(p->peer_ip);
                        lr->locked_until = now + 900; /* 15-minute IP ban on explicit deny */
                    }
                    ctl_reply_and_close(cfd, "OK\n");
                    return;
                }
            }
        }
        ctl_reply_and_close(cfd, "ERR not_found\n");
        return;
    }

    if (strcmp(buf, "BOT_LOGOUT_ALL") == 0) {
        int scnt = 0;
        time_t now = time(NULL);
        for (int i = 0; i < MAX_SESSIONS; i++) {
            if (g_sessions[i].expires > now) scnt++;
            secure_zero(&g_sessions[i], sizeof(g_sessions[i]));
        }
        basic_auth_cache_clear();
        tfa_clear_pending();
        int tcnt = trusted_devs_clear_all();
        char out[192];
        snprintf(out, sizeof(out),
                 ui_lang_is_ru()
                     ? "✅ Сброшены все активные веб-сессии (%d) и доверенные устройства (%d).\n"
                     : "✅ Cleared all active web sessions (%d) and trusted devices (%d).\n",
                 scnt, tcnt);
        ctl_reply_and_close(cfd, out);
        return;
    }

    if (strcmp(buf, "HEALTH_SUMMARY") == 0) {
        char down[256] = "";
        size_t dpos = 0;
        if (!is_pidfile_alive("/run/korra-hwd.pid") && access("/usr/sbin/korra-hwd", X_OK) == 0)
            dpos += (size_t)snprintf(down + dpos, sizeof(down) - dpos, "%skorra-hwd", dpos ? ", " : "");
        if (cfg_kv_is_one("slsk/slsk.conf", "SLSK_ENABLED") && !is_pidfile_alive("/run/korra-slskd.pid"))
            dpos += (size_t)snprintf(down + dpos, sizeof(down) - dpos, "%skorra-slskd", dpos ? ", " : "");
        if (cfg_kv_is_one("debrid/debrid.conf", "DEBRID_ENABLED") && !is_pidfile_alive("/run/korra-debridd.pid"))
            dpos += (size_t)snprintf(down + dpos, sizeof(down) - dpos, "%skorra-debridd", dpos ? ", " : "");
        if ((cfg_kv_is_one("syncthing.conf", "ENABLED") || cfg_kv_is_one("syncthing/korra.conf", "ENABLED")) &&
            !is_pidfile_alive("/run/korra-syncthing.pid"))
            dpos += (size_t)snprintf(down + dpos, sizeof(down) - dpos, "%ssyncthing", dpos ? ", " : "");
        if (cfg_kv_is_one("tailscale.conf", "ENABLED") && access("/run/korra-on-battery", F_OK) != 0 &&
            !is_pidfile_alive("/run/korra-tailscaled.pid") && !is_default_admin_password())
            dpos += (size_t)snprintf(down + dpos, sizeof(down) - dpos, "%stailscaled", dpos ? ", " : "");

        long sync_failed = 0;
        if (is_pidfile_alive("/run/korra-syncthing.pid")) {
            korra_sync_resp_t sr = korra_sync_get_status(g_cfg_dir, g_data_root, false);
            if (sr.json && sr.status == 200) {
                /* Sum "errors":N or "pullErrors":N across folders */
                const char *p = sr.json;
                while ((p = strstr(p, "\"pullErrors\":")) != NULL) {
                    sync_failed += strtol(p + 13, NULL, 10);
                    p += 13;
                }
            }
            free(sr.json);
        }
        char edown[320], out[512];
        json_escape(down, edown, sizeof(edown));
        snprintf(out, sizeof(out), "{\"syncthing_failed\":%ld,\"down_services\":\"%s\"}\n", sync_failed, edown);
        ctl_reply_and_close(cfd, out);
        return;
    }

    if (strncmp(buf, "BOT_CF_", 7) == 0 || strncmp(buf, "BOT_TUNNEL_", 11) == 0 ||
        strncmp(buf, "BOT_FUNNEL_", 11) == 0 || strcmp(buf, "BOT_STATUS") == 0) {
        ctl_spawn_async_reply(cfd, buf);
        return;
    }

    ctl_reply_and_close(cfd, "ERR unknown_cmd\n");
}

/* ---- Socket Open Helpers for Tunnel & Control Listeners ---- */

static int open_unix_listener(const char *path) {
    if (!path || !path[0]) return -1;
    unlink(path);
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return -1;
    struct sockaddr_un su;
    memset(&su, 0, sizeof(su));
    su.sun_family = AF_UNIX;
    snprintf(su.sun_path, sizeof(su.sun_path), "%.107s", path);
    mode_t old_um = umask(0117);
    int rc = bind(sfd, (struct sockaddr *)&su, sizeof(su));
    umask(old_um);
    if (rc < 0 || listen(sfd, 32) < 0) {
        close(sfd);
        return -1;
    }
    if (geteuid() == 0) {
        struct group *gr = getgrnam("korra");
        if (gr && chown(path, 0, gr->gr_gid) != 0) {}
    }
    (void)chmod(path, 0660);
    return sfd;
}

static int open_loopback_listener(int port) {
    if (port <= 0) return -1;
    int sfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return -1;
    int opt = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(sfd, 32) < 0) {
        close(sfd);
        return -1;
    }
    return sfd;
}
