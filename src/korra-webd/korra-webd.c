/*
 * korra-webd — Ultra-lightweight native C HTTP/REST backend for KorraOS
 *
 * Features:
 * - Zero external web frameworks, <2 MiB RSS, 0% idle CPU
 * - 64-bit file offsets (_FILE_OFFSET_BITS=64) for >4 GiB file upload/download
 * - Strict canonical path jail inside DATA_ROOT (no path traversal)
 * - No arbitrary shell execution from user input (validated parameters + execve only)
 * - Session cookie authentication (crypt() hash stored in /config/korraos/auth.conf)
 * - Real hardware telemetry from /proc, /sys, statvfs, and /run/korra-hwd.json
 *
 * Copyright (c) 2026 Ruslan K. (MIT License)
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <crypt.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef KORRA_TLS
#include <gnutls/gnutls.h>
#include <gnutls/x509.h>
#endif

#define MAX_REQ_HDR   16384
#define IO_BUF_SZ     65536
#define MAX_SESSIONS  16
#define SESSION_TTL_S 86400
#define MAX_LOGIN_TRACK 32
#define LOGIN_MAX_FAILS 5
#define LOGIN_WINDOW_S  60
#define LOGIN_LOCKOUT_S 60

typedef struct {
    char   token[65];
    time_t expires;
} session_t;

typedef struct {
    uint32_t ip;
    int      fails;
    time_t   window_start;
    time_t   locked_until;
} login_rate_t;

typedef struct {
    int  fd;
    bool is_tls;
#ifdef KORRA_TLS
    gnutls_session_t tls;
#endif
} client_conn_t;

static volatile sig_atomic_t g_running = 1;
static char g_web_root[512]   = "/usr/share/korraos/webui";
static char g_data_root[512]  = "/mnt/data";
static char g_cfg_dir[512]    = "/config/korraos";
static char g_hwd_state[512]  = "/run/korra-hwd.json";
static char g_hwd_sock[104]   = "/run/korra-hwd.sock";
static bool g_no_auth              = false;
static bool g_tls_ready            = false;
static bool g_force_https          = false;
static int  g_tls_port             = 0;
static char g_tls_fingerprint[128] = "";
static client_conn_t g_client_conn = { .fd = -1, .is_tls = false };
#ifdef KORRA_TLS
static gnutls_certificate_credentials_t g_tls_cred = NULL;
static gnutls_priority_t g_tls_prio = NULL;
#endif
static session_t g_sessions[MAX_SESSIONS];
static login_rate_t g_login_rates[MAX_LOGIN_TRACK];

static void on_sig(int s) { (void)s; g_running = 0; }

static void secure_zero(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static bool ct_streq(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    size_t max = la > lb ? la : lb;
    unsigned char diff = (unsigned char)(la != lb);
    for (size_t i = 0; i < max; i++) {
        unsigned char ca = i < la ? (unsigned char)a[i] : 0;
        unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
        diff |= (unsigned char)(ca ^ cb);
    }
    return diff == 0;
}

static bool read_urandom(uint8_t *buf, size_t len) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, buf + got, len - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (r == 0) { close(fd); return false; }
        got += (size_t)r;
    }
    close(fd);
    return true;
}

/* ---- Safe helpers ---- */

static ssize_t write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        sent += (size_t)n;
    }
    return (ssize_t)sent;
}

static ssize_t net_read(int fd, void *buf, size_t len) {
#ifdef KORRA_TLS
    if (g_client_conn.is_tls && fd == g_client_conn.fd) {
        for (;;) {
            ssize_t r = gnutls_record_recv(g_client_conn.tls, buf, len);
            if (r == GNUTLS_E_INTERRUPTED) continue;
            if (r < 0) return -1;
            return r;
        }
    }
#endif
    for (;;) {
        ssize_t r = read(fd, buf, len);
        if (r < 0 && errno == EINTR) continue;
        return r;
    }
}

static ssize_t net_write_all(int fd, const void *buf, size_t len) {
#ifdef KORRA_TLS
    if (g_client_conn.is_tls && fd == g_client_conn.fd) {
        const uint8_t *p = (const uint8_t *)buf;
        size_t sent = 0;
        while (sent < len) {
            ssize_t r = gnutls_record_send(g_client_conn.tls, p + sent, len - sent);
            if (r == GNUTLS_E_INTERRUPTED || r == GNUTLS_E_AGAIN) continue;
            if (r <= 0) return -1;
            sent += (size_t)r;
        }
        return (ssize_t)sent;
    }
#endif
    return write_all(fd, buf, len);
}

static void send_http(int fd, int code, const char *status, const char *ctype,
                      const char *extra_hdr, const void *body, size_t blen) {
    char hdr[1664];
    const char *hsts = (g_client_conn.is_tls && g_force_https)
        ? "Strict-Transport-Security: max-age=31536000\r\n" : "";
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "X-Frame-Options: DENY\r\n"
        "Referrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; object-src 'none'; frame-ancestors 'none'; base-uri 'self'\r\n"
        "%s"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "%s\r\n",
        code, status, ctype, blen, hsts, extra_hdr ? extra_hdr : "");
    if (n > 0 && (size_t)n < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)n);
    if (body && blen > 0) (void)net_write_all(fd, body, blen);
}

static void send_json(int fd, int code, const char *status, const char *json) {
    send_http(fd, code, status, "application/json; charset=utf-8", NULL, json, strlen(json));
}

static void json_escape(const char *src, char *dst, size_t dsz) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 6 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (c == '\t') { dst[j++] = '\\'; dst[j++] = 't'; }
        else if (c < 32) { j += (size_t)snprintf(dst + j, dsz - j, "\\u%04x", c); }
        else dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

static bool url_decode(const char *src, char *dst, size_t dsz) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < dsz; i++) {
        if (src[i] == '%') {
            if (!isxdigit((unsigned char)src[i+1]) || !isxdigit((unsigned char)src[i+2])) return false;
            char hex[3] = { src[i+1], src[i+2], 0 };
            long v = strtol(hex, NULL, 16);
            if (v <= 0) return false; /* Reject NUL (%00) injection */
            dst[j++] = (char)v;
            i += 2;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
    return true;
}

static bool query_param(const char *qs, const char *key, char *out, size_t osz) {
    if (!qs || !*qs) return false;
    size_t klen = strlen(key);
    const char *p = qs;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t slen = amp ? (size_t)(amp - p) : strlen(p);
        if (slen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            char raw[PATH_MAX];
            size_t vlen = slen - klen - 1;
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, p + klen + 1, vlen);
            raw[vlen] = '\0';
            return url_decode(raw, out, osz);
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

/* Simple JSON string/int extractor for small flat payloads */
static bool json_get_str(const char *json, const char *key, char *out, size_t osz) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < osz) {
        if (*p == '\\' && p[1]) p++;
        out[j++] = *p++;
    }
    out[j] = '\0';
    return true;
}

static bool json_get_int(const char *json, const char *key, long *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (!*p || (*p != '-' && !isdigit((unsigned char)*p))) return false;
    *out = strtol(p, NULL, 10);
    return true;
}

/* Safe canonical path resolution inside a root directory (prevents ../ and symlink escape) */
static bool resolve_jailed_path(const char *root, const char *rel, char *out, size_t osz, bool allow_missing_leaf) {
    char root_real[PATH_MAX];
    if (!realpath(root, root_real)) return false;
    size_t rlen = strlen(root_real);

    /* Reject null bytes, control chars, or explicit .. segments */
    if (!rel) rel = "/";
    if (strstr(rel, "..") != NULL) return false;
    for (size_t i = 0; rel[i]; i++) {
        unsigned char c = (unsigned char)rel[i];
        if (c < 0x20 || c == 0x7f) return false;
    }

    char combined[PATH_MAX];
    while (*rel == '/') rel++;
    if (*rel == '\0') {
        snprintf(combined, sizeof(combined), "%s", root_real);
    } else {
        if (strlen(root_real) + 1 + strlen(rel) >= sizeof(combined)) return false;
        memcpy(combined, root_real, rlen);
        combined[rlen] = '/';
        strcpy(combined + rlen + 1, rel);
    }

    char resolved[PATH_MAX];
    if (realpath(combined, resolved)) {
        if (strncmp(resolved, root_real, rlen) != 0) return false;
        if (resolved[rlen] != '\0' && resolved[rlen] != '/') return false;
        struct stat lst;
        if (lstat(combined, &lst) == 0 && S_ISLNK(lst.st_mode)) return false;
        if (strlen(resolved) >= osz) return false;
        strcpy(out, resolved);
        return true;
    }

    if (!allow_missing_leaf) return false;

    /* Check parent exists inside jail and leaf has no slashes and is not a dangling symlink */
    char parent[PATH_MAX], leaf[NAME_MAX + 1];
    const char *slash = strrchr(combined, '/');
    if (!slash || slash == combined) return false;
    size_t plen = (size_t)(slash - combined);
    if (plen >= sizeof(parent)) return false;
    memcpy(parent, combined, plen);
    parent[plen] = '\0';
    snprintf(leaf, sizeof(leaf), "%s", slash + 1);
    if (!leaf[0] || strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0 || strchr(leaf, '/')) return false;

    if (!realpath(parent, resolved)) return false;
    if (strncmp(resolved, root_real, rlen) != 0) return false;
    if (resolved[rlen] != '\0' && resolved[rlen] != '/') return false;
    size_t res_len = strlen(resolved), leaf_len = strlen(leaf);
    if (res_len + 1 + leaf_len >= osz) return false;
    memcpy(out, resolved, res_len);
    out[res_len] = '/';
    memcpy(out + res_len + 1, leaf, leaf_len + 1);
    struct stat lst;
    if (lstat(out, &lst) == 0 && S_ISLNK(lst.st_mode)) return false;
    return true;
}

/* Close all inherited FDs >= 3 in forked children before exec */
static void close_extra_fds(void) {
    long maxfd = sysconf(_SC_OPEN_MAX);
    if (maxfd < 0 || maxfd > 1024) maxfd = 1024;
    for (int fd = 3; fd < (int)maxfd; fd++) close(fd);
}

/* Safe execve helper capturing stdout (never invokes /bin/sh) */
static int run_exec_capture(char *const argv[], char *out, size_t osz) {
    int pfd[2];
    if (pipe(pfd) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(pfd[1]);
        close_extra_fds();
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t total = 0;
    while (total + 1 < osz) {
        ssize_t n = read(pfd[0], out + total, osz - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    out[total] = '\0';
    close(pfd[0]);
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool send_hwd_cmd(const char *cmd, char *resp, size_t rsz) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", g_hwd_sock);
    if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
        close(fd);
        return false;
    }
    (void)write_all(fd, cmd, strlen(cmd));
    ssize_t n = read(fd, resp, rsz - 1);
    close(fd);
    if (n <= 0) return false;
    resp[n] = '\0';
    return true;
}

/* ---- Authentication & Rate Limiting ---- */

static bool gen_token(char out[65]) {
    uint8_t rnd[32];
    if (!read_urandom(rnd, sizeof(rnd))) return false;
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i*2]     = hex[rnd[i] >> 4];
        out[i*2 + 1] = hex[rnd[i] & 0xF];
    }
    out[64] = '\0';
    secure_zero(rnd, sizeof(rnd));
    return true;
}

static bool verify_password(const char *pw) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/auth.hash", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        /* First-boot default password: "korra" until user sets one */
        return ct_streq(pw, "korra");
    }
    char stored[256] = {0};
    if (!fgets(stored, sizeof(stored), f)) { fclose(f); return false; }
    fclose(f);
    stored[strcspn(stored, "\r\n")] = '\0';
    char *hashed = crypt(pw, stored);
    bool ok = hashed && ct_streq(hashed, stored);
    secure_zero(stored, sizeof(stored));
    return ok;
}

static bool extract_cookie_sid(const char *hdrs, char sid_out[65]) {
    const char *p = hdrs;
    while ((p = strcasestr(p, "\r\nCookie:")) != NULL) {
        p += 9;
        const char *eol = strstr(p, "\r\n");
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        const char *q = p;
        const char *end = p + line_len;
        while (q + 10 < end) {
            const char *tok = strstr(q, "korra_sid=");
            if (!tok || tok >= end) break;
            if (tok == p || tok[-1] == ' ' || tok[-1] == ';' || tok[-1] == '\t') {
                tok += 10;
                size_t i = 0;
                while (i < 64 && tok + i < end && isxdigit((unsigned char)tok[i])) {
                    sid_out[i] = tok[i];
                    i++;
                }
                if (i == 64 && (tok + i == end || tok[i] == ';' || tok[i] == ' ' || tok[i] == '\t')) {
                    sid_out[64] = '\0';
                    return true;
                }
            }
            q = tok + 1;
        }
    }
    return false;
}

static bool is_authenticated(const char *hdrs) {
    if (g_no_auth) return true;
    char sid[65];
    if (!extract_cookie_sid(hdrs, sid)) return false;
    time_t now = time(NULL);
    bool found = false;
    for (int s = 0; s < MAX_SESSIONS; s++) {
        if (g_sessions[s].expires > now && ct_streq(g_sessions[s].token, sid)) {
            found = true;
        }
    }
    secure_zero(sid, sizeof(sid));
    return found;
}

/* Defense-in-depth CSRF check: if browser sends Origin on POST, require exact Host match */
static bool check_csrf_origin(const char *hdrs) {
    const char *orig = strcasestr(hdrs, "\r\nOrigin:");
    if (!orig) return true;
    orig += 9;
    while (*orig == ' ' || *orig == '\t') orig++;
    const char *oeol = strstr(orig, "\r\n");
    size_t olen = oeol ? (size_t)(oeol - orig) : strlen(orig);
    if (olen == 0 || olen >= 256) return false;
    char obuf[256];
    memcpy(obuf, orig, olen);
    obuf[olen] = '\0';
    const char *ohost = NULL;
    if (strncasecmp(obuf, "http://", 7) == 0) ohost = obuf + 7;
    else if (strncasecmp(obuf, "https://", 8) == 0) ohost = obuf + 8;
    else return false;
    char *slash = strchr((char *)ohost, '/');
    if (slash) *slash = '\0';

    const char *host = strcasestr(hdrs, "\r\nHost:");
    if (!host) return false;
    host += 7;
    while (*host == ' ' || *host == '\t') host++;
    const char *heol = strstr(host, "\r\n");
    size_t hlen = heol ? (size_t)(heol - host) : strlen(host);
    if (hlen == 0 || hlen >= 256) return false;
    char hbuf[256];
    memcpy(hbuf, host, hlen);
    hbuf[hlen] = '\0';
    while (hlen > 0 && (hbuf[hlen - 1] == ' ' || hbuf[hlen - 1] == '\t')) hbuf[--hlen] = '\0';
    return strcasecmp(ohost, hbuf) == 0;
}

static login_rate_t *get_login_slot(uint32_t ip) {
    int free_idx = -1, oldest_idx = 0;
    time_t oldest = g_login_rates[0].window_start;
    for (int i = 0; i < MAX_LOGIN_TRACK; i++) {
        if (g_login_rates[i].ip == ip && g_login_rates[i].window_start > 0) return &g_login_rates[i];
        if (g_login_rates[i].window_start == 0 && free_idx < 0) free_idx = i;
        if (g_login_rates[i].window_start < oldest) { oldest = g_login_rates[i].window_start; oldest_idx = i; }
    }
    int idx = (free_idx >= 0) ? free_idx : oldest_idx;
    memset(&g_login_rates[idx], 0, sizeof(g_login_rates[idx]));
    g_login_rates[idx].ip = ip;
    return &g_login_rates[idx];
}

static void handle_login(int fd, const char *body, uint32_t peer_ip) {
    time_t now = time(NULL);
    login_rate_t *lr = get_login_slot(peer_ip);
    if (lr->locked_until > now) {
        send_json(fd, 429, "Too Many Requests", "{\"ok\":false,\"error\":\"too_many_attempts\"}");
        return;
    }

    char user[64] = "admin", pw[128] = "";
    (void)json_get_str(body, "username", user, sizeof(user));
    if (!json_get_str(body, "password", pw, sizeof(pw))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_password\"}");
        return;
    }
    bool ok = (strcmp(user, "admin") == 0 && verify_password(pw));
    secure_zero(pw, sizeof(pw));
    if (!ok) {
        if (now - lr->window_start > LOGIN_WINDOW_S) {
            lr->window_start = now;
            lr->fails = 0;
        }
        lr->fails++;
        if (lr->fails >= LOGIN_MAX_FAILS) {
            lr->locked_until = now + LOGIN_LOCKOUT_S;
            lr->fails = 0;
        }
        send_json(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid_credentials\"}");
        return;
    }
    lr->fails = 0;
    lr->locked_until = 0;
    lr->window_start = 0;

    int slot = 0;
    time_t oldest = g_sessions[0].expires;
    for (int i = 1; i < MAX_SESSIONS; i++) {
        if (g_sessions[i].expires < oldest) { oldest = g_sessions[i].expires; slot = i; }
    }
    if (!gen_token(g_sessions[slot].token)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return;
    }
    g_sessions[slot].expires = now + SESSION_TTL_S;

    char extra[256];
    snprintf(extra, sizeof(extra),
             "Set-Cookie: korra_sid=%s; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=%d\r\n",
             g_sessions[slot].token, g_client_conn.is_tls ? " Secure;" : "", SESSION_TTL_S);
    const char *resp = "{\"ok\":true,\"user\":\"admin\"}";
    send_http(fd, 200, "OK", "application/json; charset=utf-8", extra, resp, strlen(resp));
}

static void handle_logout(int fd, const char *hdrs) {
    char sid[65];
    if (extract_cookie_sid(hdrs, sid)) {
        for (int s = 0; s < MAX_SESSIONS; s++) {
            if (ct_streq(g_sessions[s].token, sid)) {
                secure_zero(&g_sessions[s], sizeof(g_sessions[s]));
            }
        }
        secure_zero(sid, sizeof(sid));
    }
    char extra[160];
    snprintf(extra, sizeof(extra),
             "Set-Cookie: korra_sid=; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=0\r\n",
             g_client_conn.is_tls ? " Secure;" : "");
    const char *resp = "{\"ok\":true}";
    send_http(fd, 200, "OK", "application/json; charset=utf-8", extra, resp, strlen(resp));
}

static void handle_change_password(int fd, const char *hdrs, const char *body) {
    char cur_pw[128] = "", new_pw[128] = "";
    if (!json_get_str(body, "current_password", cur_pw, sizeof(cur_pw)) ||
        !json_get_str(body, "new_password", new_pw, sizeof(new_pw))) {
        secure_zero(cur_pw, sizeof(cur_pw));
        secure_zero(new_pw, sizeof(new_pw));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_fields\"}");
        return;
    }
    bool cur_ok = verify_password(cur_pw);
    secure_zero(cur_pw, sizeof(cur_pw));
    if (!cur_ok) {
        secure_zero(new_pw, sizeof(new_pw));
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"wrong_current_password\"}");
        return;
    }
    if (strlen(new_pw) < 6) {
        secure_zero(new_pw, sizeof(new_pw));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"password_too_short\"}");
        return;
    }
    static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    uint8_t rnd[16];
    if (!read_urandom(rnd, sizeof(rnd))) {
        secure_zero(new_pw, sizeof(new_pw));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return;
    }
    char salt[24] = "$6$";
    for (int i = 0; i < 16; i++) salt[3 + i] = b64[rnd[i] & 63];
    salt[19] = '$'; salt[20] = '\0';
    secure_zero(rnd, sizeof(rnd));

    char *h = crypt(new_pw, salt);
    secure_zero(new_pw, sizeof(new_pw));
    if (!h) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"crypt_failed\"}"); return; }

    char path[PATH_MAX], tmp_path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/auth.hash", g_cfg_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.auth.hash.tmp", g_cfg_dir);
    int afd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (afd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }
    size_t hlen = strlen(h);
    bool w_ok = (write_all(afd, h, hlen) == (ssize_t)hlen && write_all(afd, "\n", 1) == 1);
    (void)fsync(afd);
    close(afd);
    if (!w_ok || rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0600);

    /* Invalidate all other active sessions on password change */
    char cur_sid[65] = "";
    bool has_cur = extract_cookie_sid(hdrs, cur_sid);
    for (int s = 0; s < MAX_SESSIONS; s++) {
        if (!has_cur || !ct_streq(g_sessions[s].token, cur_sid)) {
            secure_zero(&g_sessions[s], sizeof(g_sessions[s]));
        }
    }
    secure_zero(cur_sid, sizeof(cur_sid));
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void handle_exec_json(int fd, char *const argv[], const char *fallback) {
    char out[16384];
    if (access(argv[0], X_OK) == 0 && run_exec_capture(argv, out, sizeof(out)) == 0 && out[0] == '{') {
        send_json(fd, 200, "OK", out);
        return;
    }
    send_json(fd, 200, "OK", fallback);
}

static bool is_pidfile_alive(const char *pidfile) {
    FILE *f = fopen(pidfile, "r");
    if (!f) return false;
    long pid = 0;
    if (fscanf(f, "%ld", &pid) != 1) pid = 0;
    fclose(f);
    return pid > 1 && kill((pid_t)pid, 0) == 0;
}

static void handle_services(int fd) {
    char out[512];
    snprintf(out, sizeof(out),
        "{\"korra_hwd\":%s,\"korra_webd\":true,\"dropbear\":%s,\"hostapd\":%s,\"dnsmasq\":%s,\"smbd\":%s,\"korra_slskd\":%s}",
        is_pidfile_alive("/run/korra-hwd.pid") ? "true" : "false",
        is_pidfile_alive("/var/run/dropbear.pid") || is_pidfile_alive("/run/dropbear.pid") ? "true" : "false",
        is_pidfile_alive("/run/hostapd-5g.pid") || is_pidfile_alive("/run/hostapd-2g.pid") || is_pidfile_alive("/run/hostapd.pid") ? "true" : "false",
        is_pidfile_alive("/run/dnsmasq.pid") ? "true" : "false",
        is_pidfile_alive("/run/samba/smbd.pid") || is_pidfile_alive("/var/run/smbd.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-slskd.pid") ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static bool smb_load_enabled(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/services.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return true;
    bool en = true;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "ENABLE_SMB=0", 12) == 0) en = false;
        else if (strncmp(line, "ENABLE_SMB=1", 12) == 0) en = true;
    }
    fclose(f);
    return en;
}

static bool smb_save_enabled(bool enabled) {
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/services.conf", g_cfg_dir);
    snprintf(tmp, sizeof(tmp), "%s/.services.conf.tmp", g_cfg_dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *orig = fopen(path, "r");
    bool ok = true;
    if (orig) {
        char line[256];
        while (fgets(line, sizeof(line), orig)) {
            if (strncmp(line, "ENABLE_SMB=", 11) == 0) continue;
            size_t len = strlen(line);
            if (len > 0 && write_all(fd, line, len) != (ssize_t)len) { ok = false; break; }
        }
        fclose(orig);
    }
    const char *s = enabled ? "ENABLE_SMB=1\n" : "ENABLE_SMB=0\n";
    if (ok && write_all(fd, s, strlen(s)) != (ssize_t)strlen(s)) ok = false;
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static void handle_smb_status(int fd) {
    if (access("/usr/sbin/korra-smb", X_OK) == 0) {
        char *argv[] = { "/usr/sbin/korra-smb", "status", NULL };
        handle_exec_json(fd, argv, "{\"ok\":true,\"enabled\":true,\"running\":false,\"installed\":false,\"port\":445}");
        return;
    }
    char out[256];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"running\":false,\"installed\":false,\"port\":445}",
        smb_load_enabled() ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_smb_set(int fd, const char *body) {
    long en = 1;
    if (!json_get_int(body, "enabled", &en)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_enabled\"}");
        return;
    }
    if (access("/usr/sbin/korra-smb", X_OK) == 0) {
        char en_s[4];
        snprintf(en_s, sizeof(en_s), "%d", en ? 1 : 0);
        char *argv[] = { "/usr/sbin/korra-smb", "set", en_s, NULL };
        handle_exec_json(fd, argv, "{\"ok\":true,\"enabled\":true,\"running\":false,\"installed\":false,\"port\":445}");
        return;
    }
    if (!smb_save_enabled(en != 0)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    handle_smb_status(fd);
}

static void handle_ssh_set(int fd, const char *body) {
    long en = 1, pw = 0;
    (void)json_get_int(body, "enabled", &en);
    (void)json_get_int(body, "password_auth", &pw);
    char en_s[4], pw_s[4];
    snprintf(en_s, sizeof(en_s), "%d", en ? 1 : 0);
    snprintf(pw_s, sizeof(pw_s), "%d", pw ? 1 : 0);
    char *argv[] = { "/usr/sbin/korra-ssh", "set", en_s, pw_s, NULL };
    handle_exec_json(fd, argv, "{\"ok\":true,\"enabled\":true,\"running\":false,\"password_auth\":false,\"port\":22,\"keys\":[]}");
}

static void handle_ssh_add_key(int fd, const char *body) {
    char key[2048] = "";
    if (!json_get_str(body, "key", key, sizeof(key)) || strlen(key) < 32) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ssh_key\"}");
        return;
    }
    if (strncmp(key, "ssh-ed25519 ", 12) != 0 && strncmp(key, "ssh-rsa ", 8) != 0 &&
        strncmp(key, "ecdsa-sha2-nistp256 ", 20) != 0 && strncmp(key, "ecdsa-sha2-nistp384 ", 20) != 0 &&
        strncmp(key, "ecdsa-sha2-nistp521 ", 20) != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"unsupported_key_type\"}");
        return;
    }
    for (size_t i = 0; key[i]; i++) {
        unsigned char c = (unsigned char)key[i];
        if (c < 0x20 || c > 0x7e) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_key_chars\"}");
            return;
        }
    }
    if (access("/usr/sbin/korra-ssh", X_OK) != 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"keys\":[]}");
        return;
    }
    int in_p[2], out_p[2];
    if (pipe(in_p) != 0 || pipe(out_p) != 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"pipe_failed\"}");
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);
        close_extra_fds();
        execl("/usr/sbin/korra-ssh", "korra-ssh", "add-key", (char *)NULL);
        _exit(127);
    }
    close(in_p[0]); close(out_p[1]);
    ssize_t w1 = write(in_p[1], key, strlen(key));
    ssize_t w2 = write(in_p[1], "\n", 1);
    (void)w1; (void)w2;
    close(in_p[1]);
    char out[16384];
    size_t got = 0;
    while (got + 1 < sizeof(out)) {
        ssize_t n = read(out_p[0], out + got, sizeof(out) - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    out[got] = '\0';
    close(out_p[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && out[0] == '{') {
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 400, "Bad Request", out[0] == '{' ? out : "{\"ok\":false,\"error\":\"add_key_failed\"}");
    }
}

static void handle_network_connect(int fd, const char *body) {
    char ssid[128] = "", pass[128] = "", band[16] = "5g";
    if (!json_get_str(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0' || strlen(ssid) > 32) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ssid\"}");
        return;
    }
    (void)json_get_str(body, "password", pass, sizeof(pass));
    (void)json_get_str(body, "band", band, sizeof(band));
    if (strcmp(band, "5g") != 0 && strcmp(band, "2g") != 0) strcpy(band, "5g");
    size_t plen = strlen(pass);
    if (plen > 0 && (plen < 8 || plen > 63)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"passphrase_length_8_to_63\"}");
        return;
    }
    for (size_t i = 0; ssid[i]; i++) {
        if ((unsigned char)ssid[i] < 0x20 || ssid[i] == 0x7f) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ssid_chars\"}");
            return;
        }
    }
    for (size_t i = 0; pass[i]; i++) {
        if ((unsigned char)pass[i] < 0x20 || pass[i] == 0x7f) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_pass_chars\"}");
            return;
        }
    }
    if (access("/usr/sbin/korra-net", X_OK) != 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"mode\":\"ap+sta\",\"sta_connected\":false}");
        return;
    }
    int in_p[2], out_p[2];
    if (pipe(in_p) != 0 || pipe(out_p) != 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"pipe_failed\"}");
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);
        close_extra_fds();
        execl("/usr/sbin/korra-net", "korra-net", "connect", (char *)NULL);
        _exit(127);
    }
    close(in_p[0]); close(out_p[1]);
    dprintf(in_p[1], "%s\n%s\n%s\n", ssid, pass, band);
    close(in_p[1]);
    char out[16384];
    size_t got = 0;
    while (got + 1 < sizeof(out)) {
        ssize_t n = read(out_p[0], out + got, sizeof(out) - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    out[got] = '\0';
    close(out_p[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && out[0] == '{') {
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 400, "Bad Request", out[0] == '{' ? out : "{\"ok\":false,\"error\":\"connect_failed\"}");
    }
}

static void handle_ssh_del_key(int fd, const char *body) {
    long idx = 0;
    if (!json_get_int(body, "index", &idx) || idx < 1 || idx > 1000) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_index\"}");
        return;
    }
    char idx_s[16];
    snprintf(idx_s, sizeof(idx_s), "%ld", idx);
    char *argv[] = { "/usr/sbin/korra-ssh", "del-key", idx_s, NULL };
    handle_exec_json(fd, argv, "{\"ok\":true,\"keys\":[]}");
}

/* ---- Telemetry API ---- */

static void read_file_str(const char *path, char *out, size_t osz, const char *fallback) {
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(out, osz, "%s", fallback); return; }
    size_t n = fread(out, 1, osz - 1, f);
    fclose(f);
    out[n] = '\0';
}

static void handle_overview(int fd) {
    /* Memory */
    long mem_total = 0, mem_free = 0, mem_buf = 0, mem_cached = 0, swap_total = 0, swap_free = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (f) {
        char k[64]; long v;
        while (fscanf(f, "%63[^:]: %ld kB\n", k, &v) == 2) {
            if (strcmp(k, "MemTotal") == 0) mem_total = v;
            else if (strcmp(k, "MemFree") == 0) mem_free = v;
            else if (strcmp(k, "Buffers") == 0) mem_buf = v;
            else if (strcmp(k, "Cached") == 0) mem_cached = v;
            else if (strcmp(k, "SwapTotal") == 0) swap_total = v;
            else if (strcmp(k, "SwapFree") == 0) swap_free = v;
        }
        fclose(f);
    }
    long mem_used = mem_total - mem_free - mem_buf - mem_cached;
    if (mem_used < 0) mem_used = 0;

    /* Uptime & loadavg */
    double uptime_s = 0.0, l1 = 0.0, l5 = 0.0, l15 = 0.0;
    if ((f = fopen("/proc/uptime", "r"))) { if (fscanf(f, "%lf", &uptime_s) != 1) uptime_s = 0; fclose(f); }
    if ((f = fopen("/proc/loadavg", "r"))) { if (fscanf(f, "%lf %lf %lf", &l1, &l5, &l15) != 3) l1 = l5 = l15 = 0; fclose(f); }

    /* CPU freq */
    char freq_str[32];
    read_file_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", freq_str, sizeof(freq_str), "0");
    long cpu_khz = atol(freq_str);

    /* Data volume stats (64-bit) */
    uint64_t disk_total = 0, disk_free = 0, disk_used = 0;
    bool disk_mounted = false;
    struct statvfs vfs;
    if (statvfs(g_data_root, &vfs) == 0 && vfs.f_blocks > 0) {
        disk_total = (uint64_t)vfs.f_blocks * (uint64_t)vfs.f_frsize;
        disk_free  = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
        disk_used  = disk_total > disk_free ? disk_total - disk_free : 0;
        disk_mounted = true;
    }

    /* Network RX/TX total across non-lo interfaces */
    uint64_t net_rx = 0, net_tx = 0;
    if ((f = fopen("/proc/net/dev", "r"))) {
        char line[256];
        if (!fgets(line, sizeof(line), f) || !fgets(line, sizeof(line), f)) { fclose(f); f = NULL; }
        while (f && fgets(line, sizeof(line), f)) {
            char iface[32];
            unsigned long long rx = 0, tx = 0, d;
            if (sscanf(line, " %31[^:]: %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                       iface, &rx, &d, &d, &d, &d, &d, &d, &d, &tx) == 10) {
                if (strcmp(iface, "lo") != 0) { net_rx += rx; net_tx += tx; }
            }
        }
        fclose(f);
    }

    /* Hardware daemon JSON (battery, temps, MCU) */
    char hw_json[512];
    read_file_str(g_hwd_state, hw_json, sizeof(hw_json), "{\"mcu_version\":\"n/a\",\"battery_percent\":-1,\"charging\":false,\"battery_mv\":0,\"temp_c\":[0,0,0,0]}");
    hw_json[strcspn(hw_json, "\r\n")] = '\0';
    if (hw_json[0] != '{') {
        snprintf(hw_json, sizeof(hw_json), "{\"mcu_version\":\"n/a\",\"battery_percent\":-1,\"charging\":false,\"battery_mv\":0,\"temp_c\":[0,0,0,0]}");
    }

    char host[64] = "korraos", esc_host[128] = "korraos";
    gethostname(host, sizeof(host) - 1);
    host[sizeof(host) - 1] = '\0';
    json_escape(host, esc_host, sizeof(esc_host));

    char out[2048];
    snprintf(out, sizeof(out),
        "{\"hostname\":\"%s\",\"uptime_s\":%.0f,\"load\":[%.2f,%.2f,%.2f],\"cpu_khz\":%ld,"
        "\"mem\":{\"total_kb\":%ld,\"used_kb\":%ld,\"free_kb\":%ld,\"cached_kb\":%ld,"
        "\"swap_total_kb\":%ld,\"swap_used_kb\":%ld},"
        "\"storage\":{\"mounted\":%s,\"total_bytes\":%llu,\"used_bytes\":%llu,\"free_bytes\":%llu},"
        "\"network\":{\"rx_bytes\":%llu,\"tx_bytes\":%llu},"
        "\"hardware\":%s}",
        esc_host, uptime_s, l1, l5, l15, cpu_khz,
        mem_total, mem_used, mem_free, mem_cached + mem_buf,
        swap_total, swap_total - swap_free,
        disk_mounted ? "true" : "false",
        (unsigned long long)disk_total, (unsigned long long)disk_used, (unsigned long long)disk_free,
        (unsigned long long)net_rx, (unsigned long long)net_tx,
        hw_json);
    send_json(fd, 200, "OK", out);
}

/* ---- File Manager API (64-bit offsets, paginated, jailed) ---- */

static void handle_files_list(int fd, const char *qs) {
    char rel[PATH_MAX] = "/", off_s[16] = "0", lim_s[16] = "100";
    (void)query_param(qs, "path", rel, sizeof(rel));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    long offset = atol(off_s); if (offset < 0) offset = 0;
    long limit = atol(lim_s); if (limit <= 0 || limit > 500) limit = 100;

    char full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }

    DIR *d = opendir(full);
    if (!d) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"cannot_open_dir\"}");
        return;
    }

    size_t cap = 65536;
    char *buf = malloc(cap);
    if (!buf) { closedir(d); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    char esc_path[PATH_MAX];
    json_escape(rel, esc_path, sizeof(esc_path));
    size_t len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"path\":\"%s\",\"offset\":%ld,\"limit\":%ld,\"entries\":[", esc_path, offset, limit);

    struct dirent *de;
    long idx = 0, emitted = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (idx++ < offset) continue;
        if (emitted >= limit) continue;

        char ep[PATH_MAX + NAME_MAX + 2];
        snprintf(ep, sizeof(ep), "%s/%s", full, de->d_name);
        struct stat st;
        if (lstat(ep, &st) != 0) continue;

        char ename[NAME_MAX * 2];
        json_escape(de->d_name, ename, sizeof(ename));
        if (len + 512 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) break;
            buf = nb;
        }
        len += (size_t)snprintf(buf + len, cap - len,
            "%s{\"name\":\"%s\",\"type\":\"%s\",\"size\":%lld,\"mtime\":%lld}",
            emitted ? "," : "",
            ename,
            S_ISDIR(st.st_mode) ? "dir" : "file",
            (long long)st.st_size,
            (long long)st.st_mtime);
        emitted++;
    }
    closedir(d);
    len += (size_t)snprintf(buf + len, cap - len, "],\"total\":%ld}", idx);
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf);
}

static void handle_files_download(int fd, const char *qs) {
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"open_failed\"}");
        return;
    }
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(ffd);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_a_file\"}");
        return;
    }
    const char *base = strrchr(full, '/');
    base = base ? base + 1 : full;
    char safe_name[256];
    size_t sj = 0;
    for (size_t i = 0; base[i] && sj + 1 < sizeof(safe_name); i++) {
        unsigned char c = (unsigned char)base[i];
        if (c < 0x20 || c == 0x7f || c == '"' || c == '\\' || c == ';') continue;
        safe_name[sj++] = (char)c;
    }
    if (sj == 0) { strcpy(safe_name, "download.bin"); } else { safe_name[sj] = '\0'; }
    char hdr[768];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Cache-Control: no-store\r\n"
        "Content-Length: %lld\r\n"
        "Connection: close\r\n\r\n",
        safe_name, (long long)st.st_size);
    if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);

    uint8_t *io = malloc(IO_BUF_SZ);
    if (io) {
        ssize_t n;
        while ((n = read(ffd, io, IO_BUF_SZ)) > 0) {
            if (net_write_all(fd, io, (size_t)n) < 0) break;
        }
        free(io);
    }
    close(ffd);
}

static void handle_files_upload(int fd, const char *qs, const uint8_t *initial, size_t init_len, int64_t content_len) {
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel)) || content_len < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path_or_length\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), true)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int ffd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (ffd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"create_failed\"}");
        return;
    }
    int64_t written = 0;
    if (init_len > 0) {
        size_t take = (int64_t)init_len > content_len ? (size_t)content_len : init_len;
        if (write_all(ffd, initial, take) < 0) { close(ffd); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
        written += (int64_t)take;
    }
    uint8_t *io = malloc(IO_BUF_SZ);
    while (io && written < content_len) {
        size_t want = (content_len - written) > IO_BUF_SZ ? IO_BUF_SZ : (size_t)(content_len - written);
        ssize_t n = net_read(fd, io, want);
        if (n <= 0) break;
        if (write_all(ffd, io, (size_t)n) < 0) { written = -1; break; }
        written += n;
    }
    free(io);
    close(ffd);
    if (written != content_len) {
        unlink(full);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_upload\"}");
        return;
    }
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"bytes\":%lld}", (long long)written);
    send_json(fd, 200, "OK", resp);
}

static void handle_files_mkdir(int fd, const char *body) {
    char rel[PATH_MAX] = "";
    if (!json_get_str(body, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), true)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    if (mkdir(full, 0755) != 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"mkdir_failed\"}");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void handle_files_delete(int fd, const char *body) {
    char rel[PATH_MAX] = "";
    if (!json_get_str(body, "path", rel, sizeof(rel)) || strcmp(rel, "/") == 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    char full[PATH_MAX], root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real) ||
        !resolve_jailed_path(g_data_root, rel, full, sizeof(full), false) ||
        strcmp(full, root_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int rc = remove(full);
    send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
              rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"remove_failed\"}");
}

static void handle_files_move(int fd, const char *body) {
    char src_rel[PATH_MAX] = "", dst_rel[PATH_MAX] = "";
    if (!json_get_str(body, "from", src_rel, sizeof(src_rel)) ||
        !json_get_str(body, "to", dst_rel, sizeof(dst_rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_from_or_to\"}");
        return;
    }
    char src_full[PATH_MAX], dst_full[PATH_MAX], root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real) ||
        !resolve_jailed_path(g_data_root, src_rel, src_full, sizeof(src_full), false) ||
        !resolve_jailed_path(g_data_root, dst_rel, dst_full, sizeof(dst_full), true) ||
        strcmp(src_full, root_real) == 0 || strcmp(dst_full, root_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int rc = rename(src_full, dst_full);
    send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
              rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"rename_failed\"}");
}

/* ---- ZRAM / Swap / Power / Static ---- */

static void handle_memory_status(int fd) {
    char out[1024];
    char *argv[] = { "/usr/sbin/korra-zram", "status", NULL };
    if (access(argv[0], X_OK) == 0 && run_exec_capture(argv, out, sizeof(out)) == 0 && out[0] == '{') {
        send_json(fd, 200, "OK", out);
        return;
    }
    send_json(fd, 200, "OK", "{\"zram_supported\":false,\"zram_active\":false,\"swappiness\":60}");
}

static void handle_memory_apply(int fd, const char *body) {
    long z_en = 1, z_mb = 256, swap_p = 60, d_en = 0, d_mb = 0;
    (void)json_get_int(body, "zram_enabled", &z_en);
    (void)json_get_int(body, "zram_size_mb", &z_mb);
    (void)json_get_int(body, "swappiness", &swap_p);
    (void)json_get_int(body, "disk_swap_enabled", &d_en);
    (void)json_get_int(body, "disk_swap_size_mb", &d_mb);

    if (z_mb < 0 || z_mb > 1024 || swap_p < 0 || swap_p > 100 || d_mb < 0 || d_mb > 8192) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"param_out_of_range\"}");
        return;
    }
    char path[PATH_MAX], tmp_path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/memory.conf", g_cfg_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.memory.conf.tmp", g_cfg_dir);
    int mfd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (mfd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char mcfg[256];
    int mlen = snprintf(mcfg, sizeof(mcfg),
        "ZRAM_ENABLED=%ld\nZRAM_SIZE_MB=%ld\nSWAPPINESS=%ld\nDISK_SWAP_ENABLED=%ld\nDISK_SWAP_SIZE_MB=%ld\n",
        z_en ? 1L : 0L, z_mb, swap_p, d_en ? 1L : 0L, d_mb);
    bool w_ok = (mlen > 0 && write_all(mfd, mcfg, (size_t)mlen) == mlen);
    (void)fsync(mfd);
    close(mfd);
    if (!w_ok || rename(tmp_path, path) != 0) {
        unlink(tmp_path);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0600);

    char out[256];
    char *argv[] = { "/usr/sbin/korra-zram", "apply", NULL };
    int rc = (access(argv[0], X_OK) == 0) ? run_exec_capture(argv, out, sizeof(out)) : 0;
    send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
              rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"apply_refused_or_failed\"}");
}

static void handle_system_backup(int fd) {
    char ota_dir[544], tmp[600];
    snprintf(ota_dir, sizeof(ota_dir), "%s/ota", g_cfg_dir);
    mkdir(ota_dir, 0700);
    chmod(ota_dir, 0700);
    if (access(ota_dir, W_OK) == 0)
        snprintf(tmp, sizeof(tmp), "%s/.cfg-backup-XXXXXX", ota_dir);
    else
        snprintf(tmp, sizeof(tmp), "/tmp/korra-cfg-backup-XXXXXX");
    int tfd = mkstemp(tmp);
    if (tfd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"backup_tmp_failed\"}");
        return;
    }
    fchmod(tfd, 0600);
    close(tfd);

    /* Exclude private host keys, TLS private keys, Soulseek credentials, password hashes, Samba secret DB, and OTA staging */
    char *argv[] = {
        "/bin/sh", "-c",
        "umask 077; tar -cf - -C \"$1\" --exclude=ota --exclude=tls --exclude=slsk --exclude=dropbear --exclude=samba --exclude=auth.hash --exclude=.auth.hash.tmp --exclude=msg.sock . 2>/dev/null | gzip -c > \"$2\"",
        "_", g_cfg_dir, tmp, NULL
    };
    char dummy[64];
    int rc = run_exec_capture(argv, dummy, sizeof(dummy));
    int bfd = open(tmp, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (rc != 0 || bfd < 0 || fstat(bfd, &st) != 0 || st.st_size < 20) {
        if (bfd >= 0) close(bfd);
        unlink(tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"backup_failed\"}");
        return;
    }
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/gzip\r\n"
        "Content-Disposition: attachment; filename=\"korraos-config-backup.tar.gz\"\r\n"
        "X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n"
        "Content-Length: %lld\r\nConnection: close\r\n\r\n", (long long)st.st_size);
    if (n > 0 && (size_t)n < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)n);
    uint8_t buf[16384];
    ssize_t r;
    while ((r = read(bfd, buf, sizeof(buf))) > 0) {
        if (net_write_all(fd, buf, (size_t)r) < 0) break;
    }
    close(bfd);
    unlink(tmp);
}

static void handle_system_ota(int fd, const char *qs, const uint8_t *init, size_t init_len, int64_t content_len) {
    if (content_len <= 0 || content_len > (128LL * 1024 * 1024)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_ota_size\"}");
        return;
    }
    char sha[80] = "";
    if (query_param(qs, "sha256", sha, sizeof(sha))) {
        size_t i = 0;
        for (; sha[i]; i++) {
            char c = sha[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_sha256_format\"}");
                return;
            }
            if (c >= 'A' && c <= 'F') sha[i] = (char)(c - 'A' + 'a');
        }
        if (i != 0 && i != 64) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_sha256_length\"}");
            return;
        }
    }
    char ota_dir[544], tmp[600];
    snprintf(ota_dir, sizeof(ota_dir), "%s/ota", g_cfg_dir);
    mkdir(ota_dir, 0700);
    chmod(ota_dir, 0700);
    if (access(ota_dir, W_OK) == 0)
        snprintf(tmp, sizeof(tmp), "%s/.upload-XXXXXX", ota_dir);
    else
        snprintf(tmp, sizeof(tmp), "/tmp/korra-ota-XXXXXX");
    int tfd = mkstemp(tmp);
    if (tfd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"ota_tmp_failed\"}"); return; }
    fchmod(tfd, 0600);
    int64_t written = 0;
    size_t take = init_len > (size_t)content_len ? (size_t)content_len : init_len;
    if (take > 0) {
        if (write_all(tfd, init, take) < 0) { close(tfd); unlink(tmp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"ota_write_failed\"}"); return; }
        written += (int64_t)take;
    }
    uint8_t buf[32768];
    while (written < content_len) {
        size_t want = (content_len - written) < (int64_t)sizeof(buf) ? (size_t)(content_len - written) : sizeof(buf);
        ssize_t n = net_read(fd, buf, want);
        if (n <= 0) break;
        if (write_all(tfd, buf, (size_t)n) < 0) { written = -1; break; }
        written += n;
    }
    close(tfd);
    if (written != content_len) {
        unlink(tmp);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_upload\"}");
        return;
    }
    if (access("/usr/sbin/korra-ota", X_OK) != 0) {
        unlink(tmp);
        send_json(fd, 200, "OK", "{\"ok\":true,\"staged\":false,\"note\":\"host_mode\"}");
        return;
    }
    if (!sha[0]) {
        char sum_out[128] = "";
        char *sargv[] = { "/usr/bin/sha256sum", tmp, NULL };
        if (access(sargv[0], X_OK) != 0) sargv[0] = "/bin/sha256sum";
        if (run_exec_capture(sargv, sum_out, sizeof(sum_out)) != 0 || strlen(sum_out) < 64) {
            unlink(tmp);
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"sha256_calc_failed\"}");
            return;
        }
        memcpy(sha, sum_out, 64);
        sha[64] = '\0';
    }
    char out[512];
    char *argv_sha[] = { "/usr/sbin/korra-ota", tmp, sha, NULL };
    int rc = run_exec_capture(argv_sha, out, sizeof(out));
    unlink(tmp);
    if (rc == 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"staged\":true}");
    } else {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"ota_verification_failed\"}");
    }
}

static void handle_power(int fd, const char *body) {
    char action[32] = "";
    if (!json_get_str(body, "action", action, sizeof(action))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_action\"}");
        return;
    }
    char resp[128];
    if (strcmp(action, "reboot") == 0) {
        (void)send_hwd_cmd("reboot\n", resp, sizeof(resp));
        send_json(fd, 200, "OK", "{\"ok\":true,\"action\":\"reboot\"}");
        sync();
        if (fork() == 0) { close_extra_fds(); sleep(1); execl("/sbin/reboot", "reboot", (char *)NULL); _exit(0); }
    } else if (strcmp(action, "poweroff") == 0) {
        int mfd = open("/run/korra-poweroff", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (mfd >= 0) close(mfd);
        send_json(fd, 200, "OK", "{\"ok\":true,\"action\":\"poweroff\"}");
        sync();
        if (fork() == 0) { close_extra_fds(); sleep(1); execl("/sbin/poweroff", "poweroff", (char *)NULL); _exit(0); }
    } else {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_action\"}");
    }
}

static const char *mime_for(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (strcmp(ext, ".html") == 0) return "text/html; charset=utf-8";
    if (strcmp(ext, ".css") == 0)  return "text/css; charset=utf-8";
    if (strcmp(ext, ".js") == 0)   return "application/javascript; charset=utf-8";
    if (strcmp(ext, ".svg") == 0)  return "image/svg+xml";
    if (strcmp(ext, ".json") == 0) return "application/json; charset=utf-8";
    if (strcmp(ext, ".png") == 0)  return "image/png";
    return "application/octet-stream";
}

static void serve_static(int fd, const char *url_path) {
    const char *rel = (strcmp(url_path, "/") == 0) ? "index.html" : url_path;
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_web_root, rel, full, sizeof(full), false)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) { send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10); return; }
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 4 * 1024 * 1024) {
        close(ffd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    if (st.st_size == 0) {
        close(ffd);
        send_http(fd, 200, "OK", mime_for(full), NULL, "", 0);
        return;
    }
    char *data = malloc((size_t)st.st_size);
    if (!data) { close(ffd); send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4); return; }
    ssize_t n = read(ffd, data, (size_t)st.st_size);
    close(ffd);
    if (n >= 0) send_http(fd, 200, "OK", mime_for(full), NULL, data, (size_t)n);
    free(data);
}

/* ---- Soulseek Daemon (korra-slskd) Config & Unix Socket Proxy ---- */

typedef struct {
    int  enabled;
    char username[64];
    char password[128];
    char server[128];
    long port;
    long listen_port;
    char share_dir[256];
    char download_dir[256];
    char incomplete_dir[300];
    int  incomplete_explicit;
    long upload_slots;
    int  pause_on_battery;
    int  upnp;
} web_slsk_cfg_t;

static void web_slsk_cfg_load(web_slsk_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->server, sizeof(c->server), "vps.slsknet.org");
    c->port = 2271;
    c->listen_port = 50300;
    snprintf(c->share_dir, sizeof(c->share_dir), "/mnt/data/Music");
    snprintf(c->download_dir, sizeof(c->download_dir), "/mnt/data/Downloads/Soulseek");
    snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "/mnt/data/Downloads/Soulseek/.incomplete");
    c->upload_slots = 2;
    c->pause_on_battery = 1;
    c->upnp = 1;

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/slsk/slsk.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "SLSK_ENABLED") == 0)               c->enabled = atoi(v) ? 1 : 0;
        else if (strcmp(k, "SLSK_USERNAME") == 0)         snprintf(c->username, sizeof(c->username), "%.63s", v);
        else if (strcmp(k, "SLSK_PASSWORD") == 0)         snprintf(c->password, sizeof(c->password), "%.127s", v);
        else if (strcmp(k, "SLSK_SERVER") == 0 && v[0])   snprintf(c->server, sizeof(c->server), "%.127s", v);
        else if (strcmp(k, "SLSK_PORT") == 0 && atoi(v) > 0) c->port = atoi(v);
        else if (strcmp(k, "SLSK_LISTEN_PORT") == 0 && atoi(v) > 0) c->listen_port = atoi(v);
        else if (strcmp(k, "SLSK_SHARE_DIR") == 0 && v[0]) snprintf(c->share_dir, sizeof(c->share_dir), "%.255s", v);
        else if (strcmp(k, "SLSK_DOWNLOAD_DIR") == 0 && v[0]) snprintf(c->download_dir, sizeof(c->download_dir), "%.255s", v);
        else if (strcmp(k, "SLSK_INCOMPLETE_DIR") == 0 && v[0]) {
            snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.299s", v);
            c->incomplete_explicit = 1;
        }
        else if (strcmp(k, "SLSK_UPLOAD_SLOTS") == 0)     c->upload_slots = atoi(v);
        else if (strcmp(k, "SLSK_PAUSE_ON_BATTERY") == 0) c->pause_on_battery = atoi(v) ? 1 : 0;
        else if (strcmp(k, "SLSK_UPNP") == 0)             c->upnp = atoi(v) ? 1 : 0;
    }
    fclose(f);
    if (!c->incomplete_explicit)
        snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.255s/.incomplete", c->download_dir);
}

static bool slsk_str_safe(const char *s, bool disallow_dotdot) {
    for (const char *p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20 || ch == 0x7F || ch == '\'' || ch == '"' || ch == '`' || ch == '$' || ch == ';') return false;
    }
    if (disallow_dotdot && strstr(s, "..") != NULL) return false;
    return true;
}

static bool slsk_ipc_query(const char *cmd, char **out_buf, size_t *out_len) {
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return false;
    struct timeval tv = { 3, 0 };
    setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "/run/korra-slskd.sock");
    if (connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(sfd); return false; }
    size_t clen = strlen(cmd);
    if (write_all(sfd, cmd, clen) != (ssize_t)clen) { close(sfd); return false; }
    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) { close(sfd); return false; }
    for (;;) {
        if (len + 4096 >= cap) {
            if (cap >= 262144) break;
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); close(sfd); return false; }
            buf = nb;
        }
        ssize_t n = read(sfd, buf + len, cap - len - 1);
        if (n <= 0) break;
        len += (size_t)n;
    }
    close(sfd);
    buf[len] = '\0';
    if (len == 0 || buf[0] != '{') { free(buf); return false; }
    *out_buf = buf;
    *out_len = len;
    return true;
}

static void handle_slsk_status(int fd) {
    char *resp = NULL;
    size_t rlen = 0;
    if (slsk_ipc_query("status\n", &resp, &rlen)) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
        return;
    }
    web_slsk_cfg_t c;
    web_slsk_cfg_load(&c);
    char eu[160], es[256], esh[540], edl[540], einc[620];
    json_escape(c.username, eu, sizeof(eu));
    json_escape(c.server, es, sizeof(es));
    json_escape(c.share_dir, esh, sizeof(esh));
    json_escape(c.download_dir, edl, sizeof(edl));
    json_escape(c.incomplete_dir, einc, sizeof(einc));
    char out[3072];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"connected\":false,\"logged_in\":false,\"scanning\":false,"
        "\"username\":\"%s\",\"has_password\":%s,\"server\":\"%s\",\"port\":%ld,\"listen_port\":%ld,"
        "\"listen_open\":false,\"port_status\":\"unchecked\",\"inbound_peers\":0,"
        "\"upnp\":%s,\"upnp_status\":\"disabled\",\"upnp_gw\":\"\","
        "\"own_ip\":\"\",\"share_dir\":\"%s\",\"download_dir\":\"%s\",\"incomplete_dir\":\"%s\","
        "\"upload_slots\":%ld,\"pause_on_battery\":%s,\"battery_paused\":false,"
        "\"shared_dirs\":0,\"shared_files\":0,\"shared_bytes\":0,\"shares_zlib_bytes\":0,"
        "\"wishlist_count\":0,\"wishlist_interval\":720,\"pm_count\":0,\"rss_kb\":0,\"last_error\":\"\"}",
        c.enabled ? "true" : "false", eu, c.password[0] ? "true" : "false", es, c.port, c.listen_port,
        c.upnp ? "true" : "false",
        esh, edl, einc, c.upload_slots, c.pause_on_battery ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_slsk_config(int fd, const char *body) {
    web_slsk_cfg_t c;
    web_slsk_cfg_load(&c);

    long iv = 0;
    if (json_get_int(body, "enabled", &iv))          c.enabled = iv ? 1 : 0;
    if (json_get_int(body, "port", &iv))             c.port = iv;
    if (json_get_int(body, "listen_port", &iv))      c.listen_port = iv;
    if (json_get_int(body, "upload_slots", &iv))     c.upload_slots = iv;
    if (json_get_int(body, "pause_on_battery", &iv)) c.pause_on_battery = iv ? 1 : 0;
    if (json_get_int(body, "upnp", &iv))             c.upnp = iv ? 1 : 0;

    char tmp_s[300];
    if (json_get_str(body, "username", tmp_s, sizeof(tmp_s)))
        snprintf(c.username, sizeof(c.username), "%.63s", tmp_s);
    if (json_get_str(body, "password", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0')
        snprintf(c.password, sizeof(c.password), "%.127s", tmp_s);
    if (json_get_str(body, "server", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0')
        snprintf(c.server, sizeof(c.server), "%.127s", tmp_s);
    if (json_get_str(body, "share_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0')
        snprintf(c.share_dir, sizeof(c.share_dir), "%.255s", tmp_s);
    if (json_get_str(body, "download_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
        snprintf(c.download_dir, sizeof(c.download_dir), "%.255s", tmp_s);
        if (!c.incomplete_explicit)
            snprintf(c.incomplete_dir, sizeof(c.incomplete_dir), "%.255s/.incomplete", c.download_dir);
    }
    if (json_get_str(body, "incomplete_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
        snprintf(c.incomplete_dir, sizeof(c.incomplete_dir), "%.299s", tmp_s);
        c.incomplete_explicit = 1;
    }

    if (c.port < 1 || c.port > 65535 || c.listen_port < 1024 || c.listen_port > 65535 ||
        c.upload_slots < 0 || c.upload_slots > 8 ||
        !slsk_str_safe(c.username, false) || !slsk_str_safe(c.password, false) ||
        !slsk_str_safe(c.server, false) ||
        !slsk_str_safe(c.share_dir, true) || !slsk_str_safe(c.download_dir, true) ||
        !slsk_str_safe(c.incomplete_dir, true) ||
        c.share_dir[0] != '/' || c.download_dir[0] != '/' || c.incomplete_dir[0] != '/') {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_slsk_config\"}");
        return;
    }

    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/slsk", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/slsk.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s/.slsk.conf.tmp", dir);
    int cfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (cfd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }

    char buf[1900];
    int blen = snprintf(buf, sizeof(buf),
        "SLSK_ENABLED=%d\nSLSK_USERNAME=%s\nSLSK_PASSWORD=%s\n"
        "SLSK_SERVER=%s\nSLSK_PORT=%ld\nSLSK_LISTEN_PORT=%ld\n"
        "SLSK_SHARE_DIR=%s\nSLSK_DOWNLOAD_DIR=%s\nSLSK_INCOMPLETE_DIR=%s\n"
        "SLSK_UPLOAD_SLOTS=%ld\nSLSK_PAUSE_ON_BATTERY=%d\nSLSK_UPNP=%d\n",
        c.enabled, c.username, c.password, c.server, c.port, c.listen_port,
        c.share_dir, c.download_dir, c.incomplete_dir, c.upload_slots, c.pause_on_battery, c.upnp);
    bool wok = (blen > 0 && write_all(cfd, buf, (size_t)blen) == blen);
    (void)fsync(cfd);
    close(cfd);
    if (!wok || rename(tmp, path) != 0) {
        unlink(tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0600);

    if (access("/etc/init.d/S65korra-slskd", X_OK) == 0) {
        char dummy[128];
        char *argv_act[] = { "/etc/init.d/S65korra-slskd", c.enabled ? "reload" : "stop", NULL };
        (void)run_exec_capture(argv_act, dummy, sizeof(dummy));
        usleep(200000);
    }
    handle_slsk_status(fd);
}

static void handle_slsk_proxy_simple(int fd, const char *cmd, const char *offline_json) {
    char *resp = NULL;
    size_t rlen = 0;
    if (slsk_ipc_query(cmd, &resp, &rlen)) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
    } else {
        send_json(fd, 200, "OK", offline_json);
    }
}

static void handle_slsk_search(int fd, const char *body) {
    char q[256] = "";
    if (!json_get_str(body, "query", q, sizeof(q)) || !q[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"empty_query\"}");
        return;
    }
    for (char *p = q; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "search %s\n", q);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_slsk_results(int fd, const char *qs) {
    char tok[32] = "0";
    (void)query_param(qs, "token", tok, sizeof(tok));
    unsigned long t = strtoul(tok, NULL, 10);
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "results %lu\n", t);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":true,\"token\":0,\"results\":[]}");
}

static void handle_slsk_download(int fd, const char *body) {
    char user[64] = "", vpath[512] = "";
    long sz = 0;
    if (!json_get_str(body, "user", user, sizeof(user)) || !user[0] ||
        !json_get_str(body, "path", vpath, sizeof(vpath)) || !vpath[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_user_or_path\"}");
        return;
    }
    (void)json_get_int(body, "size", &sz);
    if (sz < 0) sz = 0;
    for (char *p = user; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    for (char *p = vpath; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "download %s\t%ld\t%s\n", user, sz, vpath);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_slsk_cancel(int fd, const char *body) {
    long clr = 0, id = 0;
    if (json_get_int(body, "clear", &clr) && clr) {
        char scope[24] = "";
        (void)json_get_str(body, "scope", scope, sizeof(scope));
        if (strcmp(scope, "dl") == 0 || strcmp(scope, "ul") == 0 ||
            strcmp(scope, "dl_failed") == 0 || strcmp(scope, "ul_failed") == 0) {
            char cmd[40];
            snprintf(cmd, sizeof(cmd), "clear %s\n", scope);
            handle_slsk_proxy_simple(fd, cmd, "{\"ok\":true}");
        } else {
            handle_slsk_proxy_simple(fd, "clear\n", "{\"ok\":true}");
        }
        return;
    }
    if (!json_get_int(body, "id", &id) || id <= 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id\"}");
        return;
    }
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "cancel %ld\n", id);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_slsk_wishlist_get(int fd) {
    char *resp = NULL;
    size_t rlen = 0;
    if (slsk_ipc_query("wish_list\n", &resp, &rlen)) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
        return;
    }
    /* Offline fallback: read persisted wishlist.conf directly */
    char path[600];
    snprintf(path, sizeof(path), "%s/slsk/wishlist.conf", g_cfg_dir);
    char out[4096];
    size_t off = (size_t)snprintf(out, sizeof(out), "{\"ok\":true,\"interval\":720,\"next_in\":0,\"items\":[");
    FILE *f = fopen(path, "r");
    if (f) {
        char line[260];
        int id = 0;
        while (fgets(line, sizeof(line), f) && off + 320 < sizeof(out)) {
            size_t n = strlen(line);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
            if (!line[0] || line[0] == '#') continue;
            id++;
            char eq[520];
            json_escape(line, eq, sizeof(eq));
            off += (size_t)snprintf(out + off, sizeof(out) - off,
                "%s{\"id\":%d,\"query\":\"%s\",\"token\":0,\"hits\":0,\"last_searched\":0}",
                id > 1 ? "," : "", id, eq);
        }
        fclose(f);
    }
    snprintf(out + off, sizeof(out) - off, "]}");
    send_json(fd, 200, "OK", out);
}

static void handle_slsk_wishlist_post(int fd, const char *body) {
    long del_id = 0;
    if (json_get_int(body, "delete_id", &del_id) && del_id > 0) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "wish_del %ld\n", del_id);
        char *resp = NULL;
        size_t rlen = 0;
        if (slsk_ipc_query(cmd, &resp, &rlen)) {
            send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
            free(resp);
            return;
        }
        /* Offline fallback delete by line index */
        char path[600], tmp[620];
        snprintf(path, sizeof(path), "%s/slsk/wishlist.conf", g_cfg_dir);
        snprintf(tmp, sizeof(tmp), "%s/slsk/.wishlist.conf.tmp", g_cfg_dir);
        FILE *f = fopen(path, "r");
        int tfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (f && tfd >= 0) {
            char line[260];
            long idx = 0;
            while (fgets(line, sizeof(line), f)) {
                size_t n = strlen(line);
                while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
                if (!line[0] || line[0] == '#') continue;
                idx++;
                if (idx == del_id) continue;
                (void)write_all(tfd, line, n);
                (void)write_all(tfd, "\n", 1);
            }
            (void)fsync(tfd);
        }
        if (f) fclose(f);
        if (tfd >= 0) { close(tfd); rename(tmp, path); chmod(path, 0600); }
        handle_slsk_wishlist_get(fd);
        return;
    }

    char q[256] = "";
    if (!json_get_str(body, "query", q, sizeof(q)) || !q[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"empty_query\"}");
        return;
    }
    for (char *p = q; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "wish_add %s\n", q);
    char *resp = NULL;
    size_t rlen = 0;
    if (slsk_ipc_query(cmd, &resp, &rlen)) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
        return;
    }
    /* Offline fallback append to wishlist.conf */
    char dir[544], path[600];
    snprintf(dir, sizeof(dir), "%s/slsk", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/wishlist.conf", dir);
    int wfd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
    if (wfd >= 0) {
        (void)write_all(wfd, q, strlen(q));
        (void)write_all(wfd, "\n", 1);
        (void)fsync(wfd);
        close(wfd);
        chmod(path, 0600);
    }
    handle_slsk_wishlist_get(fd);
}

static void handle_slsk_wishlist_results(int fd, const char *qs) {
    char id_s[32] = "0";
    (void)query_param(qs, "id", id_s, sizeof(id_s));
    long id = atol(id_s);
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "wish_results %ld\n", id);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":true,\"id\":0,\"results\":[]}");
}

static void handle_slsk_pm(int fd, const char *body) {
    char user[64] = "", msg[384] = "";
    if (!json_get_str(body, "user", user, sizeof(user)) || !user[0] ||
        !json_get_str(body, "message", msg, sizeof(msg)) || !msg[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_user_or_message\"}");
        return;
    }
    for (char *p = user; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    for (char *p = msg; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "pm_send %s\t%s\n", user, msg);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_slsk_browse_post(int fd, const char *body) {
    char user[64] = "";
    if (!json_get_str(body, "user", user, sizeof(user)) || !user[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_user\"}");
        return;
    }
    for (char *p = user; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "browse %s\n", user);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_slsk_browse_get(int fd, const char *qs) {
    char flt[128] = "";
    (void)query_param(qs, "filter", flt, sizeof(flt));
    for (char *p = flt; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    char cmd[160];
    if (flt[0]) snprintf(cmd, sizeof(cmd), "browse_get %s\n", flt);
    else        snprintf(cmd, sizeof(cmd), "browse_get\n");
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":true,\"user\":\"\",\"loading\":false,\"ready\":false,\"total_dirs\":0,\"total_files\":0,\"files\":[]}");
}

static void handle_slsk_download_dir(int fd, const char *body) {
    char user[64] = "", dir[384] = "";
    if (!json_get_str(body, "user", user, sizeof(user)) || !user[0] ||
        !json_get_str(body, "dir", dir, sizeof(dir)) || !dir[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_user_or_dir\"}");
        return;
    }
    for (char *p = user; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    for (char *p = dir; *p; p++) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "download_dir %s\t%s\n", user, dir);
    handle_slsk_proxy_simple(fd, cmd, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

/* ---- TLS (GnuTLS TLS 1.2 / 1.3 + Auto ECDSA P-256 Self-Signed Cert) ---- */

static void tls_load_conf(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/tls/tls.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "TLS_FORCE_HTTPS=1", 17) == 0) g_force_https = true;
        else if (strncmp(line, "TLS_FORCE_HTTPS=0", 17) == 0) g_force_https = false;
    }
    fclose(f);
}

static bool tls_save_conf(bool force_https) {
    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/tls", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/tls.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s/.tls.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    const char *s = force_https ? "TLS_FORCE_HTTPS=1\n" : "TLS_FORCE_HTTPS=0\n";
    bool ok = (write_all(fd, s, strlen(s)) == (ssize_t)strlen(s));
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    g_force_https = force_https;
    return true;
}

static void handle_tls_status(int fd) {
    char out[1024];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"tls_enabled\":%s,\"tls_port\":%d,\"force_https\":%s,"
        "\"is_https\":%s,\"cert_fingerprint\":\"%s\",\"cert_path\":\"%s/tls/cert.pem\"}",
        g_tls_ready ? "true" : "false",
        g_tls_ready ? g_tls_port : 0,
        g_force_https ? "true" : "false",
        g_client_conn.is_tls ? "true" : "false",
        g_tls_fingerprint,
        g_cfg_dir);
    send_json(fd, 200, "OK", out);
}

static void handle_tls_set(int fd, const char *body) {
    long force = 0;
    if (!json_get_int(body, "force_https", &force)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_force_https\"}");
        return;
    }
    if (force && !g_tls_ready) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"tls_not_ready\"}");
        return;
    }
    if (!tls_save_conf(force != 0)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    handle_tls_status(fd);
}

#ifdef KORRA_TLS
static bool write_file_atomic(const char *path, const void *data, size_t len, mode_t mode) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
    if (fd < 0) return false;
    bool ok = (write_all(fd, data, len) == (ssize_t)len);
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, mode);
    return true;
}

static bool tls_generate_self_signed(const char *cert_path, const char *key_path) {
    gnutls_x509_privkey_t key = NULL;
    gnutls_x509_crt_t crt = NULL;
    gnutls_datum_t kpem = { NULL, 0 }, cpem = { NULL, 0 };
    bool ok = false;

    if (gnutls_x509_privkey_init(&key) < 0) goto done;
    if (gnutls_x509_privkey_generate(key, GNUTLS_PK_EC,
            GNUTLS_CURVE_TO_BITS(GNUTLS_ECC_CURVE_SECP256R1), 0) < 0) goto done;

    if (gnutls_x509_crt_init(&crt) < 0) goto done;
    if (gnutls_x509_crt_set_version(crt, 3) < 0) goto done;

    uint8_t serial[16];
    if (!read_urandom(serial, sizeof(serial))) goto done;
    serial[0] &= 0x7F;
    if (serial[0] == 0) serial[0] = 1;
    if (gnutls_x509_crt_set_serial(crt, serial, sizeof(serial)) < 0) goto done;

    (void)gnutls_x509_crt_set_dn_by_oid(crt, GNUTLS_OID_X520_COMMON_NAME, 0, "KorraOS Portable NAS", 20);
    (void)gnutls_x509_crt_set_dn_by_oid(crt, GNUTLS_OID_X520_ORGANIZATION_NAME, 0, "KorraOS", 7);

    /* Safe validity bounds for 32-bit time_t devices without RTC/NTP (2017..2037) */
    time_t now = time(NULL);
    time_t not_before = (now > 1510000000L) ? (time_t)1510000000L : (now > 86400 ? now - 86400 : 1);
    time_t not_after  = (time_t)2145830400L; /* 2037-12-31 UTC */
    (void)gnutls_x509_crt_set_activation_time(crt, not_before);
    (void)gnutls_x509_crt_set_expiration_time(crt, not_after);

    (void)gnutls_x509_crt_set_basic_constraints(crt, 0, -1);
    (void)gnutls_x509_crt_set_key_usage(crt, GNUTLS_KEY_DIGITAL_SIGNATURE);
    (void)gnutls_x509_crt_set_key_purpose_oid(crt, GNUTLS_KP_TLS_WWW_SERVER, 0);

    (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_DNSNAME, "korraos.local", 13, GNUTLS_FSAN_APPEND);
    (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_DNSNAME, "korraos", 7, GNUTLS_FSAN_APPEND);
    (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_DNSNAME, "localhost", 9, GNUTLS_FSAN_APPEND);

    uint8_t ip_ap[4] = { 192, 168, 60, 1 };
    uint8_t ip_lo[4] = { 127, 0, 0, 1 };
    (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_IPADDRESS, ip_ap, 4, GNUTLS_FSAN_APPEND);
    (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_IPADDRESS, ip_lo, 4, GNUTLS_FSAN_APPEND);

    /* Also include any currently assigned LAN IPv4 (e.g. Wi-Fi STA uplink) */
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) == 0) {
        for (struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
            uint8_t *b = (uint8_t *)&sin->sin_addr.s_addr;
            if ((b[0] == 127 && b[1] == 0 && b[2] == 0 && b[3] == 1) ||
                (b[0] == 192 && b[1] == 168 && b[2] == 60 && b[3] == 1)) continue;
            (void)gnutls_x509_crt_set_subject_alt_name(crt, GNUTLS_SAN_IPADDRESS, b, 4, GNUTLS_FSAN_APPEND);
        }
        freeifaddrs(ifap);
    }

    if (gnutls_x509_crt_set_key(crt, key) < 0) goto done;
    if (gnutls_x509_crt_sign2(crt, crt, key, GNUTLS_DIG_SHA256, 0) < 0) goto done;

    if (gnutls_x509_privkey_export2(key, GNUTLS_X509_FMT_PEM, &kpem) < 0) goto done;
    if (gnutls_x509_crt_export2(crt, GNUTLS_X509_FMT_PEM, &cpem) < 0) goto done;

    if (!write_file_atomic(key_path, kpem.data, kpem.size, 0600)) goto done;
    if (!write_file_atomic(cert_path, cpem.data, cpem.size, 0644)) { unlink(key_path); goto done; }
    ok = true;

done:
    if (kpem.data) { secure_zero(kpem.data, kpem.size); gnutls_free(kpem.data); }
    if (cpem.data) { gnutls_free(cpem.data); }
    if (crt) gnutls_x509_crt_deinit(crt);
    if (key) gnutls_x509_privkey_deinit(key);
    return ok;
}

static void tls_compute_fingerprint(const char *cert_path) {
    FILE *f = fopen(cert_path, "rb");
    if (!f) return;
    uint8_t pem[8192];
    size_t n = fread(pem, 1, sizeof(pem), f);
    fclose(f);
    if (n == 0) return;
    gnutls_x509_crt_t crt = NULL;
    if (gnutls_x509_crt_init(&crt) < 0) return;
    gnutls_datum_t d = { pem, (unsigned int)n };
    if (gnutls_x509_crt_import(crt, &d, GNUTLS_X509_FMT_PEM) == GNUTLS_E_SUCCESS) {
        uint8_t fp[32];
        size_t fplen = sizeof(fp);
        if (gnutls_x509_crt_get_fingerprint(crt, GNUTLS_DIG_SHA256, fp, &fplen) == GNUTLS_E_SUCCESS) {
            size_t pos = 0;
            for (size_t i = 0; i < fplen && pos + 4 < sizeof(g_tls_fingerprint); i++) {
                pos += (size_t)snprintf(g_tls_fingerprint + pos, sizeof(g_tls_fingerprint) - pos,
                                        "%s%02X", i ? ":" : "", fp[i]);
            }
        }
    }
    gnutls_x509_crt_deinit(crt);
}

static bool tls_init(void) {
    char dir[544], cert_path[600], key_path[600];
    snprintf(dir, sizeof(dir), "%s/tls", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(cert_path, sizeof(cert_path), "%s/cert.pem", dir);
    snprintf(key_path, sizeof(key_path), "%s/key.pem", dir);

    if (gnutls_global_init() < 0) return false;
    if (access(cert_path, R_OK) != 0 || access(key_path, R_OK) != 0) {
        fprintf(stderr, "[korra-webd] Generating ECDSA P-256 TLS certificate in %s...\n", dir);
        if (!tls_generate_self_signed(cert_path, key_path)) {
            fprintf(stderr, "[korra-webd] WARN: TLS certificate generation failed\n");
            return false;
        }
    }
    if (gnutls_certificate_allocate_credentials(&g_tls_cred) < 0) return false;
    if (gnutls_certificate_set_x509_key_file(g_tls_cred, cert_path, key_path, GNUTLS_X509_FMT_PEM) < 0) {
        fprintf(stderr, "[korra-webd] WARN: failed to load TLS cert/key\n");
        gnutls_certificate_free_credentials(g_tls_cred);
        g_tls_cred = NULL;
        return false;
    }
    if (gnutls_priority_init(&g_tls_prio,
            "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2:%SERVER_PRECEDENCE", NULL) < 0) {
        gnutls_certificate_free_credentials(g_tls_cred);
        g_tls_cred = NULL;
        return false;
    }
    tls_compute_fingerprint(cert_path);
    return true;
}

static void tls_cleanup(void) {
    if (g_tls_prio) { gnutls_priority_deinit(g_tls_prio); g_tls_prio = NULL; }
    if (g_tls_cred) { gnutls_certificate_free_credentials(g_tls_cred); g_tls_cred = NULL; }
    gnutls_global_deinit();
}
#endif

static void send_https_redirect(int fd, const char *hdrs, const char *raw_target) {
    char host[192] = "192.168.60.1";
    const char *h = strcasestr(hdrs, "\r\nHost:");
    if (h) {
        h += 7;
        while (*h == ' ' || *h == '\t') h++;
        size_t j = 0;
        while (h[j] && h[j] != '\r' && h[j] != '\n' && h[j] != ':' && h[j] != '/' && h[j] != ' ' && j + 1 < sizeof(host)) {
            unsigned char ch = (unsigned char)h[j];
            if (ch < 0x21 || ch > 0x7e) break;
            host[j] = (char)ch;
            j++;
        }
        if (j > 0) host[j] = '\0';
    }
    char safe_target[512] = "/";
    if (raw_target && raw_target[0] == '/') {
        size_t tj = 0;
        for (size_t i = 0; raw_target[i] && tj + 1 < sizeof(safe_target); i++) {
            unsigned char ch = (unsigned char)raw_target[i];
            if (ch < 0x20 || ch == 0x7f) break;
            safe_target[tj++] = (char)ch;
        }
        safe_target[tj] = '\0';
    }
    char extra[800];
    if (g_tls_port == 443)
        snprintf(extra, sizeof(extra), "Location: https://%s%s\r\n", host, safe_target);
    else
        snprintf(extra, sizeof(extra), "Location: https://%s:%d%s\r\n", host, g_tls_port, safe_target);
    send_http(fd, 301, "Moved Permanently", "text/plain", extra, "Redirecting to HTTPS\n", 21);
}

/* ---- HTTP Connection Handler ---- */

static void handle_client(int cfd, uint32_t peer_ip) {
    struct timeval tv = { .tv_sec = 15, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint8_t buf[MAX_REQ_HDR + 1];
    size_t got = 0;
    uint8_t *hdr_end = NULL;
    while (got < MAX_REQ_HDR) {
        ssize_t n = net_read(cfd, buf + got, MAX_REQ_HDR - got);
        if (n <= 0) break;
        got += (size_t)n;
        buf[got] = '\0';
        hdr_end = (uint8_t *)strstr((char *)buf, "\r\n\r\n");
        if (hdr_end) break;
    }
    if (!hdr_end) return;

    size_t hdr_len = (size_t)(hdr_end - buf) + 4;
    *hdr_end = '\0';
    const char *hdrs = (const char *)buf;

    char method[16] = "", target[PATH_MAX] = "";
    if (sscanf(hdrs, "%15s %4095s", method, target) != 2) return;

    if (!g_client_conn.is_tls && g_tls_ready && g_force_https) {
        send_https_redirect(cfd, hdrs, target);
        return;
    }

    char *qs = strchr(target, '?');
    if (qs) { *qs++ = '\0'; } else { qs = ""; }

    int64_t content_len = 0;
    const char *cl = strcasestr(hdrs, "\r\nContent-Length:");
    if (cl) {
        if (strcasestr(cl + 17, "\r\nContent-Length:") != NULL) {
            send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"duplicate_content_length\"}");
            return;
        }
        const char *v = cl + 17;
        while (*v == ' ' || *v == '\t') v++;
        if (!isdigit((unsigned char)*v)) {
            send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_content_length\"}");
            return;
        }
        char *endp = NULL;
        errno = 0;
        content_len = strtoll(v, &endp, 10);
        if (errno != 0 || content_len < 0 || (*endp != '\0' && *endp != '\r' && *endp != ' ' && *endp != '\t')) {
            send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_content_length\"}");
            return;
        }
    }

    if (strcmp(method, "POST") == 0 && !check_csrf_origin(hdrs)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"csrf_origin_mismatch\"}");
        return;
    }

    const uint8_t *body_init = buf + hdr_len;
    size_t body_init_len = got - hdr_len;

    /* Streaming uploads skip buffering body in RAM */
    if (strcmp(method, "POST") == 0 && (strcmp(target, "/api/files/upload") == 0 || strcmp(target, "/api/system/ota") == 0)) {
        if (!is_authenticated(hdrs)) {
            send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
            return;
        }
        if (strcmp(target, "/api/system/ota") == 0)
            handle_system_ota(cfd, qs, body_init, body_init_len, content_len);
        else
            handle_files_upload(cfd, qs, body_init, body_init_len, content_len);
        return;
    }

    /* Small JSON request body */
    char body[8192] = {0};
    if (content_len >= (int64_t)sizeof(body)) {
        send_json(cfd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"payload_too_large\"}");
        return;
    }
    if (content_len > 0) {
        size_t need = (size_t)content_len;
        if (need >= sizeof(body)) need = sizeof(body) - 1;
        size_t copied = body_init_len > need ? need : body_init_len;
        memcpy(body, body_init, copied);
        while (copied < need && copied < sizeof(body) - 1) {
            size_t avail = (sizeof(body) - 1) - copied;
            size_t rem = need - copied;
            if (rem > avail) rem = avail;
            if (rem == 0 || rem >= sizeof(body)) break;
            ssize_t n = net_read(cfd, body + copied, rem);
            if (n <= 0 || (size_t)n > rem) break;
            copied += (size_t)n;
        }
        body[copied] = '\0';
    }

    /* Public endpoints */
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/login") == 0) {
        handle_login(cfd, body, peer_ip);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/logout") == 0) {
        handle_logout(cfd, hdrs);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/auth/status") == 0) {
        send_json(cfd, 200, "OK", is_authenticated(hdrs) ? "{\"authenticated\":true}" : "{\"authenticated\":false}");
        return;
    }

    /* Static UI assets */
    if (strncmp(target, "/api/", 5) != 0) {
        if (strcmp(method, "GET") == 0) serve_static(cfd, target);
        else send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
        return;
    }

    /* Protected API endpoints */
    if (!is_authenticated(hdrs)) {
        send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/overview") == 0) {
        handle_overview(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/services") == 0) {
        handle_services(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/tls") == 0) {
        handle_tls_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/tls") == 0) {
        handle_tls_set(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/smb") == 0) {
        handle_smb_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/smb") == 0) {
        handle_smb_set(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/status") == 0) {
        handle_slsk_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/config") == 0) {
        handle_slsk_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/rescan") == 0) {
        handle_slsk_proxy_simple(cfd, "rescan\n", "{\"ok\":false,\"error\":\"daemon_not_running\"}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/portcheck") == 0) {
        handle_slsk_proxy_simple(cfd, "port_check\n", "{\"ok\":false,\"error\":\"daemon_not_running\"}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/search") == 0) {
        handle_slsk_search(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/results") == 0) {
        handle_slsk_results(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/download") == 0) {
        handle_slsk_download(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/transfers") == 0) {
        handle_slsk_proxy_simple(cfd, "transfers\n", "{\"ok\":true,\"downloads\":[],\"uploads\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/transfer/cancel") == 0) {
        handle_slsk_cancel(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/wishlist") == 0) {
        handle_slsk_wishlist_get(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/wishlist") == 0) {
        handle_slsk_wishlist_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/wishlist/results") == 0) {
        handle_slsk_wishlist_results(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/chat") == 0) {
        handle_slsk_proxy_simple(cfd, "chat_list\n", "{\"ok\":true,\"pm\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/chat/pm") == 0) {
        handle_slsk_pm(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/browse") == 0) {
        handle_slsk_browse_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/browse") == 0) {
        handle_slsk_browse_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/download/dir") == 0) {
        handle_slsk_download_dir(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/logs") == 0) {
        handle_slsk_proxy_simple(cfd, "logs\n", "{\"ok\":true,\"lines\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/logs/clear") == 0) {
        handle_slsk_proxy_simple(cfd, "logs_clear\n", "{\"ok\":true}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/backup") == 0) {
        handle_system_backup(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/ssh") == 0) {
        char *argv[] = { "/usr/sbin/korra-ssh", "status", NULL };
        handle_exec_json(cfd, argv, "{\"ok\":true,\"enabled\":true,\"running\":false,\"password_auth\":false,\"port\":22,\"keys\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/ssh") == 0) {
        handle_ssh_set(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/ssh/keys") == 0) {
        handle_ssh_add_key(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/ssh/keys/delete") == 0) {
        handle_ssh_del_key(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/password") == 0) {
        handle_change_password(cfd, hdrs, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/storage/info") == 0) {
        char *argv[] = { "/usr/sbin/korra-storage", "info", NULL };
        handle_exec_json(cfd, argv, "{\"disks\":[],\"smart\":{\"health\":\"unknown\"},\"trim_supported\":false}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/network/status") == 0) {
        char *argv[] = { "/usr/sbin/korra-net", "status", NULL };
        handle_exec_json(cfd, argv, "{\"mode\":\"ap\",\"interfaces\":\"\"}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/network/scan") == 0) {
        char *argv[] = { "/usr/sbin/korra-net", "scan", NULL };
        handle_exec_json(cfd, argv, "{\"ok\":false,\"networks\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/network/connect") == 0) {
        handle_network_connect(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/network/disconnect") == 0) {
        char *argv[] = { "/usr/sbin/korra-net", "disconnect", NULL };
        handle_exec_json(cfd, argv, "{\"ok\":true,\"mode\":\"ap\",\"sta_connected\":false}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/import/status") == 0) {
        char *argv[] = { "/usr/sbin/korra-import", "status", NULL };
        handle_exec_json(cfd, argv, "{\"state\":\"idle\",\"copied\":0,\"skipped\":0,\"failed\":0,\"percent\":0}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/import/start") == 0) {
        if (access("/usr/sbin/korra-import", X_OK) == 0 && fork() == 0) {
            close_extra_fds();
            execl("/usr/sbin/korra-import", "korra-import", "start", (char *)NULL);
            _exit(127);
        }
        send_json(cfd, 202, "Accepted", "{\"ok\":true,\"started\":true}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/list") == 0) {
        handle_files_list(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/download") == 0) {
        handle_files_download(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/mkdir") == 0) {
        handle_files_mkdir(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/delete") == 0) {
        handle_files_delete(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/move") == 0) {
        handle_files_move(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/memory/status") == 0) {
        handle_memory_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/memory/apply") == 0) {
        handle_memory_apply(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/power") == 0) {
        handle_power(cfd, body);
    } else {
        send_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_endpoint\"}");
    }
}

static int open_listen_socket(int port) {
    int sfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return -1;
    int opt = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(sfd, 16) < 0) {
        close(sfd);
        return -1;
    }
    return sfd;
}

int main(int argc, char **argv) {
    int port = 80;
    int tls_port = -1; /* -1 = default (443 when compiled with KORRA_TLS, 0 otherwise) */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--tls-port") == 0 && i + 1 < argc) tls_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--web-root") == 0 && i + 1 < argc) snprintf(g_web_root, sizeof(g_web_root), "%s", argv[++i]);
        else if (strcmp(argv[i], "--data-root") == 0 && i + 1 < argc) snprintf(g_data_root, sizeof(g_data_root), "%s", argv[++i]);
        else if (strcmp(argv[i], "--cfg-dir") == 0 && i + 1 < argc) snprintf(g_cfg_dir, sizeof(g_cfg_dir), "%s", argv[++i]);
        else if (strcmp(argv[i], "--hwd-state") == 0 && i + 1 < argc) snprintf(g_hwd_state, sizeof(g_hwd_state), "%s", argv[++i]);
        else if (strcmp(argv[i], "--redirect-http") == 0) g_force_https = true;
        else if (strcmp(argv[i], "--no-auth") == 0) g_no_auth = true;
    }
    tls_load_conf();

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Do NOT set SA_RESTART so poll()/accept() wake immediately on SIGTERM */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    /* Keep SIGCHLD default so waitpid() in run_exec_capture() gets real exit status */

    int http_sfd = open_listen_socket(port);
    if (http_sfd < 0) {
        perror("bind/listen HTTP");
        return 1;
    }

    int tls_sfd = -1;
#ifdef KORRA_TLS
    if (tls_port < 0) tls_port = (port == 80) ? 443 : 0;
    if (tls_port > 0 && tls_init()) {
        tls_sfd = open_listen_socket(tls_port);
        if (tls_sfd >= 0) {
            g_tls_ready = true;
            g_tls_port = tls_port;
            fprintf(stderr, "[korra-webd] HTTPS enabled on :%d (TLS 1.2/1.3, fp=%.23s...)\n",
                    tls_port, g_tls_fingerprint);
        } else {
            perror("bind/listen HTTPS");
            tls_cleanup();
        }
    }
#else
    (void)tls_port;
#endif
    fprintf(stderr, "[korra-webd] Listening on :%d (web=%s data=%s)\n", port, g_web_root, g_data_root);

    while (g_running) {
        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        struct pollfd pfds[2];
        int nfds = 0;
        pfds[nfds].fd = http_sfd;
        pfds[nfds].events = POLLIN;
        nfds++;
        int tls_idx = -1;
        (void)tls_idx;
        if (tls_sfd >= 0) {
            tls_idx = nfds;
            pfds[nfds].fd = tls_sfd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }

        int rc = poll(pfds, (nfds_t)nfds, 1000);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc == 0) continue;

        if (pfds[0].revents & POLLIN) {
            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            memset(&peer, 0, sizeof(peer));
            int cfd = accept(http_sfd, (struct sockaddr *)&peer, &plen);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                memset(&g_client_conn, 0, sizeof(g_client_conn));
                g_client_conn.fd = cfd;
                g_client_conn.is_tls = false;
                handle_client(cfd, peer.sin_addr.s_addr);
                g_client_conn.fd = -1;
                close(cfd);
            }
        }
#ifdef KORRA_TLS
        if (tls_idx >= 0 && (pfds[tls_idx].revents & POLLIN)) {
            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            memset(&peer, 0, sizeof(peer));
            int cfd = accept(tls_sfd, (struct sockaddr *)&peer, &plen);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
                setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                gnutls_session_t tls = NULL;
                if (gnutls_init(&tls, GNUTLS_SERVER) == GNUTLS_E_SUCCESS) {
                    gnutls_priority_set(tls, g_tls_prio);
                    gnutls_credentials_set(tls, GNUTLS_CRD_CERTIFICATE, g_tls_cred);
                    gnutls_transport_set_int(tls, cfd);
                    gnutls_handshake_set_timeout(tls, 10000);
                    int hrc;
                    do {
                        hrc = gnutls_handshake(tls);
                    } while (hrc < 0 && gnutls_error_is_fatal(hrc) == 0);
                    if (hrc == GNUTLS_E_SUCCESS) {
                        memset(&g_client_conn, 0, sizeof(g_client_conn));
                        g_client_conn.fd = cfd;
                        g_client_conn.is_tls = true;
                        g_client_conn.tls = tls;
                        handle_client(cfd, peer.sin_addr.s_addr);
                        (void)gnutls_bye(tls, GNUTLS_SHUT_WR);
                        g_client_conn.is_tls = false;
                        g_client_conn.fd = -1;
                    }
                    gnutls_deinit(tls);
                }
                close(cfd);
            }
        }
#endif
    }
    if (tls_sfd >= 0) close(tls_sfd);
    close(http_sfd);
#ifdef KORRA_TLS
    if (g_tls_ready) tls_cleanup();
#endif
    return 0;
}
