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
#include <linux/falloc.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/klog.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#ifdef KORRA_TLS
#include <gnutls/gnutls.h>
#include <gnutls/crypto.h>
#include <gnutls/x509.h>
#endif
#include "korra_books.h"
#include "korra_music.h"
#include "korra_syncthing.h"
#include "korra_knowledge.h"
#include "korra_exif.h"
#include "korra_audiometa.h"

#define MAX_REQ_HDR   16384
#define IO_BUF_SZ     65536
#define MAX_SESSIONS  16
#define SESSION_TTL_S 86400
#define MAX_LOGIN_TRACK 128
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

typedef enum {
    TUNNEL_NONE       = 0,
    TUNNEL_TAILSCALE  = 1,
    TUNNEL_CLOUDFLARE = 2
} tunnel_kind_t;

typedef struct {
    int           fd;
    bool          is_tls;
    bool          is_tunnel;
    bool          is_funnel;
    bool          is_ts_loopback;
    tunnel_kind_t tunnel_kind;
    bool          handed_off;
    bool          allow_keep_alive;
    bool          keep_alive;
    bool          accepts_gzip;
    int           req_count;
    char          client_ip_str[64];
    char          ts_user[128];
#ifdef KORRA_TLS
    gnutls_session_t tls;
#endif
} client_conn_t;

/* Readiness-driven keep-alive pool: idle/preconnected sockets never block the single-threaded loop */
#define CONN_POOL_MAX     32
#define CONN_HANDSHAKE_MS 10000
#define CONN_IDLE_MS      20000
#define CONN_MAX_REQS     1000

static volatile sig_atomic_t g_running = 1;
static int  g_sigchld_pipe[2]      = { -1, -1 };
static int  g_active_workers       = 0;
#define MAX_STREAM_WORKERS 12
static pid_t g_worker_pids[MAX_STREAM_WORKERS];
static bool g_auth_ever_configured = false;
static char g_web_root[512]   = "/usr/share/korraos/webui";
static char g_data_root[512]  = "/mnt/data";
static char g_sd_root[512]    = "/mnt/sd";
static bool g_sd_root_override = false;
static bool g_sd_test_mounted  = true;
static char g_cfg_dir[512]    = "/config/korraos";
static char g_hwd_state[512]  = "/run/korra-hwd.json";
static char g_hwd_sock[104]   = "/run/korra-hwd.sock";
static char g_debrid_sock[104]= "/run/korra-debridd.sock";
static char g_music_api_base[256] = "";
static bool g_no_auth              = false;
static bool g_tls_ready            = false;
static bool g_force_https          = false;
static int  g_tls_port             = 0;
static int  g_http_sfd             = -1;
static int  g_tls_sfd              = -1;
static char g_tls_fingerprint[128] = "";
static client_conn_t g_client_conn = { .fd = -1, .is_tls = false };
#ifdef KORRA_TLS
static gnutls_certificate_credentials_t g_tls_cred = NULL;
static gnutls_priority_t g_tls_prio = NULL;
static gnutls_datum_t g_tls_ticket_key = { NULL, 0 };
static bool g_tls_ticket_ok = false;
#endif
static session_t g_sessions[MAX_SESSIONS];
static login_rate_t g_login_rates_local[MAX_LOGIN_TRACK];
static login_rate_t g_login_rates_remote[MAX_LOGIN_TRACK];

static void on_sig(int s) {
    int saved_errno = errno;
    if (s != SIGCHLD) g_running = 0;
    /* Wake poll even if SIGTERM arrived just before it or on another thread. */
    if (g_sigchld_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(g_sigchld_pipe[1], &b, 1);
        (void)r;
    }
    errno = saved_errno;
}

static int64_t mono_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void video_reap_pids(void);

static void reap_workers(void) {
    for (int i = 0; i < MAX_STREAM_WORKERS; i++) {
        if (g_worker_pids[i] > 0) {
            pid_t r = waitpid(g_worker_pids[i], NULL, WNOHANG);
            if (r == g_worker_pids[i] || (r < 0 && errno == ECHILD)) {
                g_worker_pids[i] = 0;
                if (g_active_workers > 0) g_active_workers--;
            }
        }
    }
    video_reap_pids();
}

static void register_worker_pid(pid_t pid) {
    for (int i = 0; i < MAX_STREAM_WORKERS; i++) {
        if (g_worker_pids[i] <= 0) {
            g_worker_pids[i] = pid;
            g_active_workers++;
            return;
        }
    }
    g_active_workers++;
}

#include "korra_photos.h"

static bool remote_host_allowed(const char *hbuf);
static bool tfa_maybe_intercept_login(int fd, const char *hdrs, uint32_t peer_ip);
static bool tfa_is_enabled(void);
static void tfa_clear_pending(void);
static int  trusted_devs_clear_all(void);
static void remote_notify_async(const char *category, const char *severity,
                                const char *dedup_key, int cooldown_s, const char *text);
static void remote_close_listeners(void);
static void video_kill_all(void);
static void video_clear_tokens(void);
static bool video_request_token_authorized(const char *target, const char *qs);
static bool video_dispatch(int cfd, const char *method, const char *target, const char *qs, const char *hdrs, const char *body);
static void handle_video_direct(int fd, const char *method, const char *qs, const char *hdrs);
static void handle_video_playlist_m3u(int fd, const char *qs, const char *hdrs);
static void handle_video_subtitle(int fd, const char *qs);

static void ui_lang_read(char out[8], bool *saved_out) {
    snprintf(out, 8, "en");
    if (saved_out) *saved_out = false;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/lang", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[16];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    if (strncmp(buf, "ru", 2) == 0 && (buf[2] == '\0' || buf[2] == '\n' || buf[2] == '\r')) {
        snprintf(out, 8, "ru");
        if (saved_out) *saved_out = true;
    } else if (strncmp(buf, "en", 2) == 0 && (buf[2] == '\0' || buf[2] == '\n' || buf[2] == '\r')) {
        snprintf(out, 8, "en");
        if (saved_out) *saved_out = true;
    }
}

static bool ui_lang_is_ru(void) {
    char l[8];
    ui_lang_read(l, NULL);
    return l[0] == 'r' && l[1] == 'u';
}

static void close_worker_inherited_fds(void) {
    korra_photos_close_cache();
    if (g_http_sfd >= 0) close(g_http_sfd);
    if (g_tls_sfd >= 0) close(g_tls_sfd);
    remote_close_listeners();
    if (g_sigchld_pipe[0] >= 0) close(g_sigchld_pipe[0]);
    if (g_sigchld_pipe[1] >= 0) close(g_sigchld_pipe[1]);
    g_sigchld_pipe[0] = g_sigchld_pipe[1] = -1;
}

static bool gzip_compress_buf_level(const void *in, size_t in_len, int level, uint8_t **out, size_t *out_len);
static void basic_auth_cache_clear(void);
static ssize_t net_write_all(int fd, const void *buf, size_t len);
static size_t web_b64_decode(const char *in, char *out, size_t osz);
static bool extract_header_val(const char *hdrs, const char *name, char *out, size_t osz);

static bool get_korra_ugid(uid_t *out_uid, gid_t *out_gid) {
    static int cached = -1;
    static uid_t s_uid = 0;
    static gid_t s_gid = 0;
    if (cached < 0) {
        struct passwd *pw = getpwnam("korra");
        if (pw && pw->pw_uid != 0) {
            s_uid = pw->pw_uid;
            s_gid = pw->pw_gid;
            cached = 1;
        } else {
            cached = 0;
        }
    }
    if (cached == 1) {
        if (out_uid) *out_uid = s_uid;
        if (out_gid) *out_gid = s_gid;
        return true;
    }
    return false;
}

static void chown_to_korra_user(const char *path) {
    uid_t uid = 0;
    gid_t gid = 0;
    if (get_korra_ugid(&uid, &gid)) {
        if (chown(path, uid, gid) != 0) { /* best effort */ }
    }
}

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
            if (r == GNUTLS_E_INTERRUPTED || r == GNUTLS_E_REHANDSHAKE) continue;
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

static void graceful_close_fd(int cfd) {
    (void)shutdown(cfd, SHUT_WR);
    uint8_t trash[4096];
    struct pollfd p = { .fd = cfd, .events = POLLIN };
    for (int i = 0; i < 2; i++) {
        if (poll(&p, 1, 10) <= 0 || !(p.revents & POLLIN)) break;
        ssize_t n = recv(cfd, trash, sizeof(trash), MSG_DONTWAIT);
        if (n <= 0) break;
    }
    close(cfd);
}

static void stream_fd_to_client(int cfd, int ffd, int64_t offset, int64_t send_len) {
    if (send_len <= 0) return;
    if (send_len >= 262144) {
        (void)posix_fadvise(ffd, (off_t)offset, (off_t)send_len, POSIX_FADV_SEQUENTIAL);
    }
    const int64_t evict_win = 8 * 1024 * 1024;
    int64_t evict_base = offset & ~(int64_t)4095;
    int64_t pos = offset;
    int64_t rem = send_len;

    if (!g_client_conn.is_tls) {
        off_t sf_off = (off_t)offset;
        while (rem > 0) {
            size_t chunk = (rem > 262144) ? 262144 : (size_t)rem;
            ssize_t n = sendfile(cfd, ffd, &sf_off, chunk);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            rem -= n;
            pos += n;
            if (pos - evict_base >= evict_win) {
                int64_t end_a = pos & ~(int64_t)4095;
                if (end_a > evict_base) {
                    (void)posix_fadvise(ffd, (off_t)evict_base, (off_t)(end_a - evict_base), POSIX_FADV_DONTNEED);
                    evict_base = end_a;
                }
            }
        }
    } else {
        /* Concurrent ZIM requests may share the archive file position. */
        const size_t tls_buf_sz = 131072;
        uint8_t *io = malloc(tls_buf_sz);
        if (io) {
            while (rem > 0) {
                size_t want = (rem > (int64_t)tls_buf_sz) ? tls_buf_sz : (size_t)rem;
                ssize_t n = pread(ffd, io, want, (off_t)pos);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) break;
                if (net_write_all(cfd, io, (size_t)n) < 0) break;
                rem -= n;
                pos += n;
                if (pos - evict_base >= evict_win) {
                    int64_t end_a = pos & ~(int64_t)4095;
                    if (end_a > evict_base) {
                        (void)posix_fadvise(ffd, (off_t)evict_base, (off_t)(end_a - evict_base), POSIX_FADV_DONTNEED);
                        evict_base = end_a;
                    }
                }
            }
            free(io);
        }
    }
    if (send_len >= 1048576 && pos > evict_base) {
        (void)posix_fadvise(ffd, (off_t)evict_base, (off_t)(pos - evict_base), POSIX_FADV_DONTNEED);
    }
}

static bool is_compressible_api_ctype(const char *ctype) {
    if (!ctype) return false;
    return (strncmp(ctype, "application/json", 16) == 0 ||
            strncmp(ctype, "application/xml", 15) == 0 ||
            strncmp(ctype, "application/xhtml+xml", 21) == 0 ||
            strncmp(ctype, "application/atom+xml", 20) == 0 ||
            strncmp(ctype, "text/html", 9) == 0 ||
            strncmp(ctype, "text/xml", 8) == 0 ||
            strncmp(ctype, "text/plain", 10) == 0);
}

static ssize_t net_write_all(int fd, const void *buf, size_t len) {
#ifdef KORRA_TLS
    if (g_client_conn.is_tls && fd == g_client_conn.fd) {
        const uint8_t *p = (const uint8_t *)buf;
        size_t sent = 0;
        while (sent < len) {
            ssize_t r = gnutls_record_send(g_client_conn.tls, p + sent, len - sent);
            if (r == GNUTLS_E_INTERRUPTED && g_running) continue;
            /* Blocking socket: E_AGAIN already spent SO_SNDTIMEO. Don't block again on TLS close. */
            if (r <= 0) {
                g_client_conn.keep_alive = false;
                (void)shutdown(fd, SHUT_RDWR);
                return -1;
            }
            sent += (size_t)r;
        }
        return (ssize_t)sent;
    }
#endif
    return write_all(fd, buf, len);
}

static void send_http(int fd, int code, const char *status, const char *ctype,
                      const char *extra_hdr, const void *body, size_t blen) {
    uint8_t *dyn_gz = NULL;
    size_t dyn_gz_len = 0;
    bool did_dyn_gz = false;
    if (fd == g_client_conn.fd && g_client_conn.accepts_gzip &&
        body && blen >= 1024 && (code == 200 || code == 207) &&
        (!extra_hdr || strcasestr(extra_hdr, "Content-Encoding:") == NULL) &&
        is_compressible_api_ctype(ctype)) {
        if (gzip_compress_buf_level(body, blen, Z_BEST_SPEED, &dyn_gz, &dyn_gz_len)) {
            body = dyn_gz;
            blen = dyn_gz_len;
            did_dyn_gz = true;
        }
    }

    char hdr[1920];
    const char *hsts = ((g_client_conn.is_tls && g_force_https) || g_client_conn.is_tunnel)
        ? "Strict-Transport-Security: max-age=31536000\r\n" : "";
    bool has_cc = (extra_hdr && strcasestr(extra_hdr, "Cache-Control:") != NULL);
    bool has_csp = (extra_hdr && strcasestr(extra_hdr, "Content-Security-Policy:") != NULL);
    bool has_xfo = (extra_hdr && strcasestr(extra_hdr, "X-Frame-Options:") != NULL);
    bool use_ka = (fd == g_client_conn.fd && g_client_conn.allow_keep_alive &&
                   !g_client_conn.handed_off && code < 400);
    if (fd == g_client_conn.fd) g_client_conn.keep_alive = use_ka;
    const char *cc = has_cc ? "" : "Cache-Control: no-store\r\n";
    const char *xfo = has_xfo ? "" : "X-Frame-Options: DENY\r\n";
    const char *csp = has_csp ? ""
        : "Content-Security-Policy: default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self' blob:; child-src 'self' blob:; frame-src 'self'; connect-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; media-src 'self' blob:; object-src 'none'; frame-ancestors 'none'; base-uri 'self'\r\n";
    const char *conn_hdr = use_ka
        ? "Connection: keep-alive\r\nKeep-Alive: timeout=20, max=1000\r\n"
        : "Connection: close\r\n";
    const char *gz_hdr = did_dyn_gz
        ? ((extra_hdr && strcasestr(extra_hdr, "Vary:") != NULL)
            ? "Content-Encoding: gzip\r\n"
            : "Content-Encoding: gzip\r\nVary: Accept-Encoding\r\n")
        : "";
    char cl_hdr[48] = "";
    if (code != 304 && code != 204)
        snprintf(cl_hdr, sizeof(cl_hdr), "Content-Length: %zu\r\n", blen);
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "%s"
        "X-Content-Type-Options: nosniff\r\n"
        "%s"
        "Referrer-Policy: no-referrer\r\n"
        "%s"
        "%s"
        "%s"
        "%s"
        "%s"
        "%s\r\n",
        code, status, ctype, cl_hdr, xfo, csp, hsts, cc, conn_hdr, gz_hdr, extra_hdr ? extra_hdr : "");
    if (n > 0 && (size_t)n < sizeof(hdr) && net_write_all(fd, hdr, (size_t)n) == n) {
        if (body && blen > 0) (void)net_write_all(fd, body, blen);
    }
    if (dyn_gz) free(dyn_gz);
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

/* RFC 3986 path percent-decoder: preserves literal '+' characters in filenames */
static bool url_decode_path(const char *src, char *dst, size_t dsz) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < dsz; i++) {
        if (src[i] == '%') {
            if (!isxdigit((unsigned char)src[i+1]) || !isxdigit((unsigned char)src[i+2])) return false;
            char hex[3] = { src[i+1], src[i+2], 0 };
            long v = strtol(hex, NULL, 16);
            if (v <= 0) return false;
            dst[j++] = (char)v;
            i += 2;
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
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'u' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                char hex[5] = { p[1], p[2], p[3], p[4], '\0' };
                unsigned int cp = (unsigned int)strtoul(hex, NULL, 16);
                p += 5;
                if (cp < 0x80) {
                    if (j + 1 < osz) out[j++] = (char)cp;
                } else if (cp < 0x800) {
                    if (j + 2 < osz) {
                        out[j++] = (char)(0xC0 | (cp >> 6));
                        out[j++] = (char)(0x80 | (cp & 0x3F));
                    }
                } else {
                    if (j + 3 < osz) {
                        out[j++] = (char)(0xE0 | (cp >> 12));
                        out[j++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[j++] = (char)(0x80 | (cp & 0x3F));
                    }
                }
                continue;
            }
            if (*p == 'n') { out[j++] = '\n'; p++; continue; }
            if (*p == 'r') { out[j++] = '\r'; p++; continue; }
            if (*p == 't') { out[j++] = '\t'; p++; continue; }
        }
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

static const char *webd_find_matching_delim(const char *open, const char *limit, char open_ch, char close_ch) {
    if (!open || *open != open_ch) return NULL;
    int depth = 0;
    bool in_str = false, esc = false;
    for (const char *p = open; *p && (!limit || p < limit); p++) {
        if (in_str) {
            if (esc) esc = false;
            else if (*p == '\\') esc = true;
            else if (*p == '"') in_str = false;
        } else {
            if (*p == '"') in_str = true;
            else if (*p == open_ch) depth++;
            else if (*p == close_ch) {
                depth--;
                if (depth == 0) return p;
            }
        }
    }
    return NULL;
}

static const char *json_decode_str_range(const char *p, const char *end, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    if (!p || p >= end || *p != '"') return NULL;
    p++;
    size_t j = 0;
    while (p < end && *p && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            p++;
            if (*p == 'u' && p + 4 < end &&
                isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                char hex[5] = { p[1], p[2], p[3], p[4], '\0' };
                unsigned int cp = (unsigned int)strtoul(hex, NULL, 16);
                p += 5;
                if (cp < 0x80) {
                    if (j + 1 < osz) out[j++] = (char)cp;
                } else if (cp < 0x800) {
                    if (j + 2 < osz) {
                        out[j++] = (char)(0xC0 | (cp >> 6));
                        out[j++] = (char)(0x80 | (cp & 0x3F));
                    }
                } else if (j + 3 < osz) {
                    out[j++] = (char)(0xE0 | (cp >> 12));
                    out[j++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    out[j++] = (char)(0x80 | (cp & 0x3F));
                }
                continue;
            }
            if (j + 1 < osz) {
                if (*p == 'n') out[j++] = '\n';
                else if (*p == 'r') out[j++] = '\r';
                else if (*p == 't') out[j++] = '\t';
                else out[j++] = *p;
            }
            p++;
            continue;
        }
        if (j + 1 < osz) out[j++] = *p;
        p++;
    }
    if (osz) out[j] = '\0';
    return (p < end && *p == '"') ? p + 1 : p;
}

static const char *json_skip_val_range(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= end) return end;
    if (*p == '"') {
        bool esc = false;
        for (p++; p < end; p++) {
            if (esc) esc = false;
            else if (*p == '\\') esc = true;
            else if (*p == '"') return p + 1;
        }
        return end;
    }
    if (*p == '{') {
        const char *ce = webd_find_matching_delim(p, end, '{', '}');
        return ce ? ce + 1 : end;
    }
    if (*p == '[') {
        const char *ce = webd_find_matching_delim(p, end, '[', ']');
        return ce ? ce + 1 : end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

static const char *json_find_top_val_range(const char *obj, const char *end, const char *key) {
    if (!obj || !end || obj >= end) return NULL;
    while (obj < end && (*obj == ' ' || *obj == '\t' || *obj == '\r' || *obj == '\n')) obj++;
    if (obj >= end || *obj != '{') return NULL;
    size_t klen = strlen(key);
    const char *p = obj + 1;
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
        if (p >= end || *p == '}') return NULL;
        if (*p != '"') return NULL;
        char kbuf[96];
        const char *after_k = json_decode_str_range(p, end, kbuf, sizeof(kbuf));
        if (!after_k) return NULL;
        p = after_k;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= end || *p != ':') return NULL;
        p++;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= end) return NULL;
        if (strlen(kbuf) == klen && strcmp(kbuf, key) == 0) return p;
        p = json_skip_val_range(p, end);
    }
    return NULL;
}

static const char *json_find_top_val(const char *json, const char *key) {
    if (!json) return NULL;
    return json_find_top_val_range(json, json + strlen(json), key);
}

static bool json_get_str_range(const char *obj, const char *end, const char *key, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    const char *v = json_find_top_val_range(obj, end, key);
    if (!v || *v != '"') return false;
    return json_decode_str_range(v, end, out, osz) != NULL;
}

static bool json_get_int_range(const char *obj, const char *end, const char *key, long *out) {
    const char *v = json_find_top_val_range(obj, end, key);
    if (!v || v >= end || (*v != '-' && !isdigit((unsigned char)*v))) return false;
    *out = strtol(v, NULL, 10);
    return true;
}

static bool json_get_top_str(const char *json, const char *key, char *out, size_t osz) {
    if (!json) { if (osz) out[0] = '\0'; return false; }
    return json_get_str_range(json, json + strlen(json), key, out, osz);
}

static bool json_get_top_int(const char *json, const char *key, long *out) {
    if (!json) return false;
    return json_get_int_range(json, json + strlen(json), key, out);
}

#define VAULT_STORE ".korra-vaults"
#define TRASH_STORE ".korra-trash"

static bool path_has_forbidden_internal_dir(const char *sub) {
    if (!sub) return false;
    static const char *const k_forbid[] = {
        "/" VAULT_STORE, "/" TRASH_STORE, "/.korraos", "/.korra-syncthing", NULL
    };
    for (int i = 0; k_forbid[i]; i++) {
        size_t fl = strlen(k_forbid[i]);
        const char *p = sub;
        while ((p = strstr(p, k_forbid[i])) != NULL) {
            if (p[fl] == '\0' || p[fl] == '/') return true;
            p += fl;
        }
    }
    return false;
}

static bool leaf_is_forbidden_internal(const char *leaf) {
    return !leaf || !strcmp(leaf, VAULT_STORE) || !strcmp(leaf, TRASH_STORE) ||
           !strcmp(leaf, ".korraos") || !strcmp(leaf, ".korra-syncthing");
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
        if (path_has_forbidden_internal_dir(resolved + rlen)) return false;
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
    if (path_has_forbidden_internal_dir(resolved + rlen) || leaf_is_forbidden_internal(leaf)) return false;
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

static int run_exec_capture_timeout(char *const argv[], char *out, size_t osz, int timeout_ms) {
    int pfd[2];
    if (pipe(pfd) < 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        (void)setsid();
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
    int fl = fcntl(pfd[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);
    int64_t deadline = mono_now_ms() + (int64_t)timeout_ms;
    size_t total = 0;
    bool timed_out = false;
    while (total + 1 < osz) {
        int64_t rem = deadline - mono_now_ms();
        if (rem <= 0) { timed_out = true; break; }
        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int pr = poll(&p, 1, (int)(rem > 500 ? 500 : rem));
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        ssize_t n = read(pfd[0], out + total, osz - 1 - total);
        if (n > 0) {
            total += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            break;
        }
    }
    out[total] = '\0';
    close(pfd[0]);
    if (timed_out) {
        (void)kill(-pid, SIGTERM);
        for (int i = 0; i < 5; i++) {
            int st = 0;
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid || (r < 0 && errno == ECHILD)) return -2;
            usleep(20000);
        }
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
    while (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) < 0) {
        if (errno == EINTR && g_running) continue;
        close(fd);
        return false;
    }
    (void)write_all(fd, cmd, strlen(cmd));
    ssize_t n;
    do { n = read(fd, resp, rsz - 1); } while (n < 0 && errno == EINTR && g_running);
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

static bool is_default_admin_password(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/auth.hash", g_cfg_dir);
    struct stat st;
    if (lstat(path, &st) == 0) {
        g_auth_ever_configured = true;
        return false;
    }
    return (errno == ENOENT && !g_auth_ever_configured);
}

static bool pidfile_alive(const char *path) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[32] = {0};
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    long pid = strtol(buf, NULL, 10);
    return pid > 1 && kill((pid_t)pid, 0) == 0;
}

static bool is_sta_uplink_connected(void) {
    int fd = open("/run/korra-sta-iface", O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char iface[32] = {0};
    ssize_t n = read(fd, iface, sizeof(iface) - 1);
    close(fd);
    if (n <= 0) return false;
    iface[strcspn(iface, "\r\n \t")] = '\0';
    if (!iface[0]) return false;
    for (size_t i = 0; iface[i]; i++) {
        unsigned char c = (unsigned char)iface[i];
        if (!isalnum(c) && c != '_' && c != '-') return false;
    }
    char op_path[96], op_buf[16] = {0};
    snprintf(op_path, sizeof(op_path), "/sys/class/net/%s/operstate", iface);
    int ofd = open(op_path, O_RDONLY);
    if (ofd < 0) return false;
    ssize_t on = read(ofd, op_buf, sizeof(op_buf) - 1);
    close(ofd);
    if (on < 2 || strncmp(op_buf, "up", 2) != 0) return false;
    struct ifaddrs *ifas = NULL;
    if (getifaddrs(&ifas) != 0 || !ifas) return false;
    bool has_ip = false;
    for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (strcmp(ifa->ifa_name, iface) != 0) continue;
        const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
        uint32_t ip = ntohl(sin->sin_addr.s_addr);
        if (ip != 0 && (ip >> 24) != 127) { has_ip = true; break; }
    }
    freeifaddrs(ifas);
    return has_ip;
}

static bool is_default_ap_pass(void) {
    if (is_sta_uplink_connected()) return false;
    if (access("/usr/sbin/korra-net", X_OK) == 0 &&
        !pidfile_alive("/run/hostapd-5g.pid") &&
        !pidfile_alive("/run/hostapd-2g.pid")) {
        return false;
    }
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/network/wifi.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return (errno == ENOENT);
    char buf[2048];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    bool def = (strstr(buf, "AP_PASS='korraos1234'") != NULL ||
                strstr(buf, "AP_PASS=\"korraos1234\"") != NULL ||
                strstr(buf, "AP_PASS=korraos1234\n") != NULL);
    secure_zero(buf, sizeof(buf));
    return def;
}

static bool verify_password(const char *pw) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/auth.hash", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        int err = errno;
        struct stat cst;
        /* Fail closed on any I/O, permission, symlink, or post-initialization missing-file error */
        if (err != ENOENT || g_auth_ever_configured ||
            stat(g_cfg_dir, &cst) != 0 || !S_ISDIR(cst.st_mode)) {
            return false;
        }
        /* Clean first-boot default password until admin sets one */
        return ct_streq(pw, "korra");
    }
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return false; }
    char stored[256] = {0};
    if (!fgets(stored, sizeof(stored), f)) { fclose(f); return false; }
    fclose(f);
    stored[strcspn(stored, "\r\n")] = '\0';
    if (!stored[0]) return false;
    g_auth_ever_configured = true;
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

/* DNS Rebinding defense: reject external public FQDNs in Host header.
   Allows IPv4/IPv6 literals, single-label local hostnames (localhost, korraos),
   mDNS/LAN suffixes (.local, .lan, .home.arpa), and exact system hostname. */
static bool check_host_header(const char *hdrs, const char *proto, bool allow_local_health) {
    const char *host = strcasestr(hdrs, "\r\nHost:");
    if (!host) {
        return (proto && strncasecmp(proto, "HTTP/1.0", 8) == 0 && !g_client_conn.is_tunnel);
    }
    if (strcasestr(host + 7, "\r\nHost:") != NULL) return false;
    host += 7;
    while (*host == ' ' || *host == '\t') host++;
    const char *heol = strstr(host, "\r\n");
    size_t hlen = heol ? (size_t)(heol - host) : strlen(host);
    while (hlen > 0 && (host[hlen - 1] == ' ' || host[hlen - 1] == '\t')) hlen--;
    if (hlen == 0 || hlen >= 256) return false;

    char hbuf[256];
    memcpy(hbuf, host, hlen);
    hbuf[hlen] = '\0';

    /* tailscaled ReverseProxy over Unix socket rewrites Host to "localhost" and passes the real host in X-Forwarded-Host */
    if (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE) {
        char xfh[256] = "";
        if (extract_header_val(hdrs, "X-Forwarded-Host", xfh, sizeof(xfh)) && xfh[0]) {
            char *p = xfh;
            while (*p == ' ' || *p == '\t') p++;
            size_t xl = strlen(p);
            while (xl > 0 && (p[xl - 1] == ' ' || p[xl - 1] == '\t')) p[--xl] = '\0';
            if (xl == 0 || xl >= sizeof(hbuf)) return false;
            memcpy(hbuf, p, xl + 1);
        }
    }

    /* Strip optional :port (handling [IPv6]:port) */
    char addr[256];
    if (hbuf[0] == '[') {
        char *rb = strchr(hbuf + 1, ']');
        if (!rb) return false;
        size_t alen = (size_t)(rb - (hbuf + 1));
        if (alen == 0 || alen >= sizeof(addr)) return false;
        memcpy(addr, hbuf + 1, alen);
        addr[alen] = '\0';
        if (rb[1] == ':') {
            for (const char *p = rb + 2; *p; p++) {
                if (!isdigit((unsigned char)*p)) return false;
            }
        } else if (rb[1] != '\0') {
            return false;
        }
        struct in6_addr v6;
        if (inet_pton(AF_INET6, addr, &v6) != 1) return false;
        if (g_client_conn.is_tunnel) return remote_host_allowed(addr);
        return true;
    }

    char *colon = strchr(hbuf, ':');
    if (colon) {
        if (strchr(colon + 1, ':') != NULL) return false;
        for (const char *p = colon + 1; *p; p++) {
            if (!isdigit((unsigned char)*p)) return false;
        }
        *colon = '\0';
    }
    size_t alen = strlen(hbuf);
    if (alen == 0) return false;

    /* Tunnel listeners strictly enforce the active tunnel host allowlist before IPv4/LAN rules */
    if (g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE) {
        return remote_host_allowed(hbuf);
    }
    if (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE) {
        if (g_client_conn.is_ts_loopback && allow_local_health && strcmp(hbuf, "127.0.0.1") == 0)
            return true;
        return remote_host_allowed(hbuf);
    }

    /* IPv4 literal (local LAN/AP only) */
    struct in_addr v4;
    if (inet_pton(AF_INET, hbuf, &v4) == 1) return true;

    /* Validate RFC 1123 hostname characters */
    for (size_t i = 0; i < alen; i++) {
        unsigned char c = (unsigned char)hbuf[i];
        if (!(isalnum(c) || c == '-' || c == '.')) return false;
    }
    if (hbuf[0] == '.' || hbuf[0] == '-' || hbuf[alen - 1] == '-') return false;
    /* Strip optional trailing dot (FQDN root) */
    if (hbuf[alen - 1] == '.') {
        hbuf[--alen] = '\0';
        if (alen == 0 || hbuf[alen - 1] == '.') return false;
    }

    /* Single-label local hostname (localhost, korraos, router shortname) */
    if (strchr(hbuf, '.') == NULL) return true;

    /* Local mDNS / LAN domains */
    if ((alen > 6 && strcasecmp(hbuf + alen - 6, ".local") == 0) ||
        (alen > 4 && strcasecmp(hbuf + alen - 4, ".lan") == 0) ||
        (alen > 10 && strcasecmp(hbuf + alen - 10, ".home.arpa") == 0)) {
        return true;
    }

    /* Exact match to device hostname */
    char sys_hn[128] = "";
    if (gethostname(sys_hn, sizeof(sys_hn) - 1) == 0 && sys_hn[0] &&
        strcasecmp(hbuf, sys_hn) == 0) {
        return true;
    }
    return false;
}

static bool url_host_matches(const char *url_val, const char *hbuf) {
    if (!url_val || !hbuf || !hbuf[0]) return false;
    char ubuf[320];
    snprintf(ubuf, sizeof(ubuf), "%.319s", url_val);
    const char *uhost = NULL;
    bool is_https = false;
    if (strncasecmp(ubuf, "http://", 7) == 0) { uhost = ubuf + 7; is_https = false; }
    else if (strncasecmp(ubuf, "https://", 8) == 0) { uhost = ubuf + 8; is_https = true; }
    else return false;
    char *slash = strpbrk((char *)uhost, "/?# \t\r\n");
    if (slash) *slash = '\0';
    if (uhost[0] == '\0') return false;
    if (strcasecmp(uhost, hbuf) == 0) return true;
    /* Allow default-port normalization when X-Forwarded-Host includes :443 or :80 */
    if (strchr(uhost, ':') == NULL) {
        char norm[328];
        snprintf(norm, sizeof(norm), "%s:%d", uhost, is_https ? 443 : 80);
        if (strcasecmp(norm, hbuf) == 0) return true;
    }
    return false;
}

/* Defense-in-depth CSRF check: Origin/Sec-Fetch-Site/Referer verification against Host */
static bool check_csrf_origin(const char *hdrs) {
    char sfs[64] = "";
    if (extract_header_val(hdrs, "Sec-Fetch-Site", sfs, sizeof(sfs)) && sfs[0]) {
        if (strcasecmp(sfs, "cross-site") == 0 || strcasecmp(sfs, "same-site") == 0)
            return false;
    }

    char hbuf[256] = "";
    bool have_host = false;
    if (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE &&
        extract_header_val(hdrs, "X-Forwarded-Host", hbuf, sizeof(hbuf)) && hbuf[0]) {
        char *p = hbuf;
        while (*p == ' ' || *p == '\t') p++;
        size_t xl = strlen(p);
        while (xl > 0 && (p[xl - 1] == ' ' || p[xl - 1] == '\t')) p[--xl] = '\0';
        if (p != hbuf) memmove(hbuf, p, xl + 1);
        have_host = (xl > 0);
    }
    if (!have_host) {
        have_host = extract_header_val(hdrs, "Host", hbuf, sizeof(hbuf)) && hbuf[0];
    }

    char obuf[256] = "";
    if (extract_header_val(hdrs, "Origin", obuf, sizeof(obuf)) && obuf[0]) {
        if (!have_host) return false;
        return url_host_matches(obuf, hbuf);
    }

    /* When Origin is omitted on a cookie-authenticated browser request, enforce Referer host match if present */
    if (strcasestr(hdrs, "korra_sid=") != NULL) {
        char rbuf[320] = "";
        if (extract_header_val(hdrs, "Referer", rbuf, sizeof(rbuf)) && rbuf[0]) {
            if (!have_host || !url_host_matches(rbuf, hbuf)) return false;
        }
    }
    return true;
}

static bool check_browser_json_csrf(const char *hdrs, int64_t content_len) {
    char sfm[64] = "";
    bool has_sfm = extract_header_val(hdrs, "Sec-Fetch-Mode", sfm, sizeof(sfm)) && sfm[0];
    if (has_sfm && strcasecmp(sfm, "navigate") == 0) return false;
    bool is_browser = has_sfm || strcasestr(hdrs, "\r\nOrigin:") != NULL;
    if (is_browser && content_len > 0) {
        char ct[128] = "";
        if (!extract_header_val(hdrs, "Content-Type", ct, sizeof(ct)) ||
            strncasecmp(ct, "application/json", 16) != 0) {
            return false;
        }
    }
    return true;
}

static login_rate_t *get_login_slot(uint32_t ip) {
    login_rate_t *tbl = g_client_conn.is_tunnel ? g_login_rates_remote : g_login_rates_local;
    time_t now = time(NULL);
    int free_idx = -1, oldest_unlocked_idx = -1;
    time_t oldest_unlocked = 0;
    for (int i = 0; i < MAX_LOGIN_TRACK; i++) {
        if (tbl[i].ip == ip && tbl[i].window_start > 0) return &tbl[i];
        if (tbl[i].window_start == 0 && free_idx < 0) free_idx = i;
        if (tbl[i].locked_until <= now) {
            if (oldest_unlocked_idx < 0 || tbl[i].window_start < oldest_unlocked) {
                oldest_unlocked = tbl[i].window_start;
                oldest_unlocked_idx = i;
            }
        }
    }
    int idx = (free_idx >= 0) ? free_idx : oldest_unlocked_idx;
    if (idx < 0) {
        /* Never evict an active lockout when all slots in this table are simultaneously locked out */
        static login_rate_t s_saturated;
        memset(&s_saturated, 0, sizeof(s_saturated));
        s_saturated.ip = ip;
        s_saturated.window_start = now;
        s_saturated.locked_until = now + 5;
        return &s_saturated;
    }
    memset(&tbl[idx], 0, sizeof(tbl[idx]));
    tbl[idx].ip = ip;
    return &tbl[idx];
}

static void handle_login(int fd, const char *hdrs, const char *body, uint32_t peer_ip) {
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
            char amsg[256];
            snprintf(amsg, sizeof(amsg),
                     ui_lang_is_ru()
                         ? "🔴 Блокировка IP за брутфорс входа: %s (%s)"
                         : "🔴 IP blocked for login brute-force: %s (%s)",
                     g_client_conn.client_ip_str[0] ? g_client_conn.client_ip_str : "unknown",
                     g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "Cloudflare" :
                     (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE && g_client_conn.is_funnel) ? "Tailscale Funnel" :
                     g_client_conn.tunnel_kind == TUNNEL_TAILSCALE  ? "Tailscale" : "LAN/AP");
            remote_notify_async("security", "crit", "login_lockout", 120, amsg);
        }
        send_json(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid_credentials\"}");
        return;
    }
    lr->fails = 0;
    lr->locked_until = 0;
    lr->window_start = 0;

    if (tfa_maybe_intercept_login(fd, hdrs, peer_ip)) return;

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

    if (g_client_conn.is_tunnel) {
        char amsg[256];
        snprintf(amsg, sizeof(amsg),
                 ui_lang_is_ru()
                     ? "🌐 Вход администратора в KorraOS (%s · %s)"
                     : "🌐 Admin login to KorraOS (%s · %s)",
                 g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "Cloudflare" :
                 g_client_conn.is_funnel ? "Tailscale Funnel" : "Tailscale",
                 g_client_conn.client_ip_str[0] ? g_client_conn.client_ip_str : "remote");
        remote_notify_async("security", "info", "remote_login", 30, amsg);
    }

    char extra[256];
    snprintf(extra, sizeof(extra),
             "Set-Cookie: korra_sid=%s; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=%d\r\n",
             g_sessions[slot].token, (g_client_conn.is_tls || g_client_conn.is_tunnel || g_force_https) ? " Secure;" : "", SESSION_TTL_S);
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
    basic_auth_cache_clear();
    video_clear_tokens();
    char extra[160];
    snprintf(extra, sizeof(extra),
             "Set-Cookie: korra_sid=; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=0\r\n",
             (g_client_conn.is_tls || g_client_conn.is_tunnel || g_force_https) ? " Secure;" : "");
    const char *resp = "{\"ok\":true}";
    send_http(fd, 200, "OK", "application/json; charset=utf-8", extra, resp, strlen(resp));
}

static void handle_change_password(int fd, const char *hdrs, const char *body) {
    char cur_pw[128] = "", new_pw[128] = "", conf_pw[128] = "";
    if (!json_get_str(body, "current_password", cur_pw, sizeof(cur_pw)) ||
        !json_get_str(body, "new_password", new_pw, sizeof(new_pw))) {
        secure_zero(cur_pw, sizeof(cur_pw));
        secure_zero(new_pw, sizeof(new_pw));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_fields\"}");
        return;
    }
    if (json_get_str(body, "confirm_password", conf_pw, sizeof(conf_pw))) {
        bool match = ct_streq(new_pw, conf_pw);
        secure_zero(conf_pw, sizeof(conf_pw));
        if (!match) {
            secure_zero(cur_pw, sizeof(cur_pw));
            secure_zero(new_pw, sizeof(new_pw));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"password_mismatch\"}");
            return;
        }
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
    g_auth_ever_configured = true;
    basic_auth_cache_clear();
    video_clear_tokens();
    tfa_clear_pending();
    (void)trusted_devs_clear_all();

    /* Invalidate all other active sessions and rotate caller's session token on password change */
    char cur_sid[65] = "", rotated_sid[65] = "";
    bool has_cur = extract_cookie_sid(hdrs, cur_sid);
    int keep_slot = -1;
    for (int s = 0; s < MAX_SESSIONS; s++) {
        if (has_cur && ct_streq(g_sessions[s].token, cur_sid) && keep_slot < 0) {
            keep_slot = s;
        } else {
            secure_zero(&g_sessions[s], sizeof(g_sessions[s]));
        }
    }
    secure_zero(cur_sid, sizeof(cur_sid));
    char extra[256] = "";
    if (keep_slot >= 0 && gen_token(rotated_sid)) {
        memcpy(g_sessions[keep_slot].token, rotated_sid, sizeof(rotated_sid));
        g_sessions[keep_slot].expires = time(NULL) + SESSION_TTL_S;
        snprintf(extra, sizeof(extra),
                 "Set-Cookie: korra_sid=%s; Path=/; HttpOnly;%s SameSite=Strict; Max-Age=%d\r\n",
                 rotated_sid, (g_client_conn.is_tls || g_client_conn.is_tunnel || g_force_https) ? " Secure;" : "", SESSION_TTL_S);
        secure_zero(rotated_sid, sizeof(rotated_sid));
    }
    remote_notify_async("security", "warn", "pw_changed", 5,
                        ui_lang_is_ru()
                            ? "🔑 Пароль администратора KorraOS был изменён"
                            : "🔑 KorraOS admin password was changed");
    const char *ok_resp = "{\"ok\":true}";
    if (extra[0]) send_http(fd, 200, "OK", "application/json; charset=utf-8", extra, ok_resp, strlen(ok_resp));
    else send_json(fd, 200, "OK", ok_resp);
}

static void handle_exec_json(int fd, char *const argv[], const char *fallback) {
    char out[16384];
    if (access(argv[0], X_OK) == 0 && run_exec_capture(argv, out, sizeof(out)) == 0 && out[0] == '{') {
        send_json(fd, 200, "OK", out);
        return;
    }
    send_json(fd, 200, "OK", fallback);
}

static void handle_exec_json_timeout(int fd, char *const argv[], const char *fallback, int timeout_ms) {
    char out[16384];
    if (access(argv[0], X_OK) == 0 && run_exec_capture_timeout(argv, out, sizeof(out), timeout_ms) == 0 && out[0] == '{') {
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
    char out[640];
    snprintf(out, sizeof(out),
        "{\"korra_hwd\":%s,\"korra_webd\":true,\"dropbear\":%s,\"hostapd\":%s,\"dnsmasq\":%s,\"smbd\":%s,\"korra_slskd\":%s,\"korra_mdnsd\":%s,\"syncthing\":%s,\"korra_tgd\":%s,\"tailscaled\":%s,\"cloudflared\":%s}",
        is_pidfile_alive("/run/korra-hwd.pid") ? "true" : "false",
        is_pidfile_alive("/var/run/dropbear.pid") || is_pidfile_alive("/run/dropbear.pid") ? "true" : "false",
        is_pidfile_alive("/run/hostapd-5g.pid") || is_pidfile_alive("/run/hostapd-2g.pid") || is_pidfile_alive("/run/hostapd.pid") ? "true" : "false",
        is_pidfile_alive("/run/dnsmasq.pid") ? "true" : "false",
        is_pidfile_alive("/run/samba/smbd.pid") || is_pidfile_alive("/var/run/smbd.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-slskd.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-mdnsd.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-syncthing.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-tgd.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-tailscaled.pid") ? "true" : "false",
        is_pidfile_alive("/run/korra-cloudflared.pid") ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void smb_load_cfg(bool *enabled_out, bool *encrypt_out) {
    bool en = true, enc = true;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/services.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "ENABLE_SMB=0", 12) == 0) en = false;
            else if (strncmp(line, "ENABLE_SMB=1", 12) == 0) en = true;
            else if (strncmp(line, "SMB_ENCRYPT=0", 13) == 0) enc = false;
            else if (strncmp(line, "SMB_ENCRYPT=1", 13) == 0) enc = true;
        }
        fclose(f);
    }
    if (enabled_out) *enabled_out = en;
    if (encrypt_out) *encrypt_out = enc;
}

static bool smb_save_cfg(bool enabled, bool encrypt) {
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
            if (strncmp(line, "ENABLE_SMB=", 11) == 0 || strncmp(line, "SMB_ENCRYPT=", 12) == 0) continue;
            size_t len = strlen(line);
            if (len > 0 && write_all(fd, line, len) != (ssize_t)len) { ok = false; break; }
        }
        fclose(orig);
    }
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "ENABLE_SMB=%d\nSMB_ENCRYPT=%d\n", enabled ? 1 : 0, encrypt ? 1 : 0);
    if (ok && n > 0 && write_all(fd, buf, (size_t)n) != (ssize_t)n) ok = false;
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static void handle_smb_status(int fd) {
    if (access("/usr/sbin/korra-smb", X_OK) == 0) {
        char *argv[] = { "/usr/sbin/korra-smb", "status", NULL };
        handle_exec_json(fd, argv, "{\"ok\":true,\"enabled\":true,\"encrypt\":true,\"running\":false,\"installed\":false,\"port\":445}");
        return;
    }
    bool en = true, enc = true;
    smb_load_cfg(&en, &enc);
    char out[256];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"encrypt\":%s,\"running\":false,\"installed\":false,\"port\":445}",
        en ? "true" : "false", enc ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_smb_set(int fd, const char *body) {
    long en = 1, enc = -1;
    if (!json_get_int(body, "enabled", &en)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_enabled\"}");
        return;
    }
    bool cur_en = true, cur_enc = true;
    smb_load_cfg(&cur_en, &cur_enc);
    (void)cur_en;
    bool new_enc = json_get_int(body, "encrypt", &enc) ? (enc != 0) : cur_enc;

    if (access("/usr/sbin/korra-smb", X_OK) == 0) {
        char en_s[4], enc_s[4];
        snprintf(en_s, sizeof(en_s), "%d", en ? 1 : 0);
        snprintf(enc_s, sizeof(enc_s), "%d", new_enc ? 1 : 0);
        char *argv[] = { "/usr/sbin/korra-smb", "set", en_s, enc_s, NULL };
        handle_exec_json(fd, argv, "{\"ok\":true,\"enabled\":true,\"encrypt\":true,\"running\":false,\"installed\":false,\"port\":445}");
        return;
    }
    if (!smb_save_cfg(en != 0, new_enc)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    handle_smb_status(fd);
}

static bool webdav_load_enabled(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/services.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return true;
    bool en = true;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "ENABLE_WEBDAV=0", 15) == 0) en = false;
        else if (strncmp(line, "ENABLE_WEBDAV=1", 15) == 0) en = true;
    }
    fclose(f);
    return en;
}

static bool webdav_save_enabled(bool enabled) {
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
            if (strncmp(line, "ENABLE_WEBDAV=", 14) == 0) continue;
            size_t len = strlen(line);
            if (len > 0 && write_all(fd, line, len) != (ssize_t)len) { ok = false; break; }
        }
        fclose(orig);
    }
    const char *s = enabled ? "ENABLE_WEBDAV=1\n" : "ENABLE_WEBDAV=0\n";
    if (ok && write_all(fd, s, strlen(s)) != (ssize_t)strlen(s)) ok = false;
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static void handle_webdav_status(int fd) {
    char out[256];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"enabled\":%s,\"path\":\"/dav/\",\"auth\":\"basic\"}",
        webdav_load_enabled() ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_webdav_set(int fd, const char *body) {
    long en = 1;
    if (!json_get_int(body, "enabled", &en)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_enabled\"}");
        return;
    }
    if (!webdav_save_enabled(en != 0)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    handle_webdav_status(fd);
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

static void handle_network_ap(int fd, const char *body) {
    long auto_off = -1;
    if (!json_get_int(body, "ap_auto_off", &auto_off) || (auto_off != 0 && auto_off != 1)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ap_auto_off\"}");
        return;
    }
    char *argv[] = { "/usr/sbin/korra-net", "set-ap", auto_off ? "1" : "0", NULL };
    handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"korra_net_missing\"}");
}

static void handle_network_ap_pass(int fd, const char *body) {
    char pass[128] = "";
    if (!json_get_str(body, "password", pass, sizeof(pass))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"passphrase_length_8_to_63\"}");
        return;
    }
    size_t plen = strlen(pass);
    if (plen < 8 || plen > 63) {
        secure_zero(pass, sizeof(pass));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"passphrase_length_8_to_63\"}");
        return;
    }
    for (size_t i = 0; i < plen; i++) {
        unsigned char c = (unsigned char)pass[i];
        if (c < 0x20 || c > 0x7e) {
            secure_zero(pass, sizeof(pass));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_pass_chars\"}");
            return;
        }
    }
    if (access("/usr/sbin/korra-net", X_OK) != 0) {
        secure_zero(pass, sizeof(pass));
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"korra_net_missing\"}");
        return;
    }
    int in_p[2], out_p[2];
    if (pipe(in_p) != 0 || pipe(out_p) != 0) {
        secure_zero(pass, sizeof(pass));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"pipe_failed\"}");
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        close(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);
        close_extra_fds();
        execl("/usr/sbin/korra-net", "korra-net", "set-ap-pass", (char *)NULL);
        _exit(127);
    }
    close(in_p[0]); close(out_p[1]);
    dprintf(in_p[1], "%s\n", pass);
    secure_zero(pass, sizeof(pass));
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
        send_json(fd, 400, "Bad Request", out[0] == '{' ? out : "{\"ok\":false,\"error\":\"ap_pass_failed\"}");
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

/* Return cumulative counters: two browser samples provide rates without a daemon. */
#define NET_HIST_CAP 288
typedef struct {
    char     name[32];
    uint64_t rx;
    uint64_t tx;
    bool     seen;
} net_if_prev_t;

typedef struct {
    int64_t  ts;
    uint64_t rx_bps;
    uint64_t tx_bps;
} net_bucket_t;

static net_if_prev_t g_net_ifs[16];
static net_bucket_t  g_net_ring[NET_HIST_CAP];
static int           g_net_ring_len = 0;
static bool          g_net_inited   = false;
static int64_t       g_net_last_ms  = 0;
static uint64_t      g_net_rx_total = 0;
static uint64_t      g_net_tx_total = 0;
static uint64_t      g_net_rx_bps   = 0;
static uint64_t      g_net_tx_bps   = 0;
static int64_t       g_net_cur_bid  = 0;
static uint64_t      g_net_cur_rx   = 0;
static uint64_t      g_net_cur_tx   = 0;
static uint64_t      g_net_cur_ms   = 0;

static const char *net_hist_file_path(void) {
    const char *e = getenv("KORRA_NET_HISTORY");
    return (e && e[0]) ? e : "/run/korra-net-history";
}

static void net_hist_save(void) {
    const char *p = net_hist_file_path();
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return;
    int64_t cutoff = (int64_t)time(NULL) - 86400;
    for (int i = 0; i < g_net_ring_len; i++) {
        if (g_net_ring[i].ts >= cutoff) {
            fprintf(fp, "%lld %llu %llu\n",
                    (long long)g_net_ring[i].ts,
                    (unsigned long long)g_net_ring[i].rx_bps,
                    (unsigned long long)g_net_ring[i].tx_bps);
        }
    }
    fclose(fp);
    chmod(tmp, 0644);
    if (rename(tmp, p) != 0) unlink(tmp);
}

static void net_hist_push_bucket(int64_t ts, uint64_t rx_bps, uint64_t tx_bps) {
    if (g_net_ring_len >= NET_HIST_CAP) {
        memmove(&g_net_ring[0], &g_net_ring[1], (NET_HIST_CAP - 1) * sizeof(g_net_ring[0]));
        g_net_ring_len = NET_HIST_CAP - 1;
    }
    g_net_ring[g_net_ring_len++] = (net_bucket_t){ .ts = ts, .rx_bps = rx_bps, .tx_bps = tx_bps };
}

static void net_hist_sample(void) {
    int64_t now_ms = mono_now_ms();
    if (g_net_inited && now_ms - g_net_last_ms < 2000) return;

    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) return;
    char line[256];
    if (!fgets(line, sizeof(line), f) || !fgets(line, sizeof(line), f)) {
        fclose(f);
        return;
    }

    uint64_t raw_rx_sum = 0, raw_tx_sum = 0;
    uint64_t drx_sum = 0, dtx_sum = 0;

    while (fgets(line, sizeof(line), f)) {
        char iface[32];
        unsigned long long rx = 0, tx = 0, d;
        if (sscanf(line, " %31[^:]: %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                   iface, &rx, &d, &d, &d, &d, &d, &d, &d, &tx) != 10) continue;
        if (strcmp(iface, "lo") == 0 || strncmp(iface, "br", 2) == 0) continue;
        raw_rx_sum += rx;
        raw_tx_sum += tx;

        int slot = -1, free_slot = -1;
        for (int i = 0; i < 16; i++) {
            if (g_net_ifs[i].seen && strcmp(g_net_ifs[i].name, iface) == 0) { slot = i; break; }
            if (!g_net_ifs[i].seen && free_slot < 0) free_slot = i;
        }
        if (slot >= 0) {
            uint64_t prx = g_net_ifs[slot].rx, ptx = g_net_ifs[slot].tx;
            uint64_t drx = 0, dtx = 0;
            if (rx >= prx) drx = rx - prx;
            else if (prx <= 0xFFFFFFFFULL && rx <= 0xFFFFFFFFULL) drx = (uint64_t)((uint32_t)rx - (uint32_t)prx);
            if (tx >= ptx) dtx = tx - ptx;
            else if (ptx <= 0xFFFFFFFFULL && tx <= 0xFFFFFFFFULL) dtx = (uint64_t)((uint32_t)tx - (uint32_t)ptx);
            drx_sum += drx;
            dtx_sum += dtx;
            g_net_ifs[slot].rx = rx;
            g_net_ifs[slot].tx = tx;
        } else if (free_slot >= 0) {
            snprintf(g_net_ifs[free_slot].name, sizeof(g_net_ifs[free_slot].name), "%s", iface);
            g_net_ifs[free_slot].rx = rx;
            g_net_ifs[free_slot].tx = tx;
            g_net_ifs[free_slot].seen = true;
        }
    }
    fclose(f);

    int64_t now_ts = (int64_t)time(NULL);
    int64_t bid = now_ts > 0 ? (now_ts / 300) : 0;

    if (!g_net_inited) {
        g_net_inited = true;
        g_net_last_ms = now_ms;
        g_net_rx_total = raw_rx_sum;
        g_net_tx_total = raw_tx_sum;
        g_net_cur_bid = bid;
        return;
    }

    int64_t dt_ms = now_ms - g_net_last_ms;
    g_net_last_ms = now_ms;
    if (dt_ms <= 0) return;

    g_net_rx_total += drx_sum;
    g_net_tx_total += dtx_sum;
    g_net_rx_bps = (drx_sum * 1000ULL) / (uint64_t)dt_ms;
    g_net_tx_bps = (dtx_sum * 1000ULL) / (uint64_t)dt_ms;

    if (bid > 0) {
        if (g_net_cur_bid > 0 && bid != g_net_cur_bid) {
            if (g_net_cur_ms >= 1000) {
                net_hist_push_bucket((g_net_cur_bid + 1) * 300,
                                     (g_net_cur_rx * 1000ULL) / g_net_cur_ms,
                                     (g_net_cur_tx * 1000ULL) / g_net_cur_ms);
                net_hist_save();
            }
            g_net_cur_bid = bid;
            g_net_cur_rx = 0;
            g_net_cur_tx = 0;
            g_net_cur_ms = 0;
        } else if (g_net_cur_bid == 0) {
            g_net_cur_bid = bid;
        }
        g_net_cur_rx += drx_sum;
        g_net_cur_tx += dtx_sum;
        g_net_cur_ms += (uint64_t)dt_ms;
    }
}

static void net_hist_init(void) {
    FILE *fp = fopen(net_hist_file_path(), "r");
    if (fp) {
        int64_t cutoff = (int64_t)time(NULL) - 86400;
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            long long ts = 0;
            unsigned long long rxb = 0, txb = 0;
            if (sscanf(line, "%lld %llu %llu", &ts, &rxb, &txb) == 3 && ts >= cutoff) {
                net_hist_push_bucket((int64_t)ts, (uint64_t)rxb, (uint64_t)txb);
            }
        }
        fclose(fp);
    }
    net_hist_sample();
}

static void handle_resources(int fd, const char *body) {
    char path[600], buf[1024];
    snprintf(path, sizeof(path), "%s/pause-low", g_cfg_dir);
    if (body) {
        long pause;
        if (!json_get_int(body, "pause_low", &pause) || (pause != 0 && pause != 1)) {
            send_json(fd, 400, "Bad Request", "{\"error\":\"invalid_pause_low\"}"); return;
        }
        int f = pause ? open(path, O_CREAT | O_WRONLY | O_NOFOLLOW, 0600) : unlink(path);
        if (f < 0 && (pause || errno != ENOENT)) {
            send_json(fd, 500, "Error", "{\"error\":\"save_failed\"}"); return;
        }
        if (pause) close(f);
    }
    size_t osz = 65536;
    char *out = malloc(osz);
    if (!out) { send_json(fd, 500, "Error", "{\"error\":\"oom\"}"); return; }
    bool pause = !access(path, F_OK);
    bool on_battery = (access("/run/korra-on-battery", F_OK) == 0);
    read_file_str("/proc/uptime", buf, sizeof(buf), "0");
    double up = atof(buf);
    read_file_str("/sys/class/thermal/thermal_zone0/temp", buf, sizeof(buf), "0");
    long temp = atol(buf);
    read_file_str("/sys/block/sda/stat", buf, sizeof(buf), "");
    unsigned long long rd = 0, wr = 0;
    if (sscanf(buf, "%*s %*s %llu %*s %*s %*s %llu", &rd, &wr) != 2) rd = wr = 0;
    size_t n = snprintf(out, osz, "{\"ok\":true,\"pause_low\":%s,\"battery\":%s,\"paused\":%s,"
        "\"uptime\":%.2f,\"hz\":%ld,\"temp_mc\":%ld,\"read\":%llu,\"written\":%llu,\"processes\":[",
        pause ? "true" : "false", on_battery ? "true" : "false",
        access("/run/korra-pause-low", F_OK) ? "false" : "true", up, sysconf(_SC_CLK_TCK), temp, rd*512, wr*512);
    DIR *dir = opendir("/proc");
    struct dirent *e;
    long kb = sysconf(_SC_PAGESIZE) / 1024;
    int count = 0;
    while (dir && n + 320 < 32768 && (e = readdir(dir))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        int pid = atoi(e->d_name);
        snprintf(path, sizeof(path), "/proc/%d/stat", pid);
        read_file_str(path, buf, sizeof(buf), "");
        char *name = strchr(buf, '('), *end = strrchr(buf, ')');
        if (!name || !end || end <= name || end-name > 17) continue;
        *end = 0;
        unsigned long long u, sys, start;
        long rss;
        if (sscanf(end+1, "%*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu %llu "
                  "%*s %*s %*s %*s %*s %*s %llu %*s %ld", &u, &sys, &start, &rss) != 4 || rss <= 0) continue;
        char esc[112];
        for (char *p = name+1; *p; ++p) if (!isprint((unsigned char)*p)) *p = '?';
        json_escape(name+1, esc, sizeof(esc));
        n += snprintf(out+n, osz-n, "%s{\"pid\":%d,\"name\":\"%s\",\"start\":%llu,\"ticks\":%llu,\"rss\":%ld}",
                      count++ ? "," : "", pid, esc, start, u+sys, rss*kb);
    }
    if (dir) closedir(dir);
    n += snprintf(out+n, osz-n, "],\"battery_history\":[");
    const char *bh_env = getenv("KORRA_BAT_HISTORY");
    const char *bh_path = (bh_env && bh_env[0]) ? bh_env : "/run/korra-battery-history";
    FILE *bf = fopen(bh_path, "r");
    if (bf) {
        int hmode = -1, bcnt = 0;
        char bline[96];
        if (fgets(bline, sizeof(bline), bf) && sscanf(bline, "# mode=%d", &hmode) == 1 &&
            hmode == (on_battery ? 1 : 0)) {
            while (fgets(bline, sizeof(bline), bf) && bcnt < 720 && n + 48 < osz) {
                long bt = 0;
                int bp = -1, bmv = 0;
                if (sscanf(bline, "%ld %d %d", &bt, &bp, &bmv) == 3 && bt >= 0 && bp >= 0 && bp <= 100) {
                    n += snprintf(out+n, osz-n, "%s[%ld,%d,%d]", bcnt++ ? "," : "", bt, bp, bmv);
                }
            }
        }
        fclose(bf);
    }
    n += snprintf(out+n, osz-n, "],\"thermal_history\":[");
    const char *th_env = getenv("KORRA_THERMAL_HISTORY");
    const char *th_path = (th_env && th_env[0]) ? th_env : "/run/korra-thermal-history";
    FILE *tf = fopen(th_path, "r");
    int tcnt = 0;
    if (tf) {
        char tline[128];
        while (fgets(tline, sizeof(tline), tf) && tcnt < 180 && n + 80 < osz) {
            long long tts = 0;
            long tcpu = -1;
            int tssd = -1, tt0 = -1, tt1 = -1, tt2 = -1, tt3 = -1;
            if (sscanf(tline, "%lld %ld %d %d %d %d %d", &tts, &tcpu, &tssd, &tt0, &tt1, &tt2, &tt3) == 7 && tts > 0) {
                n += snprintf(out+n, osz-n, "%s[%lld,%ld,%d,%d,%d,%d,%d]",
                              tcnt++ ? "," : "", tts, tcpu, tssd, tt0, tt1, tt2, tt3);
            }
        }
        fclose(tf);
    } else {
        /* Fallback to hourly /run/korra-smart-history if thermal history not seeded yet */
        FILE *sf = fopen("/run/korra-smart-history", "r");
        if (sf) {
            char sline[128];
            while (fgets(sline, sizeof(sline), sf) && tcnt < 48 && n + 80 < osz) {
                long long sts = 0;
                int sssd = -1, swear = 0;
                unsigned long long slba = 0;
                if (sscanf(sline, "%lld %d %d %llu", &sts, &sssd, &swear, &slba) == 4 && sts > 0) {
                    n += snprintf(out+n, osz-n, "%s[%lld,-1,%d,-1,-1,-1,-1]",
                                  tcnt++ ? "," : "", sts, sssd);
                }
            }
            fclose(sf);
        }
    }
    net_hist_sample();
    int64_t now_ts = (int64_t)time(NULL);
    int64_t net_cutoff = now_ts - 86400;
    n += snprintf(out+n, osz-n, "],\"net_rx_bps\":%llu,\"net_tx_bps\":%llu,\"net_history\":[",
                  (unsigned long long)g_net_rx_bps, (unsigned long long)g_net_tx_bps);
    int ncnt = 0;
    for (int i = 0; i < g_net_ring_len && n + 80 < osz; i++) {
        if (g_net_ring[i].ts >= net_cutoff) {
            n += snprintf(out+n, osz-n, "%s[%lld,%llu,%llu]",
                          ncnt++ ? "," : "",
                          (long long)g_net_ring[i].ts,
                          (unsigned long long)g_net_ring[i].rx_bps,
                          (unsigned long long)g_net_ring[i].tx_bps);
        }
    }
    if (g_net_cur_ms >= 1000 && n + 80 < osz) {
        n += snprintf(out+n, osz-n, "%s[%lld,%llu,%llu]",
                      ncnt++ ? "," : "",
                      (long long)now_ts,
                      (unsigned long long)((g_net_cur_rx * 1000ULL) / g_net_cur_ms),
                      (unsigned long long)((g_net_cur_tx * 1000ULL) / g_net_cur_ms));
    }
    n += snprintf(out+n, osz-n, "],\"now\":%lld}", (long long)now_ts);
    send_json(fd, 200, "OK", out);
    free(out);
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
                if (strcmp(iface, "lo") != 0 && strncmp(iface, "br", 2) != 0) { net_rx += rx; net_tx += tx; }
            }
        }
        fclose(f);
    }
    if (g_net_inited && g_net_rx_total > net_rx) net_rx = g_net_rx_total;
    if (g_net_inited && g_net_tx_total > net_tx) net_tx = g_net_tx_total;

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

    char out[3072];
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

typedef struct {
    char *name;
    int is_dir;
    int64_t size;
    int64_t mtime;
} fm_list_entry_t;

static int g_fm_sort_key = 0; /* 0=name, 1=size, 2=mtime */
static int g_fm_sort_mul = 1; /* 1=asc, -1=desc */

static int fm_strnatcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            const char *za = a, *zb = b;
            while (*a == '0') a++;
            while (*b == '0') b++;
            const char *da = a, *db = b;
            while (isdigit((unsigned char)*a)) a++;
            while (isdigit((unsigned char)*b)) b++;
            size_t la = (size_t)(a - da), lb = (size_t)(b - db);
            if (la != lb) return la < lb ? -1 : 1;
            int c = memcmp(da, db, la);
            if (c != 0) return c;
            if ((a - za) != (b - zb)) return (a - za) < (b - zb) ? -1 : 1;
            continue;
        }
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int fm_list_cmp(const void *pa, const void *pb) {
    const fm_list_entry_t *a = (const fm_list_entry_t *)pa;
    const fm_list_entry_t *b = (const fm_list_entry_t *)pb;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    int c = 0;
    if (g_fm_sort_key == 1) {
        c = (a->size < b->size) ? -1 : (a->size > b->size ? 1 : 0);
    } else if (g_fm_sort_key == 2) {
        c = (a->mtime < b->mtime) ? -1 : (a->mtime > b->mtime ? 1 : 0);
    } else {
        c = fm_strnatcasecmp(a->name, b->name);
    }
    if (c != 0) return c * g_fm_sort_mul;
    return fm_strnatcasecmp(a->name, b->name);
}

static bool sd_is_mounted(void) {
    if (g_sd_root_override) {
        return g_sd_test_mounted && access(g_sd_root, R_OK) == 0;
    }
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return false;
    char line[1024];
    bool mounted = false;
    size_t mlen = strlen(g_sd_root);
    while (fgets(line, sizeof(line), f)) {
        char *sp1 = strchr(line, ' ');
        if (!sp1) continue;
        sp1++;
        if (strncmp(sp1, g_sd_root, mlen) == 0 && sp1[mlen] == ' ') {
            mounted = true;
            break;
        }
    }
    fclose(f);
    return mounted;
}

static bool qs_is_sd_root(const char *qs) {
    char r[16] = "";
    return qs && query_param(qs, "root", r, sizeof(r)) && strcmp(r, "sd") == 0;
}

static bool body_is_sd_root(const char *body) {
    char r[16] = "";
    return body && json_get_str(body, "root", r, sizeof(r)) && strcmp(r, "sd") == 0;
}

static const char *files_pick_root(int fd, const char *qs, bool *is_sd_out) {
    if (is_sd_out) *is_sd_out = false;
    if (qs_is_sd_root(qs)) {
        if (!sd_is_mounted()) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"sd_not_mounted\"}");
            return NULL;
        }
        if (is_sd_out) *is_sd_out = true;
        return g_sd_root;
    }
    return g_data_root;
}

static void handle_files_list(int fd, const char *qs) {
    bool is_sd = false;
    const char *root = files_pick_root(fd, qs, &is_sd);
    if (!root) return;

    char rel[PATH_MAX] = "/", off_s[16] = "0", lim_s[16] = "100";
    char sort_s[16] = "name", dir_s[16] = "asc", hid_s[8] = "1";
    (void)query_param(qs, "path", rel, sizeof(rel));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    (void)query_param(qs, "sort", sort_s, sizeof(sort_s));
    (void)query_param(qs, "dir", dir_s, sizeof(dir_s));
    (void)query_param(qs, "hidden", hid_s, sizeof(hid_s));
    long offset = atol(off_s); if (offset < 0) offset = 0;
    long limit = atol(lim_s); if (limit <= 0 || limit > 500) limit = 100;
    bool show_hidden = (hid_s[0] != '0');

    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }

    DIR *d = opendir(full);
    if (!d) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"cannot_open_dir\"}");
        return;
    }

    /* Cap full-dir sort at 65536 entries to bound transient RAM on 512 MiB hardware. */
    enum { FM_LIST_MAX = 65536 };
    size_t count = 0, icap = 256;
    fm_list_entry_t *items = malloc(icap * sizeof(*items));
    if (!items) { closedir(d); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }

    int dir_fd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (!strcmp(de->d_name, VAULT_STORE) || !strcmp(de->d_name, TRASH_STORE)) continue;
        if (!show_hidden && de->d_name[0] == '.') continue;
        if (count >= FM_LIST_MAX) break;

        struct stat st;
        if (fstatat(dir_fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;

        if (count == icap) {
            size_t ncap = icap * 2;
            if (ncap > FM_LIST_MAX) ncap = FM_LIST_MAX;
            fm_list_entry_t *ni = realloc(items, ncap * sizeof(*items));
            if (!ni) break;
            items = ni;
            icap = ncap;
        }
        char *nm = strdup(de->d_name);
        if (!nm) break;
        items[count].name = nm;
        items[count].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        items[count].size = (int64_t)st.st_size;
        items[count].mtime = (int64_t)st.st_mtime;
        count++;
    }
    closedir(d);

    g_fm_sort_key = (strcmp(sort_s, "size") == 0) ? 1 : (strcmp(sort_s, "mtime") == 0 ? 2 : 0);
    g_fm_sort_mul = (strcmp(dir_s, "desc") == 0) ? -1 : 1;
    if (count > 1) qsort(items, count, sizeof(*items), fm_list_cmp);

    size_t cap = 65536;
    char *buf = malloc(cap);
    if (!buf) {
        for (size_t i = 0; i < count; i++) free(items[i].name);
        free(items);
        send_json(fd, 500, "Error", "{\"ok\":false}");
        return;
    }
    char esc_path[PATH_MAX];
    json_escape(rel, esc_path, sizeof(esc_path));
    size_t len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"root\":\"%s\",\"readonly\":%s,\"path\":\"%s\",\"offset\":%ld,\"limit\":%ld,\"entries\":[",
        is_sd ? "sd" : "ssd", is_sd ? "true" : "false", esc_path, offset, limit);

    size_t off = (size_t)offset;
    if (off > count) off = count;
    size_t emitted = 0;
    for (size_t i = off; i < count && emitted < (size_t)limit; i++) {
        char ename[NAME_MAX * 2];
        json_escape(items[i].name, ename, sizeof(ename));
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
            items[i].is_dir ? "dir" : "file",
            (long long)items[i].size,
            (long long)items[i].mtime);
        emitted++;
    }
    for (size_t i = 0; i < count; i++) free(items[i].name);
    free(items);

    len += (size_t)snprintf(buf + len, cap - len, "],\"total\":%zu}", count);
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf);
}

static void handle_files_download(int fd, const char *qs) {
    const char *root = files_pick_root(fd, qs, NULL);
    if (!root) return;
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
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

    /* Offload large downloads (>256 KiB) to a child process; return 503 if worker pool is saturated */
    if (st.st_size > 262144) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            send_http(fd, 503, "Service Unavailable", "application/json; charset=utf-8",
                      "Retry-After: 5\r\n", "{\"ok\":false,\"error\":\"server_busy\"}", 35);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, ffd, 0, (int64_t)st.st_size);
            }
            close(ffd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        send_http(fd, 503, "Service Unavailable", "application/json; charset=utf-8",
                  "Retry-After: 5\r\n", "{\"ok\":false,\"error\":\"server_busy\"}", 35);
        return;
    }

    if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);
    stream_fd_to_client(fd, ffd, 0, (int64_t)st.st_size);
    close(ffd);
}

static bool recv_stream_to_fd(int cfd, int ffd, const uint8_t *initial, size_t init_len,
                              int64_t content_len, int64_t *written_out) {
    if (content_len >= 65536) {
        (void)fallocate(ffd, FALLOC_FL_KEEP_SIZE, 0, (off_t)content_len);
    }
    const off_t evict_win = 8 * 1024 * 1024;
    off_t win_start = 0, prev_start = 0, prev_len = 0;
    int64_t written = 0;
    bool ok = true;
    if (init_len > 0 && content_len > 0) {
        size_t take = (int64_t)init_len > content_len ? (size_t)content_len : init_len;
        if (write_all(ffd, initial, take) != (ssize_t)take) ok = false;
        written += (int64_t)take;
    }
    const size_t buf_sz = 131072;
    uint8_t *io = malloc(buf_sz);
    if (!io) ok = false;
    while (ok && written < content_len) {
        size_t want = (content_len - written) > (int64_t)buf_sz ? buf_sz : (size_t)(content_len - written);
        ssize_t n = net_read(cfd, io, want);
        if (n <= 0) { ok = false; break; }
        if (write_all(ffd, io, (size_t)n) != n) { ok = false; break; }
        written += n;
        if ((off_t)written - win_start >= evict_win) {
            off_t cur_end = (off_t)written & ~(off_t)4095;
            off_t cur_len = cur_end - win_start;
            if (prev_len > 0) {
                (void)sync_file_range(ffd, prev_start, prev_len,
                    SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
                (void)posix_fadvise(ffd, prev_start, prev_len, POSIX_FADV_DONTNEED);
            }
            if (cur_len > 0) {
                (void)sync_file_range(ffd, win_start, cur_len, SYNC_FILE_RANGE_WRITE);
                prev_start = win_start;
                prev_len = cur_len;
                win_start = cur_end;
            }
        }
    }
    free(io);
    if (ok && content_len >= 1048576) {
        (void)fsync(ffd);
        (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
    }
    if (written_out) *written_out = written;
    return ok && written == content_len;
}

/* Align created/copied/moved items inside shared group-writable libraries
 * (e.g. /mnt/data, Music/Videos/Books/Downloads owned by group korra) so
 * Syncthing, Debrid, Soulseek and SMB always retain group rw/rwx access.
 * When creating/placing normal user entries directly in a sticky shared root
 * (/mnt/data 3775 root:korra), assign top-level ownership to korra:korra so
 * UID 200 daemons can move/rename/delete user folders & files while keeping
 * dot-dirs (.korraos, .korra-vault, .korra-syncthing) and system dirs
 * (Knowledge, Imports) root-owned and protected by the sticky bit.
 * Uses openat + O_NOFOLLOW so symlinks are never followed. */
static bool fm_sticky_child_assignable(const char *leaf) {
    if (!leaf || !leaf[0] || leaf[0] == '.') return false;
    if (strcmp(leaf, "Knowledge") == 0 || strcmp(leaf, "Imports") == 0) return false;
    return true;
}

static bool fm_parent_shared_gid(const char *path, gid_t *out_gid, bool *out_setgid, bool *out_sticky) {
    char pbuf[PATH_MAX];
    const char *sl = strrchr(path, '/');
    if (!sl || sl == path) return false;
    size_t plen = (size_t)(sl - path);
    if (plen >= sizeof(pbuf)) return false;
    memcpy(pbuf, path, plen);
    pbuf[plen] = '\0';
    struct stat pst;
    if (lstat(pbuf, &pst) != 0 || !S_ISDIR(pst.st_mode)) return false;
    if (!(pst.st_mode & S_IWGRP)) return false;
    if (!(pst.st_mode & S_ISGID) && pst.st_gid == 0) return false;
    if (out_gid) *out_gid = pst.st_gid;
    if (out_setgid) *out_setgid = (pst.st_mode & S_ISGID) != 0;
    if (out_sticky) *out_sticky = (pst.st_mode & S_ISVTX) != 0;
    return true;
}

static void fm_align_shared_tree_fd(int dirfd_in, const char *name, uid_t top_uid, gid_t gid, bool setgid, int depth) {
    if (depth > 24) return;
    int fd = openat(dirfd_in, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) != 0 || S_ISLNK(st.st_mode)) { close(fd); return; }
    uid_t want_uid = (depth == 0 && top_uid != (uid_t)-1 && st.st_uid == 0) ? top_uid : (uid_t)-1;
    if (want_uid != (uid_t)-1 || st.st_gid != gid) {
        if (fchown(fd, want_uid, gid) != 0) { /* best effort */ }
    }
    if (S_ISDIR(st.st_mode)) {
        mode_t want = (st.st_mode & 07777) | 0070;
        if (setgid) want |= S_ISGID;
        if ((st.st_mode & 07777) != want) {
            if (fchmod(fd, want) != 0) { /* best effort */ }
        }
        DIR *d = fdopendir(fd);
        if (!d) { close(fd); return; }
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            fm_align_shared_tree_fd(dirfd(d), de->d_name, (uid_t)-1, gid, setgid, depth + 1);
        }
        closedir(d);
    } else if (S_ISREG(st.st_mode)) {
        mode_t want = (st.st_mode & 07777) | 0060;
        if ((st.st_mode & 07777) != want) {
            if (fchmod(fd, want) != 0) { /* best effort */ }
        }
        close(fd);
    } else {
        close(fd);
    }
}

static void fm_align_shared_path(const char *dst_full) {
    gid_t gid = 0;
    bool setgid = false, sticky = false;
    if (!fm_parent_shared_gid(dst_full, &gid, &setgid, &sticky)) return;
    const char *sl = strrchr(dst_full, '/');
    if (!sl || !sl[1]) return;
    char pbuf[PATH_MAX];
    size_t plen = (size_t)(sl - dst_full);
    if (plen >= sizeof(pbuf)) return;
    memcpy(pbuf, dst_full, plen);
    pbuf[plen] = '\0';
    int pfd = open(pbuf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (pfd < 0) return;
    uid_t top_uid = (uid_t)-1;
    if (sticky && fm_sticky_child_assignable(sl + 1)) {
        uid_t kuid = 0;
        gid_t kgid = 0;
        if (get_korra_ugid(&kuid, &kgid) && gid == kgid) top_uid = kuid;
    }
    fm_align_shared_tree_fd(pfd, sl + 1, top_uid, gid, setgid, 0);
    close(pfd);
}

static bool vault_path(const char *path) {
    const char *dot = strrchr(path, '.');
    return dot && !strcasecmp(dot, ".kdbx");
}

static int vault_replace(const char *tmp, const char *full, const struct stat *expected);
static void vault_watch(const char *full);
static void vault_track(const char *full);

static int vault_temp(const char *full, char tmp[PATH_MAX]) {
    size_t prefix = strrchr(full, '/') - full + 1;
    const char suffix[] = ".korra-dav-tmp-XXXXXX";
    if (prefix + sizeof(suffix) > PATH_MAX) return -1;
    memcpy(tmp, full, prefix);
    memcpy(tmp + prefix, suffix, sizeof(suffix));
    return mkstemp(tmp);
}

static void handle_files_upload(int fd, const char *qs, const uint8_t *initial, size_t init_len, int64_t content_len) {
    if (qs_is_sd_root(qs)) {
        g_client_conn.keep_alive = false;
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        return;
    }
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
    char tmp[PATH_MAX];
    bool vault = vault_path(full);
    if (vault) vault_watch(full);
    const char *partial = vault ? tmp : full;
    int ffd = vault ? vault_temp(full, tmp) : open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (ffd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"create_failed\"}");
        return;
    }
    /* Offload large uploads (>256 KiB) to a worker child; reject 503 if worker pool is saturated */
    if (content_len > 262144 && (int64_t)init_len < content_len) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            unlink(partial);
            send_http(fd, 503, "Service Unavailable", "application/json; charset=utf-8",
                      "Retry-After: 5\r\n", "{\"ok\":false,\"error\":\"server_busy\"}", 35);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            g_client_conn.allow_keep_alive = false;
            struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            int64_t written = 0;
            bool ok = recv_stream_to_fd(fd, ffd, initial, init_len, content_len, &written);
            if (ok && vault) ok = fsync(ffd) == 0;
            if (close(ffd) && vault) ok = false;
            if (!ok || (vault && vault_replace(tmp, full, NULL))) {
                unlink(partial);
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_upload\"}");
            } else {
                fm_align_shared_path(full);
                char resp[128];
                snprintf(resp, sizeof(resp), "{\"ok\":true,\"bytes\":%lld}", (long long)written);
                send_json(fd, 200, "OK", resp);
            }
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        unlink(partial);
        send_http(fd, 503, "Service Unavailable", "application/json; charset=utf-8",
                  "Retry-After: 5\r\n", "{\"ok\":false,\"error\":\"server_busy\"}", 35);
        return;
    }
    int64_t written = 0;
    bool ok = recv_stream_to_fd(fd, ffd, initial, init_len, content_len, &written);
    if (ok && vault) ok = fsync(ffd) == 0;
    if (close(ffd) && vault) ok = false;
    if (!ok || (vault && vault_replace(tmp, full, NULL))) {
        unlink(partial);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_upload\"}");
        return;
    }
    fm_align_shared_path(full);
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
    char *leaf = strrchr(full, '/');
    if (!leaf || !leaf[1]) { send_json(fd, 400, "Bad Request", "{\"ok\":false}"); return; }
    *leaf++ = 0;
    int dir = open(full, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat parent;
    bool shared = dir >= 0 && !fstat(dir, &parent) && (parent.st_mode & S_IWGRP) &&
                  ((parent.st_mode & S_ISGID) || parent.st_gid != 0);
    /* Single-threaded webd: grant group access at creation, never chmod a replaceable path. */
    mode_t mask = shared ? umask(0007) : 0;
    int rc = mkdirat(dir, leaf, shared ? 0770 : 0755);
    if (shared) umask(mask);
    if (rc == 0 && shared) {
        uid_t want_uid = (uid_t)-1;
        if ((parent.st_mode & S_ISVTX) && fm_sticky_child_assignable(leaf)) {
            uid_t kuid = 0;
            gid_t kgid = 0;
            if (get_korra_ugid(&kuid, &kgid) && parent.st_gid == kgid) want_uid = kuid;
        }
        if (want_uid != (uid_t)-1 || !(parent.st_mode & S_ISGID)) {
            int cfd = openat(dir, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (cfd >= 0) {
                if (fchown(cfd, want_uid, parent.st_gid) != 0) { /* best effort */ }
                if (parent.st_mode & S_ISGID) {
                    if (fchmod(cfd, 02770) != 0) { /* best effort */ }
                }
                close(cfd);
            }
        }
    }
    if (dir >= 0) close(dir);
    if (rc != 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"mkdir_failed\"}");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static int remove_tree_jailed(const char *path, int depth) {
    if (depth > 24) return -1;
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child[PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        if (n <= 0 || (size_t)n >= sizeof(child)) continue;
        if (remove_tree_jailed(child, depth + 1) != 0) { closedir(d); return -1; }
    }
    closedir(d);
    return rmdir(path);
}

static bool trash_valid_id(const char *id) {
    if (!id || !id[0]) return false;
    size_t n = strlen(id);
    if (n < 10 || n > 40) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || c == '_')) return false;
    }
    return true;
}

static bool trash_gen_id(char out[40]) {
    uint8_t rnd[6] = {0};
    if (!read_urandom(rnd, sizeof(rnd))) return false;
    unsigned long long ts = (unsigned long long)time(NULL);
    snprintf(out, 40, "%llx_%02x%02x%02x%02x%02x%02x",
             ts, rnd[0], rnd[1], rnd[2], rnd[3], rnd[4], rnd[5]);
    return true;
}

static bool trash_mkdir_checked(const char *path, mode_t mode) {
    struct stat st;
    if (lstat(path, &st) == 0) return S_ISDIR(st.st_mode);
    if (mkdir(path, mode) != 0 && errno != EEXIST) return false;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    (void)chmod(path, mode);
    return true;
}

static bool trash_ensure_dirs(char *files_dir, size_t fsz, char *info_dir, size_t isz) {
    char root_real[PATH_MAX], tdir[PATH_MAX];
    if (!realpath(g_data_root, root_real)) return false;
    if (snprintf(tdir, sizeof(tdir), "%s/%s", root_real, TRASH_STORE) >= (int)sizeof(tdir)) return false;
    if (snprintf(files_dir, fsz, "%s/files", tdir) >= (int)fsz) return false;
    if (snprintf(info_dir, isz, "%s/info", tdir) >= (int)isz) return false;
    return trash_mkdir_checked(tdir, 0700) &&
           trash_mkdir_checked(files_dir, 0700) &&
           trash_mkdir_checked(info_dir, 0700);
}

static void trash_calc_size_bounded(const char *path, int64_t *bytes, int *entries, int depth) {
    if (depth > 16 || *entries >= 2048) return;
    struct stat st;
    if (lstat(path, &st) != 0 || S_ISLNK(st.st_mode)) return;
    (*entries)++;
    if (!S_ISDIR(st.st_mode)) {
        if (st.st_size > 0) *bytes += (int64_t)st.st_size;
        return;
    }
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *entries < 2048) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char ch[PATH_MAX];
        int n = snprintf(ch, sizeof(ch), "%s/%s", path, de->d_name);
        if (n <= 0 || (size_t)n >= sizeof(ch)) continue;
        trash_calc_size_bounded(ch, bytes, entries, depth + 1);
    }
    closedir(d);
}

typedef struct {
    char    id[48];
    char    path[PATH_MAX];
    char    name[NAME_MAX + 1];
    int     is_dir;
    int64_t size;
    int64_t deleted_at;
    int     size_partial;
} trash_item_t;

static int trash_item_cmp(const void *a, const void *b) {
    const trash_item_t *x = (const trash_item_t *)a;
    const trash_item_t *y = (const trash_item_t *)b;
    if (x->deleted_at != y->deleted_at) return (x->deleted_at > y->deleted_at) ? -1 : 1;
    return strcmp(x->id, y->id);
}

static bool trash_write_info(const char *info_path, const char *orig_rel, const char *name,
                             bool is_dir, int64_t size, bool partial, int64_t deleted_at) {
    int fd = open(info_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    char buf[PATH_MAX + NAME_MAX + 160];
    int n = snprintf(buf, sizeof(buf),
                     "path=%s\nname=%s\ntype=%s\nsize=%lld\npartial=%d\ndeleted_at=%lld\n",
                     orig_rel, name, is_dir ? "dir" : "file",
                     (long long)size, partial ? 1 : 0, (long long)deleted_at);
    bool ok = (n > 0 && (size_t)n < sizeof(buf) && write_all(fd, buf, (size_t)n) == (ssize_t)n);
    close(fd);
    if (!ok) unlink(info_path);
    return ok;
}

static bool trash_read_info(const char *info_path, const char *id, trash_item_t *it) {
    memset(it, 0, sizeof(*it));
    snprintf(it->id, sizeof(it->id), "%s", id);
    int fd = open(info_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[PATH_MAX + NAME_MAX + 256];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    char *save = NULL;
    for (char *ln = strtok_r(buf, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        if (strncmp(ln, "path=", 5) == 0) snprintf(it->path, sizeof(it->path), "%s", ln + 5);
        else if (strncmp(ln, "name=", 5) == 0) snprintf(it->name, sizeof(it->name), "%s", ln + 5);
        else if (strncmp(ln, "type=", 5) == 0) it->is_dir = (strcmp(ln + 5, "dir") == 0) ? 1 : 0;
        else if (strncmp(ln, "size=", 5) == 0) it->size = strtoll(ln + 5, NULL, 10);
        else if (strncmp(ln, "partial=", 8) == 0) it->size_partial = atoi(ln + 8) ? 1 : 0;
        else if (strncmp(ln, "deleted_at=", 11) == 0) it->deleted_at = strtoll(ln + 11, NULL, 10);
    }
    if (!it->path[0] || !it->name[0]) return false;
    if (it->path[0] != '/') {
        size_t pl = strlen(it->path);
        if (pl >= sizeof(it->path) - 1) pl = sizeof(it->path) - 2;
        memmove(it->path + 1, it->path, pl);
        it->path[0] = '/';
        it->path[pl + 1] = '\0';
    }
    return true;
}

static bool trash_mkdir_parents_jailed(const char *root_real, const char *rel) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", rel);
    char *slash = strrchr(buf, '/');
    if (!slash || slash == buf) return true;
    *slash = '\0';
    size_t rlen = strlen(root_real);
    char cur[PATH_MAX];
    if (rlen >= sizeof(cur)) return false;
    memcpy(cur, root_real, rlen + 1);
    char *save = NULL;
    for (char *seg = strtok_r(buf, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!seg[0] || strcmp(seg, ".") == 0 || strcmp(seg, "..") == 0) return false;
        if (leaf_is_forbidden_internal(seg)) return false;
        size_t cl = strlen(cur), sl = strlen(seg);
        if (cl + 1 + sl >= sizeof(cur)) return false;
        cur[cl] = '/';
        memcpy(cur + cl + 1, seg, sl + 1);
        struct stat st;
        if (lstat(cur, &st) == 0) {
            if (!S_ISDIR(st.st_mode)) return false;
            continue;
        }
        if (mkdir(cur, 0775) != 0 && errno != EEXIST) return false;
        if (lstat(cur, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        fm_align_shared_path(cur);
    }
    return true;
}

static bool trash_pick_free_dest(const char *orig_full, bool is_dir, char *out, size_t osz) {
    const char *sl = strrchr(orig_full, '/');
    if (!sl || !sl[1]) return false;
    size_t plen = (size_t)(sl - orig_full);
    const char *leaf = sl + 1;
    const char *dot = is_dir ? NULL : strrchr(leaf, '.');
    if (dot == leaf) dot = NULL;
    size_t stem_len = dot ? (size_t)(dot - leaf) : strlen(leaf);
    const char *ext = dot ? dot : "";
    for (int i = 1; i <= 99; i++) {
        int n;
        if (i == 1)
            n = snprintf(out, osz, "%.*s/%.*s (restored)%s", (int)plen, orig_full, (int)stem_len, leaf, ext);
        else
            n = snprintf(out, osz, "%.*s/%.*s (restored %d)%s", (int)plen, orig_full, (int)stem_len, leaf, i, ext);
        if (n <= 0 || (size_t)n >= osz) return false;
        struct stat st;
        if (lstat(out, &st) != 0) return true;
    }
    return false;
}

static void trash_notify_restored_media(const char *dst_full);

/* Move an existing regular file or directory inside g_data_root into <g_data_root>/.korra-trash/.
   Returns 0 on success (writing trash ID into id_out if non-NULL),
   or -1 on failure (writing error code into err_out if non-NULL, leaving source intact). */
static int trash_move_path(const char *full, char *id_out, size_t isz, char *err_out, size_t esz) {
    if (id_out && isz > 0) id_out[0] = '\0';
    if (err_out && esz > 0) err_out[0] = '\0';
    if (!full || !full[0]) {
        if (err_out && esz > 0) snprintf(err_out, esz, "invalid_path");
        return -1;
    }
    struct stat st;
    if (lstat(full, &st) != 0) {
        if (err_out && esz > 0) snprintf(err_out, esz, "not_found");
        return -1;
    }
    if (S_ISLNK(st.st_mode)) {
        if (err_out && esz > 0) snprintf(err_out, esz, "symlink_forbidden");
        return -1;
    }
    char root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real)) {
        if (err_out && esz > 0) snprintf(err_out, esz, "outside_data_root");
        return -1;
    }
    size_t rlen = strlen(root_real);
    while (rlen > 1 && root_real[rlen - 1] == '/') root_real[--rlen] = '\0';
    if (strncmp(full, root_real, rlen) != 0 || full[rlen] != '/' || full[rlen + 1] == '\0') {
        if (err_out && esz > 0) snprintf(err_out, esz, "outside_data_root");
        return -1;
    }
    const char *orig_rel = full + rlen;
    if (path_has_forbidden_internal_dir(orig_rel)) {
        if (err_out && esz > 0) snprintf(err_out, esz, "invalid_path");
        return -1;
    }
    char files_dir[PATH_MAX], info_dir[PATH_MAX], id[40];
    if (!trash_ensure_dirs(files_dir, sizeof(files_dir), info_dir, sizeof(info_dir)) || !trash_gen_id(id)) {
        if (err_out && esz > 0) snprintf(err_out, esz, "trash_init_failed");
        return -1;
    }
    const char *sl = strrchr(orig_rel, '/');
    const char *leaf = (sl && sl[1]) ? (sl + 1) : orig_rel;
    bool is_dir = S_ISDIR(st.st_mode);
    int64_t sz = 0;
    int entries = 0;
    bool partial = false;
    if (is_dir) {
        trash_calc_size_bounded(full, &sz, &entries, 0);
        if (entries >= 2048) partial = true;
    } else if (st.st_size > 0) {
        sz = (int64_t)st.st_size;
    }
    char dst_file[PATH_MAX], info_path[PATH_MAX];
    if (snprintf(dst_file, sizeof(dst_file), "%s/%s", files_dir, id) >= (int)sizeof(dst_file) ||
        snprintf(info_path, sizeof(info_path), "%s/%s", info_dir, id) >= (int)sizeof(info_path)) {
        if (err_out && esz > 0) snprintf(err_out, esz, "path_too_long");
        return -1;
    }
    if (rename(full, dst_file) != 0) {
        if (err_out && esz > 0) snprintf(err_out, esz, "trash_failed");
        return -1;
    }
    if (!trash_write_info(info_path, orig_rel, leaf, is_dir, sz, partial, (int64_t)time(NULL))) {
        (void)rename(dst_file, full);
        if (err_out && esz > 0) snprintf(err_out, esz, "trash_meta_failed");
        return -1;
    }
    if (id_out && isz > 0) snprintf(id_out, isz, "%s", id);
    return 0;
}

static void handle_files_delete(int fd, const char *body) {
    char rel[PATH_MAX] = "";
    long recursive = 0, permanent = 0;
    if (!json_get_str(body, "path", rel, sizeof(rel)) || strcmp(rel, "/") == 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    (void)json_get_int(body, "recursive", &recursive);
    if (!json_get_int(body, "permanent", &permanent)) {
        if (strstr(body, "\"permanent\":true") || strstr(body, "\"permanent\": true")) permanent = 1;
    }
    char full[PATH_MAX], root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real) ||
        !resolve_jailed_path(g_data_root, rel, full, sizeof(full), false) ||
        strcmp(full, root_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    if (permanent) {
        int rc = recursive ? remove_tree_jailed(full, 0) : remove(full);
        send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
                  rc == 0 ? "{\"ok\":true,\"trashed\":false}" : "{\"ok\":false,\"error\":\"remove_failed\"}");
        return;
    }
    char id[40] = "", err[64] = "";
    if (trash_move_path(full, id, sizeof(id), err, sizeof(err)) != 0) {
        if (strcmp(err, "not_found") == 0 || strcmp(err, "symlink_forbidden") == 0)
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        else if (strcmp(err, "outside_data_root") == 0 || strcmp(err, "invalid_path") == 0)
            send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        else if (strcmp(err, "trash_failed") == 0)
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"trash_failed\"}");
        else {
            char out[128];
            snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", err[0] ? err : "trash_failed");
            send_json(fd, 500, "Error", out);
        }
        return;
    }
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"trashed\":true,\"id\":\"%s\"}", id);
    send_json(fd, 200, "OK", resp);
}

static void handle_files_trash_list(int fd) {
    char files_dir[PATH_MAX], info_dir[PATH_MAX];
    if (!trash_ensure_dirs(files_dir, sizeof(files_dir), info_dir, sizeof(info_dir))) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"count\":0,\"total_bytes\":0,\"items\":[]}");
        return;
    }
    DIR *d = opendir(info_dir);
    if (!d) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"count\":0,\"total_bytes\":0,\"items\":[]}");
        return;
    }
    size_t cap = 64, n = 0;
    int64_t total_bytes = 0;
    trash_item_t *items = calloc(cap, sizeof(*items));
    if (!items) { closedir(d); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 2000) {
        if (!trash_valid_id(de->d_name)) continue;
        char fpath[PATH_MAX], ipath[PATH_MAX];
        if (snprintf(fpath, sizeof(fpath), "%s/%s", files_dir, de->d_name) >= (int)sizeof(fpath) ||
            snprintf(ipath, sizeof(ipath), "%s/%s", info_dir, de->d_name) >= (int)sizeof(ipath)) continue;
        struct stat fst;
        if (lstat(fpath, &fst) != 0) { unlink(ipath); continue; }
        trash_item_t it;
        if (!trash_read_info(ipath, de->d_name, &it)) continue;
        if (n == cap) {
            size_t nc = cap * 2;
            trash_item_t *ni = realloc(items, nc * sizeof(*items));
            if (!ni) break;
            items = ni;
            cap = nc;
        }
        items[n++] = it;
        if (it.size > 0) total_bytes += it.size;
    }
    closedir(d);
    if (n > 1) qsort(items, n, sizeof(*items), trash_item_cmp);

    size_t show = n > 1000 ? 1000 : n;
    size_t bcap = 4096, blen = 0;
    char *buf = malloc(bcap);
    if (!buf) { free(items); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    blen = (size_t)snprintf(buf, bcap, "{\"ok\":true,\"count\":%zu,\"total_bytes\":%lld,\"items\":[",
                            n, (long long)total_bytes);
    for (size_t i = 0; i < show; i++) {
        char eid[96], ep[PATH_MAX + 256], en[NAME_MAX * 2 + 64], row[PATH_MAX * 2];
        json_escape(items[i].id, eid, sizeof(eid));
        json_escape(items[i].path, ep, sizeof(ep));
        json_escape(items[i].name, en, sizeof(en));
        int rn = snprintf(row, sizeof(row),
            "%s{\"id\":\"%s\",\"path\":\"%s\",\"name\":\"%s\",\"type\":\"%s\",\"size\":%lld,\"partial\":%s,\"deleted_at\":%lld}",
            i ? "," : "", eid, ep, en, items[i].is_dir ? "dir" : "file",
            (long long)items[i].size, items[i].size_partial ? "true" : "false",
            (long long)items[i].deleted_at);
        if (rn <= 0 || (size_t)rn >= sizeof(row)) continue;
        if (blen + (size_t)rn + 16 > bcap) {
            size_t nc = bcap * 2;
            while (nc < blen + (size_t)rn + 16) nc *= 2;
            char *nb = realloc(buf, nc);
            if (!nb) break;
            buf = nb; bcap = nc;
        }
        memcpy(buf + blen, row, (size_t)rn);
        blen += (size_t)rn;
    }
    memcpy(buf + blen, "]}", 3);
    blen += 2;
    free(items);
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, blen);
    free(buf);
}

static void handle_files_trash_restore(int fd, const char *body) {
    char id[48] = "";
    long auto_rename = 0;
    if (!json_get_str(body, "id", id, sizeof(id)) || !trash_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    if (!json_get_int(body, "auto_rename", &auto_rename)) {
        if (strstr(body, "\"auto_rename\":true") || strstr(body, "\"auto_rename\": true")) auto_rename = 1;
    }
    char files_dir[PATH_MAX], info_dir[PATH_MAX], root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real) ||
        !trash_ensure_dirs(files_dir, sizeof(files_dir), info_dir, sizeof(info_dir))) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"trash_init_failed\"}");
        return;
    }
    char fpath[PATH_MAX], ipath[PATH_MAX];
    if (snprintf(fpath, sizeof(fpath), "%s/%s", files_dir, id) >= (int)sizeof(fpath) ||
        snprintf(ipath, sizeof(ipath), "%s/%s", info_dir, id) >= (int)sizeof(ipath)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    struct stat fst;
    if (lstat(fpath, &fst) != 0) {
        unlink(ipath);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    trash_item_t it;
    if (!trash_read_info(ipath, id, &it)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"meta_missing\"}");
        return;
    }
    if (strstr(it.path, "..") != NULL || path_has_forbidden_internal_dir(it.path) ||
        !trash_mkdir_parents_jailed(root_real, it.path)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_dest\"}");
        return;
    }
    char dst_full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, it.path, dst_full, sizeof(dst_full), true) ||
        strcmp(dst_full, root_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_dest\"}");
        return;
    }
    struct stat dst_st;
    if (lstat(dst_full, &dst_st) == 0) {
        if (!auto_rename) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"target_exists\"}");
            return;
        }
        char alt[PATH_MAX];
        if (!trash_pick_free_dest(dst_full, it.is_dir != 0, alt, sizeof(alt))) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"target_exists\"}");
            return;
        }
        snprintf(dst_full, sizeof(dst_full), "%s", alt);
    }
    vault_watch(dst_full);
    if (rename(fpath, dst_full) != 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"restore_failed\"}");
        return;
    }
    fm_align_shared_path(dst_full);
    unlink(ipath);
    trash_notify_restored_media(dst_full);
    size_t rlen = strlen(root_real);
    const char *out_rel = (strlen(dst_full) > rlen && dst_full[rlen] == '/') ? (dst_full + rlen) : "/";
    char erel[PATH_MAX + 256], resp[PATH_MAX + 320];
    json_escape(out_rel, erel, sizeof(erel));
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"path\":\"%s\"}", erel);
    send_json(fd, 200, "OK", resp);
}

static void handle_files_trash_delete(int fd, const char *body) {
    char id[48] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !trash_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    char files_dir[PATH_MAX], info_dir[PATH_MAX], fpath[PATH_MAX], ipath[PATH_MAX];
    if (!trash_ensure_dirs(files_dir, sizeof(files_dir), info_dir, sizeof(info_dir)) ||
        snprintf(fpath, sizeof(fpath), "%s/%s", files_dir, id) >= (int)sizeof(fpath) ||
        snprintf(ipath, sizeof(ipath), "%s/%s", info_dir, id) >= (int)sizeof(ipath)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"trash_init_failed\"}");
        return;
    }
    struct stat st;
    if (lstat(fpath, &st) == 0 && remove_tree_jailed(fpath, 0) != 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"remove_failed\"}");
        return;
    }
    unlink(ipath);
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void handle_files_trash_empty(int fd) {
    char files_dir[PATH_MAX], info_dir[PATH_MAX];
    if (!trash_ensure_dirs(files_dir, sizeof(files_dir), info_dir, sizeof(info_dir))) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"deleted\":0}");
        return;
    }
    size_t deleted = 0;
    DIR *d = opendir(files_dir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char fpath[PATH_MAX];
            if (snprintf(fpath, sizeof(fpath), "%s/%s", files_dir, de->d_name) >= (int)sizeof(fpath)) continue;
            if (remove_tree_jailed(fpath, 0) == 0) deleted++;
        }
        closedir(d);
    }
    DIR *di = opendir(info_dir);
    if (di) {
        struct dirent *de;
        while ((de = readdir(di)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char ipath[PATH_MAX];
            if (snprintf(ipath, sizeof(ipath), "%s/%s", info_dir, de->d_name) >= (int)sizeof(ipath)) continue;
            unlink(ipath);
        }
        closedir(di);
    }
    char resp[64];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"deleted\":%zu}", deleted);
    send_json(fd, 200, "OK", resp);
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
    struct stat dst_st;
    if (lstat(dst_full, &dst_st) == 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"target_exists\"}");
        return;
    }
    vault_watch(dst_full);
    int rc = rename(src_full, dst_full);
    if (rc == 0) fm_align_shared_path(dst_full);
    send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
              rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"rename_failed\"}");
}

static int copy_file_single(const char *src, const char *dst, mode_t mode) {
    int sfd = open(src, O_RDONLY | O_NOFOLLOW);
    if (sfd < 0) return -1;
    struct stat sst;
    off_t fsz = (fstat(sfd, &sst) == 0) ? sst.st_size : 0;
    int dfd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode & 0777);
    if (dfd < 0) { close(sfd); return -1; }
    if (fsz >= 65536) {
        (void)posix_fadvise(sfd, 0, fsz, POSIX_FADV_SEQUENTIAL);
        (void)fallocate(dfd, FALLOC_FL_KEEP_SIZE, 0, fsz);
    }
    const size_t cbuf_sz = 131072;
    uint8_t *io = malloc(cbuf_sz);
    if (!io) { close(sfd); close(dfd); unlink(dst); return -1; }
    ssize_t n;
    int ok = 0;
    off_t copied = 0, evict_base = 0;
    const off_t evict_win = 8 * 1024 * 1024;
    while ((n = read(sfd, io, cbuf_sz)) > 0) {
        if (write_all(dfd, io, (size_t)n) < 0) { ok = -1; break; }
        copied += (off_t)n;
        if (copied - evict_base >= evict_win) {
            off_t end_a = copied & ~(off_t)4095;
            if (end_a > evict_base) {
                (void)posix_fadvise(sfd, evict_base, end_a - evict_base, POSIX_FADV_DONTNEED);
                (void)sync_file_range(dfd, evict_base, end_a - evict_base, SYNC_FILE_RANGE_WRITE);
                (void)posix_fadvise(dfd, evict_base, end_a - evict_base, POSIX_FADV_DONTNEED);
                evict_base = end_a;
            }
        }
    }
    if (n < 0) ok = -1;
    free(io);
    if (fsz >= 1048576) {
        (void)posix_fadvise(sfd, 0, 0, POSIX_FADV_DONTNEED);
        if (ok == 0) {
            (void)fsync(dfd);
            (void)posix_fadvise(dfd, 0, 0, POSIX_FADV_DONTNEED);
        }
    }
    close(sfd);
    close(dfd);
    if (ok != 0) unlink(dst);
    return ok;
}

static int copy_tree_jailed(const char *src, const char *dst, int depth) {
    if (depth > 24) return -1;
    struct stat st;
    if (lstat(src, &st) != 0) return -1;
    if (S_ISLNK(st.st_mode)) return 0; /* skip symlinks safely */
    if (S_ISREG(st.st_mode)) return copy_file_single(src, dst, st.st_mode ? st.st_mode : 0644);
    if (!S_ISDIR(st.st_mode)) return 0;
    if (mkdir(dst, (st.st_mode & 0777) ? (st.st_mode & 0777) : 0755) != 0) return -1;
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char s_ch[PATH_MAX], d_ch[PATH_MAX];
        int sn = snprintf(s_ch, sizeof(s_ch), "%s/%s", src, de->d_name);
        int dn = snprintf(d_ch, sizeof(d_ch), "%s/%s", dst, de->d_name);
        if (sn <= 0 || (size_t)sn >= sizeof(s_ch) || dn <= 0 || (size_t)dn >= sizeof(d_ch)) continue;
        if (copy_tree_jailed(s_ch, d_ch, depth + 1) != 0) { closedir(d); return -1; }
    }
    closedir(d);
    return 0;
}

static void handle_files_copy(int fd, const char *body) {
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
    size_t slen = strlen(src_full);
    if (strcmp(src_full, dst_full) == 0 ||
        (strncmp(dst_full, src_full, slen) == 0 && dst_full[slen] == '/')) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"copy_into_self\"}");
        return;
    }
    struct stat dst_st;
    if (lstat(dst_full, &dst_st) == 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"target_exists\"}");
        return;
    }
    vault_watch(dst_full);
    int rc = copy_tree_jailed(src_full, dst_full, 0);
    if (rc == 0) fm_align_shared_path(dst_full);
    send_json(fd, rc == 0 ? 200 : 409, rc == 0 ? "OK" : "Conflict",
              rc == 0 ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"copy_failed\"}");
}

static const char *safe_preview_mime(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "text/plain; charset=utf-8";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(dot, ".png") == 0) return "image/png";
    if (strcasecmp(dot, ".gif") == 0) return "image/gif";
    if (strcasecmp(dot, ".webp") == 0) return "image/webp";
    if (strcasecmp(dot, ".avif") == 0) return "image/avif";
    if (strcasecmp(dot, ".bmp") == 0) return "image/bmp";
    if (strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".m4v") == 0) return "video/mp4";
    if (strcasecmp(dot, ".mkv") == 0) return "video/x-matroska";
    if (strcasecmp(dot, ".webm") == 0) return "video/webm";
    if (strcasecmp(dot, ".mov") == 0) return "video/quicktime";
    if (strcasecmp(dot, ".ogv") == 0) return "video/ogg";
    if (strcasecmp(dot, ".3gp") == 0 || strcasecmp(dot, ".3g2") == 0) return "video/3gpp";
    if (strcasecmp(dot, ".avi") == 0) return "video/x-msvideo";
    if (strcasecmp(dot, ".ts") == 0 || strcasecmp(dot, ".m2ts") == 0) return "video/mp2t";
    if (strcasecmp(dot, ".mpeg") == 0 || strcasecmp(dot, ".mpg") == 0) return "video/mpeg";
    if (strcasecmp(dot, ".mp3") == 0) return "audio/mpeg";
    if (strcasecmp(dot, ".flac") == 0) return "audio/flac";
    if (strcasecmp(dot, ".ogg") == 0 || strcasecmp(dot, ".oga") == 0 || strcasecmp(dot, ".opus") == 0) return "audio/ogg";
    if (strcasecmp(dot, ".m4a") == 0 || strcasecmp(dot, ".m4b") == 0) return "audio/mp4";
    if (strcasecmp(dot, ".aac") == 0) return "audio/aac";
    if (strcasecmp(dot, ".weba") == 0) return "audio/webm";
    if (strcasecmp(dot, ".wav") == 0) return "audio/wav";
    if (strcasecmp(dot, ".pdf") == 0) return "application/pdf";
    /* Force HTML/SVG/JS/XML/text to text/plain to prevent stored XSS */
    return "text/plain; charset=utf-8";
}

static void handle_files_raw(int fd, const char *qs, const char *hdrs) {
    const char *root = files_pick_root(fd, qs, NULL);
    if (!root) return;
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"open_failed\"}");
        return;
    }
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(ffd);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_a_file\"}");
        return;
    }

    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool partial = false;
    const char *rng = strcasestr(hdrs, "\r\nRange:");
    if (rng) {
        const char *eq = strstr(rng, "bytes=");
        if (eq) {
            eq += 6;
            const char *dash = strchr(eq, '-');
            if (dash) {
                if (dash == eq) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { start = total > suf ? total - suf : 0; partial = true; }
                } else {
                    start = strtoll(eq, NULL, 10);
                    if (isdigit((unsigned char)dash[1])) end = strtoll(dash + 1, NULL, 10);
                    partial = true;
                }
            }
        }
    }
    if (partial && (start < 0 || start >= total || end < start)) {
        close(ffd);
        char r416[256];
        int n = snprintf(r416, sizeof(r416),
            "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%lld\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            (long long)total);
        if (n > 0) (void)net_write_all(fd, r416, (size_t)n);
        return;
    }
    if (end >= total && total > 0) end = total - 1;
    int64_t send_len = (total == 0) ? 0 : (end - start + 1);
    const char *mime = safe_preview_mime(full);

    char hdr[768];
    int hn;
    if (partial) {
        hn = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
            "Cache-Control: private, max-age=30\r\n"
            "Connection: close\r\n\r\n",
            mime, (long long)start, (long long)end, (long long)total, (long long)send_len);
    } else {
        hn = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
            "Cache-Control: private, max-age=30\r\n"
            "Connection: close\r\n\r\n",
            mime, (long long)send_len);
    }

    /* Fork offload for media/PDF (>64 KiB or Range requests); return 503 if worker pool is saturated */
    if (send_len > 65536 || partial) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, ffd, start, send_len);
            }
            close(ffd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }

    if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);
    stream_fd_to_client(fd, ffd, start, send_len);
    close(ffd);
}

/* EXIF thumbnail extractor is defined in korra_exif.h (shared with 32-bit parser tests) */

static bool header_contains_ci(const char *hdrs, const char *name, const char *needle);

static void handle_files_thumb(int fd, const char *qs, const char *hdrs) {
    bool is_sd = false;
    const char *root = files_pick_root(fd, qs, &is_sd);
    if (!root) return;
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    const char *mime = safe_preview_mime(full);
    if (strncmp(mime, "image/", 6) != 0) {
        send_http(fd, 204, "No Content", "text/plain", "Cache-Control: private, max-age=3600\r\n", NULL, 0);
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(ffd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    char etag[64];
    snprintf(etag, sizeof(etag), "\"th-%s%llx-%llx\"",
             is_sd ? "sd-" : "", (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);
    if (header_contains_ci(hdrs, "If-None-Match", etag)) {
        close(ffd);
        char extra[192];
        snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: private, max-age=86400\r\n", etag);
        send_http(fd, 304, "Not Modified", mime, extra, NULL, 0);
        return;
    }
    if (strcmp(mime, "image/jpeg") == 0 && st.st_size > 2048) {
        size_t head_cap = (st.st_size < 131072) ? (size_t)st.st_size : 131072;
        uint8_t *hbuf = malloc(head_cap);
        if (hbuf) {
            ssize_t nr = read(ffd, hbuf, head_cap);
            size_t toff = 0, tlen = 0;
            if (nr > 32 && extract_jpeg_exif_thumb(hbuf, (size_t)nr, &toff, &tlen)) {
                (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
                close(ffd);
                char extra[192];
                snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: private, max-age=86400\r\n", etag);
                send_http(fd, 200, "OK", "image/jpeg", extra, hbuf + toff, tlen);
                free(hbuf);
                return;
            }
            free(hbuf);
        }
        (void)lseek(ffd, 0, SEEK_SET);
    }
    /* Small images (<= 512 KiB) can be previewed directly; large non-EXIF photos return 204 to protect mobile RAM/Wi-Fi */
    if (st.st_size > 0 && st.st_size <= 512 * 1024) {
        uint8_t *img = malloc((size_t)st.st_size);
        if (img) {
            ssize_t nr = read(ffd, img, (size_t)st.st_size);
            (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
            close(ffd);
            if (nr > 0) {
                char extra[192];
                snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: private, max-age=3600\r\n", etag);
                send_http(fd, 200, "OK", mime, extra, img, (size_t)nr);
            } else {
                send_http(fd, 204, "No Content", "text/plain", NULL, NULL, 0);
            }
            free(img);
            return;
        }
    }
    (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
    close(ffd);
    char extra[192];
    snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: private, max-age=3600\r\n", etag);
    send_http(fd, 204, "No Content", "text/plain", extra, NULL, 0);
}

static void handle_files_write(int fd, const char *qs, const uint8_t *initial, size_t init_len, int64_t content_len) {
    if (qs_is_sd_root(qs)) {
        g_client_conn.keep_alive = false;
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        return;
    }
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel)) || content_len < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path_or_length\"}");
        return;
    }
    if (content_len > 524288) {
        send_json(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"file_too_large_max_512k\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), true)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    if (vault_path(full)) {
        handle_files_upload(fd, qs, initial, init_len, content_len);
        return;
    }
    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.korratmp.%ld", full, (long)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"path_too_long\"}");
        return;
    }
    int ffd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (ffd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"create_failed\"}");
        return;
    }
    int64_t written = 0;
    if (init_len > 0) {
        size_t take = (int64_t)init_len > content_len ? (size_t)content_len : init_len;
        if (write_all(ffd, initial, take) < 0) { close(ffd); unlink(tmp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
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
    (void)fsync(ffd);
    close(ffd);
    if (written != content_len || rename(tmp, full) != 0) {
        unlink(tmp);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    fm_align_shared_path(full);
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"bytes\":%lld}", (long long)written);
    send_json(fd, 200, "OK", resp);
}

static uint64_t mono_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static bool match_file_type(const char *name, bool is_dir, const char *ftype) {
    if (!ftype[0] || strcmp(ftype, "all") == 0) return true;
    if (strcmp(ftype, "dir") == 0) return is_dir;
    if (is_dir) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    if (strcmp(ftype, "image") == 0)
        return !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") ||
               !strcasecmp(dot, ".gif") || !strcasecmp(dot, ".webp") || !strcasecmp(dot, ".avif") ||
               !strcasecmp(dot, ".bmp") || !strcasecmp(dot, ".raf") || !strcasecmp(dot, ".cr2") ||
               !strcasecmp(dot, ".arw") || !strcasecmp(dot, ".dng");
    if (strcmp(ftype, "audio") == 0)
        return !strcasecmp(dot, ".mp3") || !strcasecmp(dot, ".flac") || !strcasecmp(dot, ".ogg") ||
               !strcasecmp(dot, ".oga") || !strcasecmp(dot, ".opus") || !strcasecmp(dot, ".m4a") ||
               !strcasecmp(dot, ".m4b") || !strcasecmp(dot, ".wav") || !strcasecmp(dot, ".aac") ||
               !strcasecmp(dot, ".weba");
    if (strcmp(ftype, "video") == 0)
        return !strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".mkv") || !strcasecmp(dot, ".webm") ||
               !strcasecmp(dot, ".mov") || !strcasecmp(dot, ".avi") || !strcasecmp(dot, ".m4v") ||
               !strcasecmp(dot, ".ogv") || !strcasecmp(dot, ".3gp") || !strcasecmp(dot, ".3g2") ||
               !strcasecmp(dot, ".ts") || !strcasecmp(dot, ".m2ts") || !strcasecmp(dot, ".mpg") ||
               !strcasecmp(dot, ".mpeg");
    if (strcmp(ftype, "doc") == 0)
        return !strcasecmp(dot, ".pdf") || !strcasecmp(dot, ".epub") || !strcasecmp(dot, ".fb2") ||
               !strcasecmp(dot, ".txt") || !strcasecmp(dot, ".md") || !strcasecmp(dot, ".json") ||
               !strcasecmp(dot, ".csv") || !strcasecmp(dot, ".doc") || !strcasecmp(dot, ".docx") || !strcasecmp(dot, ".log");
    if (strcmp(ftype, "archive") == 0)
        return !strcasecmp(dot, ".zip") || !strcasecmp(dot, ".tar") || !strcasecmp(dot, ".gz") ||
               !strcasecmp(dot, ".tgz") || !strcasecmp(dot, ".xz") || !strcasecmp(dot, ".7z") || !strcasecmp(dot, ".rar");
    return true;
}

typedef struct {
    const char *q;
    const char *ftype;
    bool        show_hidden;
    bool        recursive;
    int         limit;
    int         count;
    bool        truncated;
    uint64_t    deadline_ms;
    char       *buf;
    size_t      len;
    size_t      cap;
} search_ctx_t;

static void search_walk(search_ctx_t *sc, const char *abs_dir, const char *rel_dir, int depth) {
    if (sc->count >= sc->limit || depth > 12) { sc->truncated = true; return; }
    if (mono_ms_now() > sc->deadline_ms) { sc->truncated = true; return; }
    DIR *d = opendir(abs_dir);
    if (!d) return;
    int dir_fd = dirfd(d);
    struct dirent *de;
    unsigned ticks = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (!strcmp(de->d_name, VAULT_STORE) || !strcmp(de->d_name, TRASH_STORE)) continue;
        if (!sc->show_hidden && de->d_name[0] == '.') continue;
        if (sc->count >= sc->limit || ((++ticks & 63U) == 0 && mono_ms_now() > sc->deadline_ms)) {
            sc->truncated = true; break;
        }
        if (de->d_type == DT_LNK) continue;
        bool name_ok = (!sc->q[0] || strcasestr(de->d_name, sc->q) != NULL);
        /* Fast path: skip lstat() entirely for regular files that don't match query/type */
        if (de->d_type == DT_REG && (!name_ok || !match_file_type(de->d_name, false, sc->ftype))) {
            continue;
        }

        char child_abs[PATH_MAX], child_rel[PATH_MAX];
        int an = snprintf(child_abs, sizeof(child_abs), "%s/%s", abs_dir, de->d_name);
        int rn = (strcmp(rel_dir, "/") == 0)
            ? snprintf(child_rel, sizeof(child_rel), "/%s", de->d_name)
            : snprintf(child_rel, sizeof(child_rel), "%s/%s", rel_dir, de->d_name);
        if (an <= 0 || (size_t)an >= sizeof(child_abs) || rn <= 0 || (size_t)rn >= sizeof(child_rel)) continue;

        struct stat st;
        if (fstatat(dir_fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) continue;
        bool is_dir = S_ISDIR(st.st_mode);

        if (name_ok && match_file_type(de->d_name, is_dir, sc->ftype)) {
            char en[512], ep[1024], ed[1024], row[2800];
            json_escape(de->d_name, en, sizeof(en));
            json_escape(child_rel, ep, sizeof(ep));
            json_escape(rel_dir, ed, sizeof(ed));
            int n = snprintf(row, sizeof(row),
                "%s{\"name\":\"%s\",\"path\":\"%s\",\"dir\":\"%s\",\"type\":\"%s\",\"size\":%lld,\"mtime\":%lld}",
                sc->count ? "," : "", en, ep, ed, is_dir ? "dir" : "file",
                (long long)st.st_size, (long long)st.st_mtime);
            if (n > 0) {
                if (sc->len + (size_t)n + 64 >= sc->cap) {
                    sc->cap *= 2;
                    char *nb = realloc(sc->buf, sc->cap);
                    if (!nb) { sc->truncated = true; break; }
                    sc->buf = nb;
                }
                memcpy(sc->buf + sc->len, row, (size_t)n);
                sc->len += (size_t)n;
                sc->buf[sc->len] = '\0';
                sc->count++;
            }
        }
        if (is_dir && sc->recursive && sc->count < sc->limit) {
            search_walk(sc, child_abs, child_rel, depth + 1);
        }
    }
    closedir(d);
}

static void handle_files_search(int fd, const char *qs) {
    const char *root = files_pick_root(fd, qs, NULL);
    if (!root) return;
    char rel[PATH_MAX] = "/", q[128] = "", ftype[16] = "all", hid_s[8] = "0", rec_s[8] = "1", lim_s[16] = "200";
    (void)query_param(qs, "path", rel, sizeof(rel));
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "type", ftype, sizeof(ftype));
    (void)query_param(qs, "hidden", hid_s, sizeof(hid_s));
    (void)query_param(qs, "recursive", rec_s, sizeof(rec_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    if (!rel[0]) strcpy(rel, "/");

    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int lim = atoi(lim_s);
    if (lim <= 0 || lim > 300) lim = 200;

    search_ctx_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.q = q;
    sc.ftype = ftype;
    sc.show_hidden = (strcmp(hid_s, "1") == 0);
    sc.recursive = (strcmp(rec_s, "0") != 0);
    sc.limit = lim;
    sc.deadline_ms = mono_ms_now() + 2000ULL;
    sc.cap = 16384;
    sc.buf = malloc(sc.cap);
    if (!sc.buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }

    char ep[1024], eq[260];
    json_escape(rel, ep, sizeof(ep));
    json_escape(q, eq, sizeof(eq));
    sc.len = (size_t)snprintf(sc.buf, sc.cap, "{\"ok\":true,\"path\":\"%s\",\"q\":\"%s\",\"entries\":[", ep, eq);
    search_walk(&sc, full, rel, 0);
    sc.len += (size_t)snprintf(sc.buf + sc.len, sc.cap - sc.len, "],\"total\":%d,\"truncated\":%s}",
                               sc.count, sc.truncated ? "true" : "false");
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, sc.buf, sc.len);
    free(sc.buf);
}

typedef struct {
    uint64_t bytes;
    uint64_t files;
    uint64_t dirs;
    bool     truncated;
    uint64_t deadline_ms;
} du_ctx_t;

static void dir_usage_walk(du_ctx_t *du, const char *abs_dir, int depth) {
    if (depth > 20 || mono_ms_now() > du->deadline_ms) { du->truncated = true; return; }
    DIR *d = opendir(abs_dir);
    if (!d) return;
    int dir_fd = dirfd(d);
    struct dirent *de;
    unsigned ticks = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if ((++ticks & 63U) == 0 && mono_ms_now() > du->deadline_ms) { du->truncated = true; break; }
        if (de->d_type == DT_LNK) continue;
        struct stat st;
        if (fstatat(dir_fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            char child[PATH_MAX];
            int n = snprintf(child, sizeof(child), "%s/%s", abs_dir, de->d_name);
            if (n <= 0 || (size_t)n >= sizeof(child)) continue;
            du->dirs++;
            dir_usage_walk(du, child, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            du->files++;
            du->bytes += (uint64_t)st.st_size;
        }
    }
    closedir(d);
}

static void handle_files_stat(int fd, const char *qs) {
    const char *root = files_pick_root(fd, qs, NULL);
    if (!root) return;
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    struct stat st;
    if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    bool is_dir = S_ISDIR(st.st_mode);
    du_ctx_t du;
    memset(&du, 0, sizeof(du));
    if (is_dir) {
        du.deadline_ms = mono_ms_now() + 2000ULL;
        dir_usage_walk(&du, full, 0);
    } else {
        du.bytes = (uint64_t)st.st_size;
        du.files = 1;
    }
    const char *base = strrchr(rel, '/');
    base = (base && base[1]) ? base + 1 : rel;
    char en[512], ep[1024], out[2048];
    json_escape(base, en, sizeof(en));
    json_escape(rel, ep, sizeof(ep));
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"name\":\"%s\",\"path\":\"%s\",\"type\":\"%s\",\"size\":%llu,"
        "\"files\":%llu,\"dirs\":%llu,\"truncated\":%s,\"mtime\":%lld,\"mode\":\"%04o\"}",
        en, ep, is_dir ? "dir" : "file",
        (unsigned long long)du.bytes, (unsigned long long)du.files, (unsigned long long)du.dirs,
        du.truncated ? "true" : "false", (long long)st.st_mtime, (unsigned)(st.st_mode & 07777));
    send_json(fd, 200, "OK", out);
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

    /* Strict allowlist of non-secret configuration files (never includes wifi.conf, auth.hash, TLS/SSH private keys, samba/debrid/slsk/syncthing/music tokens, or kosync hashes) */
    char *argv[] = {
        "/bin/sh", "-c",
        "umask 077; stg=\"$2.dir\"; mkdir -p \"$stg\" || exit 1; "
        "trap 'rm -rf \"$stg\"' EXIT; "
        "printf 'KorraOS config backup (allowlist, secrets excluded)\\n' > \"$stg/MANIFEST.txt\"; "
        "for f in services.conf memory.conf power.conf pause-low time.conf firewall.conf import-history.jsonl "
        "tls/tls.conf ssh/ssh.conf ssh/authorized_keys books/books.conf books/progress.json "
        "photos/photos.conf knowledge/knowledge.conf knowledge/pins.json slsk/wishlist.conf; do "
        "src=\"$1/$f\"; "
        "if [ -f \"$src\" ] && [ ! -L \"$src\" ]; then "
        "d=\"$(dirname \"$f\")\"; [ \"$d\" != '.' ] && mkdir -p \"$stg/$d\"; "
        "cp -p \"$src\" \"$stg/$f\" 2>/dev/null || true; "
        "fi; done; "
        "tar -cf - -C \"$stg\" . 2>/dev/null | gzip -c > \"$2\"",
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

static void handle_system_ota(int fd, const char *qs, const char *hdrs, const uint8_t *init, size_t init_len, int64_t content_len) {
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
    char man_b64[1400] = "";
    char man_dec[1024] = "";
    size_t man_len = 0;
    if (extract_header_val(hdrs, "X-Korra-OTA-Manifest", man_b64, sizeof(man_b64)) && man_b64[0]) {
        man_len = web_b64_decode(man_b64, man_dec, sizeof(man_dec));
    }
    bool require_sig = (access("/usr/sbin/korra-ota-verify", X_OK) == 0 ||
                        access("/usr/sbin/korra-ota", X_OK) == 0);
    if (require_sig && man_len < 32) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"ota_manifest_required\"}");
        return;
    }
    char ota_dir[544], tmp[600], man_tmp[620] = "";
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
    if (man_len < 32) {
        unlink(tmp);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"ota_manifest_required\"}");
        return;
    }
    char out[512];
    int rc = -1;
    snprintf(man_tmp, sizeof(man_tmp), "%s.manifest", tmp);
    int mfd = open(man_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (mfd < 0 || write_all(mfd, man_dec, man_len) != (ssize_t)man_len) {
        if (mfd >= 0) close(mfd);
        unlink(tmp);
        unlink(man_tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"ota_manifest_write_failed\"}");
        return;
    }
    close(mfd);
    char *argv_sig[] = { "/usr/sbin/korra-ota", tmp, man_tmp, NULL };
    rc = run_exec_capture(argv_sig, out, sizeof(out));
    unlink(man_tmp);
    unlink(tmp);
    if (rc == 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"staged\":true}");
    } else {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"ota_verification_failed\"}");
    }
}

static void handle_firewall_status(int fd) {
    char *argv[] = { "/usr/sbin/korra-fw", "status", NULL };
    handle_exec_json(fd, argv,
        "{\"ok\":true,\"available\":false,\"enabled\":false,\"active\":false,\"policy\":\"UNKNOWN\",\"rules\":0,"
        "\"sta_allow_http\":true,\"sta_allow_https\":true,\"sta_allow_ssh\":true,\"sta_allow_smb\":true}");
}

static void handle_firewall_set(int fd, const char *body) {
    long en = -1, s_http = -1, s_https = -1, s_ssh = -1, s_smb = -1;
    (void)json_get_int(body, "enabled", &en);
    (void)json_get_int(body, "sta_allow_http", &s_http);
    (void)json_get_int(body, "sta_allow_https", &s_https);
    (void)json_get_int(body, "sta_allow_ssh", &s_ssh);
    (void)json_get_int(body, "sta_allow_smb", &s_smb);

    char a_en[24], a_http[24], a_https[24], a_ssh[24], a_smb[24];
    char *argv[10];
    int argc = 0;
    argv[argc++] = "/usr/sbin/korra-fw";
    argv[argc++] = "set";
    if (en == 0 || en == 1) { snprintf(a_en, sizeof(a_en), "enabled=%ld", en); argv[argc++] = a_en; }
    if (s_http == 0 || s_http == 1) { snprintf(a_http, sizeof(a_http), "sta_http=%ld", s_http); argv[argc++] = a_http; }
    if (s_https == 0 || s_https == 1) { snprintf(a_https, sizeof(a_https), "sta_https=%ld", s_https); argv[argc++] = a_https; }
    if (s_ssh == 0 || s_ssh == 1) { snprintf(a_ssh, sizeof(a_ssh), "sta_ssh=%ld", s_ssh); argv[argc++] = a_ssh; }
    if (s_smb == 0 || s_smb == 1) { snprintf(a_smb, sizeof(a_smb), "sta_smb=%ld", s_smb); argv[argc++] = a_smb; }
    argv[argc] = NULL;
    if (argc <= 2) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"no_valid_fields\"}");
        return;
    }
    handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"firewall_unavailable\"}");
}

static void handle_storage_fsck(int fd, const char *body) {
    char action[32] = "";
    if (!json_get_str(body, "action", action, sizeof(action))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_action\"}");
        return;
    }
    if (strcmp(action, "run_quick") == 0) {
        char *argv[] = { "/usr/sbin/korra-fsck", "run-data", "quick", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"fsck_failed\"}");
    } else if (strcmp(action, "run_full") == 0) {
        char *argv[] = { "/usr/sbin/korra-fsck", "run-data", "full", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"fsck_failed\"}");
    } else if (strcmp(action, "schedule") == 0) {
        char *argv[] = { "/usr/sbin/korra-fsck", "schedule", "1", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"fsck_failed\"}");
    } else if (strcmp(action, "unschedule") == 0) {
        char *argv[] = { "/usr/sbin/korra-fsck", "schedule", "0", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"fsck_failed\"}");
    } else if (strcmp(action, "config") == 0) {
        long en = 1;
        (void)json_get_int(body, "auto_enabled", &en);
        char *argv[] = { "/usr/sbin/korra-fsck", "config", en ? "1" : "0", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"fsck_failed\"}");
    } else {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_action\"}");
    }
}

static void touch_web_activity(void) {
    static time_t last_touch = 0;
    time_t now = time(NULL);
    if (now - last_touch < 10 && now >= last_touch) return;
    last_touch = now;
    int fd = open("/run/korra-web-activity", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd >= 0) close(fd);
}

static void handle_system_time_post(int fd, const char *body) {
    char action[32] = "";
    if (!json_get_str(body, "action", action, sizeof(action))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_action\"}");
        return;
    }
    if (strcmp(action, "sync") == 0) {
        char *argv[] = { "/usr/sbin/korra-timesync", "sync", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"sync_failed\"}");
        return;
    }
    if (strcmp(action, "config") == 0) {
        char tz_name[64] = "UTC", tz_posix[64] = "UTC0", ntp_srv[128] = "pool.ntp.org";
        long ntp_en = 1;
        (void)json_get_str(body, "tz_name", tz_name, sizeof(tz_name));
        (void)json_get_str(body, "tz_posix", tz_posix, sizeof(tz_posix));
        (void)json_get_str(body, "ntp_server", ntp_srv, sizeof(ntp_srv));
        (void)json_get_int(body, "ntp_enabled", &ntp_en);
        char *argv[] = { "/usr/sbin/korra-timesync", "config", tz_name, tz_posix, ntp_srv, ntp_en ? "1" : "0", NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"time_config_failed\"}");
        tzset();
        return;
    }
    if (strcmp(action, "set_browser") == 0) {
        long epoch = 0;
        char tz_name[64] = "", tz_posix[64] = "";
        if (!json_get_int(body, "epoch", &epoch) || epoch < 1704067200L) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_epoch\"}");
            return;
        }
        (void)json_get_str(body, "tz_name", tz_name, sizeof(tz_name));
        (void)json_get_str(body, "tz_posix", tz_posix, sizeof(tz_posix));
        char ep_s[32];
        snprintf(ep_s, sizeof(ep_s), "%ld", epoch);
        char *argv[] = { "/usr/sbin/korra-timesync", "set-epoch", ep_s,
                         tz_name[0] ? tz_name : NULL, tz_posix[0] ? tz_posix : NULL, NULL };
        handle_exec_json(fd, argv, "{\"ok\":false,\"error\":\"set_epoch_failed\"}");
        tzset();
        return;
    }
    send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"unknown_action\"}");
}

static void handle_idle_poweroff(int fd, const char *body) {
    long minutes = -1;
    if (!json_get_int(body, "minutes", &minutes) ||
        !(minutes == 0 || (minutes >= 5 && minutes <= 720))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_minutes\"}");
        return;
    }
    char cmd[64], resp[256] = "";
    snprintf(cmd, sizeof(cmd), "idle_poweroff %ld\n", minutes);
    if (!send_hwd_cmd(cmd, resp, sizeof(resp)) || strstr(resp, "\"ok\":true") == NULL) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"hwd_failed\"}");
        return;
    }
    char hw[1024] = "{}";
    read_file_str("/run/korra-hwd.json", hw, sizeof(hw), "{}");
    if (hw[0] != '{') snprintf(hw, sizeof(hw), "{}");
    char out[1280];
    snprintf(out, sizeof(out), "{\"ok\":true,\"minutes\":%ld,\"hardware\":%s}", minutes, hw);
    send_json(fd, 200, "OK", out);
}

static void handle_battery_protect(int fd, const char *body) {
    long mode = -1;
    if (!json_get_int(body, "mode", &mode) ||
        !(mode == 0 || mode == 1 || mode == 2 || (mode >= 50 && mode <= 99))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_mode\"}");
        return;
    }
    char cmd[64], resp[256] = "";
    snprintf(cmd, sizeof(cmd), "bat_protect %ld\n", mode);
    if (!send_hwd_cmd(cmd, resp, sizeof(resp)) || strstr(resp, "\"ok\":true") == NULL) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"hwd_failed\"}");
        return;
    }
    usleep(180000); /* allow STM32F0 to reply with RX 0x21 and update /run/korra-hwd.json */
    char hw[768] = "{}";
    read_file_str("/run/korra-hwd.json", hw, sizeof(hw), "{}");
    if (hw[0] != '{') snprintf(hw, sizeof(hw), "{}");
    char out[1024];
    snprintf(out, sizeof(out), "{\"ok\":true,\"mode\":%ld,\"hardware\":%s}", mode, hw);
    send_json(fd, 200, "OK", out);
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
    if (strcmp(ext, ".ico") == 0)  return "image/x-icon";
    if (strcmp(ext, ".json") == 0) return "application/json; charset=utf-8";
    if (strcmp(ext, ".png") == 0)  return "image/png";
    if (strcmp(ext, ".pbf") == 0)  return "application/x-protobuf";
    if (strcmp(ext, ".woff2") == 0) return "font/woff2";
    if (strcmp(ext, ".wasm") == 0)  return "application/wasm";
    if (strcmp(ext, ".pmtiles") == 0) return "application/octet-stream";
    return "application/octet-stream";
}

static bool header_contains_ci(const char *hdrs, const char *name, const char *needle) {
    if (!hdrs || !name || !needle || !needle[0]) return false;
    char pat[80];
    snprintf(pat, sizeof(pat), "\r\n%s:", name);
    const char *p = strcasestr(hdrs, pat);
    if (!p) return false;
    p += strlen(pat);
    const char *eol = strstr(p, "\r\n");
    size_t vlen = eol ? (size_t)(eol - p) : strlen(p);
    if (vlen == 0) return false;
    char val[512];
    if (vlen >= sizeof(val)) vlen = sizeof(val) - 1;
    memcpy(val, p, vlen);
    val[vlen] = '\0';
    return strcasestr(val, needle) != NULL;
}

static bool is_compressible_static(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return false;
    return (strcmp(ext, ".html") == 0 || strcmp(ext, ".css") == 0 ||
            strcmp(ext, ".js") == 0 || strcmp(ext, ".svg") == 0 ||
            strcmp(ext, ".json") == 0 || strcmp(ext, ".wasm") == 0);
}

static bool gzip_compress_buf_level(const void *in, size_t in_len, int level, uint8_t **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return false;
    uLong bound = deflateBound(&zs, (uLong)in_len) + 32;
    uint8_t *buf = malloc((size_t)bound);
    if (!buf) { deflateEnd(&zs); return false; }
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)in_len;
    zs.next_out = buf;
    zs.avail_out = (uInt)bound;
    int rc = deflate(&zs, Z_FINISH);
    size_t got = (size_t)zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END || got == 0 || got >= in_len) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_len = got;
    return true;
}

typedef struct {
    char     full[PATH_MAX];
    time_t   mtime_s;
    off_t    raw_size;
    char     etag_gz[64];
    uint8_t *gz_data;
    size_t   gz_len;
} static_gz_slot_t;

#define STATIC_GZ_CACHE_SLOTS 8
static static_gz_slot_t g_static_gz_cache[STATIC_GZ_CACHE_SLOTS];
static int g_static_gz_next = 0;

static static_gz_slot_t *static_gz_lookup(const char *full, const struct stat *st) {
    for (int i = 0; i < STATIC_GZ_CACHE_SLOTS; i++) {
        static_gz_slot_t *s = &g_static_gz_cache[i];
        if (s->gz_data && s->mtime_s == st->st_mtime && s->raw_size == st->st_size &&
            strcmp(s->full, full) == 0) {
            return s;
        }
    }
    return NULL;
}

static static_gz_slot_t *static_gz_store(const char *full, const struct stat *st,
                                         const char *etag_gz, uint8_t *gz_data, size_t gz_len) {
    int slot = -1;
    for (int i = 0; i < STATIC_GZ_CACHE_SLOTS; i++) {
        if (!g_static_gz_cache[i].gz_data || strcmp(g_static_gz_cache[i].full, full) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = g_static_gz_next % STATIC_GZ_CACHE_SLOTS;
        g_static_gz_next = (g_static_gz_next + 1) % STATIC_GZ_CACHE_SLOTS;
    }
    static_gz_slot_t *s = &g_static_gz_cache[slot];
    free(s->gz_data);
    memset(s, 0, sizeof(*s));
    snprintf(s->full, sizeof(s->full), "%s", full);
    s->mtime_s = st->st_mtime;
    s->raw_size = st->st_size;
    snprintf(s->etag_gz, sizeof(s->etag_gz), "%s", etag_gz);
    s->gz_data = gz_data;
    s->gz_len = gz_len;
    return s;
}

static void serve_static(int fd, const char *url_path, const char *hdrs) {
    const char *rel = (strcmp(url_path, "/") == 0) ? "index.html" : url_path;
    char full[PATH_MAX];
    if (!resolve_jailed_path(g_web_root, rel, full, sizeof(full), false)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 4 * 1024 * 1024) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    bool want_gz = is_compressible_static(full) && st.st_size >= 512 &&
                   header_contains_ci(hdrs, "Accept-Encoding", "gzip");
    char etag[64];
    snprintf(etag, sizeof(etag), "\"%llx-%llx%s\"",
             (unsigned long long)st.st_mtime, (unsigned long long)st.st_size,
             want_gz ? "-gz" : "");
    if (header_contains_ci(hdrs, "If-None-Match", etag)) {
        char extra[256];
        snprintf(extra, sizeof(extra),
                 "ETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n", etag);
        send_http(fd, 304, "Not Modified", mime_for(full), extra, NULL, 0);
        return;
    }
    if (st.st_size == 0) {
        char extra[256];
        snprintf(extra, sizeof(extra),
                 "ETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n", etag);
        send_http(fd, 200, "OK", mime_for(full), extra, "", 0);
        return;
    }

    /* Fast path: serve small hot gzipped Web UI assets (index.html, app.css, kdbx.js) from RAM,
     * and stream large lazy bundles (app.js, pdf.worker, maplibre) directly from build-time .gz
     * without pinning ~900 KiB permanently in korra-webd private heap. */
    if (want_gz && st.st_size <= 2 * 1024 * 1024) {
        static_gz_slot_t *hit = static_gz_lookup(full, &st);
        if (hit) {
            char extra[300];
            snprintf(extra, sizeof(extra),
                     "Content-Encoding: gzip\r\nETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n",
                     hit->etag_gz);
            send_http(fd, 200, "OK", mime_for(full), extra, hit->gz_data, hit->gz_len);
            return;
        }
        char gz_path[PATH_MAX + 8];
        int gn = snprintf(gz_path, sizeof(gz_path), "%s.gz", full);
        struct stat gz_st;
        if (gn > 0 && (size_t)gn < sizeof(gz_path) &&
            lstat(gz_path, &gz_st) == 0 && S_ISREG(gz_st.st_mode) &&
            gz_st.st_mtime >= st.st_mtime && gz_st.st_size > 0 && gz_st.st_size < st.st_size) {
            int gfd = open(gz_path, O_RDONLY | O_NOFOLLOW);
            if (gfd >= 0) {
                uint8_t *gbuf = malloc((size_t)gz_st.st_size);
                if (gbuf) {
                    ssize_t nr = read(gfd, gbuf, (size_t)gz_st.st_size);
                    close(gfd);
                    gfd = -1;
                    if (nr == gz_st.st_size) {
                        char extra[300];
                        snprintf(extra, sizeof(extra),
                                 "Content-Encoding: gzip\r\nETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n",
                                 etag);
                        if (gz_st.st_size <= 49152) {
                            hit = static_gz_store(full, &st, etag, gbuf, (size_t)nr);
                            send_http(fd, 200, "OK", mime_for(full), extra, hit->gz_data, hit->gz_len);
                        } else {
                            send_http(fd, 200, "OK", mime_for(full), extra, gbuf, (size_t)nr);
                            free(gbuf);
                        }
                        return;
                    }
                    free(gbuf);
                }
                if (gfd >= 0) close(gfd);
            }
        }
    }

    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) { send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10); return; }
    char *data = malloc((size_t)st.st_size);
    if (!data) { close(ffd); send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4); return; }
    ssize_t n = read(ffd, data, (size_t)st.st_size);
    close(ffd);
    if (n >= 0) {
        uint8_t *gz = NULL;
        size_t gz_len = 0;
        if (want_gz && gzip_compress_buf_level(data, (size_t)n,
                (st.st_size <= 2 * 1024 * 1024) ? Z_BEST_COMPRESSION : Z_BEST_SPEED, &gz, &gz_len)) {
            char extra[300];
            snprintf(extra, sizeof(extra),
                     "Content-Encoding: gzip\r\nETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n",
                     etag);
            send_http(fd, 200, "OK", mime_for(full), extra, gz, gz_len);
            if (st.st_size <= 98304 && gz_len <= 49152) {
                (void)static_gz_store(full, &st, etag, gz, gz_len);
            } else {
                free(gz);
            }
        } else {
            char plain_etag[64], extra[256];
            snprintf(plain_etag, sizeof(plain_etag), "\"%llx-%llx\"",
                     (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);
            snprintf(extra, sizeof(extra),
                     "ETag: %s\r\nCache-Control: no-cache\r\nVary: Accept-Encoding\r\n",
                     plain_etag);
            send_http(fd, 200, "OK", mime_for(full), extra, data, (size_t)n);
        }
    }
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

static FILE *fopen_nofollow_reg(const char *path) {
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

static void web_slsk_cfg_load(web_slsk_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->server, sizeof(c->server), "vps.slsknet.org");
    c->port = 2271;
    c->listen_port = 50300;
    snprintf(c->share_dir, sizeof(c->share_dir), "%.220s/Music", g_data_root);
    snprintf(c->download_dir, sizeof(c->download_dir), "%.220s/Downloads/Soulseek", g_data_root);
    snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.255s/.incomplete", c->download_dir);
    c->upload_slots = 2;
    c->pause_on_battery = 1;
    c->upnp = 0;

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/slsk/slsk.conf", g_cfg_dir);
    FILE *f = fopen_nofollow_reg(path);
    if (!f) return;
    char line[4352];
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

static bool debrid_dest_allowed(const char *dir);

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
    while (connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        if (errno == EINTR && g_running) continue;
        close(sfd);
        return false;
    }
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
        if (n < 0 && errno == EINTR && g_running) continue;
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
        !debrid_dest_allowed(c.share_dir) || !debrid_dest_allowed(c.download_dir) ||
        !debrid_dest_allowed(c.incomplete_dir)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_slsk_config\"}");
        return;
    }

    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/slsk", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    chown_to_korra_user(dir);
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
    chown_to_korra_user(path);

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
        if (tfd >= 0) { close(tfd); rename(tmp, path); chmod(path, 0600); chown_to_korra_user(path); }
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
    chown_to_korra_user(dir);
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

/* ---- Debrid API (/api/debrid/...) ---- */

typedef struct {
    const char *id;
    const char *name;
    const char *cfg_key;
    const char *json_key;
    const char *clear_key;
    bool        torrent;
    bool        magnet;
    bool        nzb;
} web_debrid_prov_t;

static const web_debrid_prov_t g_web_debrid_provs[8] = {
    { "torbox",     "TorBox",      "DEBRID_KEY_TORBOX",     "key_torbox",     "clear_torbox",     true, true, true  },
    { "realdebrid", "Real-Debrid", "DEBRID_KEY_REALDEBRID", "key_realdebrid", "clear_realdebrid", true, true, false },
    { "alldebrid",  "AllDebrid",   "DEBRID_KEY_ALLDEBRID",  "key_alldebrid",  "clear_alldebrid",  true, true, false },
    { "premiumize", "Premiumize",  "DEBRID_KEY_PREMIUMIZE", "key_premiumize", "clear_premiumize", true, true, true  },
    { "debridlink", "Debrid-Link", "DEBRID_KEY_DEBRIDLINK", "key_debridlink", "clear_debridlink", true, true, false },
    { "offcloud",   "Offcloud",    "DEBRID_KEY_OFFCLOUD",   "key_offcloud",   "clear_offcloud",   true, true, true  },
    { "easydebrid", "EasyDebrid",  "DEBRID_KEY_EASYDEBRID", "key_easydebrid", "clear_easydebrid", true, true, false },
    { "putio",      "Put.io",      "DEBRID_KEY_PUTIO",      "key_putio",      "clear_putio",      true, true, false },
};

typedef struct {
    char active[32];
    char download_dir[256];
    char incomplete_dir[300];
    int  incomplete_explicit;
    int  pause_on_battery;
    char keys[8][256];
    char search_indexers[16384]; /* id|name|protocol|type|url|key ; ... */

} web_debrid_cfg_t;

static int web_debrid_find_prov(const char *id) {
    if (!id || !id[0]) return -1;
    for (int i = 0; i < 8; i++) {
        if (strcasecmp(id, g_web_debrid_provs[i].id) == 0) return i;
    }
    return -1;
}

static void web_debrid_cfg_load(web_debrid_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->active, sizeof(c->active), "torbox");
    snprintf(c->download_dir, sizeof(c->download_dir), "%.220s/Downloads/Debrid", g_data_root);
    snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.255s/.incomplete", c->download_dir);
    c->pause_on_battery = 1;

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/debrid/debrid.conf", g_cfg_dir);
    FILE *f = fopen_nofollow_reg(path);
    if (!f) return;
    char line[20480];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "DEBRID_ACTIVE") == 0 && web_debrid_find_prov(v) >= 0) {
            snprintf(c->active, sizeof(c->active), "%.31s", v);
        } else if (strcmp(k, "DEBRID_DOWNLOAD_DIR") == 0 && v[0] == '/') {
            snprintf(c->download_dir, sizeof(c->download_dir), "%.255s", v);
        } else if (strcmp(k, "DEBRID_INCOMPLETE_DIR") == 0 && v[0] == '/') {
            snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.299s", v);
            c->incomplete_explicit = 1;
        } else if (strcmp(k, "DEBRID_PAUSE_ON_BATTERY") == 0) {
            c->pause_on_battery = atoi(v) ? 1 : 0;
        } else if (strcmp(k, "DEBRID_SEARCH_INDEXERS") == 0) {
            snprintf(c->search_indexers, sizeof(c->search_indexers), "%.16383s", v);

        } else {
            for (int i = 0; i < 8; i++) {
                if (strcmp(k, g_web_debrid_provs[i].cfg_key) == 0) {
                    snprintf(c->keys[i], sizeof(c->keys[i]), "%.255s", v);
                    break;
                }
            }
        }
    }
    fclose(f);
    if (!c->incomplete_explicit)
        snprintf(c->incomplete_dir, sizeof(c->incomplete_dir), "%.255s/.incomplete", c->download_dir);
}

static bool debrid_dest_allowed(const char *dir) {
    if (!dir || dir[0] != '/' || !slsk_str_safe(dir, true)) return false;
    if (strchr(dir, '\t') != NULL || strstr(dir, "//") != NULL) return false;
    size_t rlen = strlen(g_data_root);
    while (rlen > 1 && g_data_root[rlen - 1] == '/') rlen--;
    if (strncmp(dir, g_data_root, rlen) != 0) return false;
    if (dir[rlen] != '\0' && dir[rlen] != '/') return false;
    const char *rel = dir + rlen;
    while (*rel == '/') rel++;
    if ((strncmp(rel, ".korraos", 8) == 0 && (rel[8] == '\0' || rel[8] == '/')) ||
        (strncmp(rel, ".korra-vault", 12) == 0 && (rel[12] == '\0' || rel[12] == '/')) ||
        (strncmp(rel, TRASH_STORE, 12) == 0 && (rel[12] == '\0' || rel[12] == '/')) ||
        (strncmp(rel, ".korra-syncthing", 16) == 0 && (rel[16] == '\0' || rel[16] == '/'))) {
        return false;
    }
    char rp_root[PATH_MAX];
    if (realpath(g_data_root, rp_root)) {
        size_t prl = strlen(rp_root);
        while (prl > 1 && rp_root[prl - 1] == '/') rp_root[--prl] = '\0';
        char probe[PATH_MAX];
        if (strlen(dir) >= sizeof(probe)) return false;
        snprintf(probe, sizeof(probe), "%s", dir);
        size_t plen = strlen(probe);
        while (plen > 1 && probe[plen - 1] == '/') probe[--plen] = '\0';
        while (probe[0] == '/' && strlen(probe) >= rlen) {
            struct stat lst;
            if (lstat(probe, &lst) == 0) {
                if (S_ISLNK(lst.st_mode)) return false;
                char rp_anc[PATH_MAX];
                if (!realpath(probe, rp_anc)) return false;
                if (strncmp(rp_anc, rp_root, prl) != 0 ||
                    (rp_anc[prl] != '\0' && rp_anc[prl] != '/')) return false;
                break;
            }
            char *sl = strrchr(probe, '/');
            if (!sl || sl == probe) break;
            *sl = '\0';
        }
    }
    return true;
}

static bool debrid_ipc_query(const char *cmd, int timeout_sec, char **out_buf, size_t *out_len) {
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return false;
    struct timeval tv = { timeout_sec > 0 ? timeout_sec : 4, 0 };
    setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", g_debrid_sock);
    while (connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        if (errno == EINTR && g_running) continue;
        close(sfd);
        return false;
    }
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
        if (n < 0 && errno == EINTR && g_running) continue;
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

static void handle_debrid_proxy_simple(int fd, const char *cmd, int timeout_sec, const char *offline_json) {
    char *resp = NULL;
    size_t rlen = 0;
    if (debrid_ipc_query(cmd, timeout_sec, &resp, &rlen)) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
    } else {
        send_json(fd, 200, "OK", offline_json);
    }
}


static int web_debrid_ix_json(const char *line, char *out, size_t osz);

/* Private search IPC. Never return the request or upstream response to a probe. */
static void url_encode_str(const char *in, char *out, size_t osz);
static void handle_debrid_search(int fd, const char *qs, const char *probe) {
    char q[400] = "", t[16] = "search", tv[16] = "", key[96] = "";
    if (!query_param(qs, "q", q, sizeof(q)) || !q[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_q\"}");
        return;
    }
    if (query_param(qs, "t", tv, sizeof(tv)) && tv[0]) {
        if (strcmp(tv, "search") && strcmp(tv, "tvsearch") && strcmp(tv, "movie") && strcmp(tv, "music") && strcmp(tv, "book"))
            tv[0] = 0;
        snprintf(t, sizeof(t), "%.15s", tv[0] ? tv : "search");
    }

    char kpath[600];
    snprintf(kpath, sizeof(kpath), "%s/debrid/debrid.conf.search.key", g_cfg_dir);
    int kfd = open(kpath, O_RDONLY | O_NOFOLLOW);
    if (kfd >= 0) {
        ssize_t n = read(kfd, key, sizeof(key) - 1);
        close(kfd);
        if (n > 0) { key[n] = 0; key[strcspn(key, "\r\n")] = 0; }
    }


    char eq[1200], et[32], ek[192];
    url_encode_str(q, eq, sizeof(eq));
    url_encode_str(t, et, sizeof(et));
    url_encode_str(key, ek, sizeof(ek));
    if (!key[0]) {
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"search_disabled\"}");
        return;
    }
    /* Forward only search parameters; never accept credentials or raw query fragments. */
    static const char *const fields[] = {"indexer", "protocol", "cat", "minsize", "maxsize", "minseeds", "quality", "sort"};
    char filters[640] = "";
    size_t used = 0;
    for (size_t i = 0; i < sizeof(fields)/sizeof(*fields); i++) {
        char value[64];
        if (!query_param(qs, fields[i], value, sizeof(value)) || !value[0]) continue;
        if (strlen(value) > 47 || strspn(value, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(value)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_filter\"}");
            return;
        }
        used += (size_t)snprintf(filters + used, sizeof(filters) - used, "&%s=%s", fields[i], value);
        if (used >= sizeof(filters)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"filters_too_long\"}");
            return;
        }
    }
    char req[3200];
    int rl = snprintf(req, sizeof(req),
        "GET /api/v1/search?t=%s&q=%s%s&limit=100&apikey=%s HTTP/1.0\r\nHost: local\r\n%s%sConnection: close\r\n\r\n",
        et, eq, filters, ek, probe ? probe : "", probe ? "\r\n" : "");
    if (rl <= 0 || (size_t)rl >= sizeof(req)) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"query_too_long\"}"); return; }

    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    if (snprintf(sa.sun_path, sizeof(sa.sun_path), "%s/debrid/debrid.conf.sock", g_cfg_dir) >= (int)sizeof(sa.sun_path)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"bad_socket_path\"}");
        return;
    }

    bool in_worker = false;
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        g_client_conn.keep_alive = false;
        in_worker = true;
    }

    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) {
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"search_unavailable\"}");
        goto search_done;
    }
    struct timeval tv2 = { 90, 0 };
    setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv2, sizeof(tv2));
    setsockopt(sfd, SOL_SOCKET, SO_SNDTIMEO, &tv2, sizeof(tv2));
    while (connect(sfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        if (errno == EINTR && g_running) continue;
        close(sfd);
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"daemon_not_running\"}");
        goto search_done;
    }
    if (write_all(sfd, req, (size_t)rl) != rl) {
        close(sfd);
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"search_unavailable\"}");
        goto search_done;
    }
    size_t cap = 128 * 1024, len = 0;
    char *buf = malloc(cap);
    while (buf) {
        if (len + 4096 > cap) {
            if (cap >= 2 * 1024 * 1024) break;
            char *nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb; cap *= 2;
        }
        ssize_t n = read(sfd, buf + len, cap - len - 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        len += (size_t)n;
    }
    close(sfd);
    if (!buf || len == 0) {
        free(buf);
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"search_unavailable\"}");
        goto search_done;
    }
    buf[len] = 0;
    char *body = strstr(buf, "\r\n\r\n");
    int code = 200;
    if (!body) {
        free(buf);
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"bad_search_response\"}");
        goto search_done;
    }
    if (sscanf(buf, "HTTP/%*f %d", &code) != 1 && sscanf(buf, "HTTP/%*d.%*d %d", &code) != 1) code = 200;
    if (code < 200 || code > 599) code = 200;
    *body = 0;
    body += 4;
    size_t blen = len - (size_t)(body - buf);
    send_http(fd, code, code == 200 ? "OK" : "Error", probe ? "application/json" : "application/xml; charset=utf-8", NULL, body, blen);
    free(buf);

search_done:
    if (in_worker) {
#ifdef KORRA_TLS
        if (g_client_conn.is_tls && g_client_conn.tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
}

static void handle_debrid_status(int fd) {
    char *resp = NULL;
    size_t rlen = 0;
    if (debrid_ipc_query("status\n", 4, &resp, &rlen)) {
        web_debrid_cfg_t sc;
        web_debrid_cfg_load(&sc);
        char sj[65536];
        if (web_debrid_ix_json(sc.search_indexers, sj, sizeof(sj)) > 0 && rlen >= 2) {
            size_t body = rlen;
            while (body > 0 && (resp[body-1] == ' ' || resp[body-1] == '\n' || resp[body-1] == '\r')) body--;
            if (body > 0 && resp[body-1] == '}') {
                char *nb = malloc(rlen + strlen(sj) + 4);
                if (nb) {
                    size_t cut = body - 1;
                    memcpy(nb, resp, cut);
                    nb[cut] = 0;
                    if (cut > 1 && nb[cut-1] != '{') strcat(nb, ",");
                    strcat(nb, sj);
                    strcat(nb, "}");
                    free(resp);
                    resp = nb; rlen = strlen(nb);
                }
            }
        }
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
        return;
    }
    web_debrid_cfg_t c;
    web_debrid_cfg_load(&c);
    char edl[540], einc[620], out[65536];
    json_escape(c.download_dir, edl, sizeof(edl));
    json_escape(c.incomplete_dir, einc, sizeof(einc));
    int pos = snprintf(out, sizeof(out),
        "{\"ok\":true,\"online\":false,\"active\":\"%s\",\"download_dir\":\"%s\",\"incomplete_dir\":\"%s\","
        "\"pause_on_battery\":%s,\"active_tasks\":0,\"rss_kb\":0,\"providers\":[",
        c.active, edl, einc, c.pause_on_battery ? "true" : "false");
    for (int i = 0; i < 8 && pos > 0 && (size_t)pos + 200 < sizeof(out); i++) {
        pos += snprintf(out + pos, sizeof(out) - (size_t)pos,
            "%s{\"id\":\"%s\",\"name\":\"%s\",\"torrent\":%s,\"magnet\":%s,\"nzb\":%s,\"has_key\":%s}",
            i ? "," : "", g_web_debrid_provs[i].id, g_web_debrid_provs[i].name,
            g_web_debrid_provs[i].torrent ? "true" : "false",
            g_web_debrid_provs[i].magnet ? "true" : "false",
            g_web_debrid_provs[i].nzb ? "true" : "false",
            c.keys[i][0] ? "true" : "false");
    }
    char sj[65536];
    int sl = web_debrid_ix_json(c.search_indexers, sj, sizeof(sj));
    if (pos > 0 && (size_t)pos + 4 < sizeof(out)) {
        out[pos++] = ']';
        out[pos] = 0;
    }
    if (sl > 0 && pos > 0 && (size_t)pos + (size_t)sl + 3 < sizeof(out)) {
        out[pos++] = ','; memcpy(out + pos, sj, (size_t)sl); pos += sl; out[pos++] = '}'; out[pos] = 0;
    } else if (pos > 0 && (size_t)pos + 2 < sizeof(out))
        pos += snprintf(out + pos, sizeof(out) - (size_t)pos, "}");
    send_json(fd, 200, "OK", out);
}

/* ---- indexer search settings ---- */
static bool web_debrid_ix_field_ok(const char *v, bool no_ws) {
    for (const char *c = v; *c; c++) {
        unsigned char u = (unsigned char)*c;
        if (u < 0x20 || *c == '|' || *c == ';' || *c == '=' ) return false;
        if (no_ws && (u == ' ' || u == '\t' || u == '\r' || u == '\n')) return false;
    }
    return true;
}

static bool web_debrid_ix_id_ok(const char *v) {
    if (!v[0] || strlen(v) > 47) return false;
    for (const char *c = v; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '_' && *c != '-') return false;
    return true;
}

/* parse one "id|name|protocol|type|url|key" record; returns false if malformed */
static bool web_debrid_ix_split(char *rec, char *id, size_t idsz, char *nm, size_t nmsz,
                               char *proto, size_t psz, char *typ, size_t tsz,
                               char *url, size_t usz, char *key, size_t ksz) {
    char *f[6] = {0};
    int nf = 0;
    for (char *c = rec; *c && nf < 6; ) {
        char *bar = strchr(c, '|');
        if (bar && nf == 5) return false;
        if (bar) *bar = 0;
        f[nf++] = c;
        if (!bar) break;
        c = bar + 1;
    }
    if (nf < 5 || !*f[1] || strlen(f[0]) >= idsz || strlen(f[1]) >= nmsz ||
        strlen(f[2]) >= psz || strlen(f[3]) >= tsz || strlen(f[4]) >= usz ||
        (f[5] && strlen(f[5]) >= ksz)) return false;
    snprintf(id, idsz, "%.47s", f[0]); snprintf(nm, nmsz, "%.95s", f[1]);
    snprintf(proto, psz, "%.15s", f[2]); snprintf(typ, tsz, "%.15s", f[3]);
    snprintf(url, usz, "%.511s", f[4]); snprintf(key, ksz, "%.255s", f[5] ? f[5] : "");
    bool url_ok = !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8);
    if (!strcmp(typ, "jacred") && *key) return false;
    if (!strcmp(typ, "jacred") && strcmp(url, "https://jacred.su/database/latest.tar.zst")) {
        const char prefix[] = "https://docs.jacred.stream/trackers/";
        if (strncmp(url, prefix, sizeof(prefix)-1)) return false;
        const char *slug = url + sizeof(prefix)-1;
        if (!*slug || strlen(slug)>32 || slug[strspn(slug,"abcdefghijklmnopqrstuvwxyz0123456789")]) return false;
    }
    if (!web_debrid_ix_id_ok(id) || !web_debrid_ix_field_ok(nm, false) ||
        (strcmp(proto, "torrent") && strcmp(proto, "usenet")) ||
        (strcmp(typ, "torznab") && strcmp(typ, "newznab") && strcmp(typ, "apibay") &&
         strcmp(typ, "yts") && strcmp(typ, "nyaa") && strcmp(typ, "rutor") &&
         strcmp(typ, "rutracker") && strcmp(typ, "jacred") &&
         strcmp(typ, "knaben") && strcmp(typ, "torrentscsv") &&
         strcmp(typ, "therarbg")) ||
        (!strcmp(typ, "rutracker") && (strcmp(url, "https://disk.yandex.ru/d/EPd4aUMWzv2aSQ") || *key)) ||
        (!strcmp(proto, "usenet") != !strcmp(typ, "newznab")) ||
        !url_ok || !strcspn(strstr(url, "://") + 3, "/:?#") || strpbrk(url, "@?#\\\"") ||
        !web_debrid_ix_field_ok(url, true) ||
        !web_debrid_ix_field_ok(key, true)) return false;
    return true;
}

/* find stored key for indexer id in an existing indexers line; empty = none */
static void web_debrid_ix_stored_key(const char *line, const char *id, const char *endpoint, char *key, size_t ksz) {
    key[0] = 0;
    if (!line[0]) return;
    char tmp[16384];
    snprintf(tmp, sizeof(tmp), "%.16383s", line);
    char *save = NULL;
    for (char *tok = strtok_r(tmp, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
        char tid[48], nm[96], proto[16], typ[16], url[512], tk[256];
        if (!web_debrid_ix_split(tok, tid, sizeof(tid), nm, sizeof(nm), proto, sizeof(proto),
                                 typ, sizeof(typ), url, sizeof(url), tk, sizeof(tk))) continue;
        if (!strcmp(tid, id) && !strcmp(url, endpoint)) { snprintf(key, ksz, "%.255s", tk); return; }
    }
}

/* Probe drafts and saved entries identically. Only reuse keys on the original endpoint. */
static void handle_debrid_ix_test(int fd, const char *body) {
    char raw[1024], id[48], name[96], proto[16], type[16], url[512], key[256];
    if (!json_get_str(body, "indexer", raw, sizeof(raw)) ||
        !web_debrid_ix_split(raw, id, sizeof(id), name, sizeof(name), proto, sizeof(proto),
                             type, sizeof(type), url, sizeof(url), key, sizeof(key))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_indexer\"}");
        return;
    }
    if (!key[0]) {
        web_debrid_cfg_t c;
        web_debrid_cfg_load(&c);
        web_debrid_ix_stored_key(c.search_indexers, id, url, key, sizeof(key));
    }
    char header[840];
    snprintf(header, sizeof(header), "X-Korra-Probe: %s|%s|%s", type, url, key);
    handle_debrid_search(fd, "q=ubuntu", header);
}

/* JSON fragment for the settings/status UI: keys are never exposed */
static int web_debrid_ix_json(const char *line, char *out, size_t osz) {
    int pos = snprintf(out, osz, "\"search\":{\"indexers\":[");
    char tmp[16384];
    snprintf(tmp, sizeof(tmp), "%.16383s", line);
    char *save = NULL; int first = 1;
    for (char *tok = strtok_r(tmp, ";", &save); tok && pos > 0 && (size_t)pos + 400 < osz; tok = strtok_r(NULL, ";", &save)) {
        char tid[48], nm[96], proto[16], typ[16], url[512], tk[256];
        if (!web_debrid_ix_split(tok, tid, sizeof(tid), nm, sizeof(nm), proto, sizeof(proto),
                                 typ, sizeof(typ), url, sizeof(url), tk, sizeof(tk))) continue;
        char eid[200], enm[300], eurl[1200];
        json_escape(tid, eid, sizeof(eid)); json_escape(nm, enm, sizeof(enm)); json_escape(url, eurl, sizeof(eurl));
        pos += snprintf(out + pos, osz - (size_t)pos, "%s{\"id\":\"%s\",\"name\":\"%s\",\"protocol\":\"%s\",\"type\":\"%s\",\"url\":\"%s\",\"has_key\":%s}",
                        first ? "" : ",", eid, enm, proto, typ, eurl, tk[0] ? "true" : "false");
        first = 0;
    }
    if (pos > 0 && (size_t)pos + 2 < osz) pos += snprintf(out + pos, osz - (size_t)pos, "]}");
    return pos;
}

static void handle_debrid_config(int fd, const char *body) {
    web_debrid_cfg_t c;
    web_debrid_cfg_load(&c);

    long iv = 0;
    if (json_get_int(body, "pause_on_battery", &iv)) c.pause_on_battery = iv ? 1 : 0;

    char tmp_s[320];
    if (json_get_str(body, "active", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
        int pi = web_debrid_find_prov(tmp_s);
        if (pi < 0) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_provider\"}");
            return;
        }
        snprintf(c.active, sizeof(c.active), "%s", g_web_debrid_provs[pi].id);
    }
    if (json_get_str(body, "download_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
        snprintf(c.download_dir, sizeof(c.download_dir), "%.255s", tmp_s);
        if (!c.incomplete_explicit)
            snprintf(c.incomplete_dir, sizeof(c.incomplete_dir), "%.255s/.incomplete", c.download_dir);
    }
    if (json_get_str(body, "incomplete_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
        snprintf(c.incomplete_dir, sizeof(c.incomplete_dir), "%.299s", tmp_s);
        c.incomplete_explicit = 1;
    }

    char raw_ix[16385];
    if (json_get_str(body, "search_indexers", raw_ix, sizeof(raw_ix))) {
        if (strlen(raw_ix) >= sizeof(c.search_indexers)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"indexers_too_long\"}");
            return;
        }
        char merged[16384], ids[96][48]; size_t mp = 0; int nix = 0;
        char *save = NULL;
        merged[0] = 0;
        for (char *tok = strtok_r(raw_ix, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
            char id[48], nm[96], proto[16], typ[16], url[512], key[256];
            if (!web_debrid_ix_split(tok, id, sizeof(id), nm, sizeof(nm), proto, sizeof(proto),
                                     typ, sizeof(typ), url, sizeof(url), key, sizeof(key))) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_indexer\"}");
                return;
            }
            if (!key[0]) web_debrid_ix_stored_key(c.search_indexers, id, url, key, sizeof(key));
            size_t need = strlen(id) + strlen(nm) + strlen(proto) + strlen(typ) + strlen(url) + strlen(key) + 8;
            for (int j = 0; j < nix; j++) {
                if (!strcasecmp(ids[j], id)) {
                    send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"duplicate_indexer\"}");
                    return;
                }
            }
            if (nix >= 96 || mp + need + 2 >= sizeof(merged)) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"too_many_indexers\"}");
                return;
            }
            strcpy(ids[nix], id);
            if (nix) merged[mp++] = ';';
            mp += (size_t)snprintf(merged + mp, sizeof(merged) - mp, "%s|%s|%s|%s|%s|%s", id, nm, proto, typ, url, key);
            nix++;
        }
        snprintf(c.search_indexers, sizeof(c.search_indexers), "%s", merged);
    }


    for (int i = 0; i < 8; i++) {
        long clr = 0;
        if (json_get_int(body, g_web_debrid_provs[i].clear_key, &clr) && clr) {
            c.keys[i][0] = '\0';
        }
        if (json_get_str(body, g_web_debrid_provs[i].json_key, tmp_s, sizeof(tmp_s)) && tmp_s[0] != '\0') {
            if (!slsk_str_safe(tmp_s, false)) {
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_api_key\"}");
                return;
            }
            snprintf(c.keys[i], sizeof(c.keys[i]), "%.255s", tmp_s);
        }
    }

    if (!debrid_dest_allowed(c.download_dir) || !debrid_dest_allowed(c.incomplete_dir)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_debrid_path\"}");
        return;
    }

    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/debrid", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    chown_to_korra_user(dir);
    snprintf(path, sizeof(path), "%s/debrid.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s/.debrid.conf.tmp", dir);
    int cfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (cfd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }

    char buf[20480];
    int pos = snprintf(buf, sizeof(buf),
        "DEBRID_ACTIVE=%s\nDEBRID_DOWNLOAD_DIR=%s\nDEBRID_INCOMPLETE_DIR=%s\nDEBRID_PAUSE_ON_BATTERY=%d\n",
        c.active, c.download_dir, c.incomplete_dir, c.pause_on_battery);
    for (int i = 0; i < 8 && pos > 0 && (size_t)pos + 320 < sizeof(buf); i++) {
        if (c.keys[i][0]) {
            pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, "%s=%s\n",
                            g_web_debrid_provs[i].cfg_key, c.keys[i]);
        }
    }
    if (c.search_indexers[0] && pos > 0 && (size_t)pos + strlen(c.search_indexers) + 32 < sizeof(buf))
        pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, "DEBRID_SEARCH_INDEXERS=%s\n", c.search_indexers);

    bool wok = (pos > 0 && write_all(cfd, buf, (size_t)pos) == pos);
    secure_zero(buf, sizeof(buf));
    secure_zero(&c, sizeof(c));
    (void)fsync(cfd);
    close(cfd);
    if (!wok || rename(tmp, path) != 0) {
        unlink(tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0600);
    chown_to_korra_user(path);

    char *resp = NULL;
    size_t rlen = 0;
    if (debrid_ipc_query("reload\n", 4, &resp, &rlen)) {
        free(resp);
    } else if (access("/etc/init.d/S66korra-debridd", X_OK) == 0) {
        char dummy[128];
        char *argv_act[] = { "/etc/init.d/S66korra-debridd", "reload", NULL };
        (void)run_exec_capture(argv_act, dummy, sizeof(dummy));
        usleep(200000);
    }
    handle_debrid_status(fd);
}

static void handle_debrid_verify(int fd, const char *body) {
    char prov[32] = "";
    if (!json_get_str(body, "provider", prov, sizeof(prov)) || web_debrid_find_prov(prov) < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_provider\"}");
        return;
    }
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "verify %s\n", prov);
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        g_client_conn.keep_alive = false;
        handle_debrid_proxy_simple(fd, cmd, 20, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
#ifdef KORRA_TLS
        if (g_client_conn.is_tls && g_client_conn.tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
    handle_debrid_proxy_simple(fd, cmd, 20, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_debrid_add(int fd, const char *body) {
    web_debrid_cfg_t c;
    web_debrid_cfg_load(&c);

    char prov[32] = "", kind[16] = "", dest[512] = "", source[4096] = "", name[256] = "";
    (void)json_get_str(body, "provider", prov, sizeof(prov));
    (void)json_get_str(body, "kind", kind, sizeof(kind));
    (void)json_get_str(body, "dest_dir", dest, sizeof(dest));
    (void)json_get_str(body, "name", name, sizeof(name));
    if (name[0]) {
        size_t nw = 0;
        for (const char *p = name; *p && nw + 1 < sizeof(name); p++) {
            unsigned char ch = (unsigned char)*p;
            if (ch < 0x20 || ch == 0x7F || ch == '\t' || ch == '\r' || ch == '\n' ||
                ch == '/' || ch == '\\' || ch == '"') {
                name[nw++] = ' ';
            } else {
                name[nw++] = *p;
            }
        }
        name[nw] = '\0';
        size_t lead = 0;
        while (name[lead] == ' ') lead++;
        if (lead > 0) memmove(name, name + lead, strlen(name + lead) + 1);
        size_t nlen = strlen(name);
        while (nlen > 0 && name[nlen - 1] == ' ') name[--nlen] = '\0';
    }
    if (!json_get_str(body, "source", source, sizeof(source)) || !source[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"empty_source\"}");
        return;
    }
    if (strchr(source, '\t') || strchr(source, '\n') || strchr(source, '\r')) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_source\"}");
        return;
    }
    if (!prov[0]) snprintf(prov, sizeof(prov), "%s", c.active);
    if (web_debrid_find_prov(prov) < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_provider\"}");
        return;
    }
    if (!dest[0]) snprintf(dest, sizeof(dest), "%s", c.download_dir);
    if (!debrid_dest_allowed(dest)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dest_dir\"}");
        return;
    }
    if (!kind[0]) {
        if (strncasecmp(source, "magnet:", 7) == 0) {
            snprintf(kind, sizeof(kind), "magnet");
        } else {
            const char *q = strchr(source, '?');
            const char *path = strstr(source, "://");
            path = path ? strchr(path + 3, '/') : NULL;
            const char *grab = path ? strcasestr(path, "/getnzb/") : NULL;
            size_t plen = strcspn(source, "?&#");
            char mode[16], nid[32];
            bool api_path = (plen >= 4 && !strncasecmp(source + plen - 4, "/api", 4)) ||
                            (plen >= 8 && !strncasecmp(source + plen - 8, "/api.php", 8));
            bool nzb = (plen > 4 && !strncasecmp(source + plen - 4, ".nzb", 4)) ||
                       (grab && (!q || grab < q)) ||
                       (q && query_param(q + 1, "t", mode, sizeof(mode)) &&
                        (!strcasecmp(mode, "nzb") ||
                         (api_path && !strcasecmp(mode, "get") &&
                          query_param(q + 1, "id", nid, sizeof(nid)) && nid[0])));
            snprintf(kind, sizeof(kind), nzb ? "nzb" : "url");
        }
    } else if (strcmp(kind, "magnet") != 0 && strcmp(kind, "nzb") != 0 && strcmp(kind, "url") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_kind\"}");
        return;
    }

    /* Only /upload may enqueue a local file path. */
    if (!strcmp(kind, "nzb") && strncasecmp(source, "https://", 8) && strncasecmp(source, "http://", 7)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_nzb_url\"}");
        return;
    }
    long force_n = 0;
    bool force = (json_get_int(body, "force", &force_n) && force_n != 0) ||
                 (strstr(body, "\"force\":true") != NULL) ||
                 (strstr(body, "\"force\": true") != NULL);

    char cmd[5200];
    if (force)
        snprintf(cmd, sizeof(cmd), "add %s\t%s\t%s\t%s\t%s\t1\n", prov, kind, dest, source, name);
    else
        snprintf(cmd, sizeof(cmd), "add %s\t%s\t%s\t%s\t%s\n", prov, kind, dest, source, name);
    handle_debrid_proxy_simple(fd, cmd, 5, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static bool valid_debrid_upload_name(char *name, size_t nsz, char *kind_out, size_t ksz) {
    if (!name || !name[0]) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    if (strcasecmp(dot, ".torrent") == 0)      snprintf(kind_out, ksz, "torrent");
    else if (strcasecmp(dot, ".nzb") == 0)     snprintf(kind_out, ksz, "nzb");
    else return false;

    /* Sanitize display filename safely (preserve extension, strip path/control/tab/quote chars) */
    char clean[256];
    size_t w = 0;
    for (const char *p = name; *p && w + 1 < sizeof(clean) && w + 1 < nsz; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 0x20 || ch == 0x7F || ch == '/' || ch == '\\' || ch == '\t' || ch == '"')
            clean[w++] = '_';
        else
            clean[w++] = *p;
    }
    clean[w] = '\0';
    snprintf(name, nsz, "%s", clean);
    return true;
}

static void mkdir_p_simple(const char *path, mode_t mode) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = '\0'; mkdir(tmp, mode); *p = '/'; }
    }
    mkdir(tmp, mode);
}

static void handle_debrid_upload(int fd, const char *qs, const uint8_t *initial, size_t init_len, int64_t content_len) {
    web_debrid_cfg_t c;
    web_debrid_cfg_load(&c);

    char name[256] = "", prov[32] = "", dest[512] = "", kind[16] = "";
    if (!query_param(qs, "name", name, sizeof(name)) || !valid_debrid_upload_name(name, sizeof(name), kind, sizeof(kind)) ||
        content_len <= 0 || content_len > 64LL * 1024 * 1024) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_debrid_file\"}");
        return;
    }
    if (!query_param(qs, "provider", prov, sizeof(prov)) || !prov[0]) {
        snprintf(prov, sizeof(prov), "%s", c.active);
    }
    if (web_debrid_find_prov(prov) < 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_provider\"}");
        return;
    }
    if (!query_param(qs, "dest", dest, sizeof(dest)) || !dest[0]) {
        snprintf(dest, sizeof(dest), "%s", c.download_dir);
    }
    if (!debrid_dest_allowed(dest)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dest_dir\"}");
        return;
    }

    /* Stage on SSD (.incomplete) so large NZBs (>16 MiB) never exhaust 32 MiB /tmp tmpfs */
    char tmp[360];
    int ffd = -1;
    if (c.incomplete_dir[0] == '/') {
        mkdir_p_simple(c.incomplete_dir, 0775);
        fm_align_shared_path(c.incomplete_dir);
        snprintf(tmp, sizeof(tmp), "%.300s/.upload-XXXXXX", c.incomplete_dir);
        ffd = mkstemp(tmp);
    }
    if (ffd < 0) {
        snprintf(tmp, sizeof(tmp), "/tmp/.korra-debrid-upload-XXXXXX");
        ffd = mkstemp(tmp);
    }
    if (ffd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"tmp_failed\"}"); return; }
    fchmod(ffd, 0600);
    {
        uid_t kuid = 0;
        gid_t kgid = 0;
        if (get_korra_ugid(&kuid, &kgid)) {
            if (fchown(ffd, kuid, kgid) != 0) { /* best effort */ }
        }
    }

    int64_t written = 0;
    if (init_len > 0) {
        size_t take = (int64_t)init_len > content_len ? (size_t)content_len : init_len;
        if (write_all(ffd, initial, take) < 0) { close(ffd); unlink(tmp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
        written += (int64_t)take;
    }
    uint8_t *io = malloc(IO_BUF_SZ);
    while (io && written < content_len) {
        size_t want = (content_len - written) > IO_BUF_SZ ? IO_BUF_SZ : (size_t)(content_len - written);
        ssize_t n = net_read(fd, io, want);
        if (n <= 0) break;
        if (write_all(ffd, io, (size_t)n) < 0) { free(io); close(ffd); unlink(tmp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
        written += n;
    }
    free(io);
    close(ffd);
    if (written < content_len) {
        unlink(tmp);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_upload\"}");
        return;
    }

    char force_s[16] = "";
    bool force = query_param(qs, "force", force_s, sizeof(force_s)) &&
                 (strcmp(force_s, "1") == 0 || strcasecmp(force_s, "true") == 0);

    char cmd[1400];
    if (force)
        snprintf(cmd, sizeof(cmd), "add %s\t%s\t%s\t%s\t%s\t1\n", prov, kind, dest, tmp, name);
    else
        snprintf(cmd, sizeof(cmd), "add %s\t%s\t%s\t%s\t%s\n", prov, kind, dest, tmp, name);
    char *resp = NULL;
    size_t rlen = 0;
    if (debrid_ipc_query(cmd, 5, &resp, &rlen)) {
        if (strstr(resp, "\"ok\":true") == NULL) unlink(tmp);
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, rlen);
        free(resp);
    } else {
        unlink(tmp);
        send_json(fd, 200, "OK", "{\"ok\":false,\"error\":\"daemon_not_running\"}");
    }
}

static void handle_debrid_cancel(int fd, const char *body) {
    long clear = 0, retry = 0, id = 0;
    if (json_get_int(body, "clear", &clear) && clear) {
        char scope[32] = "";
        if (json_get_str(body, "scope", scope, sizeof(scope)) && strcmp(scope, "failed") == 0) {
            handle_debrid_proxy_simple(fd, "clear failed\n", 4, "{\"ok\":true}");
        } else {
            handle_debrid_proxy_simple(fd, "clear\n", 4, "{\"ok\":true}");
        }
        return;
    }
    if (json_get_int(body, "retry", &retry) && retry > 0) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "retry %ld\n", retry);
        handle_debrid_proxy_simple(fd, cmd, 4, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
        return;
    }
    if (!json_get_int(body, "id", &id) || id <= 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "cancel %ld\n", id);
    handle_debrid_proxy_simple(fd, cmd, 4, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_debrid_move(int fd, const char *body) {
    long id = 0;
    char dir[16] = "";
    if (!json_get_int(body, "id", &id) || id <= 0 ||
        !json_get_str(body, "dir", dir, sizeof(dir)) ||
        (strcmp(dir, "up") != 0 && strcmp(dir, "down") != 0 && strcmp(dir, "top") != 0)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_move\"}");
        return;
    }
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "move %ld %s\n", id, dir);
    handle_debrid_proxy_simple(fd, cmd, 4, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
}

static void handle_debrid_dest(int fd, const char *body) {
    long id = 0;
    char dest[512] = "";
    if (!json_get_int(body, "id", &id) || id <= 0 ||
        !json_get_str(body, "dest_dir", dest, sizeof(dest)) || !dest[0] ||
        strchr(dest, '\t') || strchr(dest, '\n') || strchr(dest, '\r')) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dest_dir\"}");
        return;
    }
    size_t dlen = strlen(dest);
    while (dlen > 1 && dest[dlen - 1] == '/') dest[--dlen] = '\0';
    if (!debrid_dest_allowed(dest)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dest_dir\"}");
        return;
    }
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "dest %ld\t%s\n", id, dest);
    handle_debrid_proxy_simple(fd, cmd, 10, "{\"ok\":false,\"error\":\"daemon_not_running\"}");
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

/* ---- Native Books Library, OPDS 1.2 & KOReader Sync ---- */

typedef struct {
    char books_dir[256];
    int  opds_enabled;
    int  kosync_enabled;
} web_books_cfg_t;

static pid_t g_books_scan_pid = -1;

static void web_books_cache_dir(char *out, size_t osz) {
    snprintf(out, osz, "%s/.korraos/books", g_data_root);
}

static void web_books_cfg_load(web_books_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->books_dir, sizeof(c->books_dir), "%.240s/Books", g_data_root);
    c->opds_enabled = 1;
    c->kosync_enabled = 1;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/books/books.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[384];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "BOOKS_DIR") == 0 && v[0]) snprintf(c->books_dir, sizeof(c->books_dir), "%.255s", v);
        else if (strcmp(k, "BOOKS_OPDS") == 0)   c->opds_enabled = atoi(v) ? 1 : 0;
        else if (strcmp(k, "BOOKS_KOSYNC") == 0) c->kosync_enabled = atoi(v) ? 1 : 0;
    }
    fclose(f);
}

static bool   g_books_rescan_pending = false;
static time_t g_books_rescan_at = 0;
static bool   g_books_rewatch = false;
static int    g_books_in_fd = -1;
static struct { int wd; char *path; } *g_books_wds = NULL;
static size_t g_books_wds_len = 0, g_books_wds_cap = 0;
static bool   g_books_watch_overflow = false;
static time_t g_books_last_auto_scan = 0;

#define BOOKS_INOTIFY_MAX_WDS 1024
#define BOOKS_INOTIFY_MASK (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF)

static void books_watch_free(void) {
    for (size_t i = 0; i < g_books_wds_len; i++) free(g_books_wds[i].path);
    free(g_books_wds);
    g_books_wds = NULL;
    g_books_wds_len = 0;
    g_books_wds_cap = 0;
    if (g_books_in_fd >= 0) { close(g_books_in_fd); g_books_in_fd = -1; }
    g_books_watch_overflow = false;
}

static const char *books_wd_find_path(int wd) {
    for (size_t i = 0; i < g_books_wds_len; i++) {
        if (g_books_wds[i].wd == wd) return g_books_wds[i].path;
    }
    return NULL;
}

static void books_wd_remove(int wd) {
    for (size_t i = 0; i < g_books_wds_len; i++) {
        if (g_books_wds[i].wd == wd) {
            free(g_books_wds[i].path);
            g_books_wds[i] = g_books_wds[--g_books_wds_len];
            return;
        }
    }
}

static void books_watch_add_tree(const char *dir_path, int depth) {
    if (g_books_in_fd < 0 || !dir_path || !dir_path[0] || depth > 10) return;
    if (g_books_wds_len >= BOOKS_INOTIFY_MAX_WDS) {
        g_books_watch_overflow = true;
        return;
    }
    int wd = inotify_add_watch(g_books_in_fd, dir_path, BOOKS_INOTIFY_MASK);
    if (wd < 0) return;
    bool exists = false;
    for (size_t i = 0; i < g_books_wds_len; i++) {
        if (g_books_wds[i].wd == wd) {
            char *np = strdup(dir_path);
            if (np) { free(g_books_wds[i].path); g_books_wds[i].path = np; }
            exists = true;
            break;
        }
    }
    if (!exists) {
        if (g_books_wds_len >= g_books_wds_cap) {
            size_t nc = g_books_wds_cap ? g_books_wds_cap * 2 : 32;
            if (nc > BOOKS_INOTIFY_MAX_WDS) nc = BOOKS_INOTIFY_MAX_WDS;
            void *na = realloc(g_books_wds, nc * sizeof(*g_books_wds));
            if (!na) return;
            g_books_wds = na;
            g_books_wds_cap = nc;
        }
        char *dup = strdup(dir_path);
        if (!dup) return;
        g_books_wds[g_books_wds_len].wd = wd;
        g_books_wds[g_books_wds_len].path = dup;
        g_books_wds_len++;
    }
    DIR *d = opendir(dir_path);
    if (!d) return;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (!S_ISDIR(st.st_mode)) continue;
        char sub[PATH_MAX];
        snprintf(sub, sizeof(sub), "%.3800s/%.255s", dir_path, de->d_name);
        books_watch_add_tree(sub, depth + 1);
    }
    closedir(d);
}

static void books_watch_init(void) {
    books_watch_free();
    g_books_in_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (g_books_in_fd < 0) return;
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    if (c.books_dir[0] == '/' && access(c.books_dir, R_OK) == 0)
        books_watch_add_tree(c.books_dir, 0);
    g_books_rewatch = false;
}

static void books_watch_drain(void) {
    if (g_books_in_fd < 0) return;
    _Alignas(struct inotify_event) char buf[4096];
    bool dirty = false;
    for (;;) {
        ssize_t n = read(g_books_in_fd, buf, sizeof(buf));
        if (n <= 0) break;
        ssize_t off = 0;
        while (off + (ssize_t)sizeof(struct inotify_event) <= n) {
            const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
            off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
            if (ev->mask & IN_Q_OVERFLOW) { g_books_rewatch = true; dirty = true; continue; }
            if (ev->mask & IN_IGNORED) { books_wd_remove(ev->wd); continue; }
            if (ev->len > 0 && ev->name[0] == '.') continue;
            if ((ev->mask & (IN_CREATE | IN_MOVED_TO)) && (ev->mask & IN_ISDIR) && ev->len > 0) {
                const char *parent = books_wd_find_path(ev->wd);
                if (parent) {
                    char sub[PATH_MAX];
                    snprintf(sub, sizeof(sub), "%.3800s/%.255s", parent, ev->name);
                    books_watch_add_tree(sub, 1);
                }
            }
            if (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) g_books_rewatch = true;
            if (ev->mask & BOOKS_INOTIFY_MASK) dirty = true;
        }
    }
    if (dirty) g_books_rescan_at = time(NULL) + 2;
}

static bool books_is_scanning(void) {
    if (g_books_scan_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_books_scan_pid, &st, WNOHANG);
    if (r == g_books_scan_pid || (r < 0 && errno == ECHILD)) {
        g_books_scan_pid = -1;
        if (g_books_rescan_pending) {
            g_books_rescan_pending = false;
            g_books_rescan_at = time(NULL) + 1;
        }
        return false;
    }
    return true;
}

static void books_trigger_scan(void) {
    if (books_is_scanning()) {
        g_books_rescan_pending = true;
        return;
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    if (g_books_wds_len == 0 && c.books_dir[0] == '/' && access(c.books_dir, R_OK) == 0) {
        books_watch_init();
    }
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        bool ok = korra_books_scan_build(c.books_dir, cache_dir);
        _exit(ok ? 0 : 1);
    } else if (pid > 0) {
        g_books_scan_pid = pid;
        g_books_last_auto_scan = time(NULL);
    }
}

static bool extract_header_val(const char *hdrs, const char *name, char *out, size_t osz) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\r\n%s:", name);
    const char *p = strcasestr(hdrs, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    const char *eol = strstr(p, "\r\n");
    size_t len = eol ? (size_t)(eol - p) : strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
    if (len == 0 || len >= osz) return false;
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

static size_t web_b64_decode(const char *in, char *out, size_t osz) {
    static const int8_t T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    uint32_t acc = 0;
    int bits = 0;
    size_t w = 0;
    for (size_t i = 0; in[i] && w + 1 < osz; i++) {
        int8_t v = T[(unsigned char)in[i]];
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[w++] = (char)((acc >> bits) & 0xFF);
        }
    }
    out[w] = '\0';
    return w;
}

/* Self-contained FIPS 180-4 SHA-256 for keyed Basic Auth verification cache */
static bool sha256_compute(const uint8_t *data, size_t len, uint8_t out[32]) {
    static const uint32_t K[64] = {
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
    };
    uint32_t H[8] = {
        0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
        0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U
    };
    size_t rem = len % 64;
    size_t pad_len = len + 1 + ((rem < 56) ? (55 - rem) : (119 - rem)) + 8;
    uint8_t *msg = calloc(1, pad_len);
    if (!msg) { memset(out, 0, 32); return false; }
    memcpy(msg, data, len);
    msg[len] = 0x80;
    uint64_t bitlen = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) msg[pad_len - 1 - i] = (uint8_t)(bitlen >> (i * 8));
    for (size_t off = 0; off < pad_len; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)msg[off + i*4] << 24) | ((uint32_t)msg[off + i*4 + 1] << 16) |
                   ((uint32_t)msg[off + i*4 + 2] << 8) | (uint32_t)msg[off + i*4 + 3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ((w[i-15] >> 7) | (w[i-15] << 25)) ^ ((w[i-15] >> 18) | (w[i-15] << 14)) ^ (w[i-15] >> 3);
            uint32_t s1 = ((w[i-2] >> 17) | (w[i-2] << 15)) ^ ((w[i-2] >> 19) | (w[i-2] << 13)) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=H[0], b=H[1], c=H[2], d=H[3], e=H[4], f=H[5], g=H[6], h=H[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ((e >> 6) | (e << 26)) ^ ((e >> 11) | (e << 21)) ^ ((e >> 25) | (e << 7));
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = h + S1 + ch + K[i] + w[i];
            uint32_t S0 = ((a >> 2) | (a << 30)) ^ ((a >> 13) | (a << 19)) ^ ((a >> 22) | (a << 10));
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        H[0]+=a; H[1]+=b; H[2]+=c; H[3]+=d; H[4]+=e; H[5]+=f; H[6]+=g; H[7]+=h;
    }
    secure_zero(msg, pad_len);
    free(msg);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(H[i] >> 24);
        out[i*4+1] = (uint8_t)(H[i] >> 16);
        out[i*4+2] = (uint8_t)(H[i] >> 8);
        out[i*4+3] = (uint8_t)(H[i]);
    }
    return true;
}

typedef struct {
    uint8_t digest[32];
    time_t  expires_at;
    ino_t   hash_ino;
    time_t  hash_mtime;
    off_t   hash_size;
    ino_t   tok_ino;
    time_t  tok_mtime;
    off_t   tok_size;
    bool    is_admin;
} basic_auth_slot_t;

#define BASIC_AUTH_CACHE_SLOTS 8
#define MAX_APP_TOKENS 16
static basic_auth_slot_t g_basic_cache[BASIC_AUTH_CACHE_SLOTS];
static uint8_t g_basic_nonce[32];
static bool g_basic_nonce_ok = false;
static int g_basic_cache_next = 0;

static void basic_auth_cache_clear(void) {
    secure_zero(g_basic_cache, sizeof(g_basic_cache));
}

static bool ct_memeq32(const uint8_t a[32], const uint8_t b[32]) {
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static void stat_file_meta(const char *p, ino_t *ino, time_t *mtime, off_t *sz) {
    struct stat st;
    if (stat(p, &st) == 0) {
        *ino = st.st_ino; *mtime = st.st_mtime; *sz = st.st_size;
    } else {
        *ino = 0; *mtime = 0; *sz = 0;
    }
}

static void basic_auth_hash_stat(ino_t *ino, time_t *mtime, off_t *sz,
                                 ino_t *t_ino, time_t *t_mtime, off_t *t_sz) {
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s/auth.hash", g_cfg_dir);
    stat_file_meta(p, ino, mtime, sz);
    snprintf(p, sizeof(p), "%s/app_tokens.conf", g_cfg_dir);
    stat_file_meta(p, t_ino, t_mtime, t_sz);
}

typedef struct {
    char   id[20];
    char   scope[16];
    char   label[64];
    char   hash[160];
    long   created_at;
} app_token_rec_t;

static int load_app_tokens(app_token_rec_t *out, int max_n) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/app_tokens.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    int cnt = 0;
    char line[384];
    while (cnt < max_n && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0] || line[0] == '#') continue;
        char *p1 = strchr(line, '|'); if (!p1) continue; *p1++ = '\0';
        char *p2 = strchr(p1, '|');   if (!p2) continue; *p2++ = '\0';
        char *p3 = strchr(p2, '|');   if (!p3) continue; *p3++ = '\0';
        char *p4 = strchr(p3, '|');   if (!p4) continue; *p4++ = '\0';
        memset(&out[cnt], 0, sizeof(out[cnt]));
        snprintf(out[cnt].id, sizeof(out[cnt].id), "%.19s", line);
        snprintf(out[cnt].scope, sizeof(out[cnt].scope), "%.15s", p1);
        snprintf(out[cnt].label, sizeof(out[cnt].label), "%.63s", p2);
        snprintf(out[cnt].hash, sizeof(out[cnt].hash), "%.159s", p3);
        out[cnt].created_at = atol(p4);
        if (out[cnt].id[0] && out[cnt].scope[0] && out[cnt].hash[0]) cnt++;
    }
    fclose(f);
    secure_zero(line, sizeof(line));
    return cnt;
}

static bool save_app_tokens(const app_token_rec_t *arr, int cnt) {
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/app_tokens.conf", g_cfg_dir);
    snprintf(tmp, sizeof(tmp), "%s/.app_tokens.conf.tmp", g_cfg_dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (int i = 0; i < cnt && ok; i++) {
        char line[384];
        int n = snprintf(line, sizeof(line), "%s|%s|%s|%s|%ld\n",
                         arr[i].id, arr[i].scope, arr[i].label, arr[i].hash, arr[i].created_at);
        if (n <= 0 || write_all(fd, line, (size_t)n) != n) ok = false;
        secure_zero(line, sizeof(line));
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    basic_auth_cache_clear();
    return true;
}

/* KOReader transmits the MD5 of a password. Store only salted crypt hashes. */
static char *app_crypt(const char *pw, const char *salt, bool reader) {
    if (!reader) return crypt(pw, salt);
#ifdef KORRA_TLS
    unsigned char md[16];
    char key[33];
    if (gnutls_hash_fast(GNUTLS_DIG_MD5, pw, strlen(pw), md)) return NULL;
    for (int i = 0; i < 16; i++) snprintf(key + 2*i, 3, "%02x", md[i]);
    char *h = crypt(key, salt);
    secure_zero(key, sizeof(key));
    secure_zero(md, sizeof(md));
    return h;
#else
    char key[33];
    korra_md5_hex_digest(pw, strlen(pw), key);
    char *h = crypt(key, salt);
    secure_zero(key, sizeof(key));
    return h;
#endif
}

static bool verify_app_token(const char *user, const char *pw, const char *req_scope) {
    if (!user || strncmp(user, "korra-", 6) != 0 || !pw || !pw[0] || !req_scope) return false;
    const char *want_id = user + 6;
    if (strlen(want_id) < 6) return false;
    app_token_rec_t arr[MAX_APP_TOKENS];
    int cnt = load_app_tokens(arr, MAX_APP_TOKENS);
    bool matched = false;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(arr[i].id, want_id) == 0) {
            /* Existing combined passwords are scoped to WebDAV + OPDS only. */
            bool reader = !strcmp(arr[i].scope, "komga");
            bool scope_ok = !strcmp(arr[i].scope, req_scope) ||
                (reader && (!strcmp(req_scope, "opds") || !strcmp(req_scope, "kosync"))) ||
                (!strcmp(arr[i].scope, "all") && (!strcmp(req_scope, "webdav") || !strcmp(req_scope, "opds")));
            if (scope_ok) {
                char *h = app_crypt(pw, arr[i].hash, reader && strcmp(req_scope, "kosync"));
                if (h && ct_streq(h, arr[i].hash)) matched = true;
            }
            break;
        }
    }
    secure_zero(arr, sizeof(arr));
    return matched;
}

static void handle_app_passwords_list(int fd) {
    app_token_rec_t arr[MAX_APP_TOKENS];
    int cnt = load_app_tokens(arr, MAX_APP_TOKENS);
    char out[4096];
    int pos = snprintf(out, sizeof(out), "{\"ok\":true,\"tokens\":[");
    for (int i = 0; i < cnt && pos > 0 && (size_t)pos + 256 < sizeof(out); i++) {
        char elab[128];
        json_escape(arr[i].label, elab, sizeof(elab));
        pos += snprintf(out + pos, sizeof(out) - (size_t)pos,
                        "%s{\"id\":\"%s\",\"username\":\"korra-%s\",\"scope\":\"%s\",\"label\":\"%s\",\"created_at\":%ld}",
                        i ? "," : "", arr[i].id, arr[i].id, arr[i].scope, elab, arr[i].created_at);
    }
    secure_zero(arr, sizeof(arr));
    snprintf(out + pos, sizeof(out) - (size_t)pos, "]}");
    send_json(fd, 200, "OK", out);
}

static void handle_app_passwords_create(int fd, const char *body) {
    char label[64] = "", scope[16] = "opds";
    (void)json_get_str(body, "label", label, sizeof(label));
    (void)json_get_str(body, "scope", scope, sizeof(scope));
    if (strcmp(scope, "opds") != 0 && strcmp(scope, "webdav") != 0 && strcmp(scope, "abs") != 0 && strcmp(scope, "komga") != 0 && strcmp(scope, "subsonic") != 0 && strcmp(scope, "all") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_scope\"}");
        return;
    }
    /* Sanitize label (no delimiter/control chars) */
    size_t w = 0;
    for (size_t i = 0; label[i] && w < 48; i++) {
        unsigned char c = (unsigned char)label[i];
        if (c >= 0x20 && c < 0x7f && c != '|' && c != '\r' && c != '\n') label[w++] = (char)c;
    }
    label[w] = '\0';
    if (!label[0]) snprintf(label, sizeof(label), "%s-client", scope);

    app_token_rec_t arr[MAX_APP_TOKENS];
    int cnt = load_app_tokens(arr, MAX_APP_TOKENS);
    if (cnt >= MAX_APP_TOKENS) {
        secure_zero(arr, sizeof(arr));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"too_many_tokens\"}");
        return;
    }

    static const char alpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    static const char b64[]   = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    uint8_t rnd[4 + 24 + 16];
    if (!read_urandom(rnd, sizeof(rnd))) {
        secure_zero(arr, sizeof(arr));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return;
    }
    char tid[16], plain[32], salt[24] = "$6$";
    snprintf(tid, sizeof(tid), "%02x%02x%02x%02x", rnd[0], rnd[1], rnd[2], rnd[3]);
    for (int i = 0; i < 24; i++) plain[i] = alpha[rnd[4 + i] % (sizeof(alpha) - 1)];
    plain[24] = '\0';
    for (int i = 0; i < 16; i++) salt[3 + i] = b64[rnd[28 + i] & 63];
    salt[19] = '$'; salt[20] = '\0';
    secure_zero(rnd, sizeof(rnd));

    char *h = app_crypt(plain, salt, !strcmp(scope, "komga"));
    if (!h) {
        secure_zero(plain, sizeof(plain));
        secure_zero(arr, sizeof(arr));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"crypt_failed\"}");
        return;
    }
    memset(&arr[cnt], 0, sizeof(arr[cnt]));
    snprintf(arr[cnt].id, sizeof(arr[cnt].id), "%s", tid);
    snprintf(arr[cnt].scope, sizeof(arr[cnt].scope), "%s", scope);
    snprintf(arr[cnt].label, sizeof(arr[cnt].label), "%s", label);
    snprintf(arr[cnt].hash, sizeof(arr[cnt].hash), "%.159s", h);
    arr[cnt].created_at = (long)time(NULL);
    bool saved = save_app_tokens(arr, cnt + 1);
    secure_zero(arr, sizeof(arr));
    if (!saved) {
        secure_zero(plain, sizeof(plain));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char elab[128], resp[512];
    json_escape(label, elab, sizeof(elab));
    snprintf(resp, sizeof(resp),
             "{\"ok\":true,\"id\":\"%s\",\"username\":\"korra-%s\",\"password\":\"%s\",\"scope\":\"%s\",\"label\":\"%s\"}",
             tid, tid, plain, scope, elab);
    secure_zero(plain, sizeof(plain));
    send_json(fd, 200, "OK", resp);
    secure_zero(resp, sizeof(resp));
}

static void handle_app_passwords_revoke(int fd, const char *body) {
    char id[32] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !id[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id\"}");
        return;
    }
    app_token_rec_t arr[MAX_APP_TOKENS];
    int cnt = load_app_tokens(arr, MAX_APP_TOKENS);
    int out_n = 0;
    bool found = false;
    for (int i = 0; i < cnt; i++) {
        if (strcmp(arr[i].id, id) == 0) { found = true; continue; }
        if (out_n != i) arr[out_n] = arr[i];
        out_n++;
    }
    bool ok = found ? save_app_tokens(arr, out_n) : false;
    secure_zero(arr, sizeof(arr));
    if (!found) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
    } else if (!ok) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
    } else {
        send_json(fd, 200, "OK", "{\"ok\":true}");
    }
}

static bool check_basic_or_cookie_auth(const char *hdrs, uint32_t peer_ip, const char *req_scope, bool *rate_limited) {
    if (rate_limited) *rate_limited = false;
    if (is_authenticated(hdrs)) return true;
    char auth[256] = "";
    bool api_key = !strcmp(req_scope, "komga") && extract_header_val(hdrs, "X-API-Key", auth, sizeof(auth));
    if (api_key) {
        if (strncmp(auth, "korra-", 6)) return false;
    } else if (!extract_header_val(hdrs, "Authorization", auth, sizeof(auth)) ||
               strncasecmp(auth, "Basic ", 6) != 0) return false;
    time_t now = time(NULL);
    login_rate_t *lr = get_login_slot(peer_ip);
    if (lr->locked_until > now) {
        secure_zero(auth, sizeof(auth));
        if (rate_limited) *rate_limited = true;
        return false;
    }

    /* Fast path: keyed SHA-256 verification cache (keyed by scope + auth.hash & app_tokens.conf stat) */
    if (!g_basic_nonce_ok) g_basic_nonce_ok = read_urandom(g_basic_nonce, sizeof(g_basic_nonce));
    uint8_t key_dig[32];
    ino_t h_ino = 0, t_ino = 0; time_t h_mtime = 0, t_mtime = 0; off_t h_sz = 0, t_sz = 0;
    bool have_dig = false;
    const char *sc = req_scope ? req_scope : "";
    if (g_basic_nonce_ok) {
        uint8_t kbuf[32 + 24 + sizeof(auth)];
        size_t slen = strlen(sc);
        if (slen > 20) slen = 20;
        size_t alen = strlen(auth);
        memcpy(kbuf, g_basic_nonce, 32);
        memcpy(kbuf + 32, sc, slen);
        kbuf[32 + slen] = '|';
        memcpy(kbuf + 32 + slen + 1, auth, alen);
        have_dig = sha256_compute(kbuf, 32 + slen + 1 + alen, key_dig);
        secure_zero(kbuf, sizeof(kbuf));
        if (!have_dig) return false;
        basic_auth_hash_stat(&h_ino, &h_mtime, &h_sz, &t_ino, &t_mtime, &t_sz);
        bool disallow_admin_basic = g_client_conn.is_tunnel || tfa_is_enabled();
        for (int i = 0; i < BASIC_AUTH_CACHE_SLOTS; i++) {
            basic_auth_slot_t *s = &g_basic_cache[i];
            if (s->expires_at > now && s->hash_ino == h_ino &&
                s->hash_mtime == h_mtime && s->hash_size == h_sz &&
                s->tok_ino == t_ino && s->tok_mtime == t_mtime && s->tok_size == t_sz &&
                ct_memeq32(s->digest, key_dig)) {
                if (s->is_admin && disallow_admin_basic) continue;
                secure_zero(auth, sizeof(auth));
                lr->fails = 0; lr->locked_until = 0; lr->window_start = 0;
                return true;
            }
        }
    }

    char dec[sizeof(auth)] = "";
    if (api_key) memcpy(dec, auth, sizeof(dec));
    else web_b64_decode(auth + 6, dec, sizeof(dec));
    char *colon = strchr(dec, ':');
    bool ok = false;
    bool is_admin_cred = false;
    if (colon) {
        *colon = '\0';
        if (strcmp(dec, "admin") == 0) {
            is_admin_cred = true;
            /* Never allow admin password Basic Auth over internet tunnels or while 2FA is active (use scoped App Passwords) */
            if (!g_client_conn.is_tunnel && !tfa_is_enabled())
                ok = verify_password(colon + 1);
        } else if (strncmp(dec, "korra-", 6) == 0) {
            ok = verify_app_token(dec, colon + 1, sc);
        }
    }
    secure_zero(dec, sizeof(dec));
    secure_zero(auth, sizeof(auth));
    if (!ok) {
        if (now - lr->window_start > LOGIN_WINDOW_S) { lr->window_start = now; lr->fails = 0; }
        lr->fails++;
        if (lr->fails >= LOGIN_MAX_FAILS) {
            lr->locked_until = now + LOGIN_LOCKOUT_S;
            lr->fails = 0;
            char amsg[256];
            snprintf(amsg, sizeof(amsg),
                     ui_lang_is_ru()
                         ? "🔴 Блокировка IP за брутфорс Basic Auth (%s): %s"
                         : "🔴 IP blocked for Basic Auth brute-force (%s): %s",
                     sc[0] ? sc : "basic",
                     g_client_conn.client_ip_str[0] ? g_client_conn.client_ip_str : "unknown");
            remote_notify_async("security", "crit", "basic_lockout", 120, amsg);
        }
        return false;
    }
    if (have_dig) {
        int slot = g_basic_cache_next % BASIC_AUTH_CACHE_SLOTS;
        g_basic_cache_next = (g_basic_cache_next + 1) % BASIC_AUTH_CACHE_SLOTS;
        memcpy(g_basic_cache[slot].digest, key_dig, 32);
        g_basic_cache[slot].expires_at = now + 60;
        g_basic_cache[slot].hash_ino = h_ino;
        g_basic_cache[slot].hash_mtime = h_mtime;
        g_basic_cache[slot].hash_size = h_sz;
        g_basic_cache[slot].tok_ino = t_ino;
        g_basic_cache[slot].tok_mtime = t_mtime;
        g_basic_cache[slot].tok_size = t_sz;
        g_basic_cache[slot].is_admin = is_admin_cred;
    }
    lr->fails = 0; lr->locked_until = 0; lr->window_start = 0;
    return true;
}

static void url_encode_str(const char *in, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && w + 4 < osz; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[w++] = (char)*p;
        } else {
            out[w++] = '%';
            out[w++] = hex[*p >> 4];
            out[w++] = hex[*p & 0x0F];
        }
    }
    out[w] = '\0';
}

static bool sb_append(char **buf, size_t *len, size_t *cap, const char *s, size_t slen) {
    if (*len + slen + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 8192;
        while (nc < *len + slen + 1) nc *= 2;
        if (nc > 2 * 1024 * 1024) return false;
        char *nb = realloc(*buf, nc);
        if (!nb) return false;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
    (*buf)[*len] = '\0';
    return true;
}

static void sb_puts(char **buf, size_t *len, size_t *cap, const char *s) {
    (void)sb_append(buf, len, cap, s, strlen(s));
}

/* ---- Book Reading Progress Store (<cfg_dir>/books/progress.json) ---- */

#define BOOKS_MAX_PROGRESS 4096

typedef struct {
    char   id[17];
    double pct;
    double pos;
    int    page;
    int    total;
    int    chapter;
    bool   finished;
    long   updated_at;
} book_prog_t;

static book_prog_t *g_book_progs = NULL;
static size_t       g_book_progs_cnt = 0;
static size_t       g_book_progs_cap = 0;
static bool         g_book_progs_loaded = false;
static ino_t        g_book_progs_ino = 0;
static time_t       g_book_progs_mtime = 0;
static off_t        g_book_progs_size = 0;

static bool books_valid_id16(const char *id) {
    if (!id || strlen(id) != 16) return false;
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)id[i])) return false;
    }
    return true;
}

static bool book_json_get_double(const char *json, const char *key, double *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (!*p || (*p != '-' && *p != '+' && *p != '.' && !isdigit((unsigned char)*p))) return false;
    char *endp = NULL;
    double v = strtod(p, &endp);
    if (endp == p) return false;
    *out = v;
    return true;
}

static bool book_json_get_bool(const char *json, const char *key, bool *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (strncmp(p, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = false; return true; }
    if (*p == '1') { *out = true; return true; }
    if (*p == '0') { *out = false; return true; }
    return false;
}

static int cmp_book_prog(const void *a, const void *b) {
    return strcmp(((const book_prog_t *)a)->id, ((const book_prog_t *)b)->id);
}

static void books_prog_path(char *out, size_t osz) {
    snprintf(out, osz, "%s/books/progress.json", g_cfg_dir);
}

static void books_prog_ensure_loaded(void) {
    char path[600];
    books_prog_path(path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        g_book_progs_cnt = 0;
        g_book_progs_ino = 0;
        g_book_progs_mtime = 0;
        g_book_progs_size = 0;
        g_book_progs_loaded = true;
        return;
    }
    if (g_book_progs_loaded && g_book_progs_ino == st.st_ino &&
        g_book_progs_mtime == st.st_mtime && g_book_progs_size == st.st_size) {
        return;
    }
    g_book_progs_cnt = 0;
    g_book_progs_loaded = true;
    g_book_progs_ino = st.st_ino;
    g_book_progs_mtime = st.st_mtime;
    g_book_progs_size = st.st_size;
    if (st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) return;

    int pfd = open(path, O_RDONLY | O_NOFOLLOW);
    if (pfd < 0) return;
    char *raw = malloc((size_t)st.st_size + 1);
    if (!raw) { close(pfd); return; }
    ssize_t n = read(pfd, raw, (size_t)st.st_size);
    close(pfd);
    if (n <= 0) { free(raw); return; }
    raw[n] = '\0';

    const char *arr = strstr(raw, "\"items\"");
    const char *p = arr ? strchr(arr, '[') : strchr(raw, '[');
    while (p && g_book_progs_cnt < BOOKS_MAX_PROGRESS) {
        const char *ob = strchr(p, '{');
        if (!ob) break;
        const char *cb = strchr(ob, '}');
        if (!cb) break;
        size_t olen = (size_t)(cb - ob + 1);
        if (olen < 512) {
            char obj[512];
            memcpy(obj, ob, olen);
            obj[olen] = '\0';
            book_prog_t rec;
            memset(&rec, 0, sizeof(rec));
            if (json_get_str(obj, "id", rec.id, sizeof(rec.id)) && books_valid_id16(rec.id)) {
                (void)book_json_get_double(obj, "pct", &rec.pct);
                (void)book_json_get_double(obj, "pos", &rec.pos);
                long lv = 0;
                if (json_get_int(obj, "page", &lv)) rec.page = (int)lv;
                if (json_get_int(obj, "total", &lv)) rec.total = (int)lv;
                if (json_get_int(obj, "chapter", &lv)) rec.chapter = (int)lv;
                if (json_get_int(obj, "updated_at", &lv)) rec.updated_at = lv;
                (void)book_json_get_bool(obj, "finished", &rec.finished);
                if (rec.pct < 0.0) rec.pct = 0.0;
                if (rec.pct > 1.0) rec.pct = 1.0;
                if (rec.pos < 0.0) rec.pos = 0.0;
                if (rec.pos > 1.0) rec.pos = 1.0;
                if (g_book_progs_cnt >= g_book_progs_cap) {
                    size_t nc = g_book_progs_cap ? g_book_progs_cap * 2 : 64;
                    if (nc > BOOKS_MAX_PROGRESS) nc = BOOKS_MAX_PROGRESS;
                    book_prog_t *na = realloc(g_book_progs, nc * sizeof(*na));
                    if (!na) break;
                    g_book_progs = na;
                    g_book_progs_cap = nc;
                }
                g_book_progs[g_book_progs_cnt++] = rec;
            }
        }
        p = cb + 1;
    }
    free(raw);
    if (g_book_progs_cnt > 1) qsort(g_book_progs, g_book_progs_cnt, sizeof(*g_book_progs), cmp_book_prog);
}

static book_prog_t *books_prog_find(const char *id) {
    if (!id || !g_book_progs || g_book_progs_cnt == 0) return NULL;
    book_prog_t key;
    memset(&key, 0, sizeof(key));
    snprintf(key.id, sizeof(key.id), "%.16s", id);
    return bsearch(&key, g_book_progs, g_book_progs_cnt, sizeof(*g_book_progs), cmp_book_prog);
}

static bool books_prog_save(void) {
    char dir[560], path[600], tmp[630];
    snprintf(dir, sizeof(dir), "%s/books", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    books_prog_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s/.progress.json.tmp.%d", dir, (int)getpid());

    char *out = NULL;
    size_t olen = 0, ocap = 0;
    if (!sb_append(&out, &olen, &ocap, "{\"items\":[", 10)) return false;
    for (size_t i = 0; i < g_book_progs_cnt; i++) {
        const book_prog_t *p = &g_book_progs[i];
        char row[256];
        snprintf(row, sizeof(row),
                 "%s{\"id\":\"%s\",\"pct\":%.4f,\"pos\":%.4f,\"page\":%d,\"total\":%d,"
                 "\"chapter\":%d,\"finished\":%s,\"updated_at\":%ld}",
                 i ? "," : "", p->id, p->pct, p->pos, p->page, p->total,
                 p->chapter, p->finished ? "true" : "false", p->updated_at);
        if (!sb_append(&out, &olen, &ocap, row, strlen(row))) { free(out); return false; }
    }
    if (!sb_append(&out, &olen, &ocap, "]}\n", 3)) { free(out); return false; }

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) { free(out); return false; }
    static int64_t s_last_bprog_sync_ms = 0;
    int64_t now_bms = mono_now_ms();
    bool ok = write_all(fd, out, olen) == (ssize_t)olen;
    if (ok && now_bms - s_last_bprog_sync_ms >= 60000) {
        if (fsync(fd) != 0) ok = false;
        else s_last_bprog_sync_ms = now_bms;
    }
    if (close(fd) != 0) ok = false;
    free(out);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    struct stat st;
    if (stat(path, &st) == 0) {
        g_book_progs_ino = st.st_ino;
        g_book_progs_mtime = st.st_mtime;
        g_book_progs_size = st.st_size;
    }
    return true;
}

static bool books_prog_remove(const char *id) {
    books_prog_ensure_loaded();
    book_prog_t *hit = books_prog_find(id);
    if (!hit) return true;
    size_t idx = (size_t)(hit - g_book_progs);
    if (idx + 1 < g_book_progs_cnt) {
        memmove(&g_book_progs[idx], &g_book_progs[idx + 1],
                (g_book_progs_cnt - idx - 1) * sizeof(*g_book_progs));
    }
    g_book_progs_cnt--;
    if (books_prog_save()) return true;
    g_book_progs_loaded = false;
    return false;
}

static double books_prog_cb(const char *book_id, bool *finished_out, void *ud) {
    (void)ud;
    const book_prog_t *p = books_prog_find(book_id);
    if (!p) {
        if (finished_out) *finished_out = false;
        return 0.0;
    }
    if (finished_out) *finished_out = p->finished;
    return p->finished ? 1.0 : p->pct;
}

static void books_prog_fmt_json(const book_prog_t *p, char *buf, size_t bsz) {
    if (!p) {
        snprintf(buf, bsz, "null");
        return;
    }
    snprintf(buf, bsz,
             "{\"pct\":%.4f,\"pos\":%.4f,\"page\":%d,\"total\":%d,\"chapter\":%d,\"finished\":%s,\"updated_at\":%ld}",
             p->pct, p->pos, p->page, p->total, p->chapter, p->finished ? "true" : "false", p->updated_at);
}

static void handle_books_progress_get(int fd, const char *qs) {
    books_prog_ensure_loaded();
    char id[32] = "";
    if (query_param(qs, "id", id, sizeof(id)) && id[0]) {
        if (!books_valid_id16(id)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
            return;
        }
        char pbuf[256], out[384];
        books_prog_fmt_json(books_prog_find(id), pbuf, sizeof(pbuf));
        snprintf(out, sizeof(out), "{\"ok\":true,\"progress\":%s}", pbuf);
        send_json(fd, 200, "OK", out);
        return;
    }
    char *out = NULL;
    size_t olen = 0, ocap = 0;
    sb_puts(&out, &olen, &ocap, "{\"ok\":true,\"items\":{");
    for (size_t i = 0; i < g_book_progs_cnt; i++) {
        char pbuf[256], row[320];
        books_prog_fmt_json(&g_book_progs[i], pbuf, sizeof(pbuf));
        snprintf(row, sizeof(row), "%s\"%s\":%s", i ? "," : "", g_book_progs[i].id, pbuf);
        sb_puts(&out, &olen, &ocap, row);
    }
    sb_puts(&out, &olen, &ocap, "}}");
    if (out) { send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, olen); free(out); }
    else send_json(fd, 500, "Error", "{\"ok\":false}");
}

static bool books_prog_store(book_prog_t rec) {
    book_prog_t *existing = books_prog_find(rec.id);
    if (existing) {
        *existing = rec;
    } else {
        if (g_book_progs_cnt >= BOOKS_MAX_PROGRESS) {
            /* Evict oldest updated_at entry */
            size_t oldest = 0;
            for (size_t i = 1; i < g_book_progs_cnt; i++) {
                if (g_book_progs[i].updated_at < g_book_progs[oldest].updated_at) oldest = i;
            }
            g_book_progs[oldest] = rec;
        } else {
            if (g_book_progs_cnt >= g_book_progs_cap) {
                size_t nc = g_book_progs_cap ? g_book_progs_cap * 2 : 64;
                if (nc > BOOKS_MAX_PROGRESS) nc = BOOKS_MAX_PROGRESS;
                book_prog_t *na = realloc(g_book_progs, nc * sizeof(*na));
                if (!na) return false;
                g_book_progs = na;
                g_book_progs_cap = nc;
            }
            g_book_progs[g_book_progs_cnt++] = rec;
        }
        qsort(g_book_progs, g_book_progs_cnt, sizeof(*g_book_progs), cmp_book_prog);
    }

    if (books_prog_save()) return true;
    g_book_progs_loaded = false;
    return false;
}

static void handle_books_progress_post(int fd, const char *body) {
    char id[32] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !books_valid_id16(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    for (int i = 0; i < 16; i++) id[i] = (char)tolower((unsigned char)id[i]);
    books_prog_ensure_loaded();

    bool reset = false;
    if (book_json_get_bool(body, "reset", &reset) && reset) {
        if (!books_prog_remove(id)) { send_json(fd, 500, "Error", "{}"); return; }
        send_json(fd, 200, "OK", "{\"ok\":true,\"progress\":null}");
        return;
    }

    book_prog_t *existing = books_prog_find(id);
    book_prog_t rec;
    if (existing) {
        rec = *existing;
    } else {
        memset(&rec, 0, sizeof(rec));
        snprintf(rec.id, sizeof(rec.id), "%.16s", id);
    }

    double dv = 0.0;
    long lv = 0;
    bool has_fin = false, fin_val = false;
    if (book_json_get_double(body, "pct", &dv)) rec.pct = dv;
    if (book_json_get_double(body, "pos", &dv)) rec.pos = dv;
    if (json_get_int(body, "page", &lv) && lv >= 0 && lv <= 100000) rec.page = (int)lv;
    if (json_get_int(body, "total", &lv) && lv >= 0 && lv <= 100000) rec.total = (int)lv;
    if (json_get_int(body, "chapter", &lv) && lv >= 0 && lv <= 100000) rec.chapter = (int)lv;
    has_fin = book_json_get_bool(body, "finished", &fin_val);

    if (rec.pct < 0.0) rec.pct = 0.0;
    if (rec.pct > 1.0) rec.pct = 1.0;
    if (rec.pos < 0.0) rec.pos = 0.0;
    if (rec.pos > 1.0) rec.pos = 1.0;

    if (has_fin) {
        rec.finished = fin_val;
        if (fin_val) rec.pct = 1.0;
    } else {
        rec.finished = (rec.pct >= 0.98);
    }
    rec.updated_at = (long)time(NULL);

    if (!books_prog_store(rec)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char pbuf[256], resp[384];
    books_prog_fmt_json(&rec, pbuf, sizeof(pbuf));
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"progress\":%s}", pbuf);
    send_json(fd, 200, "OK", resp);
}

static bool books_resolve_by_id(const char *qs, korra_book_t *b_out, char *full_out, size_t fsz, int *err_code) {
    *err_code = 400;
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || !books_valid_id16(id)) return false;
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    if (!korra_books_get_by_id(cache_dir, id, b_out)) { *err_code = 404; return false; }
    if (!resolve_jailed_path(c.books_dir, b_out->rel_path, full_out, fsz, false)) { *err_code = 403; return false; }
    *err_code = 200;
    return true;
}

static void handle_books_status(int fd) {
    if (g_books_watch_overflow && access("/run/korra-on-battery", F_OK) && !books_is_scanning() && time(NULL) - g_books_last_auto_scan >= 10) {
        books_trigger_scan();
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    char cache_dir[540], ed[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_books_stats_t st;
    (void)korra_books_get_stats(cache_dir, &st);
    json_escape(c.books_dir, ed, sizeof(ed));
    char out[1536];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"books_dir\":\"%s\",\"opds_enabled\":%s,\"kosync_enabled\":%s,"
        "\"scanning\":%s,\"total_books\":%u,\"total_authors\":%u,\"total_bytes\":%llu,"
        "\"built_at\":%lld,\"formats\":{\"epub\":%u,\"fb2\":%u,\"pdf\":%u,\"cbz\":%u,\"cbr\":%u,\"mobi\":%u,\"other\":%u}}",
        ed, c.opds_enabled ? "true" : "false", c.kosync_enabled ? "true" : "false",
        books_is_scanning() ? "true" : "false",
        st.total_books, st.total_authors, (unsigned long long)st.total_bytes, (long long)st.built_at,
        st.fmt_epub, st.fmt_fb2, st.fmt_pdf, st.fmt_cbz, st.fmt_cbr, st.fmt_mobi, st.fmt_other);
    send_json(fd, 200, "OK", out);
}

static void handle_books_config(int fd, const char *body) {
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    char old_dir[256];
    snprintf(old_dir, sizeof(old_dir), "%s", c.books_dir);
    long iv = 0;
    if (json_get_int(body, "opds_enabled", &iv))   c.opds_enabled = iv ? 1 : 0;
    if (json_get_int(body, "kosync_enabled", &iv)) c.kosync_enabled = iv ? 1 : 0;
    char tmp_s[256];
    if (json_get_str(body, "books_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0])
        snprintf(c.books_dir, sizeof(c.books_dir), "%.255s", tmp_s);
    if (!debrid_dest_allowed(c.books_dir)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_books_dir\"}");
        return;
    }
    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/books", g_cfg_dir);
    mkdir(dir, 0700); chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/books.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s/.books.conf.tmp", dir);
    int cfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (cfd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }
    char buf[512];
    int blen = snprintf(buf, sizeof(buf), "BOOKS_DIR=%s\nBOOKS_OPDS=%d\nBOOKS_KOSYNC=%d\n",
                        c.books_dir, c.opds_enabled, c.kosync_enabled);
    bool ok = (blen > 0 && write_all(cfd, buf, (size_t)blen) == blen);
    (void)fsync(cfd); close(cfd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }
    chmod(path, 0600);
    if (strcmp(old_dir, c.books_dir) != 0) {
        books_watch_init();
        books_trigger_scan();
    }
    handle_books_status(fd);
}

static void handle_books_list(int fd, const char *qs) {
    char q[160] = "", fmt[16] = "", author[160] = "", off_s[16] = "0", lim_s[16] = "48", sort_s[16] = "";
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "fmt", fmt, sizeof(fmt));
    (void)query_param(qs, "author", author, sizeof(author));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    (void)query_param(qs, "sort", sort_s, sizeof(sort_s));
    size_t offset = (size_t)strtoul(off_s, NULL, 10);
    size_t limit = (size_t)strtoul(lim_s, NULL, 10);
    if (limit == 0 || limit > 100) limit = 48;
    bool recent = (strcmp(sort_s, "recent") == 0);

    books_prog_ensure_loaded();
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_book_t *items = calloc(limit, sizeof(korra_book_t));
    if (!items) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    size_t total = 0;
    size_t got = korra_books_query(cache_dir, q, fmt, author, recent, NULL, NULL, offset, limit, items, &total);

    char *out = NULL;
    size_t olen = 0, ocap = 0;
    char hdr[160];
    snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"total\":%zu,\"offset\":%zu,\"limit\":%zu,\"books\":[", total, offset, limit);
    sb_puts(&out, &olen, &ocap, hdr);
    for (size_t i = 0; i < got; i++) {
        const korra_book_t *b = &items[i];
        char et[520], ea[340], es[340], el[40], er[1040], ep[256];
        json_escape(b->title, et, sizeof(et));
        json_escape(b->author, ea, sizeof(ea));
        json_escape(b->series, es, sizeof(es));
        json_escape(b->lang, el, sizeof(el));
        json_escape(b->rel_path, er, sizeof(er));
        books_prog_fmt_json(books_prog_find(b->id), ep, sizeof(ep));
        char row[2900];
        snprintf(row, sizeof(row),
            "%s{\"id\":\"%s\",\"rel_path\":\"%s\",\"title\":\"%s\",\"author\":\"%s\",\"series\":\"%s\","
            "\"lang\":\"%s\",\"fmt\":\"%s\",\"size\":%llu,\"mtime\":%lld,\"has_cover\":%s,\"progress\":%s}",
            i ? "," : "", b->id, er, et, ea, es, el, b->fmt,
            (unsigned long long)b->size, (long long)b->mtime, b->cover_ext[0] ? "true" : "false", ep);
        sb_puts(&out, &olen, &ocap, row);
    }
    sb_puts(&out, &olen, &ocap, "]}");
    free(items);
    if (out) { send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, olen); free(out); }
    else send_json(fd, 500, "Error", "{\"ok\":false}");
}

static void handle_books_browse(int fd, const char *qs) {
    char dir[512] = "", sort_s[16] = "";
    (void)query_param(qs, "dir", dir, sizeof(dir));
    (void)query_param(qs, "sort", sort_s, sizeof(sort_s));
    bool recent = (strcmp(sort_s, "recent") == 0);

    /* Normalize leading/trailing slashes */
    char *dp = dir;
    while (*dp == '/') dp++;
    size_t dl = strlen(dp);
    while (dl > 0 && dp[dl - 1] == '/') dp[--dl] = '\0';
    if (strstr(dp, "..") != NULL) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }

    books_prog_ensure_loaded();
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));

    korra_book_folder_t *folders = NULL;
    size_t fcnt = 0;
    korra_book_t *books = NULL;
    size_t bcnt = 0;
    if (!korra_books_browse(cache_dir, dp, recent, books_prog_cb, NULL, &folders, &fcnt, &books, &bcnt)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }

    char *out = NULL;
    size_t olen = 0, ocap = 0;
    char edir[1040], hdr[1200];
    json_escape(dp, edir, sizeof(edir));
    snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"dir\":\"%s\",\"folders\":[", edir);
    sb_puts(&out, &olen, &ocap, hdr);

    for (size_t i = 0; i < fcnt; i++) {
        const korra_book_folder_t *f = &folders[i];
        char en[520], epath[1040], row[2048];
        json_escape(f->name, en, sizeof(en));
        json_escape(f->path, epath, sizeof(epath));
        int pct_int = f->book_count ? (int)((f->progress_sum * 100.0) / (double)f->book_count + 0.5) : 0;
        if (pct_int > 100) pct_int = 100;
        bool all_fin = (f->book_count > 0 && f->finished_count >= f->book_count);
        if (all_fin) pct_int = 100;
        snprintf(row, sizeof(row),
            "%s{\"name\":\"%s\",\"path\":\"%s\",\"book_count\":%u,\"finished_count\":%u,"
            "\"all_finished\":%s,\"progress_pct\":%d,\"total_bytes\":%llu,\"latest_mtime\":%lld,"
            "\"cover_book_id\":\"%s\",\"has_subdirs\":%s}",
            i ? "," : "", en, epath, f->book_count, f->finished_count,
            all_fin ? "true" : "false", pct_int, (unsigned long long)f->total_bytes,
            (long long)f->latest_mtime, f->cover_book_id, f->has_subdirs ? "true" : "false");
        sb_puts(&out, &olen, &ocap, row);
    }

    sb_puts(&out, &olen, &ocap, "],\"books\":[");
    for (size_t i = 0; i < bcnt; i++) {
        const korra_book_t *b = &books[i];
        char et[520], ea[340], es[340], el[40], er[1040], ep[256];
        json_escape(b->title, et, sizeof(et));
        json_escape(b->author, ea, sizeof(ea));
        json_escape(b->series, es, sizeof(es));
        json_escape(b->lang, el, sizeof(el));
        json_escape(b->rel_path, er, sizeof(er));
        books_prog_fmt_json(books_prog_find(b->id), ep, sizeof(ep));
        char row[2900];
        snprintf(row, sizeof(row),
            "%s{\"id\":\"%s\",\"rel_path\":\"%s\",\"title\":\"%s\",\"author\":\"%s\",\"series\":\"%s\","
            "\"lang\":\"%s\",\"fmt\":\"%s\",\"size\":%llu,\"mtime\":%lld,\"has_cover\":%s,\"progress\":%s}",
            i ? "," : "", b->id, er, et, ea, es, el, b->fmt,
            (unsigned long long)b->size, (long long)b->mtime, b->cover_ext[0] ? "true" : "false", ep);
        sb_puts(&out, &olen, &ocap, row);
    }
    sb_puts(&out, &olen, &ocap, "]}");

    free(folders);
    free(books);
    if (out) { send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, olen); free(out); }
    else send_json(fd, 500, "Error", "{\"ok\":false}");
}

static void handle_books_epub_meta(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_json(fd, ec, ec == 404 ? "Not Found" : (ec == 403 ? "Forbidden" : "Bad Request"),
                  "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (strcasecmp(b.fmt, "epub") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"not_epub\"}");
        return;
    }
    char *json = NULL;
    size_t jlen = 0;
    if (!korra_books_epub_meta(full, &json, &jlen) || !json) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"epub_parse_failed\"}");
        return;
    }
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, json, jlen);
    free(json);
}

static void handle_books_epub_asset(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_http(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    if (strcasecmp(b.fmt, "epub") != 0) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Request\n", 12);
        return;
    }
    char apath[512] = "";
    if (!query_param(qs, "path", apath, sizeof(apath)) || !apath[0]) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Missing path\n", 13);
        return;
    }
    uint8_t *data = NULL;
    size_t dlen = 0;
    char mime[96] = "";
    if (!korra_books_epub_asset(full, apath, &data, &dlen, mime, sizeof(mime)) || !data) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Asset Not Found\n", 16);
        return;
    }
    send_http(fd, 200, "OK", mime,
              "Content-Security-Policy: default-src 'none'; sandbox\r\nCache-Control: private, max-age=3600\r\n",
              data, dlen);
    free(data);
}

static void handle_books_fb2_content(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_json(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (strcasecmp(b.fmt, "fb2") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"not_fb2\"}");
        return;
    }
    char *xml = NULL;
    size_t xlen = 0;
    if (!korra_books_fb2_content(full, &xml, &xlen) || !xml) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"fb2_parse_failed\"}");
        return;
    }
    send_http(fd, 200, "OK", "application/xml; charset=utf-8",
              "Content-Security-Policy: default-src 'none'; sandbox\r\nCache-Control: private, max-age=300\r\n",
              xml, xlen);
    free(xml);
}

static void handle_books_comic_pages(int fd, const char *qs, bool komga) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_json(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    bool is_cbr = (strcasecmp(b.fmt, "cbr") == 0);
    bool is_cbz = (strcasecmp(b.fmt, "cbz") == 0);
    if (!is_cbz && !is_cbr) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"not_comic\"}");
        return;
    }
    char **names = NULL;
    size_t cnt = 0;
    if (!korra_books_comic_list(full, is_cbr, &names, &cnt)) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"comic_parse_failed\"}");
        return;
    }
    char *out = NULL;
    size_t olen = 0, ocap = 0;
    char hdr[96];
    snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"total\":%zu,\"pages\":[", cnt);
    korra_page_size_t *sizes = komga && cnt ? calloc(cnt, sizeof(*sizes)) : NULL;
    if (sizes) korra_books_page_sizes(full, names, cnt, sizes);
    bool ok = sb_append(&out, &olen, &ocap, komga ? "[" : hdr, komga ? 1 : strlen(hdr));
    for (size_t i = 0; i < cnt; i++) {
        char en[2048], row[2304];
        json_escape(names[i], en, sizeof(en));
        const char *mime = safe_preview_mime(names[i]);
        char width[16] = "null", height[16] = "null";
        if (sizes && sizes[i].w && sizes[i].h && sizes[i].w <= 100000 && sizes[i].h <= 100000) {
            snprintf(width, sizeof(width), "%u", sizes[i].w);
            snprintf(height, sizeof(height), "%u", sizes[i].h);
        }
        int n = komga ? snprintf(row, sizeof(row), "%s{\"number\":%zu,\"fileName\":\"%s\",\"mediaType\":\"%s\","
                  "\"width\":%s,\"height\":%s,\"sizeBytes\":null,\"size\":\"\"}",
                  i ? "," : "", i+1, en, mime, width, height)
            : snprintf(row, sizeof(row), "%s\"%s\"", i ? "," : "", en);
        ok = ok && n > 0 && (size_t)n < sizeof(row) && sb_append(&out, &olen, &ocap, row, (size_t)n);
        free(names[i]);
    }
    free(sizes);
    free(names);
    if (!ok || !sb_append(&out, &olen, &ocap, komga ? "]" : "]}", komga ? 1 : 2)) { free(out); out = NULL; }
    if (out) { send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, olen); free(out); }
    else send_json(fd, 500, "Error", "{\"ok\":false}");
}

static void handle_books_comic_page(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_http(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    bool is_cbr = (strcasecmp(b.fmt, "cbr") == 0);
    bool is_cbz = (strcasecmp(b.fmt, "cbz") == 0);
    if (!is_cbz && !is_cbr) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Request\n", 12);
        return;
    }
    char idx_s[16] = "";
    if (!query_param(qs, "idx", idx_s, sizeof(idx_s)) || !isdigit((unsigned char)idx_s[0])) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Index\n", 10);
        return;
    }
    size_t pidx = (size_t)strtoul(idx_s, NULL, 10);
    /* Inflating + sending multi-MB pages blocks the single-threaded event loop (Webtoon
     * mode requests many pages at once). Offload to a short-lived worker; cap concurrent
     * comic workers to bound RAM (~2x page size each) on 512 MiB hardware. */
    reap_workers();
    if (g_active_workers >= 3) {
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 1\r\n", "Busy\n", 5);
        return;
    }
    pid_t pid = fork();
    if (pid > 0) {
        register_worker_pid(pid);
        g_client_conn.handed_off = true;
        return;
    }
    bool in_child = (pid == 0);
    if (in_child) {
        close_worker_inherited_fds();
        struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    uint8_t *data = NULL;
    size_t dlen = 0;
    char mime[64] = "";
    if (!korra_books_comic_page(full, is_cbr, pidx, &data, &dlen, mime, sizeof(mime)) || !data) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Page Not Found\n", 15);
    } else {
        send_http(fd, 200, "OK", mime, "Cache-Control: private, max-age=3600\r\n", data, dlen);
        free(data);
    }
    if (in_child) {
#ifdef KORRA_TLS
        if (g_client_conn.is_tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
}

static void handle_books_mobi_content(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_json(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (strcasecmp(b.fmt, "mobi") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"not_mobi\"}");
        return;
    }
    char *html = NULL;
    size_t hlen = 0;
    int rc = korra_books_mobi_content(full, &html, &hlen);
    if (rc == -2) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"drm_protected\"}");
        return;
    }
    if (rc == -3) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"unsupported_compression\"}");
        return;
    }
    if (rc != 0 || !html) {
        send_json(fd, 422, "Unprocessable Entity", "{\"ok\":false,\"error\":\"mobi_parse_failed\"}");
        return;
    }
    send_http(fd, 200, "OK", "text/html; charset=utf-8",
              "Content-Security-Policy: default-src 'none'; sandbox\r\nCache-Control: private, max-age=300\r\n",
              html, hlen);
    free(html);
}

static void handle_books_mobi_image(int fd, const char *qs) {
    korra_book_t b;
    char full[PATH_MAX];
    int ec = 0;
    if (!books_resolve_by_id(qs, &b, full, sizeof(full), &ec)) {
        send_http(fd, ec, ec == 404 ? "Not Found" : "Bad Request", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    if (strcasecmp(b.fmt, "mobi") != 0) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Request\n", 12);
        return;
    }
    char idx_s[16] = "";
    if (!query_param(qs, "idx", idx_s, sizeof(idx_s)) || !isdigit((unsigned char)idx_s[0])) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Index\n", 10);
        return;
    }
    uint32_t ridx = (uint32_t)strtoul(idx_s, NULL, 10);
    uint8_t *data = NULL;
    size_t dlen = 0;
    char mime[64] = "";
    if (!korra_books_mobi_image(full, ridx, &data, &dlen, mime, sizeof(mime)) || !data) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Image Not Found\n", 16);
        return;
    }
    send_http(fd, 200, "OK", mime, "Cache-Control: private, max-age=3600\r\n", data, dlen);
    free(data);
}

static void handle_books_cover(int fd, const char *qs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_book_t b;
    if (!korra_books_get_by_id(cache_dir, id, &b) || !b.cover_ext[0]) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover\n", 9);
        return;
    }
    char cpath[640];
    snprintf(cpath, sizeof(cpath), "%s/covers/%s.%s", cache_dir, b.id, b.cover_ext);
    int cfd = open(cpath, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (cfd < 0 || fstat(cfd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > KBOOK_MAX_COVER) {
        if (cfd >= 0) close(cfd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover\n", 9);
        return;
    }
    const char *ct = strcmp(b.cover_ext, "png") == 0 ? "image/png"
                   : strcmp(b.cover_ext, "webp") == 0 ? "image/webp" : "image/jpeg";
    uint8_t *buf = malloc((size_t)st.st_size);
    if (!buf || read(cfd, buf, (size_t)st.st_size) != st.st_size) {
        free(buf); close(cfd);
        send_http(fd, 500, "Error", "text/plain", NULL, "Read error\n", 11);
        return;
    }
    close(cfd);
    send_http(fd, 200, "OK", ct, "Cache-Control: private, max-age=86400\r\n", buf, (size_t)st.st_size);
    free(buf);
}

static void handle_books_download(int fd, const char *qs, const char *hdrs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    char inl_s[8] = "";
    bool is_inline = (query_param(qs, "inline", inl_s, sizeof(inl_s)) && strcmp(inl_s, "1") == 0);
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_book_t b;
    if (!korra_books_get_by_id(cache_dir, id, &b)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(c.books_dir, b.rel_path, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (ffd < 0 || fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (ffd >= 0) close(ffd);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    const char *base = strrchr(b.rel_path, '/');
    base = base ? base + 1 : b.rel_path;
    char safe_name[256];
    size_t sj = 0;
    for (size_t i = 0; base[i] && sj + 1 < sizeof(safe_name); i++) {
        unsigned char ch = (unsigned char)base[i];
        if (ch < 0x20 || ch == 0x7f || ch == '"' || ch == '\\' || ch == ';') continue;
        safe_name[sj++] = (char)ch;
    }
    if (sj == 0) strcpy(safe_name, "book.epub"); else safe_name[sj] = '\0';

    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool partial = false;
    const char *rng = hdrs ? strcasestr(hdrs, "\r\nRange:") : NULL;
    if (rng) {
        const char *eq = strstr(rng, "bytes=");
        if (eq) {
            eq += 6;
            const char *dash = strchr(eq, '-');
            if (dash) {
                if (dash == eq) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { start = total > suf ? total - suf : 0; partial = true; }
                } else {
                    start = strtoll(eq, NULL, 10);
                    if (isdigit((unsigned char)dash[1])) end = strtoll(dash + 1, NULL, 10);
                    partial = true;
                }
            }
        }
    }
    if (partial && (start < 0 || start >= total || end < start)) {
        close(ffd);
        char r416[256];
        int n = snprintf(r416, sizeof(r416),
            "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%lld\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            (long long)total);
        if (n > 0) (void)net_write_all(fd, r416, (size_t)n);
        return;
    }
    if (end >= total && total > 0) end = total - 1;
    int64_t send_len = (total == 0) ? 0 : (end - start + 1);
    const char *disp = is_inline ? "inline" : "attachment";

    char hdr[896];
    int hn = partial
        ? snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Content-Disposition: %s; filename=\"%s\"\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\n"
            "Accept-Ranges: bytes\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Cache-Control: no-store\r\n"
            "Content-Length: %lld\r\n"
            "Connection: close\r\n\r\n",
            korra_books_mime(b.fmt), disp, safe_name,
            (long long)start, (long long)end, (long long)total, (long long)send_len)
        : snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Content-Disposition: %s; filename=\"%s\"\r\n"
            "Accept-Ranges: bytes\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Cache-Control: no-store\r\n"
            "Content-Length: %lld\r\n"
            "Connection: close\r\n\r\n",
            korra_books_mime(b.fmt), disp, safe_name, (long long)send_len);

    if (send_len > 262144 || partial) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, ffd, start, send_len);
            }
            close(ffd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }
    if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);
    stream_fd_to_client(fd, ffd, start, send_len);
    close(ffd);
}

static bool valid_book_upload_name(const char *name) {
    if (!name || !name[0] || name[0] == '.' || strchr(name, '/') || strchr(name, '\\') || strstr(name, ".."))
        return false;
    size_t n = strlen(name);
    if (n > 200) return false;
    if (n > 8 && strcasecmp(name + n - 8, ".fb2.zip") == 0) return true;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".epub") == 0 || strcasecmp(dot, ".fb2") == 0 ||
           strcasecmp(dot, ".pdf") == 0 || strcasecmp(dot, ".cbz") == 0 ||
           strcasecmp(dot, ".cbr") == 0 || strcasecmp(dot, ".mobi") == 0 ||
           strcasecmp(dot, ".azw3") == 0 || strcasecmp(dot, ".djvu") == 0;
}

static void handle_books_upload(int fd, const char *qs, const uint8_t *initial, size_t init_len, int64_t content_len) {
    char name[256] = "";
    if (!query_param(qs, "name", name, sizeof(name)) || !valid_book_upload_name(name) || content_len <= 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_book_file\"}");
        return;
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    mkdir(c.books_dir, 0755);
    fm_align_shared_path(c.books_dir);
    char full[PATH_MAX];
    if (!resolve_jailed_path(c.books_dir, name, full, sizeof(full), true)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int ffd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (ffd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"create_failed\"}"); return; }
    int64_t written = 0;
    if (init_len > 0) {
        size_t take = (int64_t)init_len > content_len ? (size_t)content_len : init_len;
        if (write_all(ffd, initial, take) < 0) { close(ffd); unlink(full); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
        written += (int64_t)take;
    }
    uint8_t *io = malloc(IO_BUF_SZ);
    while (io && written < content_len) {
        size_t want = (content_len - written) > IO_BUF_SZ ? IO_BUF_SZ : (size_t)(content_len - written);
        ssize_t n = net_read(fd, io, want);
        if (n <= 0) break;
        if (write_all(ffd, io, (size_t)n) < 0) { free(io); close(ffd); unlink(full); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}"); return; }
        written += n;
    }
    free(io);
    (void)fsync(ffd);
    close(ffd);
    fm_align_shared_path(full);
    books_trigger_scan();
    send_json(fd, 200, "OK", "{\"ok\":true,\"scanning\":true}");
}

static void handle_books_delete(int fd, const char *body) {
    char id[32] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_book_t b;
    if (!korra_books_get_by_id(cache_dir, id, &b)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    char full[PATH_MAX];
    if (!resolve_jailed_path(c.books_dir, b.rel_path, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (unlink(full) != 0) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }
    if (b.cover_ext[0]) {
        char cpath[640];
        snprintf(cpath, sizeof(cpath), "%s/covers/%s.%s", cache_dir, b.id, b.cover_ext);
        unlink(cpath);
    }
    books_prog_remove(b.id);
    books_trigger_scan();
    if (trashed) {
        char out[128];
        snprintf(out, sizeof(out), "{\"ok\":true,\"trashed\":true,\"id\":\"%s\"}", tid);
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 200, "OK", "{\"ok\":true,\"trashed\":false}");
    }
}

static bool books_normalize_folder_rel(const char *raw, char *out, size_t osz) {
    if (!raw || !out || osz < 2) return false;
    const char *p = raw;
    while (*p == '/') p++;
    size_t l = strlen(p);
    while (l > 0 && p[l - 1] == '/') l--;
    if (l == 0 || l >= osz) return false;
    for (size_t i = 0; i < l; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7f || c == '\\') return false;
    }
    memcpy(out, p, l);
    out[l] = '\0';
    if (strstr(out, "..") != NULL) return false;
    return true;
}

static void books_prog_set_mem(book_prog_t rec) {
    book_prog_t *existing = books_prog_find(rec.id);
    if (existing) {
        *existing = rec;
        return;
    }
    if (g_book_progs_cnt >= BOOKS_MAX_PROGRESS) {
        size_t oldest = 0;
        for (size_t i = 1; i < g_book_progs_cnt; i++) {
            if (g_book_progs[i].updated_at < g_book_progs[oldest].updated_at) oldest = i;
        }
        g_book_progs[oldest] = rec;
    } else {
        if (g_book_progs_cnt >= g_book_progs_cap) {
            size_t nc = g_book_progs_cap ? g_book_progs_cap * 2 : 64;
            if (nc > BOOKS_MAX_PROGRESS) nc = BOOKS_MAX_PROGRESS;
            book_prog_t *na = realloc(g_book_progs, nc * sizeof(*na));
            if (!na) return;
            g_book_progs = na;
            g_book_progs_cap = nc;
        }
        g_book_progs[g_book_progs_cnt++] = rec;
    }
    qsort(g_book_progs, g_book_progs_cnt, sizeof(*g_book_progs), cmp_book_prog);
}

static void books_prog_remove_mem(const char *id) {
    book_prog_t *hit = books_prog_find(id);
    if (!hit) return;
    size_t idx = (size_t)(hit - g_book_progs);
    if (idx + 1 < g_book_progs_cnt) {
        memmove(&g_book_progs[idx], &g_book_progs[idx + 1],
                (g_book_progs_cnt - idx - 1) * sizeof(*g_book_progs));
    }
    g_book_progs_cnt--;
}

static void handle_books_folder_progress(int fd, const char *body) {
    char raw_dir[512] = "", dir[512] = "";
    if (!json_get_str(body, "dir", raw_dir, sizeof(raw_dir)) ||
        !books_normalize_folder_rel(raw_dir, dir, sizeof(dir))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }
    bool finished = true;
    (void)book_json_get_bool(body, "finished", &finished);

    books_prog_ensure_loaded();
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));

    korra_book_t *books = NULL;
    size_t cnt = korra_books_in_folder(cache_dir, dir, &books);
    long now = (long)time(NULL);
    for (size_t i = 0; i < cnt; i++) {
        if (finished) {
            book_prog_t *ex = books_prog_find(books[i].id);
            book_prog_t rec;
            if (ex) {
                rec = *ex;
            } else {
                memset(&rec, 0, sizeof(rec));
                snprintf(rec.id, sizeof(rec.id), "%.16s", books[i].id);
            }
            rec.pct = 1.0;
            rec.finished = true;
            rec.updated_at = now;
            books_prog_set_mem(rec);
        } else {
            books_prog_remove_mem(books[i].id);
        }
    }
    free(books);

    if (cnt > 0 && !books_prog_save()) {
        g_book_progs_loaded = false;
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"updated\":%zu,\"finished\":%s}",
             cnt, finished ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_books_folder_delete(int fd, const char *body) {
    char raw_dir[512] = "", dir[512] = "";
    if (!json_get_str(body, "dir", raw_dir, sizeof(raw_dir)) ||
        !books_normalize_folder_rel(raw_dir, dir, sizeof(dir))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);

    char raw_full[PATH_MAX];
    int rn = snprintf(raw_full, sizeof(raw_full), "%s/%s", c.books_dir, dir);
    if (rn <= 0 || (size_t)rn >= sizeof(raw_full)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }
    struct stat lst;
    if (lstat(raw_full, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode) || !S_ISDIR(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_directory\"}");
        return;
    }

    char books_real[PATH_MAX], full[PATH_MAX];
    if (!realpath(c.books_dir, books_real) ||
        !resolve_jailed_path(c.books_dir, dir, full, sizeof(full), false) ||
        strcmp(full, books_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }

    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    books_prog_ensure_loaded();
    korra_book_t *books = NULL;
    size_t cnt = korra_books_in_folder(cache_dir, dir, &books);

    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (remove_tree_jailed(full, 0) != 0) {
            free(books);
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        free(books);
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }

    for (size_t i = 0; i < cnt; i++) {
        if (books[i].cover_ext[0]) {
            char cpath[640];
            snprintf(cpath, sizeof(cpath), "%s/covers/%s.%s", cache_dir, books[i].id, books[i].cover_ext);
            unlink(cpath);
        }
        books_prog_remove_mem(books[i].id);
    }
    free(books);
    if (cnt > 0) (void)books_prog_save();
    books_trigger_scan();

    char out[160];
    if (trashed)
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%zu,\"trashed\":true,\"id\":\"%s\"}", cnt, tid);
    else
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%zu,\"trashed\":false}", cnt);
    send_json(fd, 200, "OK", out);
}

typedef struct {
    char     *full_path;
    char     *arc_name;
    uint16_t  name_len;
    uint64_t  size;
    time_t    mtime;
    uint64_t  lfh_off;
    uint32_t  crc;
} book_zip_ent_t;

static void bzip_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}
static void bzip_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}
static void bzip_wr64(uint8_t *p, uint64_t v) {
    bzip_wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    bzip_wr32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static void bzip_dos_time(time_t t, uint16_t *dt_out, uint16_t *dd_out) {
    struct tm tm;
    if (!localtime_r(&t, &tm)) {
        *dt_out = 0; *dd_out = (1U << 5) | 1U;
        return;
    }
    int yr = tm.tm_year + 1900;
    if (yr < 1980) yr = 1980;
    if (yr > 2107) yr = 2107;
    *dt_out = (uint16_t)(((tm.tm_hour & 31) << 11) | ((tm.tm_min & 63) << 5) | ((tm.tm_sec / 2) & 31));
    *dd_out = (uint16_t)((((yr - 1980) & 127) << 9) | (((tm.tm_mon + 1) & 15) << 5) | (tm.tm_mday & 31));
}

static void bzip_collect_dir(const char *fs_dir, const char *arc_pfx, int depth,
                             book_zip_ent_t **arr, size_t *cnt, size_t *cap) {
    if (depth > 16 || *cnt >= 4096) return;
    DIR *d = opendir(fs_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && *cnt < 4096) {
        if (de->d_name[0] == '.') continue;
        char child[PATH_MAX];
        int cn = snprintf(child, sizeof(child), "%s/%s", fs_dir, de->d_name);
        if (cn <= 0 || (size_t)cn >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        char aname[1024];
        int an = arc_pfx[0]
            ? snprintf(aname, sizeof(aname), "%s/%s", arc_pfx, de->d_name)
            : snprintf(aname, sizeof(aname), "%s", de->d_name);
        if (an <= 0 || (size_t)an >= sizeof(aname) || an > 4096) continue;
        if (S_ISDIR(st.st_mode)) {
            bzip_collect_dir(child, aname, depth + 1, arr, cnt, cap);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        if (*cnt >= *cap) {
            size_t nc = *cap ? (*cap) * 2 : 64;
            if (nc > 4096) nc = 4096;
            book_zip_ent_t *na = realloc(*arr, nc * sizeof(*na));
            if (!na) break;
            *arr = na;
            *cap = nc;
        }
        book_zip_ent_t *e = &(*arr)[*cnt];
        memset(e, 0, sizeof(*e));
        e->full_path = strdup(child);
        e->arc_name  = strdup(aname);
        if (!e->full_path || !e->arc_name) {
            free(e->full_path); free(e->arc_name);
            break;
        }
        e->name_len = (uint16_t)an;
        e->size     = (uint64_t)(st.st_size > 0 ? st.st_size : 0);
        e->mtime    = st.st_mtime;
        (*cnt)++;
    }
    closedir(d);
}

static int cmp_bzip_ent(const void *a, const void *b) {
    const book_zip_ent_t *ea = (const book_zip_ent_t *)a;
    const book_zip_ent_t *eb = (const book_zip_ent_t *)b;
    return strcmp(ea->arc_name, eb->arc_name);
}

static void bzip_free_all(book_zip_ent_t *arr, size_t cnt) {
    for (size_t i = 0; i < cnt; i++) {
        free(arr[i].full_path);
        free(arr[i].arc_name);
    }
    free(arr);
}

static void handle_books_folder_download(int fd, const char *qs) {
    char raw_dir[512] = "", dir[512] = "";
    if (!query_param(qs, "dir", raw_dir, sizeof(raw_dir)) ||
        !books_normalize_folder_rel(raw_dir, dir, sizeof(dir))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }
    web_books_cfg_t c;
    web_books_cfg_load(&c);

    char raw_full[PATH_MAX];
    int rn = snprintf(raw_full, sizeof(raw_full), "%s/%s", c.books_dir, dir);
    if (rn <= 0 || (size_t)rn >= sizeof(raw_full)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }
    struct stat lst;
    if (lstat(raw_full, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode) || !S_ISDIR(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_directory\"}");
        return;
    }

    char books_real[PATH_MAX], full[PATH_MAX];
    if (!realpath(c.books_dir, books_real) ||
        !resolve_jailed_path(c.books_dir, dir, full, sizeof(full), false) ||
        strcmp(full, books_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_dir\"}");
        return;
    }

    const char *base = strrchr(dir, '/');
    base = base ? base + 1 : dir;
    char safe_base[220];
    size_t sj = 0;
    for (size_t i = 0; base[i] && sj + 1 < sizeof(safe_base); i++) {
        unsigned char ch = (unsigned char)base[i];
        if (ch < 0x20 || ch == 0x7f || ch == '"' || ch == '\\' || ch == '/' || ch == ';') continue;
        safe_base[sj++] = (char)ch;
    }
    if (sj == 0) snprintf(safe_base, sizeof(safe_base), "books");
    else safe_base[sj] = '\0';

    book_zip_ent_t *ents = NULL;
    size_t nfiles = 0, cap = 0;
    bzip_collect_dir(full, safe_base, 0, &ents, &nfiles, &cap);
    if (nfiles == 0) {
        bzip_free_all(ents, nfiles);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"empty_folder\"}");
        return;
    }
    if (nfiles > 1) qsort(ents, nfiles, sizeof(*ents), cmp_bzip_ent);

    /* Precompute exact ZIP/ZIP64 byte length for browser download progress bar */
    uint64_t cur_off = 0;
    for (size_t i = 0; i < nfiles; i++) {
        ents[i].lfh_off = cur_off;
        bool z64_dd = (ents[i].size >= 0xFFFFFFFFULL);
        cur_off += 30ULL + ents[i].name_len + (z64_dd ? 20ULL : 0ULL);
        cur_off += ents[i].size;
        cur_off += (z64_dd ? 24ULL : 16ULL);
    }
    uint64_t cd_off = cur_off;
    uint64_t cd_size = 0;
    for (size_t i = 0; i < nfiles; i++) {
        bool z64_sz  = (ents[i].size >= 0xFFFFFFFFULL);
        bool z64_off = (ents[i].lfh_off >= 0xFFFFFFFFULL);
        uint16_t ex  = (z64_sz || z64_off) ? (uint16_t)(4 + (z64_sz ? 16 : 0) + (z64_off ? 8 : 0)) : 0;
        cd_size += 46ULL + ents[i].name_len + ex;
    }
    cur_off += cd_size;
    bool need_z64_eocd = (cd_off >= 0xFFFFFFFFULL || cd_size >= 0xFFFFFFFFULL || nfiles >= 0xFFFFU);
    uint64_t z64_eocd_off = cur_off;
    if (need_z64_eocd) cur_off += 56ULL + 20ULL;
    cur_off += 22ULL;

    char hdr[896];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename=\"%s.zip\"\r\n"
        "Content-Length: %llu\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        safe_base, (unsigned long long)cur_off);

    reap_workers();
    if (g_active_workers >= MAX_STREAM_WORKERS) {
        bzip_free_all(ents, nfiles);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Busy\n", 5);
        return;
    }

    pid_t pid = fork();
    if (pid < 0) {
        bzip_free_all(ents, nfiles);
        send_http(fd, 500, "Error", "text/plain", NULL, "Fork failed\n", 12);
        return;
    }
    if (pid > 0) {
        register_worker_pid(pid);
        bzip_free_all(ents, nfiles);
        g_client_conn.handed_off = true;
        return;
    }

    /* Worker process: stream ZIP/ZIP64 STORE archive directly to client with ~128 KiB RAM */
    close_worker_inherited_fds();
    struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn);
    const size_t io_sz = 131072;
    uint8_t *io = ok ? malloc(io_sz) : NULL;
    if (!io) ok = false;

    for (size_t i = 0; ok && i < nfiles; i++) {
        book_zip_ent_t *e = &ents[i];
        bool z64_dd = (e->size >= 0xFFFFFFFFULL);
        uint16_t dt = 0, dd = 0;
        bzip_dos_time(e->mtime, &dt, &dd);

        uint8_t lfh[50];
        memset(lfh, 0, sizeof(lfh));
        bzip_wr32(lfh + 0, 0x04034b50U);
        bzip_wr16(lfh + 4, z64_dd ? 45 : 20);
        bzip_wr16(lfh + 6, 0x0808U); /* UTF-8 + Data Descriptor */
        bzip_wr16(lfh + 8, 0);       /* STORE */
        bzip_wr16(lfh + 10, dt);
        bzip_wr16(lfh + 12, dd);
        bzip_wr16(lfh + 26, e->name_len);
        bzip_wr16(lfh + 28, z64_dd ? 20 : 0);

        if (net_write_all(fd, lfh, 30) != 30 ||
            net_write_all(fd, e->arc_name, e->name_len) != (ssize_t)e->name_len) {
            ok = false; break;
        }
        if (z64_dd) {
            uint8_t ex[20];
            bzip_wr16(ex + 0, 0x0001U);
            bzip_wr16(ex + 2, 16);
            bzip_wr64(ex + 4, 0ULL);
            bzip_wr64(ex + 12, 0ULL);
            if (net_write_all(fd, ex, 20) != 20) { ok = false; break; }
        }

        int ffd = open(e->full_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (ffd < 0) { ok = false; break; }
        if (e->size >= 262144ULL) (void)posix_fadvise(ffd, 0, (off_t)e->size, POSIX_FADV_SEQUENTIAL);
        uLong crc = crc32(0L, Z_NULL, 0);
        uint64_t rem = e->size;
        uint64_t pos = 0, evict_base = 0;
        while (rem > 0) {
            size_t want = rem > io_sz ? io_sz : (size_t)rem;
            ssize_t n = read(ffd, io, want);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { ok = false; break; }
            crc = crc32(crc, io, (uInt)n);
            if (net_write_all(fd, io, (size_t)n) != n) { ok = false; break; }
            rem -= (uint64_t)n;
            pos += (uint64_t)n;
            if (pos - evict_base >= 8ULL * 1024ULL * 1024ULL) {
                uint64_t end_a = pos & ~4095ULL;
                if (end_a > evict_base) {
                    (void)posix_fadvise(ffd, (off_t)evict_base, (off_t)(end_a - evict_base), POSIX_FADV_DONTNEED);
                    evict_base = end_a;
                }
            }
        }
        if (e->size >= 262144ULL) (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
        close(ffd);
        if (!ok) break;
        e->crc = (uint32_t)crc;

        uint8_t ddesc[24];
        bzip_wr32(ddesc + 0, 0x08074b50U);
        bzip_wr32(ddesc + 4, e->crc);
        if (z64_dd) {
            bzip_wr64(ddesc + 8, e->size);
            bzip_wr64(ddesc + 16, e->size);
            if (net_write_all(fd, ddesc, 24) != 24) { ok = false; break; }
        } else {
            bzip_wr32(ddesc + 8, (uint32_t)e->size);
            bzip_wr32(ddesc + 12, (uint32_t)e->size);
            if (net_write_all(fd, ddesc, 16) != 16) { ok = false; break; }
        }
    }

    for (size_t i = 0; ok && i < nfiles; i++) {
        book_zip_ent_t *e = &ents[i];
        bool z64_sz  = (e->size >= 0xFFFFFFFFULL);
        bool z64_off = (e->lfh_off >= 0xFFFFFFFFULL);
        uint16_t ex_len = (z64_sz || z64_off) ? (uint16_t)(4 + (z64_sz ? 16 : 0) + (z64_off ? 8 : 0)) : 0;
        uint16_t dt = 0, dd = 0;
        bzip_dos_time(e->mtime, &dt, &dd);

        uint8_t cd[46];
        memset(cd, 0, sizeof(cd));
        bzip_wr32(cd + 0, 0x02014b50U);
        bzip_wr16(cd + 4, (uint16_t)((3U << 8) | ((z64_sz || z64_off) ? 45U : 20U)));
        bzip_wr16(cd + 6, (z64_sz || z64_off) ? 45 : 20);
        bzip_wr16(cd + 8, 0x0808U);
        bzip_wr16(cd + 10, 0);
        bzip_wr16(cd + 12, dt);
        bzip_wr16(cd + 14, dd);
        bzip_wr32(cd + 16, e->crc);
        bzip_wr32(cd + 20, z64_sz ? 0xFFFFFFFFU : (uint32_t)e->size);
        bzip_wr32(cd + 24, z64_sz ? 0xFFFFFFFFU : (uint32_t)e->size);
        bzip_wr16(cd + 28, e->name_len);
        bzip_wr16(cd + 30, ex_len);
        bzip_wr32(cd + 38, (0100644U << 16));
        bzip_wr32(cd + 42, z64_off ? 0xFFFFFFFFU : (uint32_t)e->lfh_off);

        if (net_write_all(fd, cd, 46) != 46 ||
            net_write_all(fd, e->arc_name, e->name_len) != (ssize_t)e->name_len) {
            ok = false; break;
        }
        if (ex_len > 0) {
            uint8_t ex[32];
            size_t ep = 0;
            bzip_wr16(ex + ep, 0x0001U); ep += 2;
            bzip_wr16(ex + ep, (uint16_t)(ex_len - 4)); ep += 2;
            if (z64_sz) {
                bzip_wr64(ex + ep, e->size); ep += 8;
                bzip_wr64(ex + ep, e->size); ep += 8;
            }
            if (z64_off) {
                bzip_wr64(ex + ep, e->lfh_off); ep += 8;
            }
            if (net_write_all(fd, ex, ep) != (ssize_t)ep) { ok = false; break; }
        }
    }

    if (ok && need_z64_eocd) {
        uint8_t z64[76];
        memset(z64, 0, sizeof(z64));
        bzip_wr32(z64 + 0, 0x06064b50U);
        bzip_wr64(z64 + 4, 44ULL);
        bzip_wr16(z64 + 12, 45);
        bzip_wr16(z64 + 14, 45);
        bzip_wr64(z64 + 24, (uint64_t)nfiles);
        bzip_wr64(z64 + 32, (uint64_t)nfiles);
        bzip_wr64(z64 + 40, cd_size);
        bzip_wr64(z64 + 48, cd_off);
        bzip_wr32(z64 + 56, 0x07064b50U);
        bzip_wr64(z64 + 64, z64_eocd_off);
        bzip_wr32(z64 + 72, 1U);
        if (net_write_all(fd, z64, 76) != 76) ok = false;
    }

    if (ok) {
        uint8_t eocd[22];
        memset(eocd, 0, sizeof(eocd));
        bzip_wr32(eocd + 0, 0x06054b50U);
        uint16_t nf16 = nfiles >= 0xFFFFU ? 0xFFFFU : (uint16_t)nfiles;
        bzip_wr16(eocd + 8, nf16);
        bzip_wr16(eocd + 10, nf16);
        bzip_wr32(eocd + 12, cd_size >= 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)cd_size);
        bzip_wr32(eocd + 16, cd_off >= 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)cd_off);
        (void)net_write_all(fd, eocd, 22);
    }

    free(io);
    bzip_free_all(ents, nfiles);
#ifdef KORRA_TLS
    if (g_client_conn.is_tls) {
        (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
        gnutls_deinit(g_client_conn.tls);
    }
#endif
    graceful_close_fd(fd);
    _exit(0);
}

/* ---- Music Player, Tag Editor, Online Lookup & Renamer (/api/music/...) ---- */

typedef struct {
    char music_dir[256];
    char slsk_dir[256];
    char dir_fmt[192];
    char file_fmt[128];
    char discogs_token[192];
    char lb_token[192];
    char lb_user[96];
    bool lb_enabled;
    bool lb_subsonic_fwd;
    char lfm_api_key[64];
    char lfm_api_secret[64];
    char lfm_sk[64];
    char lfm_user[96];
    bool lfm_enabled;
    bool lfm_subsonic_fwd;
} web_music_cfg_t;

static pid_t g_music_scan_pid = -1;
static pid_t g_music_enrich_pid = -1;
static bool  g_music_rescan_pending = false;
static time_t g_music_rescan_at = 0;
static bool  g_music_rewatch = false;

#define MUSIC_INOTIFY_MAX_WDS 2048
#define MUSIC_INOTIFY_MASK (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF)

typedef struct {
    int   wd;
    char *path;
} music_wd_t;

static int         g_music_in_fd = -1;
static music_wd_t *g_music_wds = NULL;
static size_t      g_music_wds_len = 0;
static size_t      g_music_wds_cap = 0;
static bool        g_music_watch_overflow = false;
static time_t      g_music_last_auto_scan = 0;

static void music_watch_free(void) {
    for (size_t i = 0; i < g_music_wds_len; i++) free(g_music_wds[i].path);
    free(g_music_wds);
    g_music_wds = NULL;
    g_music_wds_len = 0;
    g_music_wds_cap = 0;
    if (g_music_in_fd >= 0) { close(g_music_in_fd); g_music_in_fd = -1; }
    g_music_watch_overflow = false;
}

static const char *music_wd_find_path(int wd) {
    for (size_t i = 0; i < g_music_wds_len; i++) {
        if (g_music_wds[i].wd == wd) return g_music_wds[i].path;
    }
    return NULL;
}

static void music_wd_remove(int wd) {
    for (size_t i = 0; i < g_music_wds_len; i++) {
        if (g_music_wds[i].wd == wd) {
            free(g_music_wds[i].path);
            g_music_wds[i] = g_music_wds[--g_music_wds_len];
            return;
        }
    }
}

static void music_watch_add_tree(const char *dir_path, int depth) {
    if (g_music_in_fd < 0 || !dir_path || !dir_path[0] || depth > 12) return;
    if (g_music_wds_len >= MUSIC_INOTIFY_MAX_WDS) {
        g_music_watch_overflow = true;
        return;
    }
    int wd = inotify_add_watch(g_music_in_fd, dir_path, MUSIC_INOTIFY_MASK);
    if (wd < 0) return;

    /* Update existing entry if watch descriptor already tracked */
    bool exists = false;
    for (size_t i = 0; i < g_music_wds_len; i++) {
        if (g_music_wds[i].wd == wd) {
            char *np = strdup(dir_path);
            if (np) { free(g_music_wds[i].path); g_music_wds[i].path = np; }
            exists = true;
            break;
        }
    }
    if (!exists) {
        if (g_music_wds_len >= g_music_wds_cap) {
            size_t nc = g_music_wds_cap ? g_music_wds_cap * 2 : 64;
            if (nc > MUSIC_INOTIFY_MAX_WDS) nc = MUSIC_INOTIFY_MAX_WDS;
            music_wd_t *na = realloc(g_music_wds, nc * sizeof(music_wd_t));
            if (!na) return;
            g_music_wds = na;
            g_music_wds_cap = nc;
        }
        char *dup = strdup(dir_path);
        if (!dup) return;
        g_music_wds[g_music_wds_len].wd = wd;
        g_music_wds[g_music_wds_len].path = dup;
        g_music_wds_len++;
    }

    DIR *d = opendir(dir_path);
    if (!d) return;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (!S_ISDIR(st.st_mode)) continue;
        char sub[PATH_MAX];
        snprintf(sub, sizeof(sub), "%.3800s/%.255s", dir_path, de->d_name);
        music_watch_add_tree(sub, depth + 1);
    }
    closedir(d);
}

static void web_music_cfg_load(web_music_cfg_t *c);

static void music_watch_init(void) {
    music_watch_free();
    g_music_in_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (g_music_in_fd < 0) return;
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    if (c.music_dir[0] == '/' && access(c.music_dir, R_OK) == 0)
        music_watch_add_tree(c.music_dir, 0);
    if (c.slsk_dir[0] == '/' && access(c.slsk_dir, R_OK) == 0 &&
        strcmp(c.music_dir, c.slsk_dir) != 0)
        music_watch_add_tree(c.slsk_dir, 0);
    g_music_rewatch = false;
}

static void music_watch_drain(void) {
    if (g_music_in_fd < 0) return;
    _Alignas(struct inotify_event) char buf[4096];
    bool dirty = false;
    for (;;) {
        ssize_t n = read(g_music_in_fd, buf, sizeof(buf));
        if (n <= 0) break;
        ssize_t off = 0;
        while (off + (ssize_t)sizeof(struct inotify_event) <= n) {
            const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
            off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
            if (ev->mask & IN_Q_OVERFLOW) {
                g_music_rewatch = true;
                dirty = true;
                continue;
            }
            if (ev->mask & IN_IGNORED) {
                music_wd_remove(ev->wd);
                continue;
            }
            if (ev->len > 0 && ev->name[0] == '.') continue;
            if ((ev->mask & (IN_CREATE | IN_MOVED_TO)) && (ev->mask & IN_ISDIR) && ev->len > 0) {
                const char *parent = music_wd_find_path(ev->wd);
                if (parent) {
                    char sub[PATH_MAX];
                    snprintf(sub, sizeof(sub), "%.3800s/%.255s", parent, ev->name);
                    music_watch_add_tree(sub, 1);
                }
            }
            if (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) g_music_rewatch = true;
            if (ev->len && !(ev->mask & IN_ISDIR)) {
                char fmt[8];
                const char *ext = strrchr(ev->name, '.');
                if (!korra_music_detect_fmt(ev->name, fmt) &&
                    (!ext || (strcasecmp(ext, ".jpg") && strcasecmp(ext, ".png")))) continue;
            }
            if (ev->mask & MUSIC_INOTIFY_MASK) dirty = true;
        }
    }
    if (dirty) {
        time_t now = time(NULL);
        static time_t first;
        if (!g_music_rescan_at) first = now;
        g_music_rescan_at = now - first >= 25 ? first + 30 : now + 5;
    }
}

static void web_music_cache_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/music", g_data_root);
}

static void web_music_cfg_load(web_music_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->music_dir, sizeof(c->music_dir), "%.220s/Music", g_data_root);
    snprintf(c->slsk_dir, sizeof(c->slsk_dir), "%.220s/Downloads/Soulseek", g_data_root);
    snprintf(c->dir_fmt, sizeof(c->dir_fmt), "{album_artist}/{year} - {album}");
    snprintf(c->file_fmt, sizeof(c->file_fmt), "{track:02d} - {title}");

    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/music/music.conf", g_cfg_dir);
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
        if (strcmp(k, "MUSIC_DIR") == 0 && v[0] == '/')          snprintf(c->music_dir, sizeof(c->music_dir), "%.255s", v);
        else if (strcmp(k, "MUSIC_SLSK_DIR") == 0 && v[0] == '/') snprintf(c->slsk_dir, sizeof(c->slsk_dir), "%.255s", v);
        else if (strcmp(k, "MUSIC_DIR_FMT") == 0)                 snprintf(c->dir_fmt, sizeof(c->dir_fmt), "%.191s", v);
        else if (strcmp(k, "MUSIC_FILE_FMT") == 0 && v[0])        snprintf(c->file_fmt, sizeof(c->file_fmt), "%.127s", v);
        else if (strcmp(k, "MUSIC_DISCOGS_TOKEN") == 0)           snprintf(c->discogs_token, sizeof(c->discogs_token), "%.191s", v);
        else if (strcmp(k, "MUSIC_LB_TOKEN") == 0)                snprintf(c->lb_token, sizeof(c->lb_token), "%.191s", v);
        else if (strcmp(k, "MUSIC_LB_USER") == 0)                 snprintf(c->lb_user, sizeof(c->lb_user), "%.95s", v);
        else if (strcmp(k, "MUSIC_LB_ENABLED") == 0)              c->lb_enabled = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0);
        else if (strcmp(k, "MUSIC_LB_SUBSONIC_FWD") == 0)         c->lb_subsonic_fwd = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0);
        else if (strcmp(k, "MUSIC_LFM_API_KEY") == 0)             snprintf(c->lfm_api_key, sizeof(c->lfm_api_key), "%.63s", v);
        else if (strcmp(k, "MUSIC_LFM_API_SECRET") == 0)          snprintf(c->lfm_api_secret, sizeof(c->lfm_api_secret), "%.63s", v);
        else if (strcmp(k, "MUSIC_LFM_SK") == 0)                  snprintf(c->lfm_sk, sizeof(c->lfm_sk), "%.63s", v);
        else if (strcmp(k, "MUSIC_LFM_USER") == 0)                snprintf(c->lfm_user, sizeof(c->lfm_user), "%.95s", v);
        else if (strcmp(k, "MUSIC_LFM_ENABLED") == 0)             c->lfm_enabled = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0);
        else if (strcmp(k, "MUSIC_LFM_SUBSONIC_FWD") == 0)        c->lfm_subsonic_fwd = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0);
    }
    fclose(f);
}

static bool music_is_scanning(void) {
    if (g_music_scan_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_music_scan_pid, &st, WNOHANG);
    if (r == g_music_scan_pid || (r < 0 && errno == ECHILD)) {
        g_music_scan_pid = -1;
        korra_music_release_stale();
        if (g_music_rescan_pending) {
            g_music_rescan_pending = false;
            g_music_rescan_at = time(NULL) + 1;
        }
        return false;
    }
    return true;
}

static void music_trigger_scan(void) {
    if (music_is_scanning()) {
        g_music_rescan_pending = true;
        return;
    }
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        bool ok = korra_music_scan_build(c.music_dir, c.slsk_dir, cache_dir);
        _exit(ok ? 0 : 1);
    } else if (pid > 0) {
        g_music_scan_pid = pid;
        g_music_last_auto_scan = time(NULL);
    }
}

static void append_track_json(char **buf, size_t *len, size_t *cap, const korra_track_t *t, bool first) {
    char et[400], ea[270], eaa[270], eal[340], eg[140], emo[140], ef[800], er[1060];
    json_escape(t->title, et, sizeof(et));
    json_escape(t->artist, ea, sizeof(ea));
    json_escape(t->album_artist, eaa, sizeof(eaa));
    json_escape(t->album, eal, sizeof(eal));
    json_escape(t->genre, eg, sizeof(eg));
    json_escape(t->mood, emo, sizeof(emo));
    json_escape(t->folder, ef, sizeof(ef));
    json_escape(t->rel_path, er, sizeof(er));
    char row[4096];
    int n = snprintf(row, sizeof(row),
        "%s{\"id\":\"%s\",\"root\":%u,\"root_name\":\"%s\",\"folder_id\":\"%s\","
        "\"folder\":\"%s\",\"rel_path\":\"%s\",\"title\":\"%s\",\"artist\":\"%s\","
        "\"album_artist\":\"%s\",\"album\":\"%s\",\"genre\":\"%s\",\"mood\":\"%s\",\"bpm\":%u,\"year\":\"%s\","
        "\"track_no\":%u,\"disc_no\":%u,\"duration\":%u,\"bitrate\":%u,\"sample_rate\":%u,"
        "\"fmt\":\"%s\",\"cover_id\":\"%s\",\"has_cover\":%s,\"size\":%llu}",
        first ? "" : ",", t->id, (unsigned)t->root_idx, t->root_idx == 1 ? "Soulseek" : "Music",
        t->folder_id, ef, er, et, ea, eaa, eal, eg, emo, (unsigned)t->bpm, t->year,
        (unsigned)t->track_no, (unsigned)t->disc_no, (unsigned)t->duration_s,
        (unsigned)t->bitrate_kbps, (unsigned)t->sample_rate, t->fmt,
        t->cover_ext[0] ? t->cover_id : "", t->cover_ext[0] ? "true" : "false",
        (unsigned long long)t->size);
    if (n <= 0) return;
    if (*len + (size_t)n + 16 >= *cap) {
        size_t nc = *cap ? *cap * 2 : 16384;
        while (nc < *len + (size_t)n + 16) nc *= 2;
        char *nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb; *cap = nc;
    }
    memcpy(*buf + *len, row, (size_t)n);
    *len += (size_t)n;
    (*buf)[*len] = '\0';
}

static void handle_music_status(int fd) {
    if (g_music_watch_overflow && access("/run/korra-on-battery", F_OK) && !music_is_scanning() && time(NULL) - g_music_last_auto_scan >= 300) {
        music_trigger_scan();
    }
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_music_stats_t st;
    if (!korra_music_get_stats(cache_dir, &st) && !music_is_scanning()) {
        /* If an older music.idx version exists on disk, rebuild in background automatically. */
        char idx_path[600];
        struct stat ixst;
        snprintf(idx_path, sizeof(idx_path), "%s/music.idx", cache_dir);
        if (stat(idx_path, &ixst) == 0 && time(NULL) - g_music_last_auto_scan >= 60) {
            music_trigger_scan();
        }
    }
    char em[540], es[540], edf[400], eff[280], out[2400];
    json_escape(c.music_dir, em, sizeof(em));
    json_escape(c.slsk_dir, es, sizeof(es));
    json_escape(c.dir_fmt, edf, sizeof(edf));
    json_escape(c.file_fmt, eff, sizeof(eff));
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"scanning\":%s,\"music_dir\":\"%s\",\"slsk_dir\":\"%s\","
        "\"dir_fmt\":\"%s\",\"file_fmt\":\"%s\",\"has_discogs_token\":%s,"
        "\"total_tracks\":%u,\"total_folders\":%u,\"total_bytes\":%llu,"
        "\"total_duration\":%llu,\"built_at\":%lld,"
        "\"fmt_mp3\":%u,\"fmt_flac\":%u,\"fmt_other\":%u}",
        music_is_scanning() ? "true" : "false", em, es, edf, eff,
        c.discogs_token[0] ? "true" : "false",
        st.total_tracks, st.total_folders, (unsigned long long)st.total_bytes,
        (unsigned long long)st.total_duration_s, (long long)st.built_at,
        st.fmt_mp3, st.fmt_flac, st.fmt_other);
    send_json(fd, 200, "OK", out);
}

static bool web_music_cfg_save(const web_music_cfg_t *c) {
    char dir[544], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/music", g_cfg_dir);
    mkdir(dir, 0700); chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/music.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s/.music.conf.tmp", dir);
    int cfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (cfd < 0) return false;

    char buf[4096];
    int blen = snprintf(buf, sizeof(buf),
        "MUSIC_DIR=%s\nMUSIC_SLSK_DIR=%s\nMUSIC_DIR_FMT=%s\nMUSIC_FILE_FMT=%s\n"
        "%s%s%s"
        "MUSIC_LB_ENABLED=%d\nMUSIC_LB_SUBSONIC_FWD=%d\n"
        "%s%s%s"
        "%s%s%s"
        "MUSIC_LFM_ENABLED=%d\nMUSIC_LFM_SUBSONIC_FWD=%d\n"
        "%s%s%s"
        "%s%s%s"
        "%s%s%s"
        "%s%s%s",
        c->music_dir, c->slsk_dir, c->dir_fmt, c->file_fmt,
        c->discogs_token[0] ? "MUSIC_DISCOGS_TOKEN=" : "",
        c->discogs_token[0] ? c->discogs_token : "",
        c->discogs_token[0] ? "\n" : "",
        c->lb_enabled ? 1 : 0,
        c->lb_subsonic_fwd ? 1 : 0,
        c->lb_user[0] ? "MUSIC_LB_USER=" : "",
        c->lb_user[0] ? c->lb_user : "",
        c->lb_user[0] ? "\n" : "",
        c->lb_token[0] ? "MUSIC_LB_TOKEN=" : "",
        c->lb_token[0] ? c->lb_token : "",
        c->lb_token[0] ? "\n" : "",
        c->lfm_enabled ? 1 : 0,
        c->lfm_subsonic_fwd ? 1 : 0,
        c->lfm_user[0] ? "MUSIC_LFM_USER=" : "",
        c->lfm_user[0] ? c->lfm_user : "",
        c->lfm_user[0] ? "\n" : "",
        c->lfm_api_key[0] ? "MUSIC_LFM_API_KEY=" : "",
        c->lfm_api_key[0] ? c->lfm_api_key : "",
        c->lfm_api_key[0] ? "\n" : "",
        c->lfm_api_secret[0] ? "MUSIC_LFM_API_SECRET=" : "",
        c->lfm_api_secret[0] ? c->lfm_api_secret : "",
        c->lfm_api_secret[0] ? "\n" : "",
        c->lfm_sk[0] ? "MUSIC_LFM_SK=" : "",
        c->lfm_sk[0] ? c->lfm_sk : "",
        c->lfm_sk[0] ? "\n" : "");
    bool wok = (blen > 0 && (size_t)blen < sizeof(buf) && write_all(cfd, buf, (size_t)blen) == blen);
    secure_zero(buf, sizeof(buf));
    (void)fsync(cfd); close(cfd);
    if (!wok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static void handle_music_config(int fd, const char *body) {
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char old_m[256], old_s[256], tmp_s[300];
    snprintf(old_m, sizeof(old_m), "%s", c.music_dir);
    snprintf(old_s, sizeof(old_s), "%s", c.slsk_dir);

    if (json_get_str(body, "music_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0])
        snprintf(c.music_dir, sizeof(c.music_dir), "%.255s", tmp_s);
    if (json_get_str(body, "slsk_dir", tmp_s, sizeof(tmp_s)) && tmp_s[0])
        snprintf(c.slsk_dir, sizeof(c.slsk_dir), "%.255s", tmp_s);
    if (json_get_str(body, "dir_fmt", tmp_s, sizeof(tmp_s)))
        snprintf(c.dir_fmt, sizeof(c.dir_fmt), "%.191s", tmp_s);
    if (json_get_str(body, "file_fmt", tmp_s, sizeof(tmp_s)) && tmp_s[0])
        snprintf(c.file_fmt, sizeof(c.file_fmt), "%.127s", tmp_s);
    if (json_get_str(body, "discogs_token", tmp_s, sizeof(tmp_s)) && tmp_s[0]) {
        if (!slsk_str_safe(tmp_s, false)) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_token\"}"); return; }
        snprintf(c.discogs_token, sizeof(c.discogs_token), "%.191s", tmp_s);
    }

    if (!debrid_dest_allowed(c.music_dir) || !debrid_dest_allowed(c.slsk_dir) ||
        !slsk_str_safe(c.dir_fmt, true) || !slsk_str_safe(c.file_fmt, true)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_music_config\"}");
        return;
    }

    if (!web_music_cfg_save(&c)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }

    if (strcmp(old_m, c.music_dir) != 0 || strcmp(old_s, c.slsk_dir) != 0) {
        music_watch_init();
        music_trigger_scan();
    }
    handle_music_status(fd);
}

static void handle_music_folders(int fd, const char *qs) {
    char q[128] = "", root_s[16] = "", off_s[16] = "0", lim_s[16] = "60";
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "root", root_s, sizeof(root_s));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    int root_f = -1;
    if (strcmp(root_s, "0") == 0 || strcasecmp(root_s, "music") == 0) root_f = 0;
    else if (strcmp(root_s, "1") == 0 || strcasecmp(root_s, "soulseek") == 0) root_f = 1;
    long off = atol(off_s); if (off < 0) off = 0;
    long lim = atol(lim_s); if (lim <= 0 || lim > 200) lim = 60;

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_music_folder_t *items = calloc((size_t)lim, sizeof(korra_music_folder_t));
    if (!items) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    size_t total = 0;
    size_t got = korra_music_list_folders(cache_dir, root_f, q, (size_t)off, (size_t)lim, items, &total);

    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(items); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"total\":%zu,\"offset\":%ld,\"folders\":[", total, off);
    for (size_t i = 0; i < got; i++) {
        char et[340], ea[270], ef[800], row[2048];
        json_escape(items[i].title, et, sizeof(et));
        json_escape(items[i].artist, ea, sizeof(ea));
        json_escape(items[i].folder, ef, sizeof(ef));
        int n = snprintf(row, sizeof(row),
            "%s{\"folder_id\":\"%s\",\"root\":%u,\"root_name\":\"%s\",\"folder\":\"%s\","
            "\"title\":\"%s\",\"artist\":\"%s\",\"year\":\"%s\",\"cover_id\":\"%s\","
            "\"has_cover\":%s,\"track_count\":%u,\"duration\":%u}",
            i ? "," : "", items[i].folder_id, (unsigned)items[i].root_idx,
            items[i].root_idx == 1 ? "Soulseek" : "Music", ef, et, ea, items[i].year,
            items[i].cover_ext[0] ? items[i].cover_id : "",
            items[i].cover_ext[0] ? "true" : "false",
            items[i].track_count, items[i].duration_s);
        if (n > 0) {
            if (len + (size_t)n + 16 >= cap) { cap *= 2; char *nb = realloc(buf, cap); if (!nb) break; buf = nb; }
            memcpy(buf + len, row, (size_t)n); len += (size_t)n; buf[len] = '\0';
        }
    }
    memcpy(buf + len, "]}", 3); len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf); free(items);
}

static void handle_music_tracks(int fd, const char *qs) {
    char q[128] = "", root_s[16] = "", fid[32] = "", off_s[16] = "0", lim_s[16] = "100";
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "root", root_s, sizeof(root_s));
    (void)query_param(qs, "folder", fid, sizeof(fid));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    int root_f = -1;
    if (strcmp(root_s, "0") == 0 || strcasecmp(root_s, "music") == 0) root_f = 0;
    else if (strcmp(root_s, "1") == 0 || strcasecmp(root_s, "soulseek") == 0) root_f = 1;
    long off = atol(off_s); if (off < 0) off = 0;
    long lim = atol(lim_s); if (lim <= 0 || lim > 300) lim = 100;

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_track_t *items = calloc((size_t)lim, sizeof(korra_track_t));
    if (!items) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    size_t total = 0;
    size_t got = korra_music_query(cache_dir, root_f, fid, q, (size_t)off, (size_t)lim, items, &total);

    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(items); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"total\":%zu,\"offset\":%ld,\"tracks\":[", total, off);
    for (size_t i = 0; i < got; i++) append_track_json(&buf, &len, &cap, &items[i], i == 0);
    memcpy(buf + len, "]}", 3); len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf); free(items);
}

static void handle_music_shuffle(int fd, const char *qs) {
    char mode[16] = "tracks", root_s[16] = "", fid[32] = "", lim_s[16] = "200";
    (void)query_param(qs, "mode", mode, sizeof(mode));
    (void)query_param(qs, "root", root_s, sizeof(root_s));
    (void)query_param(qs, "folder", fid, sizeof(fid));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    bool by_folders = (strcasecmp(mode, "folders") == 0);
    int root_f = -1;
    if (strcmp(root_s, "0") == 0 || strcasecmp(root_s, "music") == 0) root_f = 0;
    else if (strcmp(root_s, "1") == 0 || strcasecmp(root_s, "soulseek") == 0) root_f = 1;
    long lim = atol(lim_s); if (lim <= 0 || lim > 300) lim = 200;

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_track_t *items = calloc((size_t)lim, sizeof(korra_track_t));
    if (!items) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    size_t got = korra_music_shuffle(cache_dir, by_folders, root_f, fid, (size_t)lim, items);

    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(items); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"mode\":\"%s\",\"tracks\":[", by_folders ? "folders" : "tracks");
    for (size_t i = 0; i < got; i++) append_track_json(&buf, &len, &cap, &items[i], i == 0);
    memcpy(buf + len, "]}", 3); len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf); free(items);
}

static void handle_music_cover(int fd, const char *qs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found", 9);
        return;
    }
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)id[i])) {
            send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad ID", 6);
            return;
        }
    }
    char cache_dir[540], path[640];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    const char *ctype = "image/jpeg";
    snprintf(path, sizeof(path), "%s/covers/%s.jpg", cache_dir, id);
    int cfd = open(path, O_RDONLY | O_NOFOLLOW);
    if (cfd < 0) {
        snprintf(path, sizeof(path), "%s/covers/%s.png", cache_dir, id);
        cfd = open(path, O_RDONLY | O_NOFOLLOW);
        ctype = "image/png";
    }
    struct stat st;
    if (cfd < 0 || fstat(cfd, &st) != 0 || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) {
        if (cfd >= 0) close(cfd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
        return;
    }
    uint8_t *buf = malloc((size_t)st.st_size);
    if (!buf) { close(cfd); send_http(fd, 500, "Error", "text/plain", NULL, "OOM", 3); return; }
    ssize_t got = read(cfd, buf, (size_t)st.st_size);
    close(cfd);
    if (got > 0) send_http(fd, 200, "OK", ctype, "Cache-Control: public, max-age=3600\r\n", buf, (size_t)got);
    else send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
    free(buf);
}

static bool host_matches_suffix(const char *host, const char *suffix) {
    size_t hl = strlen(host), sl = strlen(suffix);
    if (hl == sl) return strcasecmp(host, suffix) == 0;
    if (hl > sl && host[hl - sl - 1] == '.') return strcasecmp(host + hl - sl, suffix) == 0;
    return false;
}

static bool music_cover_url_allowed(const char *url) {
    if (!url || !url[0]) return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p < 0x21 || *p >= 0x7f) return false;
    }
    bool is_https = (strncmp(url, "https://", 8) == 0);
    bool is_http = (strncmp(url, "http://", 7) == 0);
    if (!is_https && !is_http) return false;
    const char *hstart = url + (is_https ? 8 : 7);
    const char *hend = hstart;
    while (*hend && *hend != '/' && *hend != '?' && *hend != '#') {
        if (*hend == '@') return false;
        hend++;
    }
    const char *colon = memchr(hstart, ':', (size_t)(hend - hstart));
    size_t hlen = colon ? (size_t)(colon - hstart) : (size_t)(hend - hstart);
    if (hlen == 0 || hlen >= 256) return false;
    char host[256];
    memcpy(host, hstart, hlen);
    host[hlen] = '\0';

    /* Allow test mock origin only when --music-api-base is explicitly configured */
    if (g_music_api_base[0]) {
        size_t blen = strlen(g_music_api_base);
        if (strncmp(url, g_music_api_base, blen) == 0 && (url[blen] == '/' || url[blen] == '\0'))
            return true;
    }
    if (colon) return false; /* Reject arbitrary ports for external URLs */
    static const char *const k_hosts[] = {
        "dzcdn.net", "deezer.com", "mzstatic.com", "bcbits.com",
        "coverartarchive.org", "archive.org", "discogs.com",
        "discogs-images.com", "musicbrainz.org", NULL
    };
    for (int i = 0; k_hosts[i]; i++) {
        if (host_matches_suffix(host, k_hosts[i])) return true;
    }
    return false;
}

static const char *sniff_cover_mime(const uint8_t *b, size_t n) {
    if (!b || n < 12) return NULL;
    if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return "image/jpeg";
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return "image/png";
    if (memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WEBP", 4) == 0) return "image/webp";
    return NULL;
}

static void handle_music_cover_proxy(int fd, const char *qs) {
    char url[512] = "";
    if (!query_param(qs, "url", url, sizeof(url)) || !music_cover_url_allowed(url)) {
        send_http(fd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
        return;
    }
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            g_client_conn.allow_keep_alive = false;
            g_client_conn.keep_alive = false;
            char mime[64] = "";
            size_t len = 0;
            uint8_t *img = korra_music_fetch_url_checked(url, music_cover_url_allowed, 2 * 1024 * 1024, &len, mime, sizeof(mime));
            const char *verified = sniff_cover_mime(img, len);
            if (img && verified) {
                send_http(fd, 200, "OK", verified, "Cache-Control: private, max-age=86400\r\n", img, len);
            } else {
                send_http(fd, 404, "Not Found", "text/plain", "Cache-Control: private, max-age=300\r\n", "No Cover", 8);
            }
            free(img);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls && g_client_conn.tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        }
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }
    char mime[64] = "";
    size_t len = 0;
    uint8_t *img = korra_music_fetch_url_checked(url, music_cover_url_allowed, 2 * 1024 * 1024, &len, mime, sizeof(mime));
    const char *verified = sniff_cover_mime(img, len);
    if (img && verified) {
        send_http(fd, 200, "OK", verified, "Cache-Control: private, max-age=86400\r\n", img, len);
    } else {
        send_http(fd, 404, "Not Found", "text/plain", "Cache-Control: private, max-age=300\r\n", "No Cover", 8);
    }
    free(img);
}

static void handle_music_stream(int fd, const char *qs, const char *hdrs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_track_t t;
    if (!korra_music_get_by_id(cache_dir, id, &t)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"track_not_found\"}");
        return;
    }
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    const char *root = (t.root_idx == 1) ? c.slsk_dir : c.music_dir;
    char full[PATH_MAX];
    if (!resolve_jailed_path(root, t.rel_path, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int afd = open(full, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (afd < 0 || fstat(afd, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (afd >= 0) close(afd);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"file_missing\"}");
        return;
    }

    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool is_range = false;
    char rng[128] = "";
    if (extract_header_val(hdrs, "Range", rng, sizeof(rng)) && strncasecmp(rng, "bytes=", 6) == 0) {
        const char *p = rng + 6;
        const char *dash = strchr(p, '-');
        if (dash) {
            if (dash > p) start = strtoll(p, NULL, 10);
            if (dash[1] != '\0') end = strtoll(dash + 1, NULL, 10);
            if (start < 0) start = 0;
            if (end >= total) end = total - 1;
            if (start <= end && total > 0) is_range = true;
            else {
                close(afd);
                send_http(fd, 416, "Range Not Satisfiable", "text/plain", NULL, "Bad Range", 9);
                return;
            }
        }
    }
    int64_t send_len = (total > 0) ? (end - start + 1) : 0;

    char rhdr[768];
    int hn = is_range
        ? snprintf(rhdr, sizeof(rhdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\n"
            "Content-Length: %lld\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n",
            korra_music_mime(t.fmt), (long long)start, (long long)end, (long long)total, (long long)send_len)
        : snprintf(rhdr, sizeof(rhdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n",
            korra_music_mime(t.fmt), (long long)send_len);

    /* Offload audio streaming to a forked child; reject 503 if worker pool is saturated */
    if (send_len > 65536 || is_range) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(afd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && net_write_all(fd, rhdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, afd, start, send_len);
            }
            close(afd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(afd);
            g_client_conn.handed_off = true;
            return;
        }
        close(afd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }

    /* Small non-range file served inline */
    if (hn > 0 && net_write_all(fd, rhdr, (size_t)hn) == hn) {
        stream_fd_to_client(fd, afd, start, send_len);
    }
    close(afd);
}

static void handle_music_tags(int fd, const char *body) {
    char id[32] = "", fid[32] = "", cov_url[512] = "";
    (void)json_get_top_str(body, "id", id, sizeof(id));
    (void)json_get_top_str(body, "folder_id", fid, sizeof(fid));
    (void)json_get_top_str(body, "cover_url", cov_url, sizeof(cov_url));
    if (strlen(id) != 16 && strlen(fid) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id_or_folder\"}");
        return;
    }

    korra_tag_edit_t ed;
    memset(&ed, 0, sizeof(ed));
    ed.track_no = -1; ed.disc_no = -1;
    if (json_get_top_str(body, "title", ed.title, sizeof(ed.title)))               ed.set_title = true;
    if (json_get_top_str(body, "artist", ed.artist, sizeof(ed.artist)))            ed.set_artist = true;
    if (json_get_top_str(body, "album_artist", ed.album_artist, sizeof(ed.album_artist))) ed.set_album_artist = true;
    if (json_get_top_str(body, "album", ed.album, sizeof(ed.album)))               ed.set_album = true;
    if (json_get_top_str(body, "genre", ed.genre, sizeof(ed.genre)))               ed.set_genre = true;
    if (json_get_top_str(body, "year", ed.year, sizeof(ed.year)))                  ed.set_year = true;
    long lv = 0;
    if (json_get_top_int(body, "track_no", &lv) && lv >= 0 && lv < 65535) ed.track_no = (int)lv;
    if (json_get_top_int(body, "disc_no", &lv) && lv >= 0 && lv < 65535)  ed.disc_no = (int)lv;

    uint8_t *cov = NULL;
    size_t cov_len = 0;
    char cov_mime[64] = "";
    if (cov_url[0]) {
        if (!music_cover_url_allowed(cov_url)) {
            send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"cover_url_forbidden\"}");
            return;
        }
        cov = korra_music_fetch_url_checked(cov_url, music_cover_url_allowed, 2 * 1024 * 1024, &cov_len, cov_mime, sizeof(cov_mime));
        const char *verified = sniff_cover_mime(cov, cov_len);
        if (!verified) {
            free(cov);
            cov = NULL;
            cov_len = 0;
            cov_mime[0] = '\0';
        } else {
            snprintf(cov_mime, sizeof(cov_mime), "%s", verified);
        }
    }

    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));

    char err[128] = "";
    if (strlen(id) == 16) {
        bool ok = korra_music_write_tags(c.music_dir, c.slsk_dir, cache_dir, id, &ed, cov, cov_len, cov_mime, err, sizeof(err));
        free(cov);
        if (!ok) {
            char ee[200], out[280];
            json_escape(err, ee, sizeof(ee));
            snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", ee);
            send_json(fd, 400, "Bad Request", out);
            return;
        }
        send_json(fd, 200, "OK", "{\"ok\":true,\"updated\":1}");
        return;
    }

    /* Batch album folder update (top-level title/track_no are never applied; optional per-track overrides live in "tracks") */
    ed.set_title = false;
    ed.track_no = -1;

    typedef struct {
        char id[17];
        bool set_title;
        char title[192];
        bool set_artist;
        char artist[128];
        int  track_no;
        int  disc_no;
    } track_ov_t;

    track_ov_t *ovs = NULL;
    size_t ov_cnt = 0;
    const char *ta = json_find_top_val(body, "tracks");
    if (ta && *ta == '[') {
        const char *bend = body + strlen(body);
        const char *tae = webd_find_matching_delim(ta, bend, '[', ']');
        ovs = calloc(200, sizeof(*ovs));
        if (ovs && tae) {
            const char *p = ta + 1;
            while (p < tae && ov_cnt < 200) {
                while (p < tae && *p != '{' && *p != ']') p++;
                if (p >= tae || *p != '{') break;
                const char *oe = webd_find_matching_delim(p, tae, '{', '}');
                if (!oe) break;
                track_ov_t ov;
                memset(&ov, 0, sizeof(ov));
                ov.track_no = -1;
                ov.disc_no = -1;
                char tid[32] = "";
                if (json_get_str_range(p, oe + 1, "id", tid, sizeof(tid)) && strlen(tid) == 16) {
                    memcpy(ov.id, tid, 16);
                    ov.id[16] = '\0';
                    if (json_get_str_range(p, oe + 1, "title", ov.title, sizeof(ov.title)) && ov.title[0])
                        ov.set_title = true;
                    if (json_get_str_range(p, oe + 1, "artist", ov.artist, sizeof(ov.artist)) && ov.artist[0])
                        ov.set_artist = true;
                    long tv = 0;
                    if (json_get_int_range(p, oe + 1, "track_no", &tv) && tv >= 0 && tv < 65535)
                        ov.track_no = (int)tv;
                    if (json_get_int_range(p, oe + 1, "disc_no", &tv) && tv >= 0 && tv < 65535)
                        ov.disc_no = (int)tv;
                    ovs[ov_cnt++] = ov;
                }
                p = oe + 1;
            }
        }
    }

    korra_track_t *tracks = calloc(200, sizeof(korra_track_t));
    size_t total = 0, got = tracks ? korra_music_query(cache_dir, -1, fid, NULL, 0, 200, tracks, &total) : 0;
    int updated = 0, failed = 0, tracks_updated = 0;
    for (size_t i = 0; i < got; i++) {
        korra_tag_edit_t ted = ed;
        bool had_ov = false;
        for (size_t k = 0; k < ov_cnt; k++) {
            if (strcmp(ovs[k].id, tracks[i].id) == 0) {
                if (ovs[k].set_title) {
                    ted.set_title = true;
                    snprintf(ted.title, sizeof(ted.title), "%s", ovs[k].title);
                    had_ov = true;
                }
                if (ovs[k].set_artist) {
                    ted.set_artist = true;
                    snprintf(ted.artist, sizeof(ted.artist), "%s", ovs[k].artist);
                    had_ov = true;
                }
                if (ovs[k].track_no >= 0) { ted.track_no = ovs[k].track_no; had_ov = true; }
                if (ovs[k].disc_no >= 0)  { ted.disc_no  = ovs[k].disc_no;  had_ov = true; }
                break;
            }
        }
        if (korra_music_write_tags(c.music_dir, c.slsk_dir, cache_dir, tracks[i].id, &ted, cov, cov_len, cov_mime, err, sizeof(err))) {
            updated++;
            if (had_ov) tracks_updated++;
        } else {
            failed++;
        }
    }
    free(ovs);
    free(tracks);
    free(cov);
    char out[160];
    snprintf(out, sizeof(out), "{\"ok\":true,\"updated\":%d,\"failed\":%d,\"tracks_updated\":%d}",
             updated, failed, tracks_updated);
    send_json(fd, 200, "OK", out);
}

static void handle_music_folder_delete(int fd, const char *body) {
    char fid[32] = "";
    if (!json_get_top_str(body, "folder_id", fid, sizeof(fid)) || strlen(fid) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder_id\"}");
        return;
    }
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));

    korra_track_t sample;
    size_t total = 0;
    if (korra_music_query(cache_dir, -1, fid, NULL, 0, 1, &sample, &total) == 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"folder_not_found\"}");
        return;
    }
    if (!sample.folder[0]) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"cannot_delete_root\"}");
        return;
    }
    const char *root = (sample.root_idx == 1) ? c.slsk_dir : c.music_dir;
    char raw_full[PATH_MAX], root_real[PATH_MAX], full[PATH_MAX];
    int rn = snprintf(raw_full, sizeof(raw_full), "%s/%s", root, sample.folder);
    if (rn <= 0 || (size_t)rn >= sizeof(raw_full)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }
    struct stat lst;
    if (lstat(raw_full, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"folder_not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"symlink_forbidden\"}");
        return;
    }
    if (!S_ISDIR(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_directory\"}");
        return;
    }
    if (!realpath(root, root_real) ||
        !resolve_jailed_path(root, sample.folder, full, sizeof(full), false) ||
        strcmp(full, root_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }
    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (remove_tree_jailed(full, 0) != 0) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }

    /* Prune empty parent directories strictly inside root_real */
    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", full);
    size_t rlen = strlen(root_real);
    while (rlen > 1 && root_real[rlen - 1] == '/') rlen--;
    for (int i = 0; i < 8; i++) {
        char *sl = strrchr(parent, '/');
        if (!sl || sl == parent) break;
        *sl = '\0';
        if (strlen(parent) <= rlen || strncmp(parent, root_real, rlen) != 0 || parent[rlen] != '/')
            break;
        if (rmdir(parent) != 0) break;
    }

    size_t removed = korra_music_remove_folder(cache_dir, sample.root_idx, sample.folder, fid);
    char out[160];
    if (trashed)
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted_tracks\":%zu,\"trashed\":true,\"id\":\"%s\"}", removed, tid);
    else
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted_tracks\":%zu,\"trashed\":false}", removed);
    send_json(fd, 200, "OK", out);
}

static void handle_music_lookup(int fd, const char *body) {
    char source[32] = "itunes", mode[16] = "", query[256] = "", artist[128] = "", album[160] = "", title[192] = "";
    long exp_tracks = 0;
    (void)json_get_str(body, "source", source, sizeof(source));
    (void)json_get_str(body, "mode", mode, sizeof(mode));
    (void)json_get_str(body, "query", query, sizeof(query));
    (void)json_get_str(body, "artist", artist, sizeof(artist));
    (void)json_get_str(body, "album", album, sizeof(album));
    (void)json_get_str(body, "title", title, sizeof(title));
    if (json_get_int(body, "track_count", &exp_tracks)) {
        if (exp_tracks < 0) exp_tracks = 0;
        if (exp_tracks > 500) exp_tracks = 500;
    }

    bool in_worker = false;
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\",\"matches\":[]}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\",\"matches\":[]}");
            return;
        }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        g_client_conn.keep_alive = false;
        in_worker = true;
    }

    web_music_cfg_t c;
    web_music_cfg_load(&c);
    korra_meta_match_t matches[8];
    char err[160] = "";
    size_t cnt = korra_music_lookup(source, mode, query, artist, album, title,
                                    c.discogs_token, g_music_api_base[0] ? g_music_api_base : NULL,
                                    (int)exp_tracks, matches, 8, err, sizeof(err));
    if (cnt == 0 && err[0]) {
        char ee[240], out[320];
        json_escape(err, ee, sizeof(ee));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\",\"matches\":[]}", ee);
        send_json(fd, 200, "OK", out);
        goto lookup_done;
    }

    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); goto lookup_done; }
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"matches\":[");
    for (size_t i = 0; i < cnt; i++) {
        char er[200], et[380], ea[270], eaa[270], eal[340], eg[140], ec[1040], row[2900];
        json_escape(matches[i].ref_id, er, sizeof(er));
        json_escape(matches[i].title, et, sizeof(et));
        json_escape(matches[i].artist, ea, sizeof(ea));
        json_escape(matches[i].album_artist, eaa, sizeof(eaa));
        json_escape(matches[i].album, eal, sizeof(eal));
        json_escape(matches[i].genre, eg, sizeof(eg));
        json_escape(matches[i].cover_url, ec, sizeof(ec));
        int n = snprintf(row, sizeof(row),
            "%s{\"source\":\"%s\",\"ref_id\":\"%s\",\"track_count\":%d,\"title\":\"%s\",\"artist\":\"%s\",\"album_artist\":\"%s\","
            "\"album\":\"%s\",\"genre\":\"%s\",\"year\":\"%s\",\"track_no\":%d,\"cover_url\":\"%s\"}",
            i ? "," : "", matches[i].source, er, matches[i].track_count, et, ea, eaa, eal, eg,
            matches[i].year, matches[i].track_no, ec);
        if (n > 0) {
            if (len + (size_t)n + 16 >= cap) { cap *= 2; char *nb = realloc(buf, cap); if (!nb) break; buf = nb; }
            memcpy(buf + len, row, (size_t)n); len += (size_t)n; buf[len] = '\0';
        }
    }
    memcpy(buf + len, "]}", 3); len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf);

lookup_done:
    if (in_worker) {
#ifdef KORRA_TLS
        if (g_client_conn.is_tls && g_client_conn.tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
}

static void handle_music_lookup_tracks(int fd, const char *body) {
    char source[32] = "", ref_id[128] = "";
    (void)json_get_top_str(body, "source", source, sizeof(source));
    (void)json_get_top_str(body, "ref_id", ref_id, sizeof(ref_id));
    if (!source[0] || !ref_id[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ref_id\",\"tracks\":[]}");
        return;
    }

    bool in_worker = false;
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\",\"tracks\":[]}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\",\"tracks\":[]}");
            return;
        }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        g_client_conn.keep_alive = false;
        in_worker = true;
    }

    web_music_cfg_t c;
    web_music_cfg_load(&c);
    korra_meta_track_t *tracks = calloc(200, sizeof(*tracks));
    if (!tracks) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\",\"tracks\":[]}");
        goto lt_done;
    }
    char err[160] = "";
    size_t cnt = korra_music_lookup_tracks(source, ref_id, c.discogs_token,
                                           g_music_api_base[0] ? g_music_api_base : NULL,
                                           tracks, 200, err, sizeof(err));
    if (cnt == 0 && err[0]) {
        char ee[240], out[320];
        json_escape(err, ee, sizeof(ee));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\",\"tracks\":[]}", ee);
        send_json(fd, 200, "OK", out);
        free(tracks);
        goto lt_done;
    }

    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        free(tracks);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\",\"tracks\":[]}");
        goto lt_done;
    }
    char es[80], er[260];
    json_escape(source, es, sizeof(es));
    json_escape(ref_id, er, sizeof(er));
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"source\":\"%s\",\"ref_id\":\"%s\",\"track_count\":%zu,\"tracks\":[",
                           es, er, cnt);
    for (size_t i = 0; i < cnt; i++) {
        char et[400], ea[270], row[900];
        json_escape(tracks[i].title, et, sizeof(et));
        json_escape(tracks[i].artist, ea, sizeof(ea));
        int n = snprintf(row, sizeof(row),
            "%s{\"track_no\":%d,\"disc_no\":%d,\"title\":\"%s\",\"artist\":\"%s\",\"duration\":%d}",
            i ? "," : "", tracks[i].track_no, tracks[i].disc_no, et, ea, tracks[i].duration_s);
        if (n > 0) {
            if (len + (size_t)n + 16 >= cap) {
                cap *= 2;
                char *nb = realloc(buf, cap);
                if (!nb) break;
                buf = nb;
            }
            memcpy(buf + len, row, (size_t)n);
            len += (size_t)n;
            buf[len] = '\0';
        }
    }
    memcpy(buf + len, "]}", 3);
    len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf);
    free(tracks);

lt_done:
    if (in_worker) {
#ifdef KORRA_TLS
        if (g_client_conn.is_tls && g_client_conn.tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
}

/* ---- Audiobooks Player (/api/audiobooks/...) ---- */

#define AB_MAX_BOOKS   1024
#define AB_MAX_TRACKS  4096
#define AB_MAX_STATE   128

static void web_audiobooks_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.500s/Audiobooks", g_data_root);
}

static void web_audiobooks_state_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/audiobooks", g_data_root);
}

static bool ab_valid_book_name(const char *s) {
    if (!s || !s[0] || s[0] == '.') return false;
    size_t n = strlen(s);
    if (n > 255) return false;
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == '/' || c == '\\') return false;
    }
    return true;
}

static const char *ab_audio_fmt(const char *name) {
    if (!name) return NULL;
    size_t n = strlen(name);
    if (n > 11 && strcasecmp(name + n - 11, ".incomplete") == 0) return NULL;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return NULL;
    const char *ext = dot + 1;
    if (strcasecmp(ext, "mp3") == 0)  return "mp3";
    if (strcasecmp(ext, "m4b") == 0)  return "m4b";
    if (strcasecmp(ext, "m4a") == 0)  return "m4a";
    if (strcasecmp(ext, "aac") == 0)  return "aac";
    if (strcasecmp(ext, "ogg") == 0)  return "ogg";
    if (strcasecmp(ext, "oga") == 0)  return "ogg";
    if (strcasecmp(ext, "opus") == 0) return "opus";
    if (strcasecmp(ext, "flac") == 0) return "flac";
    if (strcasecmp(ext, "wav") == 0)  return "wav";
    if (strcasecmp(ext, "webm") == 0) return "webm";
    return NULL;
}

static const char *ab_audio_mime(const char *fmt) {
    if (!fmt) return "application/octet-stream";
    if (strcmp(fmt, "mp3") == 0)  return "audio/mpeg";
    if (strcmp(fmt, "m4b") == 0 || strcmp(fmt, "m4a") == 0) return "audio/mp4";
    if (strcmp(fmt, "aac") == 0)  return "audio/aac";
    if (strcmp(fmt, "ogg") == 0)  return "audio/ogg";
    if (strcmp(fmt, "opus") == 0) return "audio/opus";
    if (strcmp(fmt, "flac") == 0) return "audio/flac";
    if (strcmp(fmt, "wav") == 0)  return "audio/wav";
    if (strcmp(fmt, "webm") == 0) return "audio/webm";
    return "application/octet-stream";
}

static const char *ab_img_mime(const char *name) {
    if (!name) return NULL;
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return NULL;
    const char *ext = dot + 1;
    if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, "png") == 0)  return "image/png";
    if (strcasecmp(ext, "webp") == 0) return "image/webp";
    return NULL;
}

static bool ab_is_preferred_cover(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    size_t stem = (size_t)(dot - name);
    if (stem == 5 && strncasecmp(name, "cover", 5) == 0) return true;
    if (stem == 6 && strncasecmp(name, "folder", 6) == 0) return true;
    if (stem == 5 && strncasecmp(name, "front", 5) == 0) return true;
    if (stem == 5 && strncasecmp(name, "album", 5) == 0) return true;
    if (stem == 4 && strncasecmp(name, "book", 4) == 0) return true;
    return false;
}

/* Natural case-insensitive comparison for one path segment [a..a+al) vs [b..b+bl) */
static int ab_natcmp_seg(const char *a, size_t al, const char *b, size_t bl) {
    size_t i = 0, j = 0;
    while (i < al && j < bl) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[j];
        if (isdigit(ca) && isdigit(cb)) {
            size_t ai = i, bi = j;
            while (i < al && a[i] == '0') i++;
            while (j < bl && b[j] == '0') j++;
            size_t az = i, bz = j;
            while (i < al && isdigit((unsigned char)a[i])) i++;
            while (j < bl && isdigit((unsigned char)b[j])) j++;
            size_t ad = i - az, bd = j - bz;
            if (ad != bd) return (ad < bd) ? -1 : 1;
            for (size_t k = 0; k < ad; k++) {
                if (a[az + k] != b[bz + k]) return (a[az + k] < b[bz + k]) ? -1 : 1;
            }
            size_t alen = i - ai, blen = j - bi;
            if (alen != blen) return (alen < blen) ? -1 : 1;
        } else {
            int la = tolower(ca), lb = tolower(cb);
            if (la != lb) return (la < lb) ? -1 : 1;
            i++;
            j++;
        }
    }
    if (i < al) return 1;
    if (j < bl) return -1;
    /* Tie-break deterministically by raw byte order */
    size_t m = al < bl ? al : bl;
    int r = memcmp(a, b, m);
    if (r != 0) return r;
    return (al < bl) ? -1 : (al > bl ? 1 : 0);
}

/* Hierarchical natural sort: files in a folder play before subdirectories;
   both folders and files follow natural numeric order (CD1 < CD2 < CD10, 2 < 10). */
static int ab_natcmp_path(const char *pa, const char *pb) {
    const char *a = pa, *b = pb;
    for (;;) {
        const char *sa = strchr(a, '/');
        const char *sb = strchr(b, '/');
        bool a_dir = (sa != NULL);
        bool b_dir = (sb != NULL);
        if (a_dir != b_dir) return a_dir ? 1 : -1;
        size_t al = a_dir ? (size_t)(sa - a) : strlen(a);
        size_t bl = b_dir ? (size_t)(sb - b) : strlen(b);
        int cmp = ab_natcmp_seg(a, al, b, bl);
        if (cmp != 0) return cmp;
        if (!a_dir) return 0;
        a = sa + 1;
        b = sb + 1;
    }
}

static bool ab_find_cover_in_dir(const char *dir_path, char *out_full, size_t osz, int depth) {
    if (depth > 1) return false;
    DIR *d = opendir(dir_path);
    if (!d) return false;
    int dfd = dirfd(d);
    char fallback[PATH_MAX] = "";
    char subdirs[8][256];
    int nsub = 0;
    bool found_pref = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= 8 * 1024 * 1024) {
            if (ab_img_mime(de->d_name)) {
                char cand[PATH_MAX];
                snprintf(cand, sizeof(cand), "%.3800s/%.255s", dir_path, de->d_name);
                if (ab_is_preferred_cover(de->d_name)) {
                    snprintf(out_full, osz, "%s", cand);
                    found_pref = true;
                    break;
                }
                if (!fallback[0]) snprintf(fallback, sizeof(fallback), "%s", cand);
            }
        } else if (S_ISDIR(st.st_mode) && depth == 0 && nsub < 8) {
            snprintf(subdirs[nsub++], sizeof(subdirs[0]), "%.255s", de->d_name);
        }
    }
    closedir(d);
    if (found_pref) return true;
    if (fallback[0]) { snprintf(out_full, osz, "%s", fallback); return true; }
    for (int i = 0; i < nsub; i++) {
        char sub[PATH_MAX];
        snprintf(sub, sizeof(sub), "%.3800s/%.255s", dir_path, subdirs[i]);
        if (ab_find_cover_in_dir(sub, out_full, osz, depth + 1)) return true;
    }
    return false;
}

typedef struct {
    char     name[256];
    bool     is_dir;
    bool     has_cover;
    uint32_t tracks;
    uint32_t subfolders;
    uint64_t size;
    int64_t  mtime;
} ab_book_item_t;

static int cmp_ab_book(const void *a, const void *b) {
    const ab_book_item_t *ba = (const ab_book_item_t *)a;
    const ab_book_item_t *bb = (const ab_book_item_t *)b;
    return ab_natcmp_seg(ba->name, strlen(ba->name), bb->name, strlen(bb->name));
}

static void ab_count_book_rec(const char *dir_path, ab_book_item_t *bi, int depth) {
    if (depth > 8 || bi->tracks >= AB_MAX_TRACKS) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL && bi->tracks < AB_MAX_TRACKS) {
        if (de->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            bi->subfolders++;
            char sub[PATH_MAX];
            snprintf(sub, sizeof(sub), "%.3800s/%.255s", dir_path, de->d_name);
            ab_count_book_rec(sub, bi, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (st.st_size > 0 && ab_audio_fmt(de->d_name)) {
                bi->tracks++;
                bi->size += (uint64_t)st.st_size;
                if ((int64_t)st.st_mtime > bi->mtime) bi->mtime = (int64_t)st.st_mtime;
            } else if (!bi->has_cover && depth <= 1 && st.st_size > 0 && st.st_size <= 8 * 1024 * 1024 && ab_img_mime(de->d_name)) {
                bi->has_cover = true;
            }
        }
    }
    closedir(d);
}

static void handle_audiobooks_list(int fd, const char *qs) {
    char q[128] = "";
    (void)query_param(qs, "q", q, sizeof(q));

    char ab_root[540];
    web_audiobooks_dir(ab_root, sizeof(ab_root));

    ab_book_item_t *items = NULL;
    size_t cnt = 0, cap = 0;
    uint32_t total_tracks = 0;
    uint64_t total_bytes = 0;
    bool dir_exists = false;

    DIR *d = opendir(ab_root);
    if (d) {
        dir_exists = true;
        int dfd = dirfd(d);
        struct dirent *de;
        while ((de = readdir(d)) != NULL && cnt < AB_MAX_BOOKS) {
            if (de->d_name[0] == '.') continue;
            if (!ab_valid_book_name(de->d_name)) continue;
            struct stat st;
            if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
            if (S_ISLNK(st.st_mode)) continue;

            ab_book_item_t bi;
            memset(&bi, 0, sizeof(bi));
            snprintf(bi.name, sizeof(bi.name), "%.255s", de->d_name);
            bi.mtime = (int64_t)st.st_mtime;

            if (S_ISDIR(st.st_mode)) {
                bi.is_dir = true;
                char full[PATH_MAX];
                snprintf(full, sizeof(full), "%.530s/%.255s", ab_root, de->d_name);
                ab_count_book_rec(full, &bi, 0);
                if (bi.tracks == 0) continue;
            } else if (S_ISREG(st.st_mode) && st.st_size > 0 && ab_audio_fmt(de->d_name)) {
                bi.is_dir = false;
                bi.tracks = 1;
                bi.size = (uint64_t)st.st_size;
            } else {
                continue;
            }

            total_tracks += bi.tracks;
            total_bytes += bi.size;

            if (q[0] && !strcasestr(bi.name, q)) continue;
            if (cnt >= cap) {
                size_t nc = cap ? cap * 2 : 32;
                if (nc > AB_MAX_BOOKS) nc = AB_MAX_BOOKS;
                ab_book_item_t *na = realloc(items, nc * sizeof(*items));
                if (!na) break;
                items = na;
                cap = nc;
            }
            items[cnt++] = bi;
        }
        closedir(d);
    }

    if (cnt > 1) qsort(items, cnt, sizeof(*items), cmp_ab_book);

    size_t blen = 0, bcap = 4096;
    char *buf = malloc(bcap);
    if (!buf) { free(items); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    buf[0] = '\0';

    char edir[600], hdr[1024];
    json_escape(ab_root, edir, sizeof(edir));
    snprintf(hdr, sizeof(hdr),
        "{\"ok\":true,\"dir\":\"%s\",\"exists\":%s,\"total_books\":%zu,\"total_tracks\":%u,\"total_bytes\":%llu,\"books\":[",
        edir, dir_exists ? "true" : "false", cnt, (unsigned)total_tracks, (unsigned long long)total_bytes);
    sb_puts(&buf, &blen, &bcap, hdr);

    for (size_t i = 0; i < cnt; i++) {
        char en[540], row[900];
        json_escape(items[i].name, en, sizeof(en));
        snprintf(row, sizeof(row),
            "%s{\"name\":\"%s\",\"is_dir\":%s,\"has_cover\":%s,\"tracks\":%u,\"subfolders\":%u,\"size\":%llu,\"mtime\":%lld}",
            i ? "," : "", en,
            items[i].is_dir ? "true" : "false",
            items[i].has_cover ? "true" : "false",
            (unsigned)items[i].tracks,
            (unsigned)items[i].subfolders,
            (unsigned long long)items[i].size,
            (long long)items[i].mtime);
        sb_puts(&buf, &blen, &bcap, row);
    }
    sb_puts(&buf, &blen, &bcap, "]}");
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, blen);
    free(buf);
    free(items);
}

typedef struct {
    char     rel[640];      /* path relative to book root (e.g. "CD1/01.mp3") */
    char     name[256];     /* filename */
    char     folder[384];   /* subfolder relative to book root ("" if direct child) */
    char     fmt[8];
    uint64_t size;
    int64_t  mtime;
} ab_track_item_t;

typedef struct {
    ab_track_item_t *items;
    size_t           cnt;
    size_t           cap;
    uint64_t         total_size;
} ab_track_vec_t;

static int cmp_ab_track(const void *a, const void *b) {
    const ab_track_item_t *ta = (const ab_track_item_t *)a;
    const ab_track_item_t *tb = (const ab_track_item_t *)b;
    return ab_natcmp_path(ta->rel, tb->rel);
}

static void ab_collect_tracks_rec(const char *full_dir, const char *rel_dir, ab_track_vec_t *vec, int depth) {
    if (depth > 8 || vec->cnt >= AB_MAX_TRACKS) return;
    DIR *d = opendir(full_dir);
    if (!d) return;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL && vec->cnt < AB_MAX_TRACKS) {
        if (de->d_name[0] == '.') continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            char sub_full[PATH_MAX], sub_rel[640];
            snprintf(sub_full, sizeof(sub_full), "%.3800s/%.255s", full_dir, de->d_name);
            if (rel_dir[0]) snprintf(sub_rel, sizeof(sub_rel), "%.370s/%.255s", rel_dir, de->d_name);
            else            snprintf(sub_rel, sizeof(sub_rel), "%.255s", de->d_name);
            ab_collect_tracks_rec(sub_full, sub_rel, vec, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            const char *fmt = ab_audio_fmt(de->d_name);
            if (!fmt || !st.st_size) continue;
            if (vec->cnt >= vec->cap) {
                size_t nc = vec->cap ? vec->cap * 2 : 64;
                if (nc > AB_MAX_TRACKS) nc = AB_MAX_TRACKS;
                ab_track_item_t *na = realloc(vec->items, nc * sizeof(*na));
                if (!na) break;
                vec->items = na;
                vec->cap = nc;
            }
            ab_track_item_t *t = &vec->items[vec->cnt++];
            memset(t, 0, sizeof(*t));
            if (rel_dir[0]) snprintf(t->rel, sizeof(t->rel), "%.370s/%.255s", rel_dir, de->d_name);
            else            snprintf(t->rel, sizeof(t->rel), "%.255s", de->d_name);
            snprintf(t->name, sizeof(t->name), "%.255s", de->d_name);
            snprintf(t->folder, sizeof(t->folder), "%.383s", rel_dir);
            snprintf(t->fmt, sizeof(t->fmt), "%s", fmt);
            t->size = (uint64_t)st.st_size;
            t->mtime = (int64_t)st.st_mtime;
            vec->total_size += t->size;
        }
    }
    closedir(d);
}

static void handle_audiobooks_tracks(int fd, const char *qs) {
    char book[300] = "";
    if (!query_param(qs, "book", book, sizeof(book)) || !ab_valid_book_name(book)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_book\"}");
        return;
    }
    char ab_root[540], full[PATH_MAX];
    web_audiobooks_dir(ab_root, sizeof(ab_root));
    if (!resolve_jailed_path(ab_root, book, full, sizeof(full), false)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"book_not_found\"}");
        return;
    }
    struct stat st;
    if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"book_not_found\"}");
        return;
    }

    ab_track_vec_t vec;
    memset(&vec, 0, sizeof(vec));
    bool is_dir = S_ISDIR(st.st_mode);
    bool has_cover = false;

    if (is_dir) {
        ab_collect_tracks_rec(full, "", &vec, 0);
        if (vec.cnt > 1) qsort(vec.items, vec.cnt, sizeof(*vec.items), cmp_ab_track);
        char cov_tmp[PATH_MAX];
        has_cover = ab_find_cover_in_dir(full, cov_tmp, sizeof(cov_tmp), 0);
    } else if (S_ISREG(st.st_mode)) {
        const char *fmt = ab_audio_fmt(book);
        if (!fmt || !st.st_size) {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_audio\"}");
            return;
        }
        vec.items = calloc(1, sizeof(*vec.items));
        if (vec.items) {
            vec.cnt = 1;
            vec.cap = 1;
            snprintf(vec.items[0].rel, sizeof(vec.items[0].rel), "%.255s", book);
            snprintf(vec.items[0].name, sizeof(vec.items[0].name), "%.255s", book);
            snprintf(vec.items[0].fmt, sizeof(vec.items[0].fmt), "%s", fmt);
            vec.items[0].size = (uint64_t)st.st_size;
            vec.items[0].mtime = (int64_t)st.st_mtime;
            vec.total_size = vec.items[0].size;
        }
    } else {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"book_not_found\"}");
        return;
    }

    size_t blen = 0, bcap = 4096;
    char *buf = malloc(bcap);
    if (!buf) { free(vec.items); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    buf[0] = '\0';

    char ebook[540], hdr[900];
    json_escape(book, ebook, sizeof(ebook));
    snprintf(hdr, sizeof(hdr),
        "{\"ok\":true,\"book\":\"%s\",\"is_dir\":%s,\"has_cover\":%s,\"total\":%zu,\"total_size\":%llu,\"tracks\":[",
        ebook, is_dir ? "true" : "false", has_cover ? "true" : "false",
        vec.cnt, (unsigned long long)vec.total_size);
    sb_puts(&buf, &blen, &bcap, hdr);

    for (size_t i = 0; i < vec.cnt; i++) {
        char stream_rel[1024];
        if (is_dir) snprintf(stream_rel, sizeof(stream_rel), "%.255s/%.640s", book, vec.items[i].rel);
        else        snprintf(stream_rel, sizeof(stream_rel), "%.255s", book);
        char ep[1500], er[1300], en[540], ef[780], row[4400];
        json_escape(stream_rel, ep, sizeof(ep));
        json_escape(vec.items[i].rel, er, sizeof(er));
        json_escape(vec.items[i].name, en, sizeof(en));
        json_escape(vec.items[i].folder, ef, sizeof(ef));
        snprintf(row, sizeof(row),
            "%s{\"path\":\"%s\",\"rel\":\"%s\",\"name\":\"%s\",\"folder\":\"%s\",\"fmt\":\"%s\",\"size\":%llu,\"mtime\":%lld}",
            i ? "," : "", ep, er, en, ef, vec.items[i].fmt,
            (unsigned long long)vec.items[i].size, (long long)vec.items[i].mtime);
        sb_puts(&buf, &blen, &bcap, row);
    }
    sb_puts(&buf, &blen, &bcap, "]}");
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, blen);
    free(buf);
    free(vec.items);
}

static void handle_audiobooks_cover(int fd, const char *qs, const char *hdrs) {
    char book[300] = "";
    if (!query_param(qs, "book", book, sizeof(book)) || !ab_valid_book_name(book)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
        return;
    }
    char ab_root[540], full_dir[PATH_MAX], cov_path[PATH_MAX];
    web_audiobooks_dir(ab_root, sizeof(ab_root));
    if (!resolve_jailed_path(ab_root, book, full_dir, sizeof(full_dir), false)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
        return;
    }
    struct stat dst;
    if (lstat(full_dir, &dst) != 0 || !S_ISDIR(dst.st_mode) ||
        !ab_find_cover_in_dir(full_dir, cov_path, sizeof(cov_path), 0)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
        return;
    }
    const char *ctype = ab_img_mime(cov_path);
    int cfd = open(cov_path, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (!ctype || cfd < 0 || fstat(cfd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > 8 * 1024 * 1024) {
        if (cfd >= 0) close(cfd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
        return;
    }
    char etag[96], inm[128] = "";
    snprintf(etag, sizeof(etag), "\"ab-%llx-%llx\"",
             (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);
    if (extract_header_val(hdrs, "If-None-Match", inm, sizeof(inm)) && strcmp(inm, etag) == 0) {
        close(cfd);
        char eh[256];
        snprintf(eh, sizeof(eh), "ETag: %s\r\nCache-Control: private, max-age=3600\r\n", etag);
        send_http(fd, 304, "Not Modified", ctype, eh, "", 0);
        return;
    }
    uint8_t *buf = malloc((size_t)st.st_size);
    if (!buf) { close(cfd); send_http(fd, 500, "Error", "text/plain", NULL, "OOM", 3); return; }
    ssize_t got = read(cfd, buf, (size_t)st.st_size);
    close(cfd);
    if (got > 0) {
        char eh[256];
        snprintf(eh, sizeof(eh), "ETag: %s\r\nCache-Control: private, max-age=3600\r\n", etag);
        send_http(fd, 200, "OK", ctype, eh, buf, (size_t)got);
    } else {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
    }
    free(buf);
}

static void handle_audiobooks_stream(int fd, const char *qs, const char *hdrs) {
    char rel[1024] = "";
    if (!query_param(qs, "path", rel, sizeof(rel)) || !rel[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_path\"}");
        return;
    }
    const char *fmt = ab_audio_fmt(rel);
    if (!fmt) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_audio\"}");
        return;
    }
    char ab_root[540], full[PATH_MAX];
    web_audiobooks_dir(ab_root, sizeof(ab_root));
    if (!resolve_jailed_path(ab_root, rel, full, sizeof(full), false)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    int afd = open(full, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (afd < 0 || fstat(afd, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (afd >= 0) close(afd);
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"file_missing\"}");
        return;
    }

    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool is_range = false;
    char rng[128] = "";
    if (extract_header_val(hdrs, "Range", rng, sizeof(rng)) && strncasecmp(rng, "bytes=", 6) == 0) {
        const char *p = rng + 6;
        const char *dash = strchr(p, '-');
        if (dash) {
            if (dash > p) start = strtoll(p, NULL, 10);
            if (dash[1] != '\0') end = strtoll(dash + 1, NULL, 10);
            if (start < 0) start = 0;
            if (end >= total) end = total - 1;
            if (start <= end && total > 0) is_range = true;
            else {
                close(afd);
                send_http(fd, 416, "Range Not Satisfiable", "text/plain", NULL, "Bad Range", 9);
                return;
            }
        }
    }
    int64_t send_len = (total > 0) ? (end - start + 1) : 0;

    char rhdr[768];
    int hn = is_range
        ? snprintf(rhdr, sizeof(rhdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\n"
            "Content-Length: %lld\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n",
            ab_audio_mime(fmt), (long long)start, (long long)end, (long long)total, (long long)send_len)
        : snprintf(rhdr, sizeof(rhdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n",
            ab_audio_mime(fmt), (long long)send_len);

    if (send_len > 65536 || is_range) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(afd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && net_write_all(fd, rhdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, afd, start, send_len);
            }
            close(afd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(afd);
            g_client_conn.handed_off = true;
            return;
        }
        close(afd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }

    if (hn > 0 && net_write_all(fd, rhdr, (size_t)hn) == hn) {
        stream_fd_to_client(fd, afd, start, send_len);
    }
    close(afd);
}

typedef struct {
    char   book[256];
    char   track[640];
    double pos;
    double dur;
    int    idx;
    int    total;
    long   updated;
} ab_prog_t;

typedef struct {
    char      last_book[256];
    bool      repeat_one;
    double    rate;
    ab_prog_t books[AB_MAX_STATE];
    size_t    nbooks;
} ab_state_t;

static void ab_sanitize_field(char *s) {
    if (!s) return;
    for (char *p = s; *p; p++) {
        if ((unsigned char)*p < 0x20 || *p == '\t') *p = ' ';
    }
}

static bool ab_json_get_double(const char *json, const char *key, double *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char *ep = NULL;
    double v = strtod(p, &ep);
    if (!ep || ep == p) return false;
    *out = v;
    return true;
}

static bool ab_json_get_bool(const char *json, const char *key, bool *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "true", 4) == 0)  { *out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = false; return true; }
    if (*p == '1') { *out = true; return true; }
    if (*p == '0') { *out = false; return true; }
    return false;
}

static void ab_state_load(ab_state_t *st) {
    memset(st, 0, sizeof(*st));
    st->rate = 1.0;
    char dir[540], path[600];
    web_audiobooks_state_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/state.conf", dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "LAST_BOOK=", 10) == 0) {
            snprintf(st->last_book, sizeof(st->last_book), "%.255s", line + 10);
        } else if (strncmp(line, "REPEAT_ONE=", 11) == 0) {
            st->repeat_one = (atoi(line + 11) != 0);
        } else if (strncmp(line, "RATE=", 5) == 0) {
            double r = strtod(line + 5, NULL);
            if (r >= 0.5 && r <= 3.0) st->rate = r;
        } else if (strncmp(line, "BOOK\t", 5) == 0 && st->nbooks < AB_MAX_STATE) {
            char *p = line + 5;
            char *f1 = strchr(p, '\t'); if (!f1) continue; *f1++ = '\0';
            char *f2 = strchr(f1, '\t'); if (!f2) continue; *f2++ = '\0';
            char *f3 = strchr(f2, '\t'); if (!f3) continue; *f3++ = '\0';
            char *f4 = strchr(f3, '\t'); if (!f4) continue; *f4++ = '\0';
            char *f5 = strchr(f4, '\t'); if (!f5) continue; *f5++ = '\0';
            char *f6 = strchr(f5, '\t'); if (!f6) continue; *f6++ = '\0';
            if (!p[0]) continue;
            ab_prog_t *bp = &st->books[st->nbooks++];
            snprintf(bp->book, sizeof(bp->book), "%.255s", p);
            snprintf(bp->track, sizeof(bp->track), "%.639s", f1);
            bp->pos = strtod(f2, NULL);
            bp->dur = strtod(f3, NULL);
            bp->idx = atoi(f4);
            bp->total = atoi(f5);
            bp->updated = strtol(f6, NULL, 10);
            if (bp->pos < 0) bp->pos = 0;
            if (bp->dur < 0) bp->dur = 0;
        }
    }
    fclose(f);
}

static bool ab_state_save(const ab_state_t *st) {
    char dir[540], tmp[620], fin[600];
    web_audiobooks_state_dir(dir, sizeof(dir));
    mkdir_p_simple(dir, 0700);
    snprintf(tmp, sizeof(tmp), "%s/state.conf.tmp.%d", dir, (int)getpid());
    snprintf(fin, sizeof(fin), "%s/state.conf", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return false; }
    fprintf(f, "LAST_BOOK=%s\nREPEAT_ONE=%d\nRATE=%.2f\n",
            st->last_book, st->repeat_one ? 1 : 0, st->rate);
    for (size_t i = 0; i < st->nbooks; i++) {
        const ab_prog_t *bp = &st->books[i];
        fprintf(f, "BOOK\t%s\t%s\t%.2f\t%.2f\t%d\t%d\t%ld\n",
                bp->book, bp->track, bp->pos, bp->dur, bp->idx, bp->total, bp->updated);
    }
    int ferr = ferror(f);
    if (fflush(f) != 0) ferr = 1;
    static int64_t s_last_ab_sync_ms = 0;
    int64_t now_abms = mono_now_ms();
    if (now_abms - s_last_ab_sync_ms >= 60000) {
        (void)fsync(fileno(f));
        s_last_ab_sync_ms = now_abms;
    }
    if (fclose(f) != 0) ferr = 1;
    if (ferr || rename(tmp, fin) != 0) { unlink(tmp); return false; }
    chmod(fin, 0600);
    return true;
}

static void ab_state_send(int fd, const ab_state_t *st) {
    size_t blen = 0, bcap = 2048;
    char *buf = malloc(bcap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    buf[0] = '\0';
    char elb[540], hdr[768];
    json_escape(st->last_book, elb, sizeof(elb));
    snprintf(hdr, sizeof(hdr),
        "{\"ok\":true,\"last_book\":\"%s\",\"repeat_one\":%s,\"rate\":%.2f,\"books\":{",
        elb, st->repeat_one ? "true" : "false", st->rate);
    sb_puts(&buf, &blen, &bcap, hdr);
    for (size_t i = 0; i < st->nbooks; i++) {
        char eb[540], et[1300], row[2048];
        json_escape(st->books[i].book, eb, sizeof(eb));
        json_escape(st->books[i].track, et, sizeof(et));
        snprintf(row, sizeof(row),
            "%s\"%s\":{\"track\":\"%s\",\"pos\":%.2f,\"dur\":%.2f,\"idx\":%d,\"total\":%d,\"updated\":%ld}",
            i ? "," : "", eb, et, st->books[i].pos, st->books[i].dur,
            st->books[i].idx, st->books[i].total, st->books[i].updated);
        sb_puts(&buf, &blen, &bcap, row);
    }
    sb_puts(&buf, &blen, &bcap, "}}");
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, blen);
    free(buf);
}

static void handle_audiobooks_state_get(int fd) {
    ab_state_t st;
    ab_state_load(&st);
    ab_state_send(fd, &st);
}

static void handle_audiobooks_state_post(int fd, const char *body) {
    ab_state_t st;
    ab_state_load(&st);

    char lb[256] = "", book[256] = "", track[640] = "";
    bool rep = false;
    double rate = 0.0, pos = -1.0, dur = -1.0;
    long idx = -1, total = -1;

    if (json_get_str(body, "last_book", lb, sizeof(lb))) {
        ab_sanitize_field(lb);
        if (!lb[0] || ab_valid_book_name(lb)) snprintf(st.last_book, sizeof(st.last_book), "%.255s", lb);
    }
    if (ab_json_get_bool(body, "repeat_one", &rep)) {
        st.repeat_one = rep;
    }
    if (ab_json_get_double(body, "rate", &rate) && rate >= 0.5 && rate <= 3.0) {
        st.rate = rate;
    }
    if (json_get_str(body, "book", book, sizeof(book)) && ab_valid_book_name(book)) {
        ab_sanitize_field(book);
        (void)json_get_str(body, "track", track, sizeof(track));
        ab_sanitize_field(track);
        (void)ab_json_get_double(body, "pos", &pos);
        (void)ab_json_get_double(body, "dur", &dur);
        (void)json_get_int(body, "idx", &idx);
        (void)json_get_int(body, "total", &total);

        snprintf(st.last_book, sizeof(st.last_book), "%.255s", book);

        /* Find existing book entry or allocate/evict oldest */
        size_t slot = st.nbooks;
        for (size_t i = 0; i < st.nbooks; i++) {
            if (strcmp(st.books[i].book, book) == 0) { slot = i; break; }
        }
        if (slot == st.nbooks) {
            if (st.nbooks < AB_MAX_STATE) {
                slot = st.nbooks++;
                memset(&st.books[slot], 0, sizeof(st.books[slot]));
            } else {
                slot = 0;
                for (size_t i = 1; i < st.nbooks; i++) {
                    if (st.books[i].updated < st.books[slot].updated) slot = i;
                }
                memset(&st.books[slot], 0, sizeof(st.books[slot]));
            }
        }
        ab_prog_t *bp = &st.books[slot];
        snprintf(bp->book, sizeof(bp->book), "%.255s", book);
        if (track[0]) snprintf(bp->track, sizeof(bp->track), "%.639s", track);
        if (pos >= 0.0 && pos <= 360000.0) bp->pos = pos;
        if (dur >= 0.0 && dur <= 360000.0) bp->dur = dur;
        if (idx >= 0 && idx < AB_MAX_TRACKS) bp->idx = (int)idx;
        if (total >= 0 && total <= AB_MAX_TRACKS) bp->total = (int)total;
        bp->updated = (long)time(NULL);
    }

    if (!ab_state_save(&st)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    ab_state_send(fd, &st);
}

static bool ab_clear_resume(const char *book) {
    ab_state_t st;
    ab_state_load(&st);
    bool changed = !strcmp(st.last_book, book);
    if (changed) st.last_book[0] = 0;
    for (size_t i = 0; i < st.nbooks; i++) {
        if (!strcmp(st.books[i].book, book)) {
            st.books[i] = st.books[--st.nbooks];
            changed = true;
            break;
        }
    }
    return !changed || ab_state_save(&st);
}

static void handle_audiobooks_delete(int fd, const char *body) {
    char book[300] = "";
    if (!json_get_str(body, "book", book, sizeof(book)) || !ab_valid_book_name(book)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_book\"}");
        return;
    }
    char ab_root[540], ab_real[PATH_MAX], full[PATH_MAX];
    web_audiobooks_dir(ab_root, sizeof(ab_root));
    if (!realpath(ab_root, ab_real) ||
        !resolve_jailed_path(ab_root, book, full, sizeof(full), false) ||
        strcmp(full, ab_real) == 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"book_not_found\"}");
        return;
    }
    struct stat st;
    if (lstat(full, &st) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"book_not_found\"}");
        return;
    }
    if (S_ISLNK(st.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"symlink_forbidden\"}");
        return;
    }
    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (remove_tree_jailed(full, 0) != 0) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }

    (void)ab_clear_resume(book);

    if (trashed) {
        char out[128];
        snprintf(out, sizeof(out), "{\"ok\":true,\"trashed\":true,\"id\":\"%s\"}", tid);
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 200, "OK", "{\"ok\":true,\"trashed\":false}");
    }
}

static bool ab_valid_track_path(const char *p) {
    if (!p || !p[0] || p[0] == '/' || p[0] == '.') return false;
    size_t n = strlen(p);
    if (n >= 900) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7f || c == '\\') return false;
        if (p[i] == '/' && (p[i + 1] == '/' || p[i + 1] == '.' || p[i + 1] == '\0')) return false;
    }
    return true;
}

static void handle_audiobooks_delete_track(int fd, const char *body) {
    char path[920] = "";
    if (!json_get_str(body, "path", path, sizeof(path)) || !ab_valid_track_path(path)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    if (!ab_audio_fmt(path)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_audio\"}");
        return;
    }
    char ab_root[540], ab_real[PATH_MAX], full[PATH_MAX];
    web_audiobooks_dir(ab_root, sizeof(ab_root));
    if (!realpath(ab_root, ab_real) ||
        !resolve_jailed_path(ab_root, path, full, sizeof(full), false) ||
        strcmp(full, ab_real) == 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"track_not_found\"}");
        return;
    }
    struct stat st;
    if (lstat(full, &st) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"track_not_found\"}");
        return;
    }
    if (S_ISLNK(st.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"symlink_forbidden\"}");
        return;
    }
    if (!S_ISREG(st.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_file\"}");
        return;
    }
    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (unlink(full) != 0) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }

    /* Clean up saved resume entry if it pointed directly to the deleted track */
    char book[300] = "";
    const char *rel = path;
    const char *slash = strchr(path, '/');
    if (slash) {
        size_t blen = (size_t)(slash - path);
        if (blen >= sizeof(book)) blen = sizeof(book) - 1;
        memcpy(book, path, blen);
        book[blen] = '\0';
        rel = slash + 1;
    } else {
        snprintf(book, sizeof(book), "%.299s", path);
    }

    ab_state_t abst;
    ab_state_load(&abst);
    bool changed = false;
    for (size_t i = 0; i < abst.nbooks; i++) {
        if (strcmp(abst.books[i].book, book) == 0) {
            if (strcmp(abst.books[i].track, rel) == 0) {
                for (size_t j = i + 1; j < abst.nbooks; j++) abst.books[j - 1] = abst.books[j];
                abst.nbooks--;
                changed = true;
            }
            break;
        }
    }
    if (!slash && strcmp(abst.last_book, book) == 0) {
        abst.last_book[0] = '\0';
        changed = true;
    }
    if (changed) (void)ab_state_save(&abst);

    if (trashed) {
        char out[128];
        snprintf(out, sizeof(out), "{\"ok\":true,\"trashed\":true,\"id\":\"%s\"}", tid);
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 200, "OK", "{\"ok\":true,\"trashed\":false}");
    }
}

/* ---- System & Kernel Logs (/api/system/logs) ---- */

static bool syslog_is_dvfs_noise(const char *line) {
    return strstr(line, "regulator-6") != NULL ||
           strstr(line, "[I2C0] KHz =") != NULL ||
           strstr(line, "Read from reg 0x") != NULL ||
           strstr(line, "Update reg 0x") != NULL ||
           strstr(line, "[clk] frequency change:") != NULL;
}

static bool syslog_raw_append(char **buf, size_t *len, size_t *cap, const char *data, size_t dlen, size_t max_total) {
    if (dlen == 0) return true;
    if (*len >= max_total) return false;
    if (dlen > max_total - *len) dlen = max_total - *len;
    if (*len + dlen + 2 > *cap) {
        size_t nc = *cap ? *cap * 2 : 32768;
        while (nc < *len + dlen + 2) nc *= 2;
        if (nc > max_total + 2) nc = max_total + 2;
        char *nb = realloc(*buf, nc);
        if (!nb) return false;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, data, dlen);
    *len += dlen;
    (*buf)[*len] = '\0';
    return true;
}

static void syslog_read_file_tail(const char *path, char **buf, size_t *len, size_t *cap,
                                  size_t max_file_bytes, size_t max_total) {
    int ffd = open(path, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) return;
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        close(ffd);
        return;
    }
    bool skipped = false;
    size_t to_read = (size_t)st.st_size;
    if (st.st_size > (off_t)max_file_bytes) {
        if (lseek(ffd, st.st_size - (off_t)max_file_bytes, SEEK_SET) >= 0) {
            to_read = max_file_bytes;
            skipped = true;
        }
    }
    char *tmp = malloc(to_read + 1);
    if (!tmp) { close(ffd); return; }
    size_t got = 0;
    while (got < to_read) {
        ssize_t n = read(ffd, tmp + got, to_read - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(ffd);
    tmp[got] = '\0';
    const char *start = tmp;
    size_t slen = got;
    if (skipped) {
        const char *nl = memchr(start, '\n', slen);
        if (nl) {
            size_t adv = (size_t)(nl - start) + 1;
            start += adv;
            slen -= adv;
        }
    }
    if (*len > 0 && (*buf)[*len - 1] != '\n') {
        syslog_raw_append(buf, len, cap, "\n", 1, max_total);
    }
    syslog_raw_append(buf, len, cap, start, slen, max_total);
    free(tmp);
}

static void syslog_read_kmsg(char **buf, size_t *len, size_t *cap, size_t max_total) {
    int ksz = klogctl(10 /* SYSLOG_ACTION_SIZE_BUFFER */, NULL, 0);
    if (ksz <= 0) ksz = 131072;
    if (ksz > 524288) ksz = 524288;
    char *tmp = malloc((size_t)ksz + 1);
    if (!tmp) return;
    int got = klogctl(3 /* SYSLOG_ACTION_READ_ALL */, tmp, ksz);
    if (got <= 0) { free(tmp); return; }
    tmp[got] = '\0';

    /* Strip leading <N> kernel facility/level tags on each line */
    char *out = malloc((size_t)got + 1);
    if (!out) { free(tmp); return; }
    size_t olen = 0;
    const char *p = tmp;
    const char *end = tmp + got;
    while (p < end) {
        if (*p == '<') {
            const char *q = p + 1;
            while (q < end && isdigit((unsigned char)*q) && (q - p) <= 4) q++;
            if (q < end && *q == '>') p = q + 1;
        }
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t clen = nl ? (size_t)(nl - p) + 1 : (size_t)(end - p);
        memcpy(out + olen, p, clen);
        olen += clen;
        p += clen;
    }
    out[olen] = '\0';
    syslog_raw_append(buf, len, cap, out, olen, max_total);
    free(out);
    free(tmp);
}

static void handle_system_logs(int fd, const char *qs) {
    char source[32] = "syslog";
    char lines_s[16] = "200";
    char hide_s[16] = "";
    char q[128] = "";
    char fmt[16] = "json";

    (void)query_param(qs, "source", source, sizeof(source));
    (void)query_param(qs, "lines", lines_s, sizeof(lines_s));
    (void)query_param(qs, "hide_noise", hide_s, sizeof(hide_s));
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "format", fmt, sizeof(fmt));

    if (strcmp(source, "syslog") != 0 && strcmp(source, "kernel") != 0 &&
        strcmp(source, "samba") != 0 && strcmp(source, "tailscaled") != 0 &&
        strcmp(source, "cloudflared") != 0 && strcmp(source, "korra-tgd") != 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_source\"}");
        return;
    }

    long want_lines = strtol(lines_s, NULL, 10);
    if (want_lines < 10) want_lines = 10;
    if (want_lines > 1000) want_lines = 1000;

    bool is_kern_src = (strcmp(source, "syslog") == 0 || strcmp(source, "kernel") == 0);
    bool hide_noise = is_kern_src;
    if (hide_s[0]) {
        hide_noise = !(strcmp(hide_s, "0") == 0 || strcasecmp(hide_s, "false") == 0);
    }

    const char *env_log_dir = getenv("KORRA_LOG_DIR");
    const char *var_log = (env_log_dir && env_log_dir[0]) ? env_log_dir : "/var/log";

    char *raw = NULL;
    size_t rlen = 0, rcap = 0;
    const size_t MAX_RAW = 1024 * 1024;
    const char *disp_path = "";

    if (strcmp(source, "syslog") == 0) {
        disp_path = "/var/log/messages";
        const char *sfx[4] = { ".2", ".1", ".0", "" };
        for (int i = 0; i < 4; i++) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%.480s/messages%s", var_log, sfx[i]);
            syslog_read_file_tail(p, &raw, &rlen, &rcap, 262144, MAX_RAW);
        }
    } else if (strcmp(source, "kernel") == 0) {
        disp_path = "dmesg (kernel ring buffer)";
        if (env_log_dir && env_log_dir[0]) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%.480s/dmesg.log", var_log);
            syslog_read_file_tail(p, &raw, &rlen, &rcap, 524288, MAX_RAW);
        } else {
            syslog_read_kmsg(&raw, &rlen, &rcap, MAX_RAW);
        }
    } else if (strcmp(source, "tailscaled") == 0 || strcmp(source, "cloudflared") == 0 ||
               strcmp(source, "korra-tgd") == 0) {
        const char *rlog = getenv("KORRA_RUN_LOG_DIR");
        if (!rlog || !rlog[0]) rlog = "/run/korra-logs";
        char p1[PATH_MAX];
        snprintf(p1, sizeof(p1), "%.480s/%s.log", rlog, source);
        disp_path = strcmp(source, "tailscaled") == 0 ? "/run/korra-logs/tailscaled.log" :
                    strcmp(source, "cloudflared") == 0 ? "/run/korra-logs/cloudflared.log" :
                                                         "/run/korra-logs/korra-tgd.log";
        syslog_read_file_tail(p1, &raw, &rlen, &rcap, 262144, MAX_RAW);
    } else {
        disp_path = "/var/log/samba-smbd.log";
        char p1[PATH_MAX], p2[PATH_MAX];
        snprintf(p1, sizeof(p1), "%.480s/samba-smbd.log", var_log);
        snprintf(p2, sizeof(p2), "%.480s/samba/log.smbd", var_log);
        syslog_read_file_tail(p1, &raw, &rlen, &rcap, 262144, MAX_RAW);
        syslog_read_file_tail(p2, &raw, &rlen, &rcap, 262144, MAX_RAW);
    }

    const char *ring[1000];
    size_t total_matched = 0;
    size_t filtered_noise = 0;

    if (raw && rlen > 0) {
        char *p = raw;
        char *end = raw + rlen;
        while (p < end) {
            char *nl = memchr(p, '\n', (size_t)(end - p));
            char *next = nl ? nl + 1 : end;
            size_t llen = nl ? (size_t)(nl - p) : (size_t)(end - p);
            while (llen > 0 && p[llen - 1] == '\r') llen--;
            p[llen] = '\0';
            if (llen > 0) {
                if (hide_noise && syslog_is_dvfs_noise(p)) {
                    filtered_noise++;
                } else if (!q[0] || strcasestr(p, q) != NULL) {
                    ring[total_matched % (size_t)want_lines] = p;
                    total_matched++;
                }
            }
            p = next;
        }
    }

    size_t returned = total_matched < (size_t)want_lines ? total_matched : (size_t)want_lines;
    size_t start_idx = total_matched > (size_t)want_lines ? (total_matched - (size_t)want_lines) : 0;

    if (strcmp(fmt, "text") == 0) {
        char *txt = NULL;
        size_t tlen = 0, tcap = 0;
        for (size_t i = 0; i < returned; i++) {
            const char *ln = ring[(start_idx + i) % (size_t)want_lines];
            sb_puts(&txt, &tlen, &tcap, ln);
            sb_append(&txt, &tlen, &tcap, "\n", 1);
        }
        char extra[192];
        snprintf(extra, sizeof(extra),
                 "Content-Disposition: attachment; filename=\"korraos-%s.log\"\r\n", source);
        send_http(fd, 200, "OK", "text/plain; charset=utf-8", extra, txt ? txt : "", tlen);
        free(txt);
        free(raw);
        return;
    }

    char *out = NULL;
    size_t olen = 0, ocap = 0;
    char hdr[320];
    snprintf(hdr, sizeof(hdr),
             "{\"ok\":true,\"source\":\"%s\",\"path\":\"%s\",\"lines_requested\":%ld,"
             "\"returned\":%zu,\"total_matched\":%zu,\"filtered_noise\":%zu,\"text\":\"",
             source, disp_path, want_lines, returned, total_matched, filtered_noise);
    sb_puts(&out, &olen, &ocap, hdr);

    for (size_t i = 0; i < returned; i++) {
        const char *ln = ring[(start_idx + i) % (size_t)want_lines];
        if (i > 0) sb_append(&out, &olen, &ocap, "\\n", 2);
        for (const unsigned char *c = (const unsigned char *)ln; *c; c++) {
            if (*c == '"' || *c == '\\') {
                char esc[2] = { '\\', (char)*c };
                if (!sb_append(&out, &olen, &ocap, esc, 2)) break;
            } else if (*c == '\t') {
                if (!sb_append(&out, &olen, &ocap, "\\t", 2)) break;
            } else if (*c < 0x20 || *c == 0x7f) {
                char u[8];
                int un = snprintf(u, sizeof(u), "\\u%04x", (unsigned)*c);
                if (un > 0 && !sb_append(&out, &olen, &ocap, u, (size_t)un)) break;
            } else {
                if (!sb_append(&out, &olen, &ocap, (const char *)c, 1)) break;
            }
        }
    }
    sb_puts(&out, &olen, &ocap, "\"}");
    if (out) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, olen);
        free(out);
    } else {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
    }
    free(raw);
}

/* ---- Video Playback Progress (/api/files/video-state, stored in .korraos/video/state.conf) ---- */

#define VID_MAX_STATE 256

typedef struct {
    char   path[768];
    double pos;
    double dur;
    long   updated;
    char   aud[32];
    char   sub[32];
    double sub_off;
} vid_prog_t;

static bool vid_norm_rel(const char *in, char *out, size_t osz) {
    if (!in || !in[0]) return false;
    while (*in == '/') in++;
    if (!in[0]) return false;
    if (strstr(in, "..") != NULL) return false;
    size_t n = strlen(in);
    if (n >= osz || n > 760) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c < 0x20 || c == 0x7f || c == '\\' || c == '\t') return false;
    }
    memcpy(out, in, n + 1);
    return true;
}

static size_t vid_state_load(vid_prog_t *arr, size_t maxn) {
    char path[600];
    snprintf(path, sizeof(path), "%.480s/.korraos/video/state.conf", g_data_root);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t cnt = 0;
    char line[1280];
    while (cnt < maxn && fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "VID\t", 4) != 0) continue;
        char *p = line + 4;
        char *f1 = strchr(p, '\t'); if (!f1) continue; *f1++ = '\0';
        char *f2 = strchr(f1, '\t'); if (!f2) continue; *f2++ = '\0';
        char *f3 = strchr(f2, '\t'); if (!f3) continue; *f3++ = '\0';
        if (!p[0]) continue;
        char *f4 = strchr(f3, '\t');
        if (f4) *f4++ = '\0';
        vid_prog_t *vp = &arr[cnt++];
        memset(vp, 0, sizeof(*vp));
        snprintf(vp->path, sizeof(vp->path), "%.767s", p);
        vp->pos = strtod(f1, NULL);
        vp->dur = strtod(f2, NULL);
        vp->updated = strtol(f3, NULL, 10);
        if (f4) {
            char *f5 = strchr(f4, '\t');
            if (f5) *f5++ = '\0';
            snprintf(vp->aud, sizeof(vp->aud), "%.31s", f4);
            if (f5) {
                char *f6 = strchr(f5, '\t');
                if (f6) *f6++ = '\0';
                snprintf(vp->sub, sizeof(vp->sub), "%.31s", f5);
                if (f6 && f6[0]) {
                    double so = strtod(f6, NULL);
                    if (so == so) {
                        if (so < -60.0) so = -60.0;
                        if (so > 60.0) so = 60.0;
                        vp->sub_off = so;
                    }
                }
            }
        }
        if (vp->pos < 0) vp->pos = 0;
        if (vp->dur < 0) vp->dur = 0;
    }
    fclose(f);
    return cnt;
}

static bool vid_state_save(const vid_prog_t *arr, size_t cnt) {
    char dir[540], tmp[620], fin[600];
    snprintf(dir, sizeof(dir), "%.480s/.korraos/video", g_data_root);
    mkdir_p_simple(dir, 0700);
    snprintf(tmp, sizeof(tmp), "%s/state.conf.tmp.%d", dir, (int)getpid());
    snprintf(fin, sizeof(fin), "%s/state.conf", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return false; }
    for (size_t i = 0; i < cnt; i++) {
        if (arr[i].aud[0] || arr[i].sub[0] || arr[i].sub_off <= -0.05 || arr[i].sub_off >= 0.05) {
            fprintf(f, "VID\t%s\t%.2f\t%.2f\t%ld\t%s\t%s\t%.1f\n",
                    arr[i].path, arr[i].pos, arr[i].dur, arr[i].updated,
                    arr[i].aud, arr[i].sub, arr[i].sub_off);
        } else {
            fprintf(f, "VID\t%s\t%.2f\t%.2f\t%ld\n",
                    arr[i].path, arr[i].pos, arr[i].dur, arr[i].updated);
        }
    }
    int ferr = ferror(f);
    if (fflush(f) != 0) ferr = 1;
    static int64_t s_last_ab_sync_ms = 0;
    int64_t now_abms = mono_now_ms();
    if (now_abms - s_last_ab_sync_ms >= 60000) {
        (void)fsync(fileno(f));
        s_last_ab_sync_ms = now_abms;
    }
    if (fclose(f) != 0) ferr = 1;
    if (ferr || rename(tmp, fin) != 0) { unlink(tmp); return false; }
    chmod(fin, 0600);
    return true;
}

static void handle_files_video_state_get(int fd, const char *qs) {
    char raw_p[800] = "", rel[768] = "";
    if (!query_param(qs, "path", raw_p, sizeof(raw_p)) || !vid_norm_rel(raw_p, rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    vid_prog_t *arr = malloc(VID_MAX_STATE * sizeof(*arr));
    if (!arr) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t cnt = vid_state_load(arr, VID_MAX_STATE);
    double pos = 0.0, dur = 0.0;
    long upd = 0;
    for (size_t i = 0; i < cnt; i++) {
        if (strcmp(arr[i].path, rel) == 0) {
            pos = arr[i].pos;
            dur = arr[i].dur;
            upd = arr[i].updated;
            break;
        }
    }
    free(arr);
    char ep[1600], out[2048];
    json_escape(rel, ep, sizeof(ep));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"path\":\"%s\",\"pos\":%.2f,\"dur\":%.2f,\"updated\":%ld}",
             ep, pos, dur, upd);
    send_json(fd, 200, "OK", out);
}

static void handle_files_video_state_post(int fd, const char *body) {
    char raw_p[800] = "", rel[768] = "";
    if (!json_get_str(body, "path", raw_p, sizeof(raw_p)) || !vid_norm_rel(raw_p, rel, sizeof(rel))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    double pos = 0.0, dur = 0.0;
    (void)ab_json_get_double(body, "pos", &pos);
    (void)ab_json_get_double(body, "dur", &dur);
    if (pos < 0.0) pos = 0.0;
    if (pos > 360000.0) pos = 360000.0;
    if (dur < 0.0) dur = 0.0;
    if (dur > 360000.0) dur = 360000.0;

    vid_prog_t *arr = malloc(VID_MAX_STATE * sizeof(*arr));
    if (!arr) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t cnt = vid_state_load(arr, VID_MAX_STATE);

    size_t slot = cnt;
    for (size_t i = 0; i < cnt; i++) {
        if (strcmp(arr[i].path, rel) == 0) { slot = i; break; }
    }
    if (pos <= 0.5) {
        /* Position reset / finished: remove entry cleanly */
        if (slot < cnt) {
            for (size_t j = slot + 1; j < cnt; j++) arr[j - 1] = arr[j];
            cnt--;
        }
    } else {
        if (slot == cnt) {
            if (cnt < VID_MAX_STATE) {
                slot = cnt++;
            } else {
                slot = 0;
                for (size_t i = 1; i < cnt; i++) {
                    if (arr[i].updated < arr[slot].updated) slot = i;
                }
            }
        }
        memset(&arr[slot], 0, sizeof(arr[slot]));
        snprintf(arr[slot].path, sizeof(arr[slot].path), "%s", rel);
        arr[slot].pos = pos;
        arr[slot].dur = dur;
        arr[slot].updated = (long)time(NULL);
    }

    bool ok = vid_state_save(arr, cnt);
    free(arr);
    if (!ok) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char ep[1600], out[2048];
    json_escape(rel, ep, sizeof(ep));
    snprintf(out, sizeof(out), "{\"ok\":true,\"path\":\"%s\",\"pos\":%.2f,\"dur\":%.2f}", ep, pos, dur);
    send_json(fd, 200, "OK", out);
}

/* ---- KeePass Vault Discovery (/api/vault/list) & RFC 4918 WebDAV (/dav/...) ---- */

static void dav_make_etag(const struct stat *st, char *out, size_t osz) {
    snprintf(out, osz, "\"%llx-%llx-%llx\"",
             (unsigned long long)st->st_ino,
             (unsigned long long)st->st_size,
             (unsigned long long)st->st_mtime);
}

static void dav_http_date(time_t t, char *out, size_t osz) {
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, osz, "%a, %d %b %Y %H:%M:%S GMT", &tm);
}

static void dav_encode_href(const char *rel, bool is_dir, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = (size_t)snprintf(out, osz, "/dav");
    if (!rel || !rel[0] || strcmp(rel, "/") == 0) {
        if (w + 2 < osz) { out[w++] = '/'; out[w] = '\0'; }
        return;
    }
    const unsigned char *p = (const unsigned char *)rel;
    if (*p != '/' && w + 2 < osz) out[w++] = '/';
    for (; *p && w + 5 < osz; p++) {
        if (*p == '/' || isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[w++] = (char)*p;
        } else {
            out[w++] = '%';
            out[w++] = hex[*p >> 4];
            out[w++] = hex[*p & 0x0F];
        }
    }
    if (is_dir && w > 0 && out[w - 1] != '/' && w + 2 < osz) out[w++] = '/';
    out[w] = '\0';
}

static bool dav_is_forbidden_rel(const char *rel) {
    if (!rel) return true;
    const char *p = rel;
    while (*p == '/') p++;
    if (strncmp(p, ".korra-syncthing", 16) == 0 && (p[16] == '\0' || p[16] == '/'))
        return true;
    if (strncmp(p, ".korraos", 8) == 0 && (p[8] == '\0' || p[8] == '/'))
        return true;
    if (strncmp(p, VAULT_STORE, strlen(VAULT_STORE)) == 0 &&
        (p[strlen(VAULT_STORE)] == '\0' || p[strlen(VAULT_STORE)] == '/'))
        return true;
    if (strncmp(p, TRASH_STORE, strlen(TRASH_STORE)) == 0 &&
        (p[strlen(TRASH_STORE)] == '\0' || p[strlen(TRASH_STORE)] == '/'))
        return true;
    if (strstr(p, "/.korra-syncthing") != NULL || strstr(p, "/.korraos") != NULL ||
        strstr(p, "/" TRASH_STORE) != NULL) return true;
    if (strstr(p, VAULT_STORE) || strstr(p, ".korra-dav-tmp-")) return true;
    return false;
}

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    int    count;
    time_t deadline;
} vault_scan_t;

static void vault_scan_dir(vault_scan_t *vs, const char *abs_dir, const char *rel_dir, int depth) {
    if (depth > 6 || vs->count >= 64 || time(NULL) > vs->deadline) return;
    DIR *d = opendir(abs_dir);
    if (!d) return;
    int dir_fd = dirfd(d);
    struct dirent *de;
    unsigned ticks = 0;
    while ((de = readdir(d)) != NULL && vs->count < 64) {
        if (de->d_name[0] == '.') continue; /* skip hidden dirs/files */
        if ((++ticks & 63U) == 0 && time(NULL) > vs->deadline) break;
        if (de->d_type == DT_LNK) continue;
        /* Fast path: avoid lstat() on millions of non-.kdbx regular files on 8 TB SSD */
        bool is_kdbx = vault_path(de->d_name);
        if (de->d_type == DT_REG && !is_kdbx) continue;

        char abs_ch[PATH_MAX], rel_ch[PATH_MAX];
        int an = snprintf(abs_ch, sizeof(abs_ch), "%s/%s", abs_dir, de->d_name);
        int rn = (rel_dir[0] == '/' && rel_dir[1] == '\0')
            ? snprintf(rel_ch, sizeof(rel_ch), "/%s", de->d_name)
            : snprintf(rel_ch, sizeof(rel_ch), "%s/%s", rel_dir, de->d_name);
        if (an <= 0 || (size_t)an >= sizeof(abs_ch) || rn <= 0 || (size_t)rn >= sizeof(rel_ch)) continue;
        if (de->d_type == DT_DIR) {
            vault_scan_dir(vs, abs_ch, rel_ch, depth + 1);
            continue;
        }
        struct stat st;
        if (fstatat(dir_fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            vault_scan_dir(vs, abs_ch, rel_ch, depth + 1);
        } else if (S_ISREG(st.st_mode) && is_kdbx) {
            vault_track(abs_ch);
            if (!vs->buf) { vs->count++; continue; }
            char ep[PATH_MAX * 2], en[NAME_MAX * 2], etag[96];
            json_escape(rel_ch, ep, sizeof(ep));
            json_escape(de->d_name, en, sizeof(en));
            dav_make_etag(&st, etag, sizeof(etag));
            char eet[128];
            json_escape(etag, eet, sizeof(eet));
            if (vs->len + sizeof(ep) + sizeof(en) + 256 >= vs->cap) {
                size_t ncap = vs->cap * 2;
                char *nb = realloc(vs->buf, ncap);
                if (!nb) break;
                vs->buf = nb; vs->cap = ncap;
            }
            vs->len += (size_t)snprintf(vs->buf + vs->len, vs->cap - vs->len,
                "%s{\"path\":\"%s\",\"name\":\"%s\",\"size\":%lld,\"mtime\":%lld,\"etag\":\"%s\"}",
                vs->count ? "," : "", ep, en, (long long)st.st_size, (long long)st.st_mtime, eet);
            vs->count++;
        }
    }
    closedir(d);
}

static void handle_vault_list(int fd) {
    vault_scan_t vs;
    vs.cap = 16384;
    vs.buf = malloc(vs.cap);
    if (!vs.buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    vs.count = 0;
    vs.deadline = time(NULL) + 2;
    vs.len = (size_t)snprintf(vs.buf, vs.cap, "{\"ok\":true,\"webdav_enabled\":%s,\"vaults\":[",
                              webdav_load_enabled() ? "true" : "false");
    char root_real[PATH_MAX];
    if (realpath(g_data_root, root_real)) {
        vault_scan_dir(&vs, root_real, "/", 0);
    }
    vs.len += (size_t)snprintf(vs.buf + vs.len, vs.cap - vs.len, "]}");
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, vs.buf, vs.len);
    free(vs.buf);
}

static void dav_append_xml_entry(char **bufp, size_t *lenp, size_t *capp,
                                 const char *rel, const char *name, const struct stat *st) {
    bool is_dir = S_ISDIR(st->st_mode);
    char href[PATH_MAX * 2], href_xml[PATH_MAX * 2], name_xml[NAME_MAX * 2];
    char date_s[64], etag[96];
    dav_encode_href(rel, is_dir, href, sizeof(href));
    korra_xml_escape(href, href_xml, sizeof(href_xml));
    korra_xml_escape(name && name[0] ? name : "korraos", name_xml, sizeof(name_xml));
    dav_http_date(st->st_mtime, date_s, sizeof(date_s));
    dav_make_etag(st, etag, sizeof(etag));

    if (*lenp + 2048 >= *capp) {
        size_t ncap = (*capp) * 2;
        if (ncap > 4 * 1024 * 1024) return;
        char *nb = realloc(*bufp, ncap);
        if (!nb) return;
        *bufp = nb; *capp = ncap;
    }
    if (is_dir) {
        *lenp += (size_t)snprintf(*bufp + *lenp, *capp - *lenp,
            "<D:response><D:href>%s</D:href><D:propstat><D:prop>"
            "<D:displayname>%s</D:displayname>"
            "<D:resourcetype><D:collection/></D:resourcetype>"
            "<D:getlastmodified>%s</D:getlastmodified>"
            "<D:getetag>%s</D:getetag>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>",
            href_xml, name_xml, date_s, etag);
    } else {
        const char *dot = strrchr(name ? name : "", '.');
        const char *ct = (dot && strcasecmp(dot, ".kdbx") == 0)
            ? "application/octet-stream"
            : safe_preview_mime(name ? name : "");
        *lenp += (size_t)snprintf(*bufp + *lenp, *capp - *lenp,
            "<D:response><D:href>%s</D:href><D:propstat><D:prop>"
            "<D:displayname>%s</D:displayname>"
            "<D:resourcetype/>"
            "<D:getcontentlength>%lld</D:getcontentlength>"
            "<D:getcontenttype>%s</D:getcontenttype>"
            "<D:getlastmodified>%s</D:getlastmodified>"
            "<D:getetag>%s</D:getetag>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>",
            href_xml, name_xml, (long long)st->st_size, ct, date_s, etag);
    }
}

static bool dav_parse_dest_rel(const char *hdrs, char *out_rel, size_t osz) {
    char dest[PATH_MAX] = "";
    if (!extract_header_val(hdrs, "Destination", dest, sizeof(dest))) return false;
    const char *p = dest;
    if (strncasecmp(p, "http://", 7) == 0) p += 7;
    else if (strncasecmp(p, "https://", 8) == 0) p += 8;
    if (p != dest) {
        p = strchr(p, '/');
        if (!p) return false;
    }
    if (strcmp(p, "/dav") == 0) { snprintf(out_rel, osz, "/"); return true; }
    if (strncmp(p, "/dav/", 5) != 0) return false;
    char raw[PATH_MAX];
    snprintf(raw, sizeof(raw), "%s", p + 4);
    char *q = strchr(raw, '?');
    if (q) *q = '\0';
    return url_decode_path(raw, out_rel, osz);
}

#define MAX_DAV_LOCKS 32
#define DAV_LOCK_TTL_S 600
typedef struct {
    char   rel[512];
    char   token[64];
    time_t expires;
} dav_lock_t;
static dav_lock_t g_dav_locks[MAX_DAV_LOCKS];

static void dav_locks_gc(time_t now) {
    for (int i = 0; i < MAX_DAV_LOCKS; i++) {
        if (g_dav_locks[i].expires > 0 && g_dav_locks[i].expires <= now) {
            memset(&g_dav_locks[i], 0, sizeof(g_dav_locks[i]));
        }
    }
}

static dav_lock_t *dav_lock_find(const char *rel, time_t now) {
    dav_locks_gc(now);
    for (int i = 0; i < MAX_DAV_LOCKS; i++) {
        if (g_dav_locks[i].expires > now && strcmp(g_dav_locks[i].rel, rel) == 0) {
            return &g_dav_locks[i];
        }
    }
    return NULL;
}

static void dav_lock_clear(const char *rel) {
    for (int i = 0; i < MAX_DAV_LOCKS; i++) {
        if (g_dav_locks[i].expires > 0 && strcmp(g_dav_locks[i].rel, rel) == 0) {
            memset(&g_dav_locks[i], 0, sizeof(g_dav_locks[i]));
        }
    }
}

static bool dav_hdr_matches_token(const char *hdrs, const char *tok) {
    char val[512] = "";
    if (extract_header_val(hdrs, "If", val, sizeof(val)) && strstr(val, tok) != NULL) return true;
    val[0] = '\0';
    if (extract_header_val(hdrs, "Lock-Token", val, sizeof(val)) && strstr(val, tok) != NULL) return true;
    return false;
}

static bool dav_check_lock_conflict(const char *rel, const char *hdrs) {
    dav_lock_t *lk = dav_lock_find(rel, time(NULL));
    if (!lk) return false;
    return !dav_hdr_matches_token(hdrs, lk->token);
}

#include "korra_vault.inc"

static void handle_webdav(int cfd, const char *method, const char *target, const char *hdrs,
                          const uint8_t *body_init, size_t body_init_len, int64_t content_len,
                          uint32_t peer_ip) {
    if (!webdav_load_enabled()) {
        send_http(cfd, 503, "Service Unavailable", "text/plain", NULL, "WebDAV disabled\n", 16);
        return;
    }

    bool rate_limited = false;
    if (!check_basic_or_cookie_auth(hdrs, peer_ip, "webdav", &rate_limited)) {
        if (rate_limited) {
            send_http(cfd, 429, "Too Many Requests", "text/plain", "Retry-After: 60\r\n", "Too Many Requests\n", 18);
        } else {
            send_http(cfd, 401, "Unauthorized", "text/plain",
                      "WWW-Authenticate: Basic realm=\"KorraOS WebDAV\"\r\n", "Unauthorized\n", 13);
        }
        return;
    }
    touch_web_activity();

    const char *raw_rel = (strcmp(target, "/dav") == 0) ? "/" : (target + 4);
    char rel[PATH_MAX] = "/";
    if (!url_decode_path(raw_rel, rel, sizeof(rel)) || rel[0] != '/') {
        send_http(cfd, 400, "Bad Request", "text/plain", NULL, "Bad path\n", 9);
        return;
    }
    size_t rlen = strlen(rel);
    while (rlen > 1 && rel[rlen - 1] == '/') rel[--rlen] = '\0';
    if (dav_is_forbidden_rel(rel)) {
        send_http(cfd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
        return;
    }

    if (strcmp(method, "OPTIONS") == 0) {
        send_http(cfd, 200, "OK", "text/plain",
                  "DAV: 1, 2\r\nAllow: OPTIONS, GET, HEAD, PUT, DELETE, MKCOL, MOVE, COPY, PROPFIND, LOCK, UNLOCK\r\nMS-Author-Via: DAV\r\n",
                  "", 0);
        return;
    }

    if (strcmp(method, "LOCK") == 0) {
        time_t now = time(NULL);
        dav_lock_t *existing = dav_lock_find(rel, now);
        char tok[64];
        if (existing) {
            if (!dav_hdr_matches_token(hdrs, existing->token)) {
                send_http(cfd, 423, "Locked", "text/plain", NULL, "Resource locked\n", 16);
                return;
            }
            existing->expires = now + DAV_LOCK_TTL_S;
            snprintf(tok, sizeof(tok), "%s", existing->token);
        } else {
            if (strlen(rel) >= sizeof(g_dav_locks[0].rel)) {
                send_http(cfd, 414, "URI Too Long", "text/plain", NULL, "Path too long\n", 14);
                return;
            }
            int free_slot = -1;
            for (int i = 0; i < MAX_DAV_LOCKS; i++) {
                if (g_dav_locks[i].expires == 0) { free_slot = i; break; }
            }
            if (free_slot < 0) {
                send_http(cfd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Lock table full\n", 16);
                return;
            }
            uint8_t u[16];
            if (!read_urandom(u, sizeof(u))) {
                send_http(cfd, 500, "Error", "text/plain", NULL, "RNG unavailable\n", 16);
                return;
            }
            snprintf(tok, sizeof(tok), "urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     u[0],u[1],u[2],u[3],u[4],u[5],(u[6]&0x0f)|0x40,u[7],(u[8]&0x3f)|0x80,u[9],
                     u[10],u[11],u[12],u[13],u[14],u[15]);
            secure_zero(u, sizeof(u));
            snprintf(g_dav_locks[free_slot].rel, sizeof(g_dav_locks[free_slot].rel), "%.511s", rel);
            snprintf(g_dav_locks[free_slot].token, sizeof(g_dav_locks[free_slot].token), "%s", tok);
            g_dav_locks[free_slot].expires = now + DAV_LOCK_TTL_S;
        }
        char extra[160], xml[512];
        snprintf(extra, sizeof(extra), "Lock-Token: <%s>\r\n", tok);
        int xn = snprintf(xml, sizeof(xml),
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<D:prop xmlns:D=\"DAV:\"><D:lockdiscovery><D:activelock>"
            "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope>"
            "<D:depth>0</D:depth><D:timeout>Second-600</D:timeout>"
            "<D:locktoken><D:href>%s</D:href></D:locktoken>"
            "</D:activelock></D:lockdiscovery></D:prop>", tok);
        send_http(cfd, 200, "OK", "application/xml; charset=utf-8", extra, xml, (size_t)xn);
        return;
    }

    if (strcmp(method, "UNLOCK") == 0) {
        time_t now = time(NULL);
        dav_lock_t *existing = dav_lock_find(rel, now);
        if (existing) {
            if (!dav_hdr_matches_token(hdrs, existing->token)) {
                send_http(cfd, 409, "Conflict", "text/plain", NULL, "Lock token mismatch\n", 20);
                return;
            }
            memset(existing, 0, sizeof(*existing));
        }
        send_http(cfd, 204, "No Content", "text/plain", NULL, "", 0);
        return;
    }

    if (strcmp(method, "PROPFIND") == 0) {
        char full[PATH_MAX];
        if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), false)) {
            send_http(cfd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) {
            send_http(cfd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        char depth_s[32] = "1";
        (void)extract_header_val(hdrs, "Depth", depth_s, sizeof(depth_s));
        int depth = (strcmp(depth_s, "0") == 0) ? 0 : 1;

        size_t cap = 32768;
        char *xml = malloc(cap);
        if (!xml) { send_http(cfd, 500, "Error", "text/plain", NULL, "OOM\n", 4); return; }
        size_t len = (size_t)snprintf(xml, cap,
            "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\">");
        const char *bname = strrchr(rel, '/');
        bname = (bname && bname[1]) ? bname + 1 : "korraos";
        dav_append_xml_entry(&xml, &len, &cap, rel, bname, &st);

        if (depth >= 1 && S_ISDIR(st.st_mode)) {
            DIR *d = opendir(full);
            if (d) {
                struct dirent *de;
                int cnt = 0;
                while ((de = readdir(d)) != NULL && cnt < 2000) {
                    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                    if (!strcmp(de->d_name, VAULT_STORE) || !strcmp(de->d_name, ".korra-syncthing")) continue;
                    if (strncmp(de->d_name, ".korra-dav-tmp-", 15) == 0) continue;
                    char ep[PATH_MAX], erel[PATH_MAX];
                    int an = snprintf(ep, sizeof(ep), "%s/%s", full, de->d_name);
                    int rn = (strcmp(rel, "/") == 0)
                        ? snprintf(erel, sizeof(erel), "/%s", de->d_name)
                        : snprintf(erel, sizeof(erel), "%s/%s", rel, de->d_name);
                    if (an <= 0 || (size_t)an >= sizeof(ep) || rn <= 0 || (size_t)rn >= sizeof(erel)) continue;
                    struct stat cst;
                    if (lstat(ep, &cst) != 0 || S_ISLNK(cst.st_mode)) continue;
                    dav_append_xml_entry(&xml, &len, &cap, erel, de->d_name, &cst);
                    cnt++;
                }
                closedir(d);
            }
        }
        if (len + 32 < cap)
            len += (size_t)snprintf(xml + len, cap - len, "</D:multistatus>");
        send_http(cfd, 207, "Multi-Status", "application/xml; charset=utf-8", NULL, xml, len);
        free(xml);
        return;
    }

    if (strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) {
        char full[PATH_MAX];
        if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), false)) {
            send_http(cfd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        int ffd = open(full, O_RDONLY | O_NOFOLLOW);
        if (ffd < 0) {
            send_http(cfd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        struct stat st;
        if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
            close(ffd);
            send_http(cfd, S_ISDIR(st.st_mode) ? 405 : 404,
                      S_ISDIR(st.st_mode) ? "Method Not Allowed" : "Not Found",
                      "text/plain", NULL, "Not a file\n", 11);
            return;
        }
        char etag[96], date_s[64], inm[128] = "";
        dav_make_etag(&st, etag, sizeof(etag));
        dav_http_date(st.st_mtime, date_s, sizeof(date_s));
        if (extract_header_val(hdrs, "If-None-Match", inm, sizeof(inm)) &&
            (strcmp(inm, etag) == 0 || strcmp(inm, "*") == 0)) {
            close(ffd);
            char ex[220];
            snprintf(ex, sizeof(ex), "ETag: %s\r\nLast-Modified: %s\r\n", etag, date_s);
            send_http(cfd, 304, "Not Modified", "application/octet-stream", ex, "", 0);
            return;
        }
        const char *dot = strrchr(full, '.');
        const char *ct = (dot && strcasecmp(dot, ".kdbx") == 0)
            ? "application/octet-stream"
            : safe_preview_mime(full);

        int64_t fsz = (int64_t)st.st_size;
        int64_t rstart = 0, rend = fsz > 0 ? fsz - 1 : 0;
        bool is_range = false;
        char rng[128] = "";
        if (fsz > 0 && extract_header_val(hdrs, "Range", rng, sizeof(rng)) &&
            strncasecmp(rng, "bytes=", 6) == 0) {
            const char *dash = strchr(rng + 6, '-');
            if (dash) {
                if (dash == rng + 6) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { rstart = suf >= fsz ? 0 : fsz - suf; rend = fsz - 1; is_range = true; }
                } else {
                    rstart = strtoll(rng + 6, NULL, 10);
                    rend = dash[1] ? strtoll(dash + 1, NULL, 10) : (fsz - 1);
                    if (rend >= fsz) rend = fsz - 1;
                    if (rstart >= 0 && rstart <= rend) is_range = true;
                }
            }
        }
        int64_t send_len = (fsz == 0) ? 0 : (rend - rstart + 1);
        char hbuf[768];
        int hn;
        if (is_range) {
            hn = snprintf(hbuf, sizeof(hbuf),
                "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
                "Content-Range: bytes %lld-%lld/%lld\r\nAccept-Ranges: bytes\r\n"
                "ETag: %s\r\nLast-Modified: %s\r\nX-Content-Type-Options: nosniff\r\n"
                "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
                "Content-Security-Policy: default-src 'none'; sandbox\r\n"
                "Connection: close\r\n\r\n",
                ct, (long long)send_len, (long long)rstart, (long long)rend, (long long)fsz,
                etag, date_s);
        } else {
            hn = snprintf(hbuf, sizeof(hbuf),
                "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
                "Accept-Ranges: bytes\r\nETag: %s\r\nLast-Modified: %s\r\n"
                "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
                "Referrer-Policy: no-referrer\r\n"
                "Content-Security-Policy: default-src 'none'; sandbox\r\n"
                "Connection: close\r\n\r\n",
                ct, (long long)send_len, etag, date_s);
        }
        if (strcmp(method, "HEAD") == 0 || send_len == 0) {
            (void)net_write_all(cfd, hbuf, (size_t)hn);
            close(ffd);
            return;
        }
        if (send_len > 262144) {
            reap_workers();
            if (g_active_workers >= MAX_STREAM_WORKERS) {
                close(ffd);
                send_http(cfd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
                return;
            }
            pid_t pid = fork();
            if (pid == 0) {
                close_worker_inherited_fds();
                struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
                setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                if (hn > 0 && net_write_all(cfd, hbuf, (size_t)hn) == hn) {
                    stream_fd_to_client(cfd, ffd, rstart, send_len);
                }
                close(ffd);
#ifdef KORRA_TLS
                if (g_client_conn.is_tls) {
                    (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                    gnutls_deinit(g_client_conn.tls);
                }
#endif
                graceful_close_fd(cfd);
                _exit(0);
            } else if (pid > 0) {
                register_worker_pid(pid);
                close(ffd);
                g_client_conn.handed_off = true;
                return;
            }
            close(ffd);
            send_http(cfd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        (void)net_write_all(cfd, hbuf, (size_t)hn);
        stream_fd_to_client(cfd, ffd, rstart, send_len);
        close(ffd);
        return;
    }

    if (strcmp(method, "PUT") == 0) {
        if (dav_check_lock_conflict(rel, hdrs)) {
            send_http(cfd, 423, "Locked", "text/plain", NULL, "Resource locked\n", 16);
            return;
        }
        /* Reject Transfer-Encoding: chunked or missing Content-Length so vaults are never truncated to 0 bytes */
        if (strcasestr(hdrs, "\r\nTransfer-Encoding:") != NULL ||
            strcasestr(hdrs, "\r\nContent-Length:") == NULL) {
            send_http(cfd, 411, "Length Required", "text/plain", NULL, "Content-Length required\n", 24);
            return;
        }
        char full[PATH_MAX], root_real[PATH_MAX];
        if (!realpath(g_data_root, root_real) ||
            !resolve_jailed_path(g_data_root, rel, full, sizeof(full), true) ||
            strcmp(full, root_real) == 0) {
            send_http(cfd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
            return;
        }
        struct stat existing = {0};
        bool existed = (lstat(full, &existing) == 0);
        if (existed && S_ISDIR(existing.st_mode)) {
            send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Is a directory\n", 15);
            return;
        }
        char ifm[128] = "", ifnm[128] = "";
        if (extract_header_val(hdrs, "If-Match", ifm, sizeof(ifm))) {
            if (!existed) {
                send_http(cfd, 412, "Precondition Failed", "text/plain", NULL, "Precondition Failed\n", 20);
                return;
            }
            char cur_etag[96];
            dav_make_etag(&existing, cur_etag, sizeof(cur_etag));
            if (strcmp(ifm, "*") != 0 && strcmp(ifm, cur_etag) != 0) {
                send_http(cfd, 412, "Precondition Failed", "text/plain", NULL, "ETag mismatch\n", 14);
                return;
            }
        }
        if (extract_header_val(hdrs, "If-None-Match", ifnm, sizeof(ifnm)) &&
            strcmp(ifnm, "*") == 0 && existed) {
            send_http(cfd, 412, "Precondition Failed", "text/plain", NULL, "Already exists\n", 15);
            return;
        }

        vault_watch(full);
        /* Atomic temp file in target directory so dropped transfers never corrupt .kdbx vaults */
        char tmp[PATH_MAX];
        int tfd = vault_temp(full, tmp);
        if (tfd < 0) {
            send_http(cfd, 409, "Conflict", "text/plain", NULL, "Parent missing\n", 15);
            return;
        }
        if (!vault_path(full)) fchmod(tfd, 0644);
        if (content_len > 262144 && (int64_t)body_init_len < content_len) {
            reap_workers();
            if (g_active_workers >= MAX_STREAM_WORKERS) {
                close(tfd);
                unlink(tmp);
                send_http(cfd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
                return;
            }
            pid_t pid = fork();
            if (pid == 0) {
                close_worker_inherited_fds();
                g_client_conn.allow_keep_alive = false;
                struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
                setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                int64_t written = 0;
                bool ok = recv_stream_to_fd(cfd, tfd, body_init, body_init_len, content_len, &written);
                if (ok) ok = fsync(tfd) == 0;
                if (close(tfd)) ok = false;
                if (!ok || vault_replace(tmp, full, &existing) != 0) {
                    unlink(tmp);
                    send_http(cfd, 500, "Error", "text/plain", NULL, "Write failed\n", 13);
                } else {
                    fm_align_shared_path(full);
                    struct stat nst;
                    char extra[160] = "";
                    if (stat(full, &nst) == 0) {
                        char netag[96];
                        dav_make_etag(&nst, netag, sizeof(netag));
                        snprintf(extra, sizeof(extra), "ETag: %s\r\n", netag);
                    }
                    send_http(cfd, existed ? 204 : 201, existed ? "No Content" : "Created", "text/plain", extra, "", 0);
                }
#ifdef KORRA_TLS
                if (g_client_conn.is_tls) {
                    (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                    gnutls_deinit(g_client_conn.tls);
                }
#endif
                graceful_close_fd(cfd);
                _exit(0);
            } else if (pid > 0) {
                register_worker_pid(pid);
                close(tfd);
                g_client_conn.handed_off = true;
                return;
            }
            close(tfd);
            unlink(tmp);
            send_http(cfd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        int64_t written = 0;
        bool ok = recv_stream_to_fd(cfd, tfd, body_init, body_init_len, content_len, &written);
        if (ok) ok = fsync(tfd) == 0;
        if (close(tfd)) ok = false;
        if (!ok || vault_replace(tmp, full, &existing) != 0) {
            unlink(tmp);
            send_http(cfd, 500, "Error", "text/plain", NULL, "Write failed\n", 13);
            return;
        }
        fm_align_shared_path(full);
        struct stat nst;
        char extra[160] = "";
        if (stat(full, &nst) == 0) {
            char netag[96];
            dav_make_etag(&nst, netag, sizeof(netag));
            snprintf(extra, sizeof(extra), "ETag: %s\r\n", netag);
        }
        send_http(cfd, existed ? 204 : 201, existed ? "No Content" : "Created", "text/plain", extra, "", 0);
        return;
    }

    if (strcmp(method, "MKCOL") == 0) {
        if (dav_check_lock_conflict(rel, hdrs)) {
            send_http(cfd, 423, "Locked", "text/plain", NULL, "Resource locked\n", 16);
            return;
        }
        char full[PATH_MAX];
        if (!resolve_jailed_path(g_data_root, rel, full, sizeof(full), true)) {
            send_http(cfd, 409, "Conflict", "text/plain", NULL, "Conflict\n", 9);
            return;
        }
        struct stat st;
        if (lstat(full, &st) == 0) {
            send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Already exists\n", 15);
            return;
        }
        if (mkdir(full, 0755) != 0) {
            send_http(cfd, errno == ENOENT ? 409 : 403, errno == ENOENT ? "Conflict" : "Forbidden",
                      "text/plain", NULL, "MKCOL failed\n", 13);
            return;
        }
        fm_align_shared_path(full);
        send_http(cfd, 201, "Created", "text/plain", NULL, "", 0);
        return;
    }

    if (strcmp(method, "DELETE") == 0) {
        if (dav_check_lock_conflict(rel, hdrs)) {
            send_http(cfd, 423, "Locked", "text/plain", NULL, "Resource locked\n", 16);
            return;
        }
        char full[PATH_MAX], root_real[PATH_MAX];
        if (!realpath(g_data_root, root_real) ||
            !resolve_jailed_path(g_data_root, rel, full, sizeof(full), false) ||
            strcmp(full, root_real) == 0) {
            send_http(cfd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
            return;
        }
        struct stat st;
        if (lstat(full, &st) != 0) {
            send_http(cfd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        if (remove_tree_jailed(full, 0) != 0) {
            send_http(cfd, 500, "Error", "text/plain", NULL, "Delete failed\n", 14);
            return;
        }
        dav_lock_clear(rel);
        send_http(cfd, 204, "No Content", "text/plain", NULL, "", 0);
        return;
    }

    if (strcmp(method, "MOVE") == 0 || strcmp(method, "COPY") == 0) {
        char dst_rel[PATH_MAX] = "";
        if (!dav_parse_dest_rel(hdrs, dst_rel, sizeof(dst_rel)) || dav_is_forbidden_rel(dst_rel)) {
            send_http(cfd, 400, "Bad Request", "text/plain", NULL, "Bad Destination\n", 16);
            return;
        }
        if ((strcmp(method, "MOVE") == 0 && dav_check_lock_conflict(rel, hdrs)) ||
            dav_check_lock_conflict(dst_rel, hdrs)) {
            send_http(cfd, 423, "Locked", "text/plain", NULL, "Resource locked\n", 16);
            return;
        }
        char src_full[PATH_MAX], dst_full[PATH_MAX], root_real[PATH_MAX];
        if (!realpath(g_data_root, root_real) ||
            !resolve_jailed_path(g_data_root, rel, src_full, sizeof(src_full), false) ||
            !resolve_jailed_path(g_data_root, dst_rel, dst_full, sizeof(dst_full), true) ||
            strcmp(src_full, root_real) == 0 || strcmp(dst_full, root_real) == 0) {
            send_http(cfd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
            return;
        }
        size_t slen = strlen(src_full);
        if (strcmp(src_full, dst_full) == 0 ||
            (strncmp(dst_full, src_full, slen) == 0 && dst_full[slen] == '/')) {
            send_http(cfd, 400, "Bad Request", "text/plain", NULL, "Cannot copy or move into self\n", 30);
            return;
        }
        char ov[16] = "T";
        (void)extract_header_val(hdrs, "Overwrite", ov, sizeof(ov));
        bool overwrite = !(ov[0] == 'F' || ov[0] == 'f');
        struct stat dst_st;
        bool dst_existed = (lstat(dst_full, &dst_st) == 0);
        if (dst_existed && !overwrite) {
            send_http(cfd, 412, "Precondition Failed", "text/plain", NULL, "Target exists\n", 14);
            return;
        }
        vault_watch(dst_full);
        bool move = !strcmp(method, "MOVE");
        int rc;
        if (vault_path(dst_full) && dst_existed && S_ISREG(dst_st.st_mode)) {
            rc = move ? vault_replace(src_full, dst_full, &dst_st) : vault_copy(src_full, dst_full, &dst_st);
        } else {
            if (dst_existed && (!move || S_ISDIR(dst_st.st_mode))) (void)remove_tree_jailed(dst_full, 0);
            rc = move ? rename(src_full, dst_full) : copy_tree_jailed(src_full, dst_full, 0);
        }
        if (rc != 0) {
            send_http(cfd, 409, "Conflict", "text/plain", NULL, "Operation failed\n", 17);
            return;
        }
        fm_align_shared_path(dst_full);
        if (strcmp(method, "MOVE") == 0) dav_lock_clear(rel);
        send_http(cfd, dst_existed ? 204 : 201, dst_existed ? "No Content" : "Created", "text/plain", NULL, "", 0);
        return;
    }

    send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
}

static void handle_music_rename(int fd, const char *body) {
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char id[32] = "", fid[32] = "", dir_fmt[192] = "", file_fmt[128] = "";
    (void)json_get_str(body, "id", id, sizeof(id));
    (void)json_get_str(body, "folder_id", fid, sizeof(fid));
    if (!json_get_str(body, "dir_fmt", dir_fmt, sizeof(dir_fmt))) snprintf(dir_fmt, sizeof(dir_fmt), "%s", c.dir_fmt);
    if (!json_get_str(body, "file_fmt", file_fmt, sizeof(file_fmt)) || !file_fmt[0]) snprintf(file_fmt, sizeof(file_fmt), "%s", c.file_fmt);
    long preview = 1;
    (void)json_get_int(body, "preview", &preview);

    /* Persist user's chosen rename pattern automatically so it never resets */
    if (slsk_str_safe(dir_fmt, true) && slsk_str_safe(file_fmt, true) &&
        (strcmp(dir_fmt, c.dir_fmt) != 0 || strcmp(file_fmt, c.file_fmt) != 0)) {
        snprintf(c.dir_fmt, sizeof(c.dir_fmt), "%.191s", dir_fmt);
        snprintf(c.file_fmt, sizeof(c.file_fmt), "%.127s", file_fmt);
        (void)web_music_cfg_save(&c);
    }

    if (strlen(id) != 16 && strlen(fid) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id_or_folder\"}");
        return;
    }

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));

    korra_track_t *tracks = calloc(200, sizeof(korra_track_t));
    size_t got = 0;
    if (tracks) {
        if (strlen(id) == 16) {
            if (korra_music_get_by_id(cache_dir, id, &tracks[0])) got = 1;
        } else {
            size_t tot = 0;
            got = korra_music_query(cache_dir, -1, fid, NULL, 0, 200, tracks, &tot);
        }
    }

    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(tracks); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"preview\":%s,\"items\":[", preview ? "true" : "false");

    int renamed = 0;
    for (size_t i = 0; i < got; i++) {
        char old_r[512] = "", new_r[512] = "", err[128] = "";
        bool ok = korra_music_rename_track(c.music_dir, c.slsk_dir, cache_dir, tracks[i].id,
                                           dir_fmt, file_fmt, preview != 0,
                                           old_r, sizeof(old_r), new_r, sizeof(new_r), err, sizeof(err));
        if (ok && !preview) renamed++;
        char eo[1040], en[1040], ee[200], row[2400];
        json_escape(old_r, eo, sizeof(eo));
        json_escape(new_r, en, sizeof(en));
        json_escape(err, ee, sizeof(ee));
        int n = snprintf(row, sizeof(row), "%s{\"id\":\"%s\",\"ok\":%s,\"old\":\"%s\",\"new\":\"%s\",\"error\":\"%s\"}",
                         i ? "," : "", tracks[i].id, ok ? "true" : "false", eo, en, ee);
        if (n > 0) {
            if (len + (size_t)n + 32 >= cap) { cap *= 2; char *nb = realloc(buf, cap); if (!nb) break; buf = nb; }
            memcpy(buf + len, row, (size_t)n); len += (size_t)n; buf[len] = '\0';
        }
    }
    int tail = snprintf(buf + len, cap - len, "],\"renamed\":%d}", renamed);
    if (tail > 0) len += (size_t)tail;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf); free(tracks);
    if (!preview && renamed > 0) music_trigger_scan();
}

/* ---- OPDS 1.2 Atom Feed Generator (/opds*) ---- */

static void iso8601_utc(int64_t ts, char *out, size_t osz) {
    time_t t = (ts > 0) ? (time_t)ts : time(NULL);
    struct tm g;
    gmtime_r(&t, &g);
    (void)strftime(out, osz, "%Y-%m-%dT%H:%M:%SZ", &g);
}

static void send_opds_entries(int fd, const char *feed_id, const char *feed_title,
                              const char *self_href, const char *q, const char *fmt,
                              const char *author, bool recent, size_t offset) {
    const size_t limit = 30;
    char cache_dir[540];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    korra_book_t *items = calloc(limit, sizeof(korra_book_t));
    if (!items) { send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4); return; }
    size_t total = 0;
    size_t got = korra_books_query(cache_dir, q, fmt, author, recent, NULL, NULL, offset, limit, items, &total);

    char now_s[32], xtitle[384], xself[512];
    iso8601_utc(0, now_s, sizeof(now_s));
    korra_xml_escape(feed_title, xtitle, sizeof(xtitle));
    korra_xml_escape(self_href, xself, sizeof(xself));

    char *xml = NULL;
    size_t xlen = 0, xcap = 0;
    char hdr[1600];
    snprintf(hdr, sizeof(hdr),
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<feed xmlns=\"http://www.w3.org/2005/Atom\" xmlns:pse=\"http://vaemendis.net/opds-pse/ns\" xmlns:opds=\"http://opds-spec.org/2010/catalog\">\n"
        "  <id>urn:korraos:opds:%s</id>\n"
        "  <title>%s</title>\n"
        "  <updated>%s</updated>\n"
        "  <link rel=\"start\" href=\"/opds\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/>\n"
        "  <link rel=\"self\" href=\"%s\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/>\n"
        "  <link rel=\"search\" href=\"/opds/opensearch.xml\" type=\"application/opensearchdescription+xml\"/>\n",
        feed_id, xtitle, now_s, xself);
    sb_puts(&xml, &xlen, &xcap, hdr);

    books_prog_ensure_loaded();
    if (offset + got < total) {
        char nxt[768];
        const char *sep = strchr(self_href, '?') ? "&amp;" : "?";
        snprintf(nxt, sizeof(nxt),
            "  <link rel=\"next\" href=\"%s%soffset=%zu\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/>\n",
            xself, sep, offset + limit);
        sb_puts(&xml, &xlen, &xcap, nxt);
    }

    for (size_t i = 0; i < got; i++) {
        const korra_book_t *b = &items[i];
        char bt[520], ba[340], bs[340], upd[32], ent[3072];
        korra_xml_escape(b->title, bt, sizeof(bt));
        korra_xml_escape(b->author, ba, sizeof(ba));
        korra_xml_escape(b->series, bs, sizeof(bs));
        iso8601_utc(b->mtime, upd, sizeof(upd));
        char pse[400] = "", cov_xml[320] = "";
        if (b->pages) {
            char last[112] = "";
            const book_prog_t *p = books_prog_find(b->id);
            if (p && p->page > 0 && (unsigned)p->page <= b->pages) {
                char stamp[32];
                iso8601_utc(p->updated_at, stamp, sizeof(stamp));
                snprintf(last, sizeof(last), " pse:lastRead=\"%d\" pse:lastReadDate=\"%s\"", p->page, stamp);
            }
            snprintf(pse, sizeof(pse),
                "    <link rel=\"http://vaemendis.net/opds-pse/stream\" type=\"image/%s\" "
                "href=\"/opds/stream/%s/{pageNumber}\" pse:count=\"%u\"%s/>\n",
                !strcmp(b->cover_ext, "png") ? "png" : "jpeg", b->id, b->pages, last);
        }
        if (b->cover_ext[0]) {
            const char *ct = strcmp(b->cover_ext, "png") == 0 ? "image/png"
                           : strcmp(b->cover_ext, "webp") == 0 ? "image/webp" : "image/jpeg";
            snprintf(cov_xml, sizeof(cov_xml),
                "    <link rel=\"http://opds-spec.org/image\" href=\"/api/books/cover?id=%s\" type=\"%s\"/>\n"
                "    <link rel=\"http://opds-spec.org/image/thumbnail\" href=\"/api/books/cover?id=%s\" type=\"%s\"/>\n",
                b->id, ct, b->id, ct);
        }
        snprintf(ent, sizeof(ent),
            "  <entry>\n"
            "    <id>urn:korraos:book:%s</id>\n"
            "    <title>%s</title>\n"
            "    <author><name>%s</name></author>\n"
            "    <updated>%s</updated>\n"
            "    <summary type=\"text\">%s%s%s (%llu KB)</summary>\n"
            "%s%s"
            "    <link rel=\"http://opds-spec.org/acquisition\" href=\"/api/books/download?id=%s\" type=\"%s\"/>\n"
            "  </entry>\n",
            b->id, bt, ba, upd,
            b->fmt, bs[0] ? " · " : "", bs, (unsigned long long)((b->size + 1023) / 1024),
            cov_xml, pse, b->id, korra_books_mime(b->fmt));
        sb_puts(&xml, &xlen, &xcap, ent);
    }
    sb_puts(&xml, &xlen, &xcap, "</feed>\n");
    free(items);
    if (xml) {
        send_http(fd, 200, "OK", "application/atom+xml; profile=opds-catalog; charset=utf-8", NULL, xml, xlen);
        free(xml);
    } else {
        send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4);
    }
}

static void handle_opds(int fd, const char *target, const char *qs, const char *hdrs, uint32_t peer_ip) {
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    if (!c.opds_enabled) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "OPDS disabled\n", 14);
        return;
    }
    bool rl = false;
    if (!check_basic_or_cookie_auth(hdrs, peer_ip, "opds", &rl)) {
        if (rl) send_http(fd, 429, "Too Many Requests", "text/plain", NULL, "Too many attempts\n", 18);
        else send_http(fd, 401, "Unauthorized", "text/plain",
                       "WWW-Authenticate: Basic realm=\"KorraOS Books OPDS\"\r\n", "Auth required\n", 14);
        return;
    }

    if (!strncmp(target, "/opds/stream/", 13)) {
        char id[17], idx[6], extra, query[48];
        if (sscanf(target + 13, "%16[0-9a-f]/%5[0-9]%c", id, idx, &extra) != 2 || strlen(id) != 16) {
            send_json(fd, 404, "Not Found", "{}"); return;
        }
        snprintf(query, sizeof(query), "id=%s&idx=%s", id, idx);
        handle_books_comic_page(fd, query);
        return;
    }
    if (strcmp(target, "/opds/opensearch.xml") == 0) {
        static const char os_xml[] =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<OpenSearchDescription xmlns=\"http://a9.com/-/spec/opensearch/1.1/\">\n"
            "  <ShortName>KorraOS Books</ShortName>\n"
            "  <Description>Search KorraOS Book Library</Description>\n"
            "  <InputEncoding>UTF-8</InputEncoding>\n"
            "  <Url type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\" template=\"/opds/search?q={searchTerms}\"/>\n"
            "</OpenSearchDescription>\n";
        send_http(fd, 200, "OK", "application/opensearchdescription+xml; charset=utf-8", NULL, os_xml, sizeof(os_xml) - 1);
        return;
    }

    char off_s[16] = "0";
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    size_t offset = (size_t)strtoul(off_s, NULL, 10);

    if (strcmp(target, "/opds") == 0 || strcmp(target, "/opds/") == 0) {
        char now_s[32], cache_dir[540];
        iso8601_utc(0, now_s, sizeof(now_s));
        web_books_cache_dir(cache_dir, sizeof(cache_dir));
        korra_books_stats_t st;
        (void)korra_books_get_stats(cache_dir, &st);
        char xml[2400];
        int n = snprintf(xml, sizeof(xml),
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">\n"
            "  <id>urn:korraos:opds:root</id>\n"
            "  <title>KorraOS Books</title>\n"
            "  <updated>%s</updated>\n"
            "  <link rel=\"self\" href=\"/opds\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/>\n"
            "  <link rel=\"start\" href=\"/opds\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/>\n"
            "  <link rel=\"search\" href=\"/opds/opensearch.xml\" type=\"application/opensearchdescription+xml\"/>\n"
            "  <entry><id>urn:korraos:opds:all</id><title>All Books (%u)</title><updated>%s</updated>"
            "<link rel=\"subsection\" href=\"/opds/all\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:recent</id><title>Recently Added</title><updated>%s</updated>"
            "<link rel=\"subsection\" href=\"/opds/recent\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:authors</id><title>By Author (%u)</title><updated>%s</updated>"
            "<link rel=\"subsection\" href=\"/opds/authors\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:formats</id><title>By Format</title><updated>%s</updated>"
            "<link rel=\"subsection\" href=\"/opds/formats\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/></entry>\n"
            "</feed>\n",
            now_s, st.total_books, now_s, now_s, st.total_authors, now_s, now_s);
        if (n > 0) send_http(fd, 200, "OK", "application/atom+xml; profile=opds-catalog; charset=utf-8", NULL, xml, (size_t)n);
        return;
    }

    if (strcmp(target, "/opds/all") == 0) {
        send_opds_entries(fd, "all", "All Books", "/opds/all", "", "", "", false, offset);
    } else if (strcmp(target, "/opds/recent") == 0) {
        send_opds_entries(fd, "recent", "Recently Added", "/opds/recent", "", "", "", true, offset);
    } else if (strcmp(target, "/opds/search") == 0) {
        char q[160] = "", eq[480] = "", href[512];
        (void)query_param(qs, "q", q, sizeof(q));
        url_encode_str(q, eq, sizeof(eq));
        snprintf(href, sizeof(href), "/opds/search?q=%s", eq);
        send_opds_entries(fd, "search", "Search Results", href, q, "", "", false, offset);
    } else if (strcmp(target, "/opds/author") == 0) {
        char name[160] = "", en[480] = "", href[512];
        (void)query_param(qs, "name", name, sizeof(name));
        url_encode_str(name, en, sizeof(en));
        snprintf(href, sizeof(href), "/opds/author?name=%s", en);
        send_opds_entries(fd, "author", name[0] ? name : "Author", href, "", "", name, false, offset);
    } else if (strcmp(target, "/opds/format") == 0) {
        char ext[16] = "", href[64];
        (void)query_param(qs, "ext", ext, sizeof(ext));
        snprintf(href, sizeof(href), "/opds/format?ext=%s", ext);
        send_opds_entries(fd, "format", ext[0] ? ext : "Format", href, "", ext, "", false, offset);
    } else if (strcmp(target, "/opds/authors") == 0) {
        char cache_dir[540], now_s[32];
        web_books_cache_dir(cache_dir, sizeof(cache_dir));
        iso8601_utc(0, now_s, sizeof(now_s));
        korra_book_author_t *auths = calloc(500, sizeof(korra_book_author_t));
        size_t acnt = auths ? korra_books_list_authors(cache_dir, auths, 500) : 0;
        char *xml = NULL;
        size_t xlen = 0, xcap = 0;
        char hdr[640];
        snprintf(hdr, sizeof(hdr),
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">\n"
            "  <id>urn:korraos:opds:authors</id><title>Authors</title><updated>%s</updated>\n"
            "  <link rel=\"start\" href=\"/opds\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/>\n", now_s);
        sb_puts(&xml, &xlen, &xcap, hdr);
        for (size_t i = 0; i < acnt; i++) {
            char xn[340], un[480], ent[1200];
            korra_xml_escape(auths[i].name, xn, sizeof(xn));
            url_encode_str(auths[i].name, un, sizeof(un));
            snprintf(ent, sizeof(ent),
                "  <entry><id>urn:korraos:opds:author:%zu</id><title>%s (%u)</title><updated>%s</updated>"
                "<link rel=\"subsection\" href=\"/opds/author?name=%s\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n",
                i, xn, auths[i].count, now_s, un);
            sb_puts(&xml, &xlen, &xcap, ent);
        }
        sb_puts(&xml, &xlen, &xcap, "</feed>\n");
        free(auths);
        if (xml) { send_http(fd, 200, "OK", "application/atom+xml; profile=opds-catalog; charset=utf-8", NULL, xml, xlen); free(xml); }
    } else if (strcmp(target, "/opds/formats") == 0) {
        char cache_dir[540], now_s[32];
        web_books_cache_dir(cache_dir, sizeof(cache_dir));
        iso8601_utc(0, now_s, sizeof(now_s));
        korra_books_stats_t st;
        (void)korra_books_get_stats(cache_dir, &st);
        char xml[2048];
        int n = snprintf(xml, sizeof(xml),
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">\n"
            "  <id>urn:korraos:opds:formats</id><title>Formats</title><updated>%s</updated>\n"
            "  <link rel=\"start\" href=\"/opds\" type=\"application/atom+xml;profile=opds-catalog;kind=navigation\"/>\n"
            "  <entry><id>urn:korraos:opds:fmt:epub</id><title>EPUB (%u)</title><updated>%s</updated><link rel=\"subsection\" href=\"/opds/format?ext=epub\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:fmt:fb2</id><title>FB2 (%u)</title><updated>%s</updated><link rel=\"subsection\" href=\"/opds/format?ext=fb2\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:fmt:pdf</id><title>PDF (%u)</title><updated>%s</updated><link rel=\"subsection\" href=\"/opds/format?ext=pdf\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "  <entry><id>urn:korraos:opds:fmt:cbz</id><title>CBZ (%u)</title><updated>%s</updated><link rel=\"subsection\" href=\"/opds/format?ext=cbz\" type=\"application/atom+xml;profile=opds-catalog;kind=acquisition\"/></entry>\n"
            "</feed>\n",
            now_s, st.fmt_epub, now_s, st.fmt_fb2, now_s, st.fmt_pdf, now_s, st.fmt_cbz, now_s);
        if (n > 0) send_http(fd, 200, "OK", "application/atom+xml; profile=opds-catalog; charset=utf-8", NULL, xml, (size_t)n);
    } else {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Unknown OPDS feed\n", 18);
    }
}

/* ---- KOReader Sync API (/koreader/...) ---- */

static bool hash_password_sha512(const char *pw, char *out, size_t osz) {
    static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    uint8_t rnd[16];
    if (!read_urandom(rnd, sizeof(rnd))) return false;
    char salt[24] = "$6$";
    for (int i = 0; i < 16; i++) salt[3 + i] = b64[rnd[i] & 63];
    salt[19] = '$'; salt[20] = '\0';
    secure_zero(rnd, sizeof(rnd));
    const char *h = crypt(pw, salt);
    if (!h || strlen(h) >= osz) return false;
    snprintf(out, osz, "%s", h);
    return true;
}

static bool kosync_safe_id(const char *s, size_t max_len) {
    if (!s || !s[0]) return false;
    size_t n = strlen(s);
    if (n == 0 || n > max_len || strstr(s, "..")) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '-' && c != '.') return false;
    }
    return true;
}

static bool kosync_verify_user(const char *user, const char *key) {
    if (!kosync_safe_id(user, 48) || !key || !key[0]) return false;
    char path[600];
    snprintf(path, sizeof(path), "%s/books/kosync_users.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[384];
    bool ok = false;
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        if (strcmp(line, user) == 0) {
            const char *stored = eq + 1;
            const char *res = crypt(key, stored);
            if (res && ct_streq(res, stored)) ok = true;
            break;
        }
    }
    fclose(f);
    return ok;
}

static bool comic_save(const korra_book_t *b, int page) {
    if (!page) return books_prog_remove(b->id);
    book_prog_t rec = { .page = page, .total = (int)b->pages, .pct = (double)page / b->pages,
                        .finished = page == (int)b->pages, .updated_at = (long)time(NULL) };
    memcpy(rec.id, b->id, sizeof(rec.id));
    return books_prog_store(rec);
}

static void handle_koreader_sync(int fd, const char *method, const char *target,
                                 const char *hdrs, const char *body, uint32_t peer_ip) {
    web_books_cfg_t c;
    web_books_cfg_load(&c);
    if (!c.kosync_enabled) {
        send_json(fd, 404, "Not Found", "{\"message\":\"KOReader sync disabled\"}");
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(target, "/koreader/users/create") == 0) {
        if (g_client_conn.is_tunnel) {
            send_json(fd, 403, "Forbidden", "{\"message\":\"Remote registration disabled\"}");
            return;
        }
        time_t rnow = time(NULL);
        login_rate_t *rlr = get_login_slot(peer_ip);
        if (rlr->locked_until > rnow) {
            send_json(fd, 429, "Too Many Requests", "{\"message\":\"Too many attempts\"}");
            return;
        }
        char user[64] = "", pw[128] = "";
        if (!json_get_str(body, "username", user, sizeof(user)) ||
            !json_get_str(body, "password", pw, sizeof(pw)) ||
            !kosync_safe_id(user, 48) || !pw[0]) {
            secure_zero(pw, sizeof(pw));
            send_json(fd, 400, "Bad Request", "{\"message\":\"Invalid request\"}");
            return;
        }
        char dir[544], path[600];
        snprintf(dir, sizeof(dir), "%s/books", g_cfg_dir);
        mkdir(dir, 0700); chmod(dir, 0700);
        snprintf(path, sizeof(path), "%s/kosync_users.conf", dir);
        int user_count = 0;
        FILE *f = fopen_nofollow_reg(path);
        if (f) {
            char line[384];
            while (fgets(line, sizeof(line), f)) {
                char *eq = strchr(line, '=');
                if (eq) {
                    *eq = '\0';
                    user_count++;
                    if (strcmp(line, user) == 0) {
                        fclose(f);
                        secure_zero(pw, sizeof(pw));
                        send_json(fd, 402, "Payment Required", "{\"message\":\"Username is already registered.\"}");
                        return;
                    }
                }
            }
            fclose(f);
        }
        if (user_count >= 16) {
            secure_zero(pw, sizeof(pw));
            send_json(fd, 403, "Forbidden", "{\"message\":\"Registration limit reached.\"}");
            return;
        }
        if (rnow - rlr->window_start > LOGIN_WINDOW_S) { rlr->window_start = rnow; rlr->fails = 0; }
        rlr->fails++;
        if (rlr->fails >= LOGIN_MAX_FAILS) { rlr->locked_until = rnow + LOGIN_LOCKOUT_S; rlr->fails = 0; }
        char hash[256];
        if (!hash_password_sha512(pw, hash, sizeof(hash))) {
            secure_zero(pw, sizeof(pw));
            send_json(fd, 500, "Error", "{\"message\":\"Hash failed\"}");
            return;
        }
        secure_zero(pw, sizeof(pw));
        int ufd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
        if (ufd < 0) { send_json(fd, 500, "Error", "{\"message\":\"Save failed\"}"); return; }
        char rec[360];
        int rl = snprintf(rec, sizeof(rec), "%s=%s\n", user, hash);
        if (rl > 0) (void)write_all(ufd, rec, (size_t)rl);
        (void)fsync(ufd); close(ufd); chmod(path, 0600);
        char out[128];
        snprintf(out, sizeof(out), "{\"username\":\"%s\"}", user);
        send_json(fd, 201, "Created", out);
        return;
    }

    /* All other /koreader/ routes require x-auth-user + x-auth-key */
    char user[64] = "", key[128] = "";
    (void)extract_header_val(hdrs, "x-auth-user", user, sizeof(user));
    (void)extract_header_val(hdrs, "x-auth-key", key, sizeof(key));
    time_t now = time(NULL);
    login_rate_t *lr = get_login_slot(peer_ip);
    if (lr->locked_until > now) {
        send_json(fd, 429, "Too Many Requests", "{\"message\":\"Too many attempts\"}");
        return;
    }
    bool shared = kosync_safe_id(user, 48) && strlen(key) == 32 && verify_app_token(user, key, "kosync");
    bool authed = shared || kosync_verify_user(user, key);
    secure_zero(key, sizeof(key));
    if (!authed) {
        if (now - lr->window_start > LOGIN_WINDOW_S) { lr->window_start = now; lr->fails = 0; }
        lr->fails++;
        if (lr->fails >= LOGIN_MAX_FAILS) { lr->locked_until = now + LOGIN_LOCKOUT_S; lr->fails = 0; }
        send_json(fd, 401, "Unauthorized", "{\"message\":\"Unauthorized\"}");
        return;
    }
    lr->fails = 0; lr->locked_until = 0; lr->window_start = 0;

    if (strcmp(method, "GET") == 0 && strcmp(target, "/koreader/users/auth") == 0) {
        send_json(fd, 200, "OK", "{\"authorized\":\"OK\"}");
        return;
    }

    char cache_dir[540], ks_dir[600];
    web_books_cache_dir(cache_dir, sizeof(cache_dir));
    char dot_korra[540];
    snprintf(dot_korra, sizeof(dot_korra), "%s/.korraos", g_data_root);
    mkdir(dot_korra, 0711);
    mkdir(cache_dir, 0700);
    snprintf(ks_dir, sizeof(ks_dir), "%s/kosync", cache_dir);
    mkdir(ks_dir, 0700);

    if (strcmp(method, "PUT") == 0 && strcmp(target, "/koreader/syncs/progress") == 0) {
        char doc[132] = "", prog[512] = "", dev[128] = "", dev_id[128] = "";
        if (!json_get_str(body, "document", doc, sizeof(doc)) || !kosync_safe_id(doc, 128)) {
            send_json(fd, 400, "Bad Request", "{\"message\":\"Invalid document\"}");
            return;
        }
        (void)json_get_str(body, "progress", prog, sizeof(prog));
        korra_book_t comic;
        if (shared && korra_books_by_digest(cache_dir, doc, &comic)) {
            char *end;
            long page = strtol(prog, &end, 10);
            if (*end || page < 1 || page > (long)comic.pages) { send_json(fd, 400, "Bad Request", "{}"); return; }
            books_prog_ensure_loaded();
            if (!comic_save(&comic, (int)page)) { send_json(fd, 500, "Error", "{}"); return; }
            char result[128];
            snprintf(result, sizeof(result), "{\"document\":\"%.32s\",\"timestamp\":%ld}", doc, (long)now);
            send_json(fd, 200, "OK", result);
            return;
        }
        (void)json_get_str(body, "device", dev, sizeof(dev));
        (void)json_get_str(body, "device_id", dev_id, sizeof(dev_id));
        /* Extract floating percentage safely */
        double pct = 0.0;
        const char *pp = strstr(body, "\"percentage\"");
        if (pp) {
            pp = strchr(pp, ':');
            if (pp) pct = strtod(pp + 1, NULL);
        }
        char ep[1040], edev[260], edid[260], out[2048];
        json_escape(prog, ep, sizeof(ep));
        json_escape(dev, edev, sizeof(edev));
        json_escape(dev_id, edid, sizeof(edid));
        int olen = snprintf(out, sizeof(out),
            "{\"document\":\"%s\",\"progress\":\"%s\",\"percentage\":%.6f,"
            "\"device\":\"%s\",\"device_id\":\"%s\",\"timestamp\":%lld}",
            doc, ep, pct, edev, edid, (long long)now);
        char ppath[840], ptmp[840];
        snprintf(ppath, sizeof(ppath), "%s/%s_%s.json", ks_dir, user, doc);
        if (access(ppath, F_OK) != 0) {
            /* Bound distinct progress files per user to prevent SSD inode/space exhaustion */
            DIR *kd = opendir(ks_dir);
            int ufiles = 0;
            if (kd) {
                char upfx[72];
                size_t upfx_len = (size_t)snprintf(upfx, sizeof(upfx), "%s_", user);
                struct dirent *de;
                while ((de = readdir(kd)) != NULL) {
                    if (strncmp(de->d_name, upfx, upfx_len) == 0) ufiles++;
                }
                closedir(kd);
            }
            if (ufiles >= 512) {
                send_json(fd, 403, "Forbidden", "{\"message\":\"Document limit reached\"}");
                return;
            }
        }
        snprintf(ptmp, sizeof(ptmp), "%s/.%s_%s.tmp", ks_dir, user, doc);
        int pfd = open(ptmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (pfd < 0 || olen <= 0 || write_all(pfd, out, (size_t)olen) != olen) {
            if (pfd >= 0) close(pfd);
            unlink(ptmp);
            send_json(fd, 500, "Error", "{\"message\":\"Save failed\"}");
            return;
        }
        (void)fsync(pfd); close(pfd);
        (void)rename(ptmp, ppath);
        char resp[256];
        snprintf(resp, sizeof(resp), "{\"document\":\"%s\",\"timestamp\":%lld}", doc, (long long)now);
        send_json(fd, 200, "OK", resp);
        return;
    }

    if (strcmp(method, "GET") == 0 && strncmp(target, "/koreader/syncs/progress/", 25) == 0) {
        const char *doc = target + 25;
        if (!kosync_safe_id(doc, 128)) {
            send_json(fd, 400, "Bad Request", "{\"message\":\"Invalid document\"}");
            return;
        }
        korra_book_t comic;
        if (shared && korra_books_by_digest(cache_dir, doc, &comic)) {
            books_prog_ensure_loaded();
            const book_prog_t *p = books_prog_find(comic.id);
            if (!p || p->page < 1 || p->page > (int)comic.pages) { send_json(fd, 200, "OK", "{}"); return; }
            char result[320];
            snprintf(result, sizeof(result), "{\"document\":\"%.32s\",\"progress\":\"%d\",\"percentage\":%.6f,"
                "\"timestamp\":%ld,\"device\":\"KorraOS\",\"device_id\":\"korraos\"}",
                doc, p->page, (double)p->page / comic.pages, p->updated_at);
            send_json(fd, 200, "OK", result);
            return;
        }
        char ppath[820];
        snprintf(ppath, sizeof(ppath), "%s/%s_%.128s.json", ks_dir, user, doc);
        int pfd = open(ppath, O_RDONLY | O_NOFOLLOW);
        if (pfd < 0) {
            send_json(fd, 200, "OK", "{}");
            return;
        }
        char pbuf[2048];
        ssize_t n = read(pfd, pbuf, sizeof(pbuf) - 1);
        close(pfd);
        if (n > 0) { pbuf[n] = '\0'; send_json(fd, 200, "OK", pbuf); }
        else send_json(fd, 200, "OK", "{}");
        return;
    }

    send_json(fd, 404, "Not Found", "{\"message\":\"Unknown koreader endpoint\"}");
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
    /* Prefer ChaCha20-Poly1305 on ARMv7 Cortex-A7 (no ARMv8 AES crypto extensions) */
    if (gnutls_priority_init(&g_tls_prio,
            "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2:-CIPHER-ALL:+CHACHA20-POLY1305:+AES-128-GCM:+AES-256-GCM:%SERVER_PRECEDENCE",
            NULL) < 0 &&
        gnutls_priority_init(&g_tls_prio,
            "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2:%SERVER_PRECEDENCE", NULL) < 0) {
        gnutls_certificate_free_credentials(g_tls_cred);
        g_tls_cred = NULL;
        return false;
    }
    if (gnutls_session_ticket_key_generate(&g_tls_ticket_key) == GNUTLS_E_SUCCESS) {
        g_tls_ticket_ok = true;
    }
    tls_compute_fingerprint(cert_path);
    return true;
}

static void tls_cleanup(void) {
    if (g_tls_ticket_ok) {
        if (g_tls_ticket_key.data) gnutls_free(g_tls_ticket_key.data);
        g_tls_ticket_key.data = NULL;
        g_tls_ticket_key.size = 0;
        g_tls_ticket_ok = false;
    }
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

/* ---- Offline Knowledge (OpenZIM, World PMTiles Maps, LastbookData, Pack Downloader) ---- */

typedef struct {
    char knowledge_dir[256];
    char lastbook_dir[256];
} web_knowledge_cfg_t;

static void web_knowledge_cfg_load(web_knowledge_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->knowledge_dir, sizeof(c->knowledge_dir), "%.240s/Knowledge", g_data_root);
    snprintf(c->lastbook_dir, sizeof(c->lastbook_dir), "%.240s/Lastbook", g_data_root);
    char path[560];
    snprintf(path, sizeof(path), "%s/knowledge/knowledge.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "KNOWLEDGE_DIR") == 0 && v[0] == '/')
            snprintf(c->knowledge_dir, sizeof(c->knowledge_dir), "%.255s", v);
        else if (strcmp(k, "LASTBOOK_DIR") == 0 && v[0] == '/')
            snprintf(c->lastbook_dir, sizeof(c->lastbook_dir), "%.255s", v);
    }
    fclose(f);
}

static bool web_knowledge_cfg_save(const web_knowledge_cfg_t *c) {
    char dir[560], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/knowledge", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/knowledge.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return false; }
    fprintf(f, "KNOWLEDGE_DIR=%s\nLASTBOOK_DIR=%s\n", c->knowledge_dir, c->lastbook_dir);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    if (rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

/* Background Pack Downloader + Persistent Download Queue */
#define KNOWLEDGE_QUEUE_MAX   32
#define KNOWLEDGE_HIST_MAX    10

typedef struct {
    char     qid[17];
    char     pack_id[64];
    char     target[16];
    char     filename[256];
    char     url[1024];
    uint64_t expected_bytes;
} knowledge_qitem_t;

typedef struct {
    char     pack_id[64];
    char     filename[256];
    char     state[16];     /* done, error, skipped */
    char     error[160];
    uint64_t bytes_done;
} knowledge_hist_t;

typedef struct {
    pid_t    pid;
    char     state[16];     /* idle, downloading, extracting, done, error, cancelled */
    char     pack_id[64];
    char     target[16];
    char     filename[256];
    char     dest_path[768];
    char     part_path[784];
    char     stage_path[784];
    char     err_path[784];
    char     url[1024];
    char     error[160];
    uint64_t expected_bytes;
    uint64_t bytes_done;
    uint64_t last_bytes;
    int64_t  started_ms;
    int64_t  last_poll_ms;
    uint64_t speed_bps;
} knowledge_dl_t;

static knowledge_dl_t    g_kn_dl = { .pid = -1, .state = "idle" };
/* The active transfer is also the first record on disk, never a volatile dequeue. */
static knowledge_qitem_t g_kn_current;
static knowledge_qitem_t g_kn_queue[KNOWLEDGE_QUEUE_MAX + 1];
static bool g_kn_adopted;
static size_t            g_kn_queue_len = 0;
static bool              g_kn_queue_loaded = false;
static bool              g_kn_queue_paused = false;
static uint32_t          g_kn_qid_seq = 1;
static knowledge_hist_t  g_kn_hist[KNOWLEDGE_HIST_MAX];
static size_t            g_kn_hist_len = 0;

static void knowledge_target_dir(const web_knowledge_cfg_t *cfg, const char *target,
                                 char *out, size_t osz);
static bool knowledge_dl_start_item(const knowledge_qitem_t *it);

static void knowledge_hist_push(const char *pack_id, const char *filename,
                                const char *state, uint64_t bytes_done, const char *err) {
    if (!filename || !filename[0]) return;
    if (g_kn_hist_len == KNOWLEDGE_HIST_MAX) {
        memmove(&g_kn_hist[0], &g_kn_hist[1], (KNOWLEDGE_HIST_MAX - 1) * sizeof(g_kn_hist[0]));
        g_kn_hist_len--;
    }
    knowledge_hist_t *h = &g_kn_hist[g_kn_hist_len++];
    memset(h, 0, sizeof(*h));
    snprintf(h->pack_id, sizeof(h->pack_id), "%.63s", pack_id ? pack_id : "");
    snprintf(h->filename, sizeof(h->filename), "%.255s", filename);
    snprintf(h->state, sizeof(h->state), "%.15s", state ? state : "done");
    snprintf(h->error, sizeof(h->error), "%.159s", err ? err : "");
    h->bytes_done = bytes_done;
}

static bool knowledge_queue_save(void) {
    char dir[560], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/knowledge", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/queue.tsv", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (wfd < 0) return false;
    FILE *f = fdopen(wfd, "w");
    if (!f) { close(wfd); unlink(tmp); return false; }
    if (g_kn_queue_paused) fputs("#paused\n", f);
    for (int i = g_kn_current.qid[0] ? -1 : 0; i < (int)g_kn_queue_len; i++) {
        const knowledge_qitem_t *it = i < 0 ? &g_kn_current : &g_kn_queue[i];
        fprintf(f, "%s\t%s\t%s\t%s\t%llu\t%s\n", it->qid, it->pack_id, it->target,
                it->filename, (unsigned long long)it->expected_bytes, it->url);
    }
    bool ok = !ferror(f) && !fflush(f) && !fsync(wfd);
    if (fclose(f) || !ok || rename(tmp, path)) { unlink(tmp); return false; }
    int dfd = open(dir, O_DIRECTORY | O_RDONLY);
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    return true;
}

static void knowledge_queue_load(void) {
    if (g_kn_queue_loaded) return;
    g_kn_queue_loaded = true;
    char path[600];
    snprintf(path, sizeof(path), "%s/knowledge/queue.tsv", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1600];
    while (g_kn_queue_len < KNOWLEDGE_QUEUE_MAX + 1 && fgets(line, sizeof(line), f)) {
        if (!strcmp(line, "#paused\n")) { g_kn_queue_paused = true; continue; }
        line[strcspn(line, "\r\n")] = '\0';
        char *cols[6] = { NULL };
        int ci = 0;
        char *p = line;
        while (ci < 6) {
            cols[ci++] = p;
            char *tb = strchr(p, '\t');
            if (!tb) break;
            *tb = '\0';
            p = tb + 1;
        }
        if (ci < 6) continue;
        if (!korra_knowledge_valid_filename(cols[2], cols[3]) ||
            !korra_knowledge_valid_url(cols[5])) continue;
        knowledge_qitem_t *it = &g_kn_queue[g_kn_queue_len++];
        memset(it, 0, sizeof(*it));
        snprintf(it->qid, sizeof(it->qid), "%.16s", cols[0]);

        snprintf(it->pack_id, sizeof(it->pack_id), "%.63s", cols[1]);
        snprintf(it->target, sizeof(it->target), "%.15s", cols[2]);
        snprintf(it->filename, sizeof(it->filename), "%.255s", cols[3]);
        it->expected_bytes = strtoull(cols[4], NULL, 10);
        snprintf(it->url, sizeof(it->url), "%.1023s", cols[5]);
    }
    fclose(f);
    /* Legacy TSV rows without an explicit pause resume on boot, too. */
}

/* Only the download supervisor holds this POSIX lock. A restarted webd can
 * follow it without trusting a stale PID or opening the partial a second time. */
static int knowledge_worker_file(void) {
    char path[600];
    snprintf(path, sizeof(path), "%s/knowledge/transfer.lock", g_cfg_dir);
    return open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
}

static pid_t knowledge_owner(int fd) {
    struct flock lk = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    if (fd < 0 || fcntl(fd, F_GETLK, &lk)) return -1;
    return lk.l_type == F_UNLCK ? 0 : lk.l_pid;
}

static bool knowledge_lock_write(int fd, char state, const knowledge_qitem_t *it) {
    if (fd < 0 || !it || !it->qid[0]) return false;
    char line[1664];
    int n = snprintf(line, sizeof(line), "%c\t%s\t%s\t%s\t%s\t%llu\t%s\n",
                     state, it->qid, it->pack_id, it->target, it->filename,
                     (unsigned long long)it->expected_bytes, it->url);
    if (n <= 0 || (size_t)n >= sizeof(line)) return false;
    if (ftruncate(fd, 0) != 0) return false;
    if (pwrite(fd, line, (size_t)n, 0) != (ssize_t)n) return false;
    (void)fsync(fd);
    return true;
}

static bool knowledge_lock_read(int fd, char *state_out, knowledge_qitem_t *out) {
    if (fd < 0) return false;
    char buf[1664];
    ssize_t n = pread(fd, buf, sizeof(buf) - 1, 0);
    if (n <= 0) return false;
    buf[n] = '\0';
    if (n == 16 && buf[1] != '\t') {
        if (state_out) *state_out = 'D';
        if (out) {
            memset(out, 0, sizeof(*out));
            snprintf(out->qid, sizeof(out->qid), "%.16s", buf);
        }
        return true;
    }
    if (n < 18 || (buf[0] != 'R' && buf[0] != 'D') || buf[1] != '\t') return false;
    buf[strcspn(buf, "\r\n")] = '\0';
    if (state_out) *state_out = buf[0];
    char *cols[6] = { NULL };
    int ci = 0;
    char *p = buf + 2;
    while (ci < 6) {
        cols[ci++] = p;
        char *tb = strchr(p, '\t');
        if (!tb) break;
        *tb = '\0';
        p = tb + 1;
    }
    if (ci < 1 || strlen(cols[0]) != 16) return false;
    if (out) {
        memset(out, 0, sizeof(*out));
        snprintf(out->qid, sizeof(out->qid), "%.16s", cols[0]);
        if (ci >= 6 && korra_knowledge_valid_filename(cols[2], cols[3]) &&
            korra_knowledge_valid_url(cols[5])) {
            snprintf(out->pack_id, sizeof(out->pack_id), "%.63s", cols[1]);
            snprintf(out->target, sizeof(out->target), "%.15s", cols[2]);
            snprintf(out->filename, sizeof(out->filename), "%.255s", cols[3]);
            out->expected_bytes = strtoull(cols[4], NULL, 10);
            snprintf(out->url, sizeof(out->url), "%.1023s", cols[5]);
        }
    }
    return true;
}

static bool knowledge_completed_qid(int fd, const char *qid) {
    if (!qid || !qid[0]) return false;
    char st = 0;
    knowledge_qitem_t lit;
    return knowledge_lock_read(fd, &st, &lit) && st == 'D' && strcmp(lit.qid, qid) == 0;
}

static bool knowledge_completed(int fd) {
    return knowledge_completed_qid(fd, g_kn_current.qid);
}

static const char *knowledge_find_ca_bundle(void) {
    static const char *cands[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/ssl/cert.pem",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/certs/ca-bundle.crt",
        NULL
    };
    for (int i = 0; cands[i]; i++) {
        if (access(cands[i], R_OK) == 0) return cands[i];
    }
    return NULL;
}

static void knowledge_read_err_file(const char *path, char *out, size_t osz) {
    out[0] = '\0';
    if (!path || !path[0]) return;
    int efd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (efd < 0) return;
    char raw[512];
    /* curl --retry may report earlier failures before the terminal error. */
    off_t end = lseek(efd, 0, SEEK_END);
    ssize_t n = pread(efd, raw, sizeof(raw)-1, end >= (off_t)sizeof(raw) ? end-(off_t)sizeof(raw)+1 : 0);
    close(efd);
    if (n <= 0) return;
    while (n && (raw[n-1] == '\n' || raw[n-1] == '\r')) n--;
    raw[n] = 0;
    char *s = strrchr(raw, '\n');
    s = s ? s+1 : raw;
    while (*s == '\r' || *s == '\n' || *s == ' ') s++;
    size_t j = 0;
    while (s[j] && s[j] != '\r' && s[j] != '\n' && j + 1 < osz) {
        unsigned char c = (unsigned char)s[j];
        out[j] = (c >= 32 && c < 127) ? (char)c : ' ';
        j++;
    }
    out[j] = '\0';
}

static void knowledge_write_err_file(const char *path, const char *msg) {
    if (!path || !path[0] || !msg || !msg[0]) return;
    int efd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (efd < 0) return;
    size_t len = strlen(msg);
    if (write(efd, msg, len) > 0) {
        if (write(efd, "\n", 1) < 0) { /* best-effort */ }
    }
    close(efd);
}

static void knowledge_queue_advance(void) {
    if (g_kn_dl.pid > 0 || g_kn_queue_paused || g_kn_queue_len == 0) return;
    knowledge_qitem_t next = g_kn_queue[0];
    if (g_kn_queue_len > 1) {
        memmove(&g_kn_queue[0], &g_kn_queue[1], (g_kn_queue_len - 1) * sizeof(g_kn_queue[0]));
    }
    g_kn_queue_len--;
    if (!knowledge_dl_start_item(&next)) {
        memmove(g_kn_queue + 1, g_kn_queue, g_kn_queue_len * sizeof(next));
        g_kn_queue[0] = next;
        g_kn_queue_len++;
        g_kn_queue_paused = true;
    }
}

static void knowledge_dl_reap(void) {
    knowledge_queue_load();
    if (g_kn_dl.pid <= 0) {
        if (!g_kn_queue_paused && g_kn_queue_len > 0) knowledge_queue_advance();
        if (g_kn_dl.pid <= 0) {
            /* Re-attach an already-running supervisor even if queue.tsv was paused or emptied. */
            int lock = knowledge_worker_file();
            pid_t owner = knowledge_owner(lock);
            char lst = 0;
            knowledge_qitem_t lit;
            bool has_live = (owner > 0 && knowledge_lock_read(lock, &lst, &lit) &&
                             lst == 'R' && lit.filename[0]);
            if (lock >= 0) close(lock);
            if (has_live) {
                for (size_t i = 0; i < g_kn_queue_len; i++) {
                    if (strcmp(g_kn_queue[i].target, lit.target) == 0 &&
                        strcmp(g_kn_queue[i].filename, lit.filename) == 0) {
                        if (i + 1 < g_kn_queue_len) {
                            memmove(&g_kn_queue[i], &g_kn_queue[i + 1],
                                    (g_kn_queue_len - i - 1) * sizeof(g_kn_queue[0]));
                        }
                        g_kn_queue_len--;
                        break;
                    }
                }
                (void)knowledge_dl_start_item(&lit);
            }
        }
        return;
    }
    int status = 0;
    pid_t r;
    if (g_kn_adopted) {
        int lock = knowledge_worker_file();
        pid_t owner = knowledge_owner(lock);
        r = owner == 0 ? g_kn_dl.pid : 0;
        if (r && !knowledge_completed(lock)) status = 1 << 8;
        if (lock >= 0) close(lock);
    } else r = waitpid(g_kn_dl.pid, &status, WNOHANG);
    if (r == g_kn_dl.pid) {
        g_kn_dl.pid = -1;
        g_kn_dl.speed_bps = 0;
        unlink(g_kn_dl.stage_path);
        if (strcmp(g_kn_dl.state, "cancelled") == 0) {
            unlink(g_kn_dl.err_path);
            return;
        }
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "done");
            struct stat st;
            if (stat(g_kn_dl.dest_path, &st) == 0) g_kn_dl.bytes_done = (uint64_t)st.st_size;
            else if (g_kn_dl.bytes_done == 0 && g_kn_dl.expected_bytes > 0) g_kn_dl.bytes_done = g_kn_dl.expected_bytes;
            g_kn_dl.error[0] = '\0';
            unlink(g_kn_dl.err_path);
            knowledge_hist_push(g_kn_dl.pack_id, g_kn_dl.filename, "done", g_kn_dl.bytes_done, "");
        } else {
            snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "error");
            char errmsg[160] = "";
            knowledge_read_err_file(g_kn_dl.err_path, errmsg, sizeof(errmsg));
            unlink(g_kn_dl.err_path);
            if (errmsg[0]) {
                snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "%.159s", errmsg);
            } else {
                snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "curl_exit_%d",
                         WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            }
            knowledge_hist_push(g_kn_dl.pack_id, g_kn_dl.filename, "error", g_kn_dl.bytes_done, g_kn_dl.error);
        }
        g_kn_current.qid[0] = 0;
        knowledge_queue_save();
        /* Auto-advance queue to next pack */
        if (!g_kn_queue_paused && g_kn_queue_len > 0) {
            knowledge_queue_advance();
        }
    } else if (r == 0) {
        if (g_kn_dl.stage_path[0] && access(g_kn_dl.stage_path, F_OK) == 0) {
            snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "extracting");
        }
        struct stat st;
        uint64_t cur = 0;
        if (stat(g_kn_dl.part_path, &st) == 0) cur = (uint64_t)st.st_size;
        else if (stat(g_kn_dl.dest_path, &st) == 0) cur = (uint64_t)st.st_size;
        int64_t now = mono_now_ms();
        if (g_kn_dl.last_poll_ms > 0 && now > g_kn_dl.last_poll_ms && cur >= g_kn_dl.last_bytes) {
            int64_t dt = now - g_kn_dl.last_poll_ms;
            if (dt >= 400) {
                g_kn_dl.speed_bps = (uint64_t)(((cur - g_kn_dl.last_bytes) * 1000ULL) / (uint64_t)dt);
                g_kn_dl.last_bytes = cur;
                g_kn_dl.last_poll_ms = now;
            }
        } else if (g_kn_dl.last_poll_ms == 0) {
            g_kn_dl.last_bytes = cur;
            g_kn_dl.last_poll_ms = now;
        }
        g_kn_dl.bytes_done = cur;
    }
}

typedef struct {
    const char *id;
    const char *category;   /* "maps", "zim", "lastbook" */
    const char *target;     /* "maps", "zim", "lastbook" */
    const char *title;
    const char *desc;
    const char *lang;
    const char *filename;
    uint64_t    size_bytes;
    const char *url;
} knowledge_pack_def_t;

static const knowledge_pack_def_t g_knowledge_catalog[] = {
    {
        "protomaps-world", "maps", "maps",
        "World Planet Map (OSM Vector, zoom 0-15)",
        "Complete worldwide OpenStreetMap vector map down to street & building level in one .pmtiles file (Protomaps daily build).",
        "mul", "world-planet.pmtiles", 140414102821ULL,
        "https://build.protomaps.com/20261214.pmtiles"
    },
    {
        "wiki-ru-maxi", "zim", "zim",
        "Русская Википедия",
        "Полная русскоязычная Википедия с фотографиями, схемами и формулами.",
        "ru", "wikipedia_ru_all_maxi_2026-10.zim", 37105728413ULL,
        "https://download.kiwix.org/zim/wikipedia/wikipedia_ru_all_maxi_2026-10.zim"
    },
    {
        "wiki-en-maxi", "zim", "zim",
        "English Wikipedia",
        "Complete English Wikipedia (7M+ articles with images & illustrations).",
        "en", "wikipedia_en_all_maxi_2026-08.zim", 127418087648ULL,
        "https://download.kiwix.org/zim/wikipedia/wikipedia_en_all_maxi_2026-08.zim"
    },
    {
        "mdwiki-en", "zim", "zim",
        "MDWiki Medical Encyclopedia",
        "Offline clinical medical encyclopedia with illustrations for emergencies & healthcare.",
        "en", "mdwiki_en_all_maxi_2025-11.zim", 2302838768ULL,
        "https://download.kiwix.org/zim/other/mdwiki_en_all_maxi_2025-11.zim"
    },
    {
        "ifixit-ru", "zim", "zim",
        "iFixit — Руководства по ремонту (RU)",
        "Пошаговые инструкции по ремонту электроники, бытовой техники и инструментов.",
        "ru", "ifixit_ru_all_2026-03.zim", 3629972566ULL,
        "https://download.kiwix.org/zim/ifixit/ifixit_ru_all_2026-03.zim"
    },
    {
        "ifixit-en", "zim", "zim",
        "iFixit Repair Guides (EN)",
        "Complete English step-by-step repair manuals for electronics, appliances & vehicles.",
        "en", "ifixit_en_all_2026-12.zim", 4261438116ULL,
        "https://download.kiwix.org/zim/ifixit/ifixit_en_all_2026-12.zim"
    },
    {
        "post-disaster-en", "zim", "zim",
        "Post-Disaster Resource Library",
        "Curated survival, first aid, water purification, agriculture, energy & shelter manuals.",
        "en", "zimgit-post-disaster_en_2024-05.zim", 644665513ULL,
        "https://download.kiwix.org/zim/other/zimgit-post-disaster_en_2024-05.zim"
    },
    {
        "wiktionary-ru", "zim", "zim",
        "Викисловарь (RU)",
        "Полный русскоязычный толковый и переводной словарь.",
        "ru", "wiktionary_ru_all_nopic_2026-09.zim", 2146353166ULL,
        "https://download.kiwix.org/zim/wiktionary/wiktionary_ru_all_nopic_2026-09.zim"
    },
    {
        "wikibooks-ru", "zim", "zim",
        "Викиучебник (RU)",
        "Коллекция свободных учебников и практических руководств на русском языке.",
        "ru", "wikibooks_ru_all_maxi_2026-10.zim", 130568734ULL,
        "https://download.kiwix.org/zim/wikibooks/wikibooks_ru_all_maxi_2026-10.zim"
    },
    {
        "archwiki-en", "zim", "zim",
        "ArchWiki Linux Reference",
        "Compact comprehensive Linux administration & troubleshooting wiki.",
        "en", "archlinux_en_all_maxi_2026-10.zim", 38311014ULL,
        "https://download.kiwix.org/zim/other/archlinux_en_all_maxi_2026-10.zim"
    },
    {
        "lastbook-all", "lastbook", "lastbook",
        "Lastbook All (Complete Library)",
        "12,864 records: every video, PDF manual, encyclopedia & Wikipedia + US maps.",
        "en", "Lastbook-All.zip", 387878571619ULL,
        "https://downloads.lastbook.org/Lastbook-All.zip"
    }
};

static bool json_append_fmt(char **buf, size_t *len, size_t *cap, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int need = vsnprintf(*buf + *len, *cap - *len, fmt, ap);
        va_end(ap);
        if (need < 0) return false;
        if (*len + (size_t)need < *cap) {
            *len += (size_t)need;
            return true;
        }
        size_t ncap = (*cap) * 2;
        while (ncap <= *len + (size_t)need) ncap *= 2;
        if (ncap > 4U * 1024U * 1024U) return false;
        char *nb = realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
}

#include "korra_komga.inc"

static void percent_encode_url_path(const char *src, char *dst, size_t dsz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 4 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':' || c == '(' || c == ')') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0xF];
            dst[j++] = hex[c & 0xF];
        }
    }
    dst[j] = '\0';
}

static void knowledge_append_queue_json(char **buf, size_t *len, size_t *cap) {
    json_append_fmt(buf, len, cap, "\"queue_paused\":%s,\"queue_count\":%zu,\"queue\":[",
                    g_kn_queue_paused ? "true" : "false", g_kn_queue_len);
    for (size_t i = 0; i < g_kn_queue_len; i++) {
        char epk[130], efn[520];
        json_escape(g_kn_queue[i].pack_id, epk, sizeof(epk));
        json_escape(g_kn_queue[i].filename, efn, sizeof(efn));
        json_append_fmt(buf, len, cap,
            "%s{\"qid\":\"%s\",\"pack_id\":\"%s\",\"target\":\"%s\",\"filename\":\"%s\",\"expected_bytes\":%llu}",
            i ? "," : "", g_kn_queue[i].qid, epk, g_kn_queue[i].target, efn,
            (unsigned long long)g_kn_queue[i].expected_bytes);
    }
    json_append_fmt(buf, len, cap, "],\"history\":[");
    for (size_t i = 0; i < g_kn_hist_len; i++) {
        char epk[130], efn[520], eerr[340];
        json_escape(g_kn_hist[i].pack_id, epk, sizeof(epk));
        json_escape(g_kn_hist[i].filename, efn, sizeof(efn));
        json_escape(g_kn_hist[i].error, eerr, sizeof(eerr));
        json_append_fmt(buf, len, cap,
            "%s{\"pack_id\":\"%s\",\"filename\":\"%s\",\"state\":\"%s\",\"bytes_done\":%llu,\"error\":\"%s\"}",
            i ? "," : "", epk, efn, g_kn_hist[i].state,
            (unsigned long long)g_kn_hist[i].bytes_done, eerr);
    }
    json_append_fmt(buf, len, cap, "]");
}

static void handle_knowledge_status(int fd) {
    knowledge_dl_reap();
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_zim_entry_t *zims = NULL;
    size_t zcnt = korra_knowledge_list_zims(cfg.knowledge_dir, cfg.lastbook_dir, &zims);
    free(zims);
    korra_pmtiles_info_t *maps = NULL;
    size_t mcnt = korra_knowledge_list_maps(cfg.knowledge_dir, cfg.lastbook_dir, &maps);
    free(maps);
    korra_lb_status_t lb;
    korra_lastbook_get_status(cfg.lastbook_dir, &lb);

    uint64_t free_bytes = 0;
    struct statvfs sv;
    if (statvfs(g_data_root, &sv) == 0) {
        free_bytes = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
    }

    char ekd[520], elbd[520], efn[520], eerr[340], epk[130];
    json_escape(cfg.knowledge_dir, ekd, sizeof(ekd));
    json_escape(cfg.lastbook_dir, elbd, sizeof(elbd));
    json_escape(g_kn_dl.filename, efn, sizeof(efn));
    json_escape(g_kn_dl.error, eerr, sizeof(eerr));
    json_escape(g_kn_dl.pack_id, epk, sizeof(epk));

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    json_append_fmt(&buf, &len, &cap,
        "{\"ok\":true,\"knowledge_dir\":\"%s\",\"lastbook_dir\":\"%s\","
        "\"zim_count\":%zu,\"map_count\":%zu,\"free_bytes\":%llu,"
        "\"lastbook\":{\"installed\":%s,\"has_search_db\":%s,\"has_topics\":%s,\"topic_count\":%u},"
        "\"download\":{\"state\":\"%s\",\"pack_id\":\"%s\",\"target\":\"%s\",\"filename\":\"%s\","
        "\"bytes_done\":%llu,\"expected_bytes\":%llu,\"speed_bps\":%llu,\"has_part\":%s,\"error\":\"%s\"},",
        ekd, elbd, zcnt, mcnt, (unsigned long long)free_bytes,
        lb.installed ? "true" : "false",
        lb.has_search_db ? "true" : "false",
        lb.has_topics ? "true" : "false",
        lb.topic_count,
        g_kn_dl.state, epk, g_kn_dl.target, efn,
        (unsigned long long)g_kn_dl.bytes_done,
        (unsigned long long)g_kn_dl.expected_bytes,
        (unsigned long long)g_kn_dl.speed_bps,
        (g_kn_dl.part_path[0] && access(g_kn_dl.part_path, F_OK) == 0) ? "true" : "false",
        eerr);
    knowledge_append_queue_json(&buf, &len, &cap);
    json_append_fmt(&buf, &len, &cap, "}");
    send_json(fd, 200, "OK", buf);
    free(buf);
}

static void handle_knowledge_config(int fd, const char *body) {
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char kd[256] = "", lbd[256] = "";
    if (json_get_str(body, "knowledge_dir", kd, sizeof(kd)) && kd[0]) {
        if (!debrid_dest_allowed(kd)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_knowledge_dir\"}");
            return;
        }
        snprintf(cfg.knowledge_dir, sizeof(cfg.knowledge_dir), "%.255s", kd);
    }
    if (json_get_str(body, "lastbook_dir", lbd, sizeof(lbd)) && lbd[0]) {
        if (!debrid_dest_allowed(lbd)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_lastbook_dir\"}");
            return;
        }
        snprintf(cfg.lastbook_dir, sizeof(cfg.lastbook_dir), "%.255s", lbd);
    }
    if (!web_knowledge_cfg_save(&cfg)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    korra_knowledge_zim_cache_clear();
    handle_knowledge_status(fd);
}

static void handle_knowledge_zim_list(int fd) {
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_zim_entry_t *list = NULL;
    size_t cnt = korra_knowledge_list_zims(cfg.knowledge_dir, cfg.lastbook_dir, &list);

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(list); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    json_append_fmt(&buf, &len, &cap, "{\"ok\":true,\"zims\":[");
    for (size_t i = 0; i < cnt; i++) {
        char et[520], ed[1040], el[64], edate[64], efn[520], emain[1040];
        json_escape(list[i].info.title, et, sizeof(et));
        json_escape(list[i].info.description, ed, sizeof(ed));
        json_escape(list[i].info.language, el, sizeof(el));
        json_escape(list[i].info.date, edate, sizeof(edate));
        json_escape(list[i].filename, efn, sizeof(efn));
        json_escape(list[i].info.main_url, emain, sizeof(emain));
        json_append_fmt(&buf, &len, &cap,
            "%s{\"id\":\"%s\",\"filename\":\"%s\",\"source\":\"%s\","
            "\"title\":\"%s\",\"description\":\"%s\",\"language\":\"%s\",\"date\":\"%s\","
            "\"articles\":%u,\"size\":%llu,\"main_url\":\"%s\",\"has_icon\":%s}",
            i ? "," : "", list[i].id, efn, list[i].source,
            et, ed, el, edate,
            list[i].info.article_count,
            (unsigned long long)list[i].info.file_size,
            emain, list[i].info.has_icon ? "true" : "false");
    }
    json_append_fmt(&buf, &len, &cap, "]}");
    send_json(fd, 200, "OK", buf);
    free(buf);
    free(list);
}

static void handle_knowledge_zim_icon(int fd, const char *qs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char zpath[640];
    if (!korra_knowledge_find_zim(cfg.knowledge_dir, cfg.lastbook_dir, id, zpath, sizeof(zpath))) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    korra_zim_t *z = korra_knowledge_zim_acquire(zpath);
    uint8_t *data = NULL;
    size_t dlen = 0;
    char mime[64] = "image/png";
    if (!z || !korra_zim_get_icon(z, &data, &dlen, mime, sizeof(mime))) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    send_http(fd, 200, "OK", mime, "Cache-Control: private, max-age=86400\r\n", data, dlen);
    free(data);
}

static void handle_knowledge_zim_search(int fd, const char *qs) {
    char id[32] = "", q[256] = "", lim_s[16] = "";
    (void)query_param(qs, "id", id, sizeof(id));
    if (!query_param(qs, "q", q, sizeof(q)) || !q[0]) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"hits\":[]}");
        return;
    }
    size_t limit = 25;
    if (query_param(qs, "limit", lim_s, sizeof(lim_s))) {
        long lv = strtol(lim_s, NULL, 10);
        if (lv >= 1 && lv <= 50) limit = (size_t)lv;
    }

    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    json_append_fmt(&buf, &len, &cap, "{\"ok\":true,\"hits\":[");
    bool first = true;

    if (strlen(id) == 16) {
        char zpath[640];
        if (korra_knowledge_find_zim(cfg.knowledge_dir, cfg.lastbook_dir, id, zpath, sizeof(zpath))) {
            korra_zim_t *z = korra_knowledge_zim_acquire(zpath);
            if (z) {
                korra_zim_hit_t hits[50];
                size_t nh = korra_zim_search(z, q, hits, limit);
                for (size_t i = 0; i < nh; i++) {
                    char et[520], eu[1040];
                    json_escape(hits[i].title, et, sizeof(et));
                    json_escape(hits[i].url, eu, sizeof(eu));
                    json_append_fmt(&buf, &len, &cap,
                        "%s{\"zim_id\":\"%s\",\"title\":\"%s\",\"url\":\"%s\"}",
                        first ? "" : ",", id, et, eu);
                    first = false;
                }
            }
        }
    } else {
        /* Search across all installed ZIM archives */
        korra_zim_entry_t *list = NULL;
        size_t zcnt = korra_knowledge_list_zims(cfg.knowledge_dir, cfg.lastbook_dir, &list);
        size_t per_zim = (zcnt > 1) ? (limit / zcnt + 4) : limit;
        if (per_zim > 15) per_zim = 15;
        size_t total = 0;
        for (size_t zi = 0; zi < zcnt && total < limit; zi++) {
            korra_zim_t *z = korra_knowledge_zim_acquire(list[zi].full_path);
            if (!z) continue;
            korra_zim_hit_t hits[20];
            size_t nh = korra_zim_search(z, q, hits, per_zim);
            char eztitle[520];
            json_escape(list[zi].info.title, eztitle, sizeof(eztitle));
            for (size_t i = 0; i < nh && total < limit; i++) {
                char et[520], eu[1040];
                json_escape(hits[i].title, et, sizeof(et));
                json_escape(hits[i].url, eu, sizeof(eu));
                json_append_fmt(&buf, &len, &cap,
                    "%s{\"zim_id\":\"%s\",\"zim_title\":\"%s\",\"title\":\"%s\",\"url\":\"%s\"}",
                    first ? "" : ",", list[zi].id, eztitle, et, eu);
                first = false;
                total++;
            }
        }
        free(list);
    }

    json_append_fmt(&buf, &len, &cap, "]}");
    send_json(fd, 200, "OK", buf);
    free(buf);
}

static void handle_knowledge_zim_random(int fd, const char *qs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id\"}");
        return;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char zpath[640];
    if (!korra_knowledge_find_zim(cfg.knowledge_dir, cfg.lastbook_dir, id, zpath, sizeof(zpath))) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    korra_zim_t *z = korra_knowledge_zim_acquire(zpath);
    korra_zim_hit_t hit;
    if (!z || !korra_zim_random(z, &hit)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"no_article\"}");
        return;
    }
    char et[520], eu[1040], out[2048];
    json_escape(hit.title, et, sizeof(et));
    json_escape(hit.url, eu, sizeof(eu));
    snprintf(out, sizeof(out), "{\"ok\":true,\"zim_id\":\"%s\",\"title\":\"%s\",\"url\":\"%s\"}", id, et, eu);
    send_json(fd, 200, "OK", out);
}

/* Detect small mwoffliner HTML meta-refresh redirect stubs:
   <meta http-equiv="refresh" content="0;URL='./Target#Anchor'" />
   and extract a safe relative target path (+ optional #fragment) for HTTP 302. */
static bool extract_zim_meta_refresh(const uint8_t *data, size_t dlen, const char *cur_path,
                                     char *path_out, size_t psz, char *frag_out, size_t fsz) {
    path_out[0] = '\0';
    frag_out[0] = '\0';
    if (!data || dlen == 0 || dlen > 1536) return false;
    char buf[1537];
    memcpy(buf, data, dlen);
    buf[dlen] = '\0';
    const char *m = strcasestr(buf, "http-equiv");
    if (!m) return false;
    const char *rf = strcasestr(m, "refresh");
    if (!rf || (size_t)(rf - m) > 32) return false;
    const char *u = strcasestr(rf, "url=");
    if (!u || (size_t)(u - rf) > 64) return false;
    u += 4;
    while (*u == ' ' || *u == '\t') u++;
    char quote = '\0';
    if (*u == '\'' || *u == '"') { quote = *u++; }
    char raw[512];
    size_t j = 0;
    while (*u && j + 1 < sizeof(raw)) {
        if (quote && *u == quote) break;
        if (!quote && (*u == '"' || *u == '\'' || *u == '>' || *u == ' ' || *u == '\r' || *u == '\n')) break;
        raw[j++] = *u++;
    }
    raw[j] = '\0';
    if (!raw[0]) return false;
    /* Reject external schemes or protocol-relative URLs */
    if (strncasecmp(raw, "http:", 5) == 0 || strncasecmp(raw, "https:", 6) == 0 ||
        strncasecmp(raw, "javascript:", 11) == 0 || strncmp(raw, "//", 2) == 0)
        return false;

    /* Split optional #fragment */
    char *hash = strchr(raw, '#');
    if (hash) {
        *hash++ = '\0';
        snprintf(frag_out, fsz, "%.255s", hash);
    }
    /* Decode any %XX in raw target so percent_encode_url_path won't double-encode */
    char dec_raw[512];
    if (!url_decode_path(raw, dec_raw, sizeof(dec_raw))) return false;

    /* Resolve relative path against cur_path's directory */
    char base[512] = "";
    if (cur_path && cur_path[0]) {
        snprintf(base, sizeof(base), "%.511s", cur_path);
        char *sl = strrchr(base, '/');
        if (sl) *sl = '\0';
        else base[0] = '\0';
    }
    const char *rp = dec_raw;
    if (*rp == '/') {
        base[0] = '\0';
        while (*rp == '/') rp++;
    }
    while (strncmp(rp, "./", 2) == 0) rp += 2;
    while (strncmp(rp, "../", 3) == 0) {
        rp += 3;
        char *sl = strrchr(base, '/');
        if (sl) *sl = '\0';
        else base[0] = '\0';
    }
    if (!rp[0] || strstr(rp, "..") != NULL) return false;
    if (base[0]) snprintf(path_out, psz, "%.255s/%.254s", base, rp);
    else snprintf(path_out, psz, "%.510s", rp);
    return path_out[0] != '\0';
}

static void send_knowledge_file(int fd, const char *hdrs, int ffd, const char *mime,
                                int64_t base, int64_t total);

static void handle_knowledge_zim_view(int fd, const char *target, const char *hdrs) {
    /* target is /zim/<16-hex-id>/<path...> */
    const char *p = target + 5;
    const char *slash = strchr(p, '/');
    char id[32] = "";
    const char *raw_path = "";
    if (slash) {
        size_t idlen = (size_t)(slash - p);
        if (idlen != 16) {
            send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        memcpy(id, p, 16);
        id[16] = '\0';
        raw_path = slash + 1;
    } else {
        if (strlen(p) != 16) {
            send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
        memcpy(id, p, 16);
        id[16] = '\0';
    }
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)id[i])) {
            send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
            return;
        }
    }

    char decoded[PATH_MAX] = "";
    if (raw_path[0] && !url_decode_path(raw_path, decoded, sizeof(decoded))) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Request\n", 12);
        return;
    }
    if (strstr(decoded, "..") != NULL) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad Request\n", 12);
        return;
    }

    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char zpath[640];
    if (!korra_knowledge_find_zim(cfg.knowledge_dir, cfg.lastbook_dir, id, zpath, sizeof(zpath))) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "ZIM not found\n", 14);
        return;
    }
    korra_zim_t *z = korra_knowledge_zim_acquire(zpath);
    if (!z) {
        send_http(fd, 500, "Error", "text/plain", NULL, "Failed to open ZIM\n", 19);
        return;
    }

    if (strcmp(safe_preview_mime(decoded), "application/pdf") == 0) {
        uint64_t offset, size;
        int pdf = korra_zim_open_pdf(z, decoded, &offset, &size);
        if (pdf >= 0) {
            send_knowledge_file(fd, hdrs, pdf, "application/pdf", offset, size);
            return;
        }
    }

    uint8_t *data = NULL;
    size_t dlen = 0;
    char mime[96] = "application/octet-stream";
    char redir[512] = "";
    int rc = korra_zim_get_content(z, decoded, false, &data, &dlen, mime, sizeof(mime), redir, sizeof(redir));
    if (rc == 2 && redir[0]) {
        char enc[1200], extra[1600];
        percent_encode_url_path(redir, enc, sizeof(enc));
        snprintf(extra, sizeof(extra),
            "Location: /zim/%s/%s\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: sandbox allow-same-origin; default-src 'self' 'unsafe-inline' data: blob:; script-src 'none'; object-src 'none'; form-action 'none'; base-uri 'none'; frame-ancestors 'self'\r\n",
            id, enc);
        send_http(fd, 302, "Found", "text/plain", extra, "", 0);
        return;
    }
    if (rc != 1 || !data) {
        send_http(fd, 404, "Not Found", "text/plain",
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: sandbox; default-src 'none'; frame-ancestors 'self'\r\n",
            "Article not found in ZIM archive.\n", 34);
        return;
    }

    /* Convert tiny mwoffliner HTML meta-refresh stubs into real HTTP 302 redirects (preserving #anchor) */
    if (strncmp(mime, "text/html", 9) == 0 && dlen <= 1536) {
        char mtarget[512], mfrag[256];
        if (extract_zim_meta_refresh(data, dlen, decoded, mtarget, sizeof(mtarget), mfrag, sizeof(mfrag)) &&
            strcmp(mtarget, decoded) != 0) {
            char enc[1200], fenc[384] = "", extra[2112];
            percent_encode_url_path(mtarget, enc, sizeof(enc));
            if (mfrag[0]) {
                fenc[0] = '#';
                percent_encode_url_path(mfrag, fenc + 1, sizeof(fenc) - 1);
            }
            snprintf(extra, sizeof(extra),
                "Location: /zim/%s/%s%s\r\n"
                "X-Frame-Options: SAMEORIGIN\r\n"
                "Content-Security-Policy: sandbox allow-same-origin; default-src 'self' 'unsafe-inline' data: blob:; script-src 'none'; object-src 'none'; form-action 'none'; base-uri 'none'; frame-ancestors 'self'\r\n",
                id, enc, fenc);
            free(data);
            send_http(fd, 302, "Found", "text/plain", extra, "", 0);
            return;
        }
    }

    /* ZIM entries are content-immutable per archive: support ETag/304 so CSS/fonts/images cache instantly */
    char etag[48];
    snprintf(etag, sizeof(etag), "\"zim-%s-%llx\"", id, (unsigned long long)dlen);
    if (hdrs && header_contains_ci(hdrs, "If-None-Match", etag)) {
        char extra[512];
        snprintf(extra, sizeof(extra),
            "ETag: %s\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: sandbox allow-same-origin; default-src 'self' 'unsafe-inline' data: blob:; script-src 'none'; object-src 'none'; form-action 'none'; base-uri 'none'; frame-ancestors 'self'\r\n"
            "Cache-Control: private, max-age=86400\r\n", etag);
        send_http(fd, 304, "Not Modified", mime, extra, NULL, 0);
        free(data);
        return;
    }

    bool is_static_asset = (strncmp(mime, "image/", 6) == 0 ||
                            strncmp(mime, "text/css", 8) == 0 ||
                            strncmp(mime, "font/", 5) == 0);
    char zim_hdrs[576];
    snprintf(zim_hdrs, sizeof(zim_hdrs),
        "ETag: %s\r\n"
        "X-Frame-Options: SAMEORIGIN\r\n"
        "Content-Security-Policy: sandbox allow-same-origin; default-src 'self' 'unsafe-inline' data: blob:; script-src 'none'; object-src 'none'; form-action 'none'; base-uri 'none'; frame-ancestors 'self'\r\n"
        "Cache-Control: %s\r\n",
        etag, is_static_asset ? "private, max-age=86400, immutable" : "private, max-age=3600");
    send_http(fd, 200, "OK", mime, zim_hdrs, data, dlen);
    free(data);
}

static void handle_knowledge_maps_list(int fd) {
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_pmtiles_info_t *list = NULL;
    size_t cnt = korra_knowledge_list_maps(cfg.knowledge_dir, cfg.lastbook_dir, &list);

    size_t cap = 2048, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(list); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    json_append_fmt(&buf, &len, &cap, "{\"ok\":true,\"maps\":[");
    for (size_t i = 0; i < cnt; i++) {
        char efn[520], en[340], ed[520], ea[520];
        json_escape(list[i].filename, efn, sizeof(efn));
        json_escape(list[i].name, en, sizeof(en));
        json_escape(list[i].description, ed, sizeof(ed));
        json_escape(list[i].attribution, ea, sizeof(ea));
        json_append_fmt(&buf, &len, &cap,
            "%s{\"id\":\"%s\",\"filename\":\"%s\",\"name\":\"%s\",\"description\":\"%s\","
            "\"attribution\":\"%s\",\"schema\":\"%s\",\"tile_type\":%u,\"size\":%llu,"
            "\"min_zoom\":%u,\"max_zoom\":%u,\"center_zoom\":%u,"
            "\"bounds\":[%.5f,%.5f,%.5f,%.5f],\"center\":[%.5f,%.5f]}",
            i ? "," : "", list[i].id, efn, en, ed, ea, list[i].schema,
            (unsigned)list[i].tile_type, (unsigned long long)list[i].file_size,
            (unsigned)list[i].min_zoom, (unsigned)list[i].max_zoom, (unsigned)list[i].center_zoom,
            list[i].min_lon, list[i].min_lat, list[i].max_lon, list[i].max_lat,
            list[i].center_lon, list[i].center_lat);
    }
    json_append_fmt(&buf, &len, &cap, "]}");
    send_json(fd, 200, "OK", buf);
    free(buf);
    free(list);
}

/* Serve .pmtiles with fast inline Keep-Alive HTTP Range (<= 256 KiB) + forked offload for larger reads */
static void handle_knowledge_maps_pmtiles(int fd, const char *method, const char *qs, const char *hdrs) {
    char id[32] = "";
    if (!query_param(qs, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Map not found\n", 14);
        return;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char mpath[640];
    if (!korra_knowledge_find_map(cfg.knowledge_dir, cfg.lastbook_dir, id, mpath, sizeof(mpath))) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Map not found\n", 14);
        return;
    }
    int ffd = open(mpath, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (ffd < 0) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Map open failed\n", 16);
        return;
    }
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(ffd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Map invalid\n", 12);
        return;
    }

    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool partial = false;
    const char *rng = strcasestr(hdrs, "\r\nRange:");
    if (rng) {
        const char *eq = strstr(rng, "bytes=");
        if (eq) {
            eq += 6;
            const char *dash = strchr(eq, '-');
            if (dash) {
                if (dash == eq) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { start = total > suf ? total - suf : 0; partial = true; }
                } else {
                    start = strtoll(eq, NULL, 10);
                    if (isdigit((unsigned char)dash[1])) end = strtoll(dash + 1, NULL, 10);
                    partial = true;
                }
            }
        }
    }
    if (partial && (start < 0 || start >= total || end < start)) {
        close(ffd);
        char extra[128];
        snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", (long long)total);
        send_http(fd, 416, "Range Not Satisfiable", "text/plain", extra, "", 0);
        return;
    }
    if (end >= total && total > 0) end = total - 1;
    int64_t send_len = (total == 0) ? 0 : (end - start + 1);

    char etag[64];
    snprintf(etag, sizeof(etag), "\"%llx-%llx\"",
             (unsigned long long)st.st_mtime, (unsigned long long)st.st_size);

    if (strcmp(method, "HEAD") == 0) {
        close(ffd);
        char extra[256];
        snprintf(extra, sizeof(extra),
            "Accept-Ranges: bytes\r\nETag: %s\r\nContent-Length: %lld\r\nCache-Control: private, max-age=300\r\n",
            etag, (long long)total);
        char hdr[768];
        int n = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n%s"
            "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n", extra);
        if (n > 0 && (size_t)n < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)n);
        return;
    }

    /* Fast inline Keep-Alive path for PMTiles header, directory & vector tiles (<= 256 KiB) */
    if (send_len <= 256 * 1024) {
        uint8_t *buf = send_len > 0 ? malloc((size_t)send_len) : NULL;
        if (send_len > 0 && !buf) {
            close(ffd);
            send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4);
            return;
        }
        size_t got = 0;
        while (got < (size_t)send_len) {
            ssize_t r = pread(ffd, buf + got, (size_t)send_len - got, (off_t)(start + (int64_t)got));
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
        close(ffd);
        char extra[320];
        if (partial) {
            snprintf(extra, sizeof(extra),
                "Content-Range: bytes %lld-%lld/%lld\r\nAccept-Ranges: bytes\r\n"
                "ETag: %s\r\nCache-Control: private, max-age=300\r\n",
                (long long)start, (long long)(start + (int64_t)got - (got > 0 ? 1 : 0)),
                (long long)total, etag);
            send_http(fd, 206, "Partial Content", "application/octet-stream", extra, buf, got);
        } else {
            snprintf(extra, sizeof(extra),
                "Accept-Ranges: bytes\r\nETag: %s\r\nCache-Control: private, max-age=300\r\n", etag);
            send_http(fd, 200, "OK", "application/octet-stream", extra, buf, got);
        }
        free(buf);
        return;
    }

    /* Forked offload for large Range reads (> 256 KiB) */
    reap_workers();
    if (g_active_workers >= MAX_STREAM_WORKERS) {
        close(ffd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 3\r\n", "Busy\n", 5);
        return;
    }
    char hdr[640];
    int hn = partial
        ? snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\nContent-Type: application/octet-stream\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\nAccept-Ranges: bytes\r\n"
            "ETag: %s\r\nContent-Length: %lld\r\nX-Content-Type-Options: nosniff\r\n"
            "Cache-Control: private, max-age=300\r\nConnection: close\r\n\r\n",
            (long long)start, (long long)end, (long long)total, etag, (long long)send_len)
        : snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
            "Accept-Ranges: bytes\r\nETag: %s\r\nContent-Length: %lld\r\n"
            "X-Content-Type-Options: nosniff\r\nCache-Control: private, max-age=300\r\n"
            "Connection: close\r\n\r\n",
            etag, (long long)send_len);

    pid_t pid = fork();
    if (pid == 0) {
        close_worker_inherited_fds();
        struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
            stream_fd_to_client(fd, ffd, start, send_len);
        }
        close(ffd);
#ifdef KORRA_TLS
        if (g_client_conn.is_tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    } else if (pid > 0) {
        register_worker_pid(pid);
        close(ffd);
        g_client_conn.handed_off = true;
        return;
    }
    close(ffd);
    send_http(fd, 500, "Error", "text/plain", NULL, "Fork failed\n", 12);
}

static void handle_knowledge_maps_glyphs(int fd, const char *target) {
    /* target is /api/knowledge/maps/glyphs/<font>/<range>.pbf */
    const char *rel_raw = target + 27;
    char decoded[512] = "";
    if (!url_decode_path(rel_raw, decoded, sizeof(decoded)) || !decoded[0] || strstr(decoded, "..") != NULL) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad glyph path\n", 15);
        return;
    }
    const char *slash = strchr(decoded, '/');
    if (!slash || strchr(slash + 1, '/') != NULL) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad glyph path\n", 15);
        return;
    }
    const char *range_file = slash + 1;
    size_t rlen = strlen(range_file);
    if (rlen < 5 || strcmp(range_file + rlen - 4, ".pbf") != 0) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Bad glyph ext\n", 14);
        return;
    }

    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);

    char candidates[4][PATH_MAX];
    int ncand = 0;
    char ext_root[560];
    snprintf(ext_root, sizeof(ext_root), "%.500s/Maps/glyphs", cfg.knowledge_dir);
    if (resolve_jailed_path(ext_root, decoded, candidates[ncand], sizeof(candidates[ncand]), false))
        ncand++;
    char web_glyphs[PATH_MAX];
    snprintf(web_glyphs, sizeof(web_glyphs), "%.3800s/glyphs", g_web_root);
    if (resolve_jailed_path(web_glyphs, decoded, candidates[ncand], sizeof(candidates[ncand]), false))
        ncand++;
    /* Fallback to bundled Noto Sans Regular for Bold/Medium/Italic variants */
    char fb_rel[256];
    snprintf(fb_rel, sizeof(fb_rel), "Noto Sans Regular/%.180s", range_file);
    if (resolve_jailed_path(web_glyphs, fb_rel, candidates[ncand], sizeof(candidates[ncand]), false))
        ncand++;

    for (int i = 0; i < ncand; i++) {
        struct stat st;
        if (lstat(candidates[i], &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 1024 * 1024)
            continue;
        int gfd = open(candidates[i], O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (gfd < 0) continue;
        uint8_t *buf = malloc((size_t)st.st_size + 1);
        if (!buf) { close(gfd); continue; }
        ssize_t n = read(gfd, buf, (size_t)st.st_size);
        close(gfd);
        if (n >= 0) {
            send_http(fd, 200, "OK", "application/x-protobuf",
                      "Cache-Control: private, max-age=86400\r\n", buf, (size_t)n);
            free(buf);
            return;
        }
        free(buf);
    }

    /* Missing unicode block outside Latin/Cyrillic: return valid empty PBF cleanly */
    send_http(fd, 200, "OK", "application/x-protobuf",
              "Cache-Control: private, max-age=86400\r\n", "", 0);
}

static void handle_knowledge_maps_pins_get(int fd) {
    char path[600];
    snprintf(path, sizeof(path), "%s/knowledge/pins.json", g_cfg_dir);
    int pfd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (pfd < 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"pins\":[]}");
        return;
    }
    struct stat st;
    if (fstat(pfd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 65536) {
        close(pfd);
        send_json(fd, 200, "OK", "{\"ok\":true,\"pins\":[]}");
        return;
    }
    char *raw = malloc((size_t)st.st_size + 1);
    if (!raw) { close(pfd); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    ssize_t n = read(pfd, raw, (size_t)st.st_size);
    close(pfd);
    if (n <= 0 || raw[0] != '[') {
        free(raw);
        send_json(fd, 200, "OK", "{\"ok\":true,\"pins\":[]}");
        return;
    }
    raw[n] = '\0';
    size_t osz = (size_t)n + 32;
    char *out = malloc(osz);
    if (!out) { free(raw); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    snprintf(out, osz, "{\"ok\":true,\"pins\":%s}", raw);
    send_json(fd, 200, "OK", out);
    free(out);
    free(raw);
}

static void handle_knowledge_maps_pins_post(int fd, const char *body) {
    /* Body must contain {"pins":[...]} (small JSON array <= 8 KiB) */
    const char *p = strstr(body, "\"pins\"");
    if (!p) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_pins\"}");
        return;
    }
    p = strchr(p + 6, '[');
    const char *end = p ? strrchr(p, ']') : NULL;
    if (!p || !end || end < p) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_pins\"}");
        return;
    }
    size_t alen = (size_t)(end - p + 1);
    if (alen > 65536) {
        send_json(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"too_large\"}");
        return;
    }

    char dir[560], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/knowledge", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/pins.json", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (wfd < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"write_failed\"}");
        return;
    }
    ssize_t wn = write(wfd, p, alen);
    fsync(wfd);
    close(wfd);
    if (wn != (ssize_t)alen || rename(tmp, path) != 0) {
        unlink(tmp);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    chmod(path, 0600);
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void web_lastbook_catalog_db(char *out, size_t osz) {
    snprintf(out, osz, "%s/.korraos/knowledge/lastbook_catalog.sqlite", g_data_root);
}

static void handle_knowledge_lastbook_status(int fd) {
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_lb_status_t st;
    korra_lastbook_get_status(cfg.lastbook_dir, &st);
    uint32_t topic_cnt = st.topic_count;
    uint32_t catalog_items = 0;
    if (!st.has_topics && st.has_catalog) {
        char cdb[640];
        web_lastbook_catalog_db(cdb, sizeof(cdb));
        uint32_t cc = 0, ic = 0;
        if (korra_lastbook_catalog_topics_json(cfg.lastbook_dir, cdb, NULL, NULL, &cc, &ic)) {
            topic_cnt = cc;
            catalog_items = ic;
        }
    }
    char eroot[520], edata[520];
    json_escape(st.root_dir, eroot, sizeof(eroot));
    json_escape(st.data_dir, edata, sizeof(edata));
    char out[1536];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"installed\":%s,\"root_dir\":\"%s\",\"data_dir\":\"%s\","
        "\"has_search_db\":%s,\"has_topics\":%s,\"has_catalog\":%s,\"topic_count\":%u,\"catalog_items\":%u}",
        st.installed ? "true" : "false", eroot, edata,
        st.has_search_db ? "true" : "false",
        st.has_topics ? "true" : "false",
        st.has_catalog ? "true" : "false",
        topic_cnt, catalog_items);
    send_json(fd, 200, "OK", out);
}

static void handle_knowledge_lastbook_topics(int fd) {
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_lb_status_t st;
    korra_lastbook_get_status(cfg.lastbook_dir, &st);
    char *topics = NULL;
    size_t tlen = 0;
    bool ok = false;
    if (st.has_topics) {
        ok = korra_lastbook_read_topics_json(cfg.lastbook_dir, &topics, &tlen);
    } else if (st.has_catalog) {
        char cdb[640];
        web_lastbook_catalog_db(cdb, sizeof(cdb));
        ok = korra_lastbook_catalog_topics_json(cfg.lastbook_dir, cdb, &topics, &tlen, NULL, NULL);
    }
    if (!ok || !topics) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"topics\":[]}");
        return;
    }
    size_t osz = tlen + 40;
    char *out = malloc(osz);
    if (!out) { free(topics); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    snprintf(out, osz, "{\"ok\":true,\"topics\":%s}", topics);
    send_json(fd, 200, "OK", out);
    free(out);
    free(topics);
}

static void handle_knowledge_lastbook_items(int fd, const char *qs) {
    char cat[128] = "", kind[32] = "", q[128] = "", off_s[16] = "0", lim_s[16] = "50";
    (void)query_param(qs, "category", cat, sizeof(cat));
    (void)query_param(qs, "kind", kind, sizeof(kind));
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "offset", off_s, sizeof(off_s));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    size_t offset = (size_t)strtoul(off_s, NULL, 10);
    size_t limit = (size_t)strtoul(lim_s, NULL, 10);
    if (limit == 0 || limit > 100) limit = 50;

    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char cdb[640];
    web_lastbook_catalog_db(cdb, sizeof(cdb));
    char *json = NULL;
    size_t jlen = 0;
    if (!korra_lastbook_catalog_items_json(cfg.lastbook_dir, cdb, cat, kind, q, offset, limit, &json, &jlen) || !json) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"total\":0,\"offset\":0,\"limit\":50,\"items\":[]}");
        return;
    }
    send_json(fd, 200, "OK", json);
    free(json);
}

static void handle_knowledge_lastbook_search(int fd, const char *qs) {
    char q[256] = "", lim_s[16] = "";
    if (!query_param(qs, "q", q, sizeof(q)) || !q[0]) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"hits\":[]}");
        return;
    }
    size_t limit = 30;
    if (query_param(qs, "limit", lim_s, sizeof(lim_s))) {
        long lv = strtol(lim_s, NULL, 10);
        if (lv >= 1 && lv <= 50) limit = (size_t)lv;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_lb_hit_t hits[50];
    size_t nh = korra_lastbook_search(cfg.lastbook_dir, q, hits, limit);

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    json_append_fmt(&buf, &len, &cap, "{\"ok\":true,\"hits\":[");
    for (size_t i = 0; i < nh; i++) {
        char ed[260], et[520], ec[200], ecat[200], ep[1040], es[1040];
        json_escape(hits[i].doc_id, ed, sizeof(ed));
        json_escape(hits[i].title, et, sizeof(et));
        json_escape(hits[i].collection, ec, sizeof(ec));
        json_escape(hits[i].category, ecat, sizeof(ecat));
        json_escape(hits[i].path, ep, sizeof(ep));
        json_escape(hits[i].snippet, es, sizeof(es));
        json_append_fmt(&buf, &len, &cap,
            "%s{\"doc_id\":\"%s\",\"title\":\"%s\",\"collection\":\"%s\","
            "\"category\":\"%s\",\"path\":\"%s\",\"page\":%d,\"snippet\":\"%s\"}",
            i ? "," : "", ed, et, ec, ecat, ep, hits[i].page, es);
    }
    json_append_fmt(&buf, &len, &cap, "]}");
    send_json(fd, 200, "OK", buf);
    free(buf);
}

static void serve_lastbook_html(int fd, int ffd, int64_t fsize) {
    /* Rewrite Lastbook root-relative links (/pages/, /documents/, /courses/, /assets/, /reader.css)
       so internal navigation & stylesheets work seamlessly inside the KorraOS iframe under /lastbook/. */
    static const char *const k_csp =
        "X-Frame-Options: SAMEORIGIN\r\n"
        "Content-Security-Policy: sandbox allow-same-origin; default-src 'none'; "
        "style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self' data:; "
        "media-src 'self'; frame-ancestors 'self'\r\n"
        "Cache-Control: private, max-age=300\r\n";

    if (fsize <= 0 || fsize > 4LL * 1024LL * 1024LL) {
        char hdr[768];
        int hn = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
            "Content-Length: %lld\r\nX-Content-Type-Options: nosniff\r\n%s"
            "Connection: close\r\n\r\n", (long long)fsize, k_csp);
        g_client_conn.keep_alive = false;
        if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
            stream_fd_to_client(fd, ffd, 0, fsize);
        }
        close(ffd);
        return;
    }

    char *raw = malloc((size_t)fsize + 1);
    if (!raw) {
        close(ffd);
        send_http(fd, 500, "Error", "text/plain", NULL, "OOM\n", 4);
        return;
    }
    size_t got = 0;
    while (got < (size_t)fsize) {
        ssize_t n = read(ffd, raw + got, (size_t)fsize - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(ffd);
    raw[got] = '\0';

    static const char *const k_roots[] = {
        "pages/", "documents/", "courses/", "assets/", "videos/", "transcripts/", "reader.css", NULL
    };
    size_t ocap = got + 4096, olen = 0;
    char *out = malloc(ocap);
    if (!out) {
        send_http(fd, 200, "OK", "text/html; charset=utf-8", k_csp, raw, got);
        free(raw);
        return;
    }

    size_t i = 0;
    while (i < got) {
        bool rewrote = false;
        if ((raw[i] == 'h' || raw[i] == 'H') && i + 7 < got &&
            strncasecmp(raw + i, "href=", 5) == 0 && (raw[i + 5] == '"' || raw[i + 5] == '\'') && raw[i + 6] == '/') {
            for (int k = 0; k_roots[k]; k++) {
                size_t rl = strlen(k_roots[k]);
                if (i + 7 + rl <= got && strncasecmp(raw + i + 7, k_roots[k], rl) == 0) {
                    if (olen + 16 >= ocap) {
                        size_t nc = ocap * 2;
                        char *nb = realloc(out, nc);
                        if (!nb) break;
                        out = nb; ocap = nc;
                    }
                    memcpy(out + olen, raw + i, 6); olen += 6;
                    memcpy(out + olen, "/lastbook/", 10); olen += 10;
                    i += 7;
                    rewrote = true;
                    break;
                }
            }
        } else if ((raw[i] == 's' || raw[i] == 'S') && i + 6 < got &&
                   strncasecmp(raw + i, "src=", 4) == 0 && (raw[i + 4] == '"' || raw[i + 4] == '\'') && raw[i + 5] == '/') {
            for (int k = 0; k_roots[k]; k++) {
                size_t rl = strlen(k_roots[k]);
                if (i + 6 + rl <= got && strncasecmp(raw + i + 6, k_roots[k], rl) == 0) {
                    if (olen + 16 >= ocap) {
                        size_t nc = ocap * 2;
                        char *nb = realloc(out, nc);
                        if (!nb) break;
                        out = nb; ocap = nc;
                    }
                    memcpy(out + olen, raw + i, 5); olen += 5;
                    memcpy(out + olen, "/lastbook/", 10); olen += 10;
                    i += 6;
                    rewrote = true;
                    break;
                }
            }
        }
        if (!rewrote) {
            if (olen + 2 >= ocap) {
                size_t nc = ocap * 2;
                char *nb = realloc(out, nc);
                if (!nb) break;
                out = nb; ocap = nc;
            }
            out[olen++] = raw[i++];
        }
    }
    free(raw);
    send_http(fd, 200, "OK", "text/html; charset=utf-8", k_csp, out, olen);
    free(out);
}

static void serve_lastbook_asset(int fd, const char *rel, const char *hdrs) {
    if (!rel || !rel[0]) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Missing path\n", 13);
        return;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_lb_status_t st;
    korra_lastbook_get_status(cfg.lastbook_dir, &st);
    if (!st.data_dir[0]) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Lastbook not installed\n", 23);
        return;
    }

    char full[PATH_MAX];
    if (!resolve_jailed_path(st.data_dir, rel, full, sizeof(full), false)) {
        send_http(fd, 403, "Forbidden", "text/plain", NULL, "Invalid path\n", 13);
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (ffd < 0) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    struct stat sb;
    if (fstat(ffd, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        close(ffd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }

    const char *dot = strrchr(full, '.');
    if (dot && (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)) {
        serve_lastbook_html(fd, ffd, sb.st_size);
        return;
    }
    const char *mime = safe_preview_mime(full);
    if (dot) {
        if (strcasecmp(dot, ".css") == 0) mime = "text/css; charset=utf-8";
        else if (strcasecmp(dot, ".svg") == 0) mime = "image/svg+xml";
        else if (strcasecmp(dot, ".woff2") == 0) mime = "font/woff2";
        else if (strcasecmp(dot, ".woff") == 0) mime = "font/woff";
        else if (strcasecmp(dot, ".ttf") == 0) mime = "font/ttf";
    }
    send_knowledge_file(fd, hdrs, ffd, mime, 0, sb.st_size);
}

static void handle_knowledge_lastbook_file(int fd, const char *qs, const char *hdrs) {
    char rel[PATH_MAX] = "";
    if (!query_param(qs, "path", rel, sizeof(rel)) || !rel[0]) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Missing path\n", 13);
        return;
    }
    serve_lastbook_asset(fd, rel, hdrs);
}

static void handle_lastbook_view(int fd, const char *target, const char *hdrs) {
    const char *raw_rel = target + 10; /* after "/lastbook/" */
    while (*raw_rel == '/') raw_rel++;
    char rel[PATH_MAX] = "";
    if (!raw_rel[0] || !url_decode_path(raw_rel, rel, sizeof(rel)) || !rel[0] || strstr(rel, "..") != NULL) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "Invalid path\n", 13);
        return;
    }
    serve_lastbook_asset(fd, rel, hdrs);
}

static void send_knowledge_file(int fd, const char *hdrs, int ffd, const char *mime,
                                int64_t base, int64_t total) {
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool partial = false;
    const char *rng = strcasestr(hdrs, "\r\nRange:");
    if (rng) {
        const char *eq = strstr(rng, "bytes=");
        if (eq) {
            eq += 6;
            const char *dash = strchr(eq, '-');
            if (dash) {
                if (dash == eq) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { start = total > suf ? total - suf : 0; partial = true; }
                } else {
                    start = strtoll(eq, NULL, 10);
                    if (isdigit((unsigned char)dash[1])) end = strtoll(dash + 1, NULL, 10);
                    partial = true;
                }
            }
        }
    }
    if (partial && (start < 0 || start >= total || end < start)) {
        close(ffd);
        char extra[128];
        snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", (long long)total);
        send_http(fd, 416, "Range Not Satisfiable", "text/plain", extra, "", 0);
        return;
    }
    if (end >= total && total > 0) end = total - 1;
    int64_t send_len = (total == 0) ? 0 : (end - start + 1);

    char hdr[768];
    int hn = partial
        ? snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\nAccept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\nX-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
            "Cache-Control: private, max-age=300\r\nConnection: close\r\n\r\n",
            mime, (long long)start, (long long)end, (long long)total, (long long)send_len)
        : snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\n"
            "Content-Length: %lld\r\nX-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: SAMEORIGIN\r\n"
            "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
            "Cache-Control: private, max-age=300\r\nConnection: close\r\n\r\n",
            mime, (long long)send_len);

    if (send_len > 65536 || partial) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Busy\n", 5);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, ffd, base + start, send_len);
            }
            close(ffd);
#ifdef KORRA_TLS
            if (g_client_conn.is_tls) {
                (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                gnutls_deinit(g_client_conn.tls);
            }
#endif
            graceful_close_fd(fd);
            _exit(0);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        send_http(fd, 500, "Error", "text/plain", NULL, "Fork failed\n", 12);
        return;
    }

    if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
        stream_fd_to_client(fd, ffd, base + start, send_len);
    }
    close(ffd);
}

static void knowledge_target_dir(const web_knowledge_cfg_t *cfg, const char *target,
                                 char *out, size_t osz) {
    if (strcmp(target, "zim") == 0) {
        snprintf(out, osz, "%.255s/ZIM", cfg->knowledge_dir);
    } else if (strcmp(target, "maps") == 0) {
        snprintf(out, osz, "%.255s/Maps", cfg->knowledge_dir);
    } else {
        snprintf(out, osz, "%.255s", cfg->lastbook_dir);
    }
}

static bool knowledge_dl_start_item(const knowledge_qitem_t *it) {
    if (!it || g_kn_dl.pid > 0) return false;
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char dir[320];
    knowledge_target_dir(&cfg, it->target, dir, sizeof(dir));
    mkdir_p_simple(dir, 0755);

    memset(&g_kn_dl, 0, sizeof(g_kn_dl));
    g_kn_dl.pid = -1;
    snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "downloading");
    snprintf(g_kn_dl.pack_id, sizeof(g_kn_dl.pack_id), "%.63s", it->pack_id);
    snprintf(g_kn_dl.target, sizeof(g_kn_dl.target), "%.15s", it->target);
    snprintf(g_kn_dl.filename, sizeof(g_kn_dl.filename), "%.255s", it->filename);
    snprintf(g_kn_dl.dest_path, sizeof(g_kn_dl.dest_path), "%.300s/%.255s", dir, it->filename);
    snprintf(g_kn_dl.part_path, sizeof(g_kn_dl.part_path), "%.750s.part", g_kn_dl.dest_path);
    snprintf(g_kn_dl.stage_path, sizeof(g_kn_dl.stage_path), "%.750s.extracting", g_kn_dl.dest_path);
    snprintf(g_kn_dl.err_path, sizeof(g_kn_dl.err_path), "%.750s.err", g_kn_dl.dest_path);
    snprintf(g_kn_dl.url, sizeof(g_kn_dl.url), "%.1023s", it->url);
    g_kn_dl.expected_bytes = it->expected_bytes;
    g_kn_dl.started_ms = mono_now_ms();
    g_kn_dl.last_poll_ms = g_kn_dl.started_ms;
    struct stat pst;
    if (stat(g_kn_dl.part_path, &pst) == 0) {
        g_kn_dl.bytes_done = (uint64_t)pst.st_size;
        g_kn_dl.last_bytes = g_kn_dl.bytes_done;
    }

    g_kn_current = *it;
    int lock = knowledge_worker_file();
    pid_t owner = knowledge_owner(lock);
    if (owner > 0) {
        char lst = 0;
        knowledge_qitem_t lit;
        if (knowledge_lock_read(lock, &lst, &lit) && lst == 'R' && lit.qid[0]) {
            if (lit.filename[0] &&
                (strcmp(lit.target, it->target) != 0 || strcmp(lit.filename, it->filename) != 0)) {
                close(lock);
                g_kn_current.qid[0] = 0;
                snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "error");
                snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "worker_busy");
                return false;
            }
            /* Preserve the running supervisor's qid so completion matching never false-fails. */
            snprintf(g_kn_current.qid, sizeof(g_kn_current.qid), "%.16s", lit.qid);
        }
        close(lock);
        if (!knowledge_queue_save()) {
            g_kn_current.qid[0] = 0;
            snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "error");
            snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "queue_save_failed");
            return false;
        }
        g_kn_adopted = true;
        g_kn_dl.pid = owner;
        return true;
    }
    g_kn_adopted = false;
    if (!knowledge_queue_save()) {
        if (lock >= 0) close(lock);
        g_kn_current.qid[0] = 0;
        snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "error");
        snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "queue_save_failed");
        return false;
    }
    unlink(g_kn_dl.err_path);
    const char *ca_bundle = knowledge_find_ca_bundle();
    pid_t pid = owner < 0 ? -1 : fork();
    if (pid != 0 && lock >= 0) close(lock);
    if (pid < 0) {
        g_kn_current.qid[0] = 0;
        snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "error");
        snprintf(g_kn_dl.error, sizeof(g_kn_dl.error), "fork_failed");
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        /* Unlike response workers this one must not retain any webd sockets or ZIMs. */
        DIR *fds = opendir("/proc/self/fd");
        if (fds) {
            struct dirent *ent;
            while ((ent = readdir(fds))) {
                int f = atoi(ent->d_name);
                if (f > 2 && f != dirfd(fds) && f != lock) close(f);
            }
            closedir(fds);
        } else close_worker_inherited_fds();
        struct flock lk = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
        if (fcntl(lock, F_SETLK, &lk)) _exit(1);
        if (knowledge_completed_qid(lock, g_kn_current.qid)) _exit(0);
        if (!knowledge_lock_write(lock, 'R', &g_kn_current)) _exit(1);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDOUT_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }

        pid_t supervisor = getpid();
        unsigned delay = 1, range_retries = 0;
        /* Networking may come up well after the data volume on a cold boot.
         * Restart curl with a fresh offset, not a stale -C offset after a broken stream. */
retry_transfer:
        ;
        uint64_t before = stat(g_kn_dl.part_path, &pst) == 0 ? (uint64_t)pst.st_size : 0;
        pid_t cpid = fork();
        if (cpid == 0) {
            if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != supervisor) _exit(1);
            int efd = open(g_kn_dl.err_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
            if (efd >= 0) {
                dup2(efd, STDERR_FILENO);
                if (efd > 2) close(efd);
            }
            char *argv[36];
            int ai = 0;
            argv[ai++] = "curl";
            argv[ai++] = "-fsSL";
            argv[ai++] = "--proto";
            argv[ai++] = "=https";
            argv[ai++] = "--proto-redir";
            argv[ai++] = "=https";
            argv[ai++] = "--max-redirs";
            argv[ai++] = "5";
            argv[ai++] = "-C";
            argv[ai++] = "-";
            argv[ai++] = "--retry";
            argv[ai++] = "12";
            argv[ai++] = "--retry-connrefused";
            argv[ai++] = "--retry-delay";
            argv[ai++] = "5";
            argv[ai++] = "--connect-timeout";
            argv[ai++] = "20";
            argv[ai++] = "--speed-time";
            argv[ai++] = "60";
            argv[ai++] = "--speed-limit";
            argv[ai++] = "1024";
            if (ca_bundle) {
                argv[ai++] = "--cacert";
                argv[ai++] = (char *)ca_bundle;
            }
            argv[ai++] = "-o";
            argv[ai++] = g_kn_dl.part_path;
            argv[ai++] = "--";
            argv[ai++] = g_kn_dl.url;
            argv[ai] = NULL;
            execvp("curl", argv);
            _exit(127);
        }
        int cst = 0;
        if (cpid < 0 || waitpid(cpid, &cst, 0) != cpid || !WIFEXITED(cst)) _exit(1);
        int rc = WEXITSTATUS(cst);
        uint64_t after = stat(g_kn_dl.part_path, &pst) == 0 ? (uint64_t)pst.st_size : 0;
        if (after > before) {
            delay = 1;
            range_retries = 0;
        }
        /* A CDN can transiently ignore Range (200); reset budget whenever the partial grows. */
        if (rc == 5 || rc == 6 || rc == 7 || rc == 18 || rc == 28 || rc == 52 || rc == 55 || rc == 56 ||
            (rc == 33 && range_retries++ < 8)) {
            sleep(delay);
            delay = delay < 32 ? delay * 2 : 60;
            goto retry_transfer;
        }
        if (rc) _exit(rc);
        if (rename(g_kn_dl.part_path, g_kn_dl.dest_path) != 0) {
            _exit(2);
        }

        /* Auto-extract Lastbook .zip / ZIP64 pack natively (no 4 GiB BusyBox unzip limit) */
        size_t flen = strlen(g_kn_dl.filename);
        if (strcmp(g_kn_dl.target, "lastbook") == 0 && flen > 4 &&
            strcasecmp(g_kn_dl.filename + flen - 4, ".zip") == 0) {
            int sfd = open(g_kn_dl.stage_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
            if (sfd >= 0) close(sfd);
            char zerr[160] = "";
            bool zok = korra_knowledge_extract_zip(g_kn_dl.dest_path, dir, zerr, sizeof(zerr));
            unlink(g_kn_dl.stage_path);
            if (!zok) {
                knowledge_write_err_file(g_kn_dl.err_path, zerr[0] ? zerr : "zip_extract_failed");
                _exit(3);
            }
            unlink(g_kn_dl.dest_path);
        }
        (void)knowledge_lock_write(lock, 'D', &g_kn_current);
        _exit(0);
    }

    g_kn_dl.pid = pid;
    return true;
}

static void knowledge_dl_stop_active(bool remove_partial) {
    if (g_kn_dl.pid > 0) {
        snprintf(g_kn_dl.state, sizeof(g_kn_dl.state), "cancelled");
        int lock = knowledge_worker_file();
        pid_t pid = g_kn_dl.pid;
        if (!g_kn_adopted || knowledge_owner(lock) == pid) {
            kill(-pid, SIGTERM);
            kill(pid, SIGTERM);
            for (int i = 0; i < 10; i++) {
                if (g_kn_adopted ? knowledge_owner(lock) != pid : waitpid(pid, NULL, WNOHANG) == pid) {
                    pid = -1;
                    break;
                }
                usleep(50000);
            }
            if (pid > 0 && (!g_kn_adopted || knowledge_owner(lock) == pid)) {
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                if (!g_kn_adopted) waitpid(pid, NULL, 0);
                else {
                    for (int i = 0; i < 10 && knowledge_owner(lock) == pid; i++) usleep(20000);
                }
            }
        }
        if (lock >= 0) close(lock);
        g_kn_dl.pid = -1;
        unlink(g_kn_dl.stage_path);
        unlink(g_kn_dl.err_path);
        g_kn_dl.speed_bps = 0;
    }
    if (remove_partial && g_kn_dl.part_path[0]) {
        unlink(g_kn_dl.part_path);
        g_kn_dl.bytes_done = 0;
    }
}



static void handle_knowledge_packs(int fd) {
    knowledge_dl_reap();
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    korra_lb_status_t lb;
    korra_lastbook_get_status(cfg.lastbook_dir, &lb);

    uint64_t free_bytes = 0;
    struct statvfs sv;
    if (statvfs(g_data_root, &sv) == 0) {
        free_bytes = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
    }

    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }

    char efn[520], eerr[340], epk[130];
    json_escape(g_kn_dl.filename, efn, sizeof(efn));
    json_escape(g_kn_dl.error, eerr, sizeof(eerr));
    json_escape(g_kn_dl.pack_id, epk, sizeof(epk));

    json_append_fmt(&buf, &len, &cap,
        "{\"ok\":true,\"free_bytes\":%llu,"
        "\"download\":{\"state\":\"%s\",\"pack_id\":\"%s\",\"target\":\"%s\",\"filename\":\"%s\","
        "\"bytes_done\":%llu,\"expected_bytes\":%llu,\"speed_bps\":%llu,\"has_part\":%s,\"error\":\"%s\"},",
        (unsigned long long)free_bytes,
        g_kn_dl.state, epk, g_kn_dl.target, efn,
        (unsigned long long)g_kn_dl.bytes_done,
        (unsigned long long)g_kn_dl.expected_bytes,
        (unsigned long long)g_kn_dl.speed_bps,
        (g_kn_dl.part_path[0] && access(g_kn_dl.part_path, F_OK) == 0) ? "true" : "false",
        eerr);
    knowledge_append_queue_json(&buf, &len, &cap);
    json_append_fmt(&buf, &len, &cap, ",\"packs\":[");

    size_t ncat = sizeof(g_knowledge_catalog) / sizeof(g_knowledge_catalog[0]);
    for (size_t i = 0; i < ncat; i++) {
        const knowledge_pack_def_t *p = &g_knowledge_catalog[i];
        char dir[320], full[640], part[660];
        knowledge_target_dir(&cfg, p->target, dir, sizeof(dir));
        snprintf(full, sizeof(full), "%.300s/%.255s", dir, p->filename);
        snprintf(part, sizeof(part), "%.630s.part", full);
        struct stat st;
        bool installed = (stat(full, &st) == 0 && S_ISREG(st.st_mode));
        if (!installed && strcmp(p->category, "lastbook") == 0 && lb.installed) {
            installed = true;
        }
        uint64_t partial_bytes = 0;
        if (stat(part, &st) == 0 && S_ISREG(st.st_mode)) partial_bytes = (uint64_t)st.st_size;

        bool is_active = (g_kn_dl.pid > 0 && strcmp(g_kn_dl.filename, p->filename) == 0 &&
                          strcmp(g_kn_dl.target, p->target) == 0);
        int qpos = 0;
        for (size_t qi = 0; qi < g_kn_queue_len; qi++) {
            if (strcmp(g_kn_queue[qi].filename, p->filename) == 0 &&
                strcmp(g_kn_queue[qi].target, p->target) == 0) {
                qpos = (int)(qi + 1);
                break;
            }
        }

        char et[320], ed[520], eu[1200];
        json_escape(p->title, et, sizeof(et));
        json_escape(p->desc, ed, sizeof(ed));
        json_escape(p->url, eu, sizeof(eu));
        json_append_fmt(&buf, &len, &cap,
            "%s{\"id\":\"%s\",\"category\":\"%s\",\"target\":\"%s\",\"lang\":\"%s\","
            "\"title\":\"%s\",\"description\":\"%s\",\"filename\":\"%s\","
            "\"size_bytes\":%llu,\"url\":\"%s\",\"installed\":%s,\"partial_bytes\":%llu,"
            "\"downloading\":%s,\"queue_pos\":%d}",
            i ? "," : "", p->id, p->category, p->target, p->lang,
            et, ed, p->filename,
            (unsigned long long)p->size_bytes, eu,
            installed ? "true" : "false", (unsigned long long)partial_bytes,
            is_active ? "true" : "false", qpos);
    }
    json_append_fmt(&buf, &len, &cap, "]}");
    send_json(fd, 200, "OK", buf);
    free(buf);
}

static void handle_knowledge_download(int fd, const char *body) {
    knowledge_dl_reap();

    char pack_id[64] = "", target[16] = "", filename[256] = "", url[1024] = "";
    uint64_t expected = 0;

    if (json_get_str(body, "pack_id", pack_id, sizeof(pack_id)) && pack_id[0]) {
        bool found = false;
        size_t ncat = sizeof(g_knowledge_catalog) / sizeof(g_knowledge_catalog[0]);
        for (size_t i = 0; i < ncat; i++) {
            if (strcmp(g_knowledge_catalog[i].id, pack_id) == 0) {
                snprintf(target, sizeof(target), "%.15s", g_knowledge_catalog[i].target);
                snprintf(filename, sizeof(filename), "%.255s", g_knowledge_catalog[i].filename);
                snprintf(url, sizeof(url), "%.1023s", g_knowledge_catalog[i].url);
                expected = g_knowledge_catalog[i].size_bytes;
                found = true;
                break;
            }
        }
        if (!found) {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_pack\"}");
            return;
        }
    } else {
        snprintf(pack_id, sizeof(pack_id), "custom");
        if (!json_get_str(body, "target", target, sizeof(target)) ||
            !json_get_str(body, "filename", filename, sizeof(filename)) ||
            !json_get_str(body, "url", url, sizeof(url))) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_fields\"}");
            return;
        }
    }

    if (!korra_knowledge_valid_filename(target, filename)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_filename\"}");
        return;
    }
    if (!korra_knowledge_valid_url(url)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_url_https_only\"}");
        return;
    }
    /* Defense-in-depth SSRF check: if host resolves locally, reject private/loopback/link-local IPs */
    {
        const char *hs = url + 8;
        const char *he = hs;
        while (*he && *he != '/' && *he != '?' && *he != '#') he++;
        const char *col = memchr(hs, ':', (size_t)(he - hs));
        size_t hlen = col ? (size_t)(col - hs) : (size_t)(he - hs);
        if (hlen > 0 && hlen < 256) {
            char khost[256];
            memcpy(khost, hs, hlen);
            khost[hlen] = '\0';
            struct addrinfo hints, *res = NULL;
            memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            if (getaddrinfo(khost, NULL, &hints, &res) == 0 && res) {
                bool bad_ip = false;
                for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
                    if (ai->ai_family == AF_INET) {
                        uint32_t h = ntohl(((struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr);
                        if ((h >> 24) == 0 || (h >> 24) == 10 || (h >> 22) == (100u << 2 | 1u) ||
                            (h >> 24) == 127 || (h >> 16) == 0xA9FEu || (h >> 20) == 0xAC1u ||
                            (h >> 16) == 0xC0A8u || (h >> 28) >= 14) {
                            bad_ip = true; break;
                        }
                    } else if (ai->ai_family == AF_INET6) {
                        const uint8_t *b = ((struct sockaddr_in6 *)ai->ai_addr)->sin6_addr.s6_addr;
                        bool z = true;
                        for (int i = 0; i < 15; i++) if (b[i]) { z = false; break; }
                        if ((z && (b[15] == 0 || b[15] == 1)) || (b[0] & 0xFE) == 0xFC ||
                            (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) || b[0] == 0xFF) {
                            bad_ip = true; break;
                        }
                    }
                }
                freeaddrinfo(res);
                if (bad_ip) {
                    send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"private_host_blocked\"}");
                    return;
                }
            }
        }
    }

    /* Deduplicate against active download or existing queue entry */
    if (g_kn_dl.pid > 0 && strcmp(g_kn_dl.target, target) == 0 && strcmp(g_kn_dl.filename, filename) == 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"started\":false,\"queued\":false,\"already_active\":true}");
        return;
    }
    for (size_t i = 0; i < g_kn_queue_len; i++) {
        if (strcmp(g_kn_queue[i].target, target) == 0 && strcmp(g_kn_queue[i].filename, filename) == 0) {
            char out[128];
            snprintf(out, sizeof(out), "{\"ok\":true,\"started\":false,\"queued\":true,\"position\":%zu}", i + 1);
            send_json(fd, 200, "OK", out);
            return;
        }
    }

    knowledge_qitem_t it;
    memset(&it, 0, sizeof(it));
    uint32_t random_id[2];
    if (!read_urandom((uint8_t *)random_id, sizeof(random_id))) {
        random_id[0] = (uint32_t)time(NULL);
        random_id[1] = g_kn_qid_seq++;
    }
    snprintf(it.qid, sizeof(it.qid), "%08x%08x", random_id[0], random_id[1]);
    snprintf(it.pack_id, sizeof(it.pack_id), "%.63s", pack_id);
    snprintf(it.target, sizeof(it.target), "%.15s", target);
    snprintf(it.filename, sizeof(it.filename), "%.255s", filename);
    snprintf(it.url, sizeof(it.url), "%.1023s", url);
    it.expected_bytes = expected;

    /* Start immediately if idle (and not explicitly queue-only while paused); otherwise enqueue */
    long force_queue = 0;
    (void)json_get_int(body, "enqueue_only", &force_queue);
    if (g_kn_dl.pid <= 0 && !force_queue && g_kn_queue_len <= KNOWLEDGE_QUEUE_MAX) {
        g_kn_queue_paused = false;
        if (!knowledge_dl_start_item(&it)) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"fork_failed\"}");
            return;
        }
        send_json(fd, 202, "Accepted", "{\"ok\":true,\"started\":true,\"queued\":false}");
        return;
    }

    if (g_kn_queue_len >= KNOWLEDGE_QUEUE_MAX) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"queue_full\"}");
        return;
    }
    g_kn_queue[g_kn_queue_len++] = it;
    if (!knowledge_queue_save()) {
        g_kn_queue_len--;
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"queue_save_failed\"}");
        return;
    }

    char out[160];
    snprintf(out, sizeof(out), "{\"ok\":true,\"started\":false,\"queued\":true,\"qid\":\"%s\",\"position\":%zu}",
             it.qid, g_kn_queue_len);
    send_json(fd, 202, "Accepted", out);
}

static void handle_knowledge_download_cancel(int fd, const char *body) {
    knowledge_dl_reap();
    char action[32] = "cancel", qid[32] = "";
    (void)json_get_str(body, "action", action, sizeof(action));
    (void)json_get_str(body, "qid", qid, sizeof(qid));
    long rm_part = 0;
    (void)json_get_int(body, "remove_partial", &rm_part);

    if (strcmp(action, "remove") == 0 && qid[0]) {
        for (size_t i = 0; i < g_kn_queue_len; i++) {
            if (strcmp(g_kn_queue[i].qid, qid) == 0) {
                if (i + 1 < g_kn_queue_len) {
                    memmove(&g_kn_queue[i], &g_kn_queue[i + 1], (g_kn_queue_len - i - 1) * sizeof(g_kn_queue[0]));
                }
                g_kn_queue_len--;
                knowledge_queue_save();
                break;
            }
        }
    } else if (strcmp(action, "move_up") == 0 && qid[0]) {
        for (size_t i = 1; i < g_kn_queue_len; i++) {
            if (strcmp(g_kn_queue[i].qid, qid) == 0) {
                knowledge_qitem_t tmp = g_kn_queue[i - 1];
                g_kn_queue[i - 1] = g_kn_queue[i];
                g_kn_queue[i] = tmp;
                knowledge_queue_save();
                break;
            }
        }
    } else if (strcmp(action, "move_down") == 0 && qid[0]) {
        for (size_t i = 0; i + 1 < g_kn_queue_len; i++) {
            if (strcmp(g_kn_queue[i].qid, qid) == 0) {
                knowledge_qitem_t tmp = g_kn_queue[i + 1];
                g_kn_queue[i + 1] = g_kn_queue[i];
                g_kn_queue[i] = tmp;
                knowledge_queue_save();
                break;
            }
        }
    } else if (strcmp(action, "clear_queue") == 0) {
        g_kn_queue_len = 0;
        knowledge_queue_save();
    } else if (strcmp(action, "resume") == 0) {
        g_kn_queue_paused = false;
        knowledge_queue_save();
        if (g_kn_dl.pid <= 0 && g_kn_queue_len > 0) {
            knowledge_queue_advance();
        }
    } else if (strcmp(action, "skip") == 0) {
        knowledge_dl_stop_active(rm_part != 0);
        g_kn_current.qid[0] = 0;
        g_kn_queue_paused = false;
        knowledge_queue_save();
        if (g_kn_queue_len > 0) knowledge_queue_advance();
    } else {
        /* Default "cancel" / "pause": stop active download (keep .part unless remove_partial) and pause queue */
        g_kn_queue_paused = true;
        knowledge_dl_stop_active(rm_part != 0);
        if (g_kn_current.qid[0] && !strcmp(action, "pause") && !rm_part) {
            memmove(g_kn_queue + 1, g_kn_queue, g_kn_queue_len * sizeof(g_kn_queue[0]));
            g_kn_queue[0] = g_kn_current;
            g_kn_queue_len++;
        }
        g_kn_current.qid[0] = 0;
        knowledge_queue_save();
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void handle_knowledge_delete(int fd, const char *body) {
    char kind[16] = "", id[32] = "";
    if (!json_get_str(body, "kind", kind, sizeof(kind)) ||
        !json_get_str(body, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_params\"}");
        return;
    }
    web_knowledge_cfg_t cfg;
    web_knowledge_cfg_load(&cfg);
    char path[640];
    bool found = false;
    if (strcmp(kind, "zim") == 0) {
        found = korra_knowledge_find_zim(cfg.knowledge_dir, cfg.lastbook_dir, id, path, sizeof(path));
    } else if (strcmp(kind, "map") == 0) {
        found = korra_knowledge_find_map(cfg.knowledge_dir, cfg.lastbook_dir, id, path, sizeof(path));
    }
    if (!found) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    struct stat lst;
    if (lstat(path, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"symlink_forbidden\"}");
        return;
    }
    char real_p[PATH_MAX];
    const char *del_p = realpath(path, real_p) ? real_p : path;
    korra_knowledge_zim_cache_clear();
    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(del_p, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (unlink(del_p) != 0) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"unlink_failed\"}");
            return;
        }
    } else {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"trash_failed\"}");
        return;
    }
    if (trashed) {
        char out[128];
        snprintf(out, sizeof(out), "{\"ok\":true,\"trashed\":true,\"id\":\"%s\"}", tid);
        send_json(fd, 200, "OK", out);
    } else {
        send_json(fd, 200, "OK", "{\"ok\":true,\"trashed\":false}");
    }
}

/* ---- Audiobookshelf-compatible API ---- */
#include "korra_abs.inc"

/* ---- Photos & Zero-Copy Camera RAW API ---- */
#include "korra_photos.inc"

static bool trash_path_under_dir(const char *dst_full, const char *dir_cfg) {
    if (!dst_full || !dir_cfg || !dir_cfg[0]) return false;
    char rd[PATH_MAX];
    if (!realpath(dir_cfg, rd)) return false;
    size_t l = strlen(rd);
    while (l > 1 && rd[l - 1] == '/') rd[--l] = '\0';
    return strncmp(dst_full, rd, l) == 0 && dst_full[l] == '/';
}

static void trash_notify_restored_media(const char *dst_full) {
    if (!dst_full || !dst_full[0]) return;
    web_books_cfg_t bc;
    web_books_cfg_load(&bc);
    if (trash_path_under_dir(dst_full, bc.books_dir)) books_trigger_scan();

    web_music_cfg_t mc;
    web_music_cfg_load(&mc);
    if (trash_path_under_dir(dst_full, mc.music_dir) ||
        trash_path_under_dir(dst_full, mc.slsk_dir))
        music_trigger_scan();

    web_photos_cfg_t pc;
    web_photos_cfg_load(&pc);
    char roots_copy[512];
    snprintf(roots_copy, sizeof(roots_copy), "%s", pc.roots);
    char *save = NULL;
    for (char *tok = strtok_r(roots_copy, ",;\r\n", &save); tok; tok = strtok_r(NULL, ",;\r\n", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        if (trash_path_under_dir(dst_full, tok)) { photos_start_scan(false); break; }
    }

    web_knowledge_cfg_t kc;
    web_knowledge_cfg_load(&kc);
    if (trash_path_under_dir(dst_full, kc.knowledge_dir) ||
        trash_path_under_dir(dst_full, kc.lastbook_dir))
        korra_knowledge_zim_cache_clear();
}

static void handle_sd_status_override(int fd) {
    bool mounted = sd_is_mounted();
    uint64_t total = 0, used = 0, avail = 0;
    if (mounted) {
        struct statvfs sv;
        if (statvfs(g_sd_root, &sv) == 0) {
            uint64_t fr = sv.f_frsize ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
            total = (uint64_t)sv.f_blocks * fr;
            avail = (uint64_t)sv.f_bavail * fr;
            uint64_t bfree = (uint64_t)sv.f_bfree * fr;
            used = total >= bfree ? (total - bfree) : 0;
        }
    }
    char emnt[1040], out[1536];
    json_escape(g_sd_root, emnt, sizeof(emnt));
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"present\":true,\"mounted\":%s,\"importing\":false,"
        "\"device\":\"/dev/mmcblk0p1\",\"label\":\"SDCARD\",\"mount\":\"%s\","
        "\"size_bytes\":%llu,\"used_bytes\":%llu,\"avail_bytes\":%llu,"
        "\"usb_present\":false,\"usb_mounted\":false,\"usb_device\":\"\"}",
        mounted ? "true" : "false", emnt,
        (unsigned long long)total, (unsigned long long)used, (unsigned long long)avail);
    send_json(fd, 200, "OK", out);
}

static void handle_sd_status(int fd) {
    if (g_sd_root_override) {
        handle_sd_status_override(fd);
        return;
    }
    char *argv[] = { "/usr/sbin/korra-import", "sd-status", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":true,\"present\":false,\"mounted\":false,\"importing\":false,"
        "\"device\":\"\",\"label\":\"\",\"mount\":\"/mnt/sd\",\"size_bytes\":0,\"used_bytes\":0,\"avail_bytes\":0,"
        "\"usb_present\":false,\"usb_mounted\":false,\"usb_device\":\"\"}",
        5000);
}

static void handle_sd_mount(int fd) {
    if (g_sd_root_override) {
        g_sd_test_mounted = true;
        handle_sd_status_override(fd);
        return;
    }
    char *argv[] = { "/usr/sbin/korra-import", "sd-mount", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":false,\"error\":\"sd_timeout\",\"present\":true,\"mounted\":false,\"importing\":false}",
        15000);
}

static void handle_sd_unmount(int fd) {
    sd_photos_stop_and_purge();
    if (g_sd_root_override) {
        g_sd_test_mounted = false;
        handle_sd_status_override(fd);
        return;
    }
    char *argv[] = { "/usr/sbin/korra-import", "sd-unmount", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":false,\"error\":\"sd_timeout\",\"present\":true,\"mounted\":false,\"importing\":false}",
        10000);
}

static void handle_import_stop(int fd) {
    if (g_sd_root_override || access("/usr/sbin/korra-import", X_OK) != 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"stopped\":false,\"was_running\":false}");
        return;
    }
    char *argv[] = { "/usr/sbin/korra-import", "stop", NULL };
    handle_exec_json_timeout(fd, argv,
        "{\"ok\":false,\"error\":\"stop_timeout\"}",
        12000);
}

static void handle_import_eject(int fd, const char *body) {
    sd_photos_stop_and_purge();
    if (g_sd_root_override) {
        g_sd_test_mounted = false;
        handle_sd_status_override(fd);
        return;
    }
    bool want_stop = false;
    if (body && body[0]) (void)book_json_get_bool(body, "stop", &want_stop);
    if (want_stop) {
        char *argv[] = { "/usr/sbin/korra-import", "eject", "--stop", NULL };
        handle_exec_json_timeout(fd, argv,
            "{\"ok\":false,\"error\":\"sd_timeout\",\"present\":true,\"mounted\":false,\"importing\":false}",
            15000);
    } else {
        char *argv[] = { "/usr/sbin/korra-import", "eject", NULL };
        handle_exec_json_timeout(fd, argv,
            "{\"ok\":false,\"error\":\"sd_timeout\",\"present\":true,\"mounted\":false,\"importing\":false}",
            10000);
    }
}

/* ---- Smart Disk Usage Analyzer API ---- */
#include "korra_diskusage.inc"

/* ---- Offline Radio Engine & OpenSubsonic 1.16.1 REST API ---- */
#include "korra_radio.inc"
#include "korra_subsonic.inc"
#include "korra_remote.inc"
#include "korra_cloud.inc"
#include "korra_video.inc"
#include "korra_slsk_recs.inc"
#include "korra_debrid_imdb.inc"
#include "korra_debrid_recs.inc"

static void remote_close_listeners(void) {
    if (g_ts_tunnel_sfd >= 0) { close(g_ts_tunnel_sfd); g_ts_tunnel_sfd = -1; }
    if (g_cf_tunnel_sfd >= 0) { close(g_cf_tunnel_sfd); g_cf_tunnel_sfd = -1; }
    if (g_ctl_sfd >= 0) { close(g_ctl_sfd); g_ctl_sfd = -1; }
}

/* ---- HTTP Connection Handler ---- */

static void handle_client(int cfd, uint32_t peer_ip) {
    g_client_conn.allow_keep_alive = false;
    g_client_conn.keep_alive = false;
    g_client_conn.accepts_gzip = false;

    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint8_t buf[MAX_REQ_HDR + 1];
    size_t got = 0;
    uint8_t *hdr_end = NULL;
    int64_t hdr_deadline = mono_now_ms() + 10000;
    while (got < MAX_REQ_HDR) {
        int64_t rem_ms = hdr_deadline - mono_now_ms();
        if (rem_ms <= 0) return;
        struct timeval rtv = { .tv_sec = (time_t)(rem_ms / 1000), .tv_usec = (suseconds_t)((rem_ms % 1000) * 1000) };
        if (rtv.tv_sec == 0 && rtv.tv_usec < 50000) rtv.tv_usec = 50000;
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
        ssize_t n = net_read(cfd, buf + got, MAX_REQ_HDR - got);
        if (n <= 0) break;
        got += (size_t)n;
        buf[got] = '\0';
        hdr_end = (uint8_t *)strstr((char *)buf, "\r\n\r\n");
        if (hdr_end) break;
    }
    if (!hdr_end) return;
    /* Restore standard I/O timeout for body/response handling */
    tv.tv_sec = 15; tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = 3; /* Inline responses share the event loop; stream workers set their own timeout. */
    setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    size_t hdr_len = (size_t)(hdr_end - buf) + 4;
    *hdr_end = '\0';
    const char *hdrs = (const char *)buf;

    /* Strict HTTP/1.x framing validation (defeats request smuggling via bare LF, obs-fold, or Transfer-Encoding) */
    for (const char *hp = hdrs; *hp; hp++) {
        if (*hp == '\n' && (hp == hdrs || hp[-1] != '\r')) {
            g_client_conn.keep_alive = false;
            send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"malformed_headers\"}");
            return;
        }
    }
    {
        const char *line = strstr(hdrs, "\r\n");
        while (line && line[2]) {
            line += 2;
            const char *eol = strstr(line, "\r\n");
            size_t llen = eol ? (size_t)(eol - line) : strlen(line);
            const char *col = memchr(line, ':', llen);
            if (!col || col == line || line[0] == ' ' || line[0] == '\t') {
                g_client_conn.keep_alive = false;
                send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"malformed_headers\"}");
                return;
            }
            for (const char *np = line; np < col; np++) {
                if (*np == ' ' || *np == '\t') {
                    g_client_conn.keep_alive = false;
                    send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"malformed_headers\"}");
                    return;
                }
            }
            if (!eol) break;
            line = eol;
        }
    }
    if (strcasestr(hdrs, "\r\nTransfer-Encoding:") != NULL) {
        g_client_conn.keep_alive = false;
        if (strncmp(hdrs, "PUT /dav", 8) == 0)
            send_http(cfd, 411, "Length Required", "text/plain", NULL, "Content-Length required\n", 24);
        else
            send_json(cfd, 501, "Not Implemented", "{\"ok\":false,\"error\":\"transfer_encoding_unsupported\"}");
        return;
    }

    char method[16] = "", target[PATH_MAX] = "", proto[16] = "";
    if (sscanf(hdrs, "%15s %4095s %15s", method, target, proto) < 2) return;
    g_client_conn.accepts_gzip = header_contains_ci(hdrs, "Accept-Encoding", "gzip");

    if (g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE && !remote_cf_is_active_host()) {
        g_client_conn.keep_alive = false;
        send_json(cfd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"cloudflare_tunnel_inactive\"}");
        return;
    }

    remote_resolve_peer(hdrs, &peer_ip);

    bool local_health_probe = (strcmp(method, "GET") == 0 && strcmp(target, "/api/auth/status") == 0);
    if (!check_host_header(hdrs, proto, local_health_probe)) {
        g_client_conn.keep_alive = false;
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_host\"}");
        return;
    }

    if (!g_client_conn.is_tls && !g_client_conn.is_tunnel && g_tls_ready && g_force_https) {
        send_https_redirect(cfd, hdrs, target);
        return;
    }

    char *qs = strchr(target, '?');
    if (qs) { *qs++ = '\0'; } else { qs = ""; }

    if (!remote_check_policy(cfd, method, target)) {
        return;
    }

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

    if ((strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 ||
         strcmp(method, "DELETE") == 0 || strcmp(method, "MKCOL") == 0 ||
         strcmp(method, "MOVE") == 0 || strcmp(method, "COPY") == 0 ||
         strcmp(method, "LOCK") == 0 || strcmp(method, "UNLOCK") == 0 ||
         strcmp(method, "PATCH") == 0) && !check_csrf_origin(hdrs)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"csrf_origin_mismatch\"}");
        return;
    }

    const uint8_t *body_init = buf + hdr_len;
    size_t body_init_len = got - hdr_len;

    /* RFC 4918 WebDAV endpoint (/dav/...) — streaming PUT + Basic/Cookie Auth */
    if (strcmp(target, "/dav") == 0 || strncmp(target, "/dav/", 5) == 0) {
        handle_webdav(cfd, method, target, hdrs, body_init, body_init_len, content_len, peer_ip);
        return;
    }

    /* Streaming uploads skip buffering body in RAM */
    if (strcmp(method, "POST") == 0 && (strcmp(target, "/api/files/upload") == 0 ||
        strcmp(target, "/api/files/write") == 0 ||
        strcmp(target, "/api/system/ota") == 0 || strcmp(target, "/api/books/upload") == 0 ||
        strcmp(target, "/api/debrid/upload") == 0)) {
        if (!is_authenticated(hdrs)) {
            send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
            return;
        }
        touch_web_activity();
        if (strcmp(target, "/api/system/ota") == 0)
            handle_system_ota(cfd, qs, hdrs, body_init, body_init_len, content_len);
        else if (strcmp(target, "/api/books/upload") == 0)
            handle_books_upload(cfd, qs, body_init, body_init_len, content_len);
        else if (strcmp(target, "/api/debrid/upload") == 0)
            handle_debrid_upload(cfd, qs, body_init, body_init_len, content_len);
        else if (strcmp(target, "/api/files/write") == 0)
            handle_files_write(cfd, qs, body_init, body_init_len, content_len);
        else
            handle_files_upload(cfd, qs, body_init, body_init_len, content_len);
        return;
    }

    /* Audiobookshelf API: large JSON bodies (offline session sync, batch progress) read into heap */
    if (content_len >= 8192 && (!strcmp(target, "/api/session/local-all") ||
        !strcmp(target, "/api/me/progress/batch/update") || !strcmp(target, "/api/items/batch/get"))) {
        if (!abs_authenticate(hdrs, qs, NULL)) {
            send_http(cfd, 401, "Unauthorized", "text/plain", NULL, "Unauthorized", 12);
            return;
        }
        if (content_len > 4 * 1024 * 1024) {
            send_http(cfd, 413, "Payload Too Large", "text/plain", NULL, "Payload Too Large", 17);
            return;
        }
        size_t need = (size_t)content_len;
        char *big = malloc(need + 1);
        if (!big) { send_http(cfd, 500, "Error", "text/plain", NULL, "OOM", 3); return; }
        size_t copied = body_init_len > need ? need : body_init_len;
        memcpy(big, body_init, copied);
        while (copied < need) {
            ssize_t n = net_read(cfd, big + copied, need - copied);
            if (n <= 0) break;
            copied += (size_t)n;
        }
        big[copied] = '\0';
        if (copied < need || !abs_dispatch(cfd, method, target, qs, hdrs, big, peer_ip))
            send_http(cfd, 400, "Bad Request", "text/plain", NULL, "Bad Request", 11);
        free(big);
        return;
    }

    /* Small JSON request body */
    char body[32768] = {0};
    bool body_ok = true;
    if (content_len >= (int64_t)sizeof(body)) {
        if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/tags") == 0) {
            if (content_len > 256 * 1024) {
                send_json(cfd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"payload_too_large\"}");
                return;
            }
            if (!check_browser_json_csrf(hdrs, content_len)) {
                send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"csrf_form_blocked\"}");
                return;
            }
            if (!is_authenticated(hdrs)) {
                send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
                return;
            }
            touch_web_activity();
            size_t need = (size_t)content_len;
            char *big = malloc(need + 1);
            if (!big) { send_json(cfd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
            size_t copied = body_init_len > need ? need : body_init_len;
            memcpy(big, body_init, copied);
            while (copied < need) {
                ssize_t n = net_read(cfd, big + copied, need - copied);
                if (n <= 0) break;
                copied += (size_t)n;
            }
            big[copied] = '\0';
            if (copied < need) send_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"incomplete_body\"}");
            else handle_music_tags(cfd, big);
            free(big);
            return;
        }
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
        if (copied < need) body_ok = false;
        body[copied] = '\0';
    }

    /* Safe non-blocking burst HTTP/1.1 Keep-Alive (only if no pipelined excess bytes and no Connection: close) */
    if (body_ok && strcmp(proto, "HTTP/1.1") == 0 &&
        !header_contains_ci(hdrs, "Connection", "close") &&
        body_init_len <= (size_t)content_len &&
        g_client_conn.req_count < CONN_MAX_REQS) {
        g_client_conn.allow_keep_alive = true;
    }

    if (!strncmp(target, "/api/v1/", 8) || !strncmp(target, "/api/v2/", 8)) {
        if (!body_ok) { send_json(cfd, 400, "Bad Request", "{}"); return; }
        handle_komga(cfd, method, target + 8, qs, hdrs, body, peer_ip);
        return;
    }

    /* Audiobookshelf-compatible API (own token auth; public discovery routes) */
    if (!body_ok && abs_is_route(target)) { abs_send_text(cfd, 400, "Bad Request", "Incomplete request"); return; }
    if (abs_dispatch(cfd, method, target, qs, hdrs, body, peer_ip)) return;

    /* OpenSubsonic 1.16.1 REST API (/rest/<method>[.view]; own scoped App Password auth) */
    if (sub_is_route(target)) {
        if (!body_ok) { sub_send_err(cfd, 0, "Incomplete request"); return; }
        handle_subsonic(cfd, method, target, qs, hdrs, body, peer_ip);
        return;
    }

    /* Public endpoints */
    if (strncmp(target, "/api/", 5) == 0 &&
        (strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 ||
         strcmp(method, "DELETE") == 0 || strcmp(method, "PATCH") == 0) &&
        !check_browser_json_csrf(hdrs, content_len)) {
        send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"csrf_form_blocked\"}");
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/login") == 0) {
        handle_login(cfd, hdrs, body, peer_ip);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/2fa/poll") == 0) {
        handle_2fa_login_poll(cfd, body, peer_ip);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/2fa/verify") == 0) {
        handle_2fa_login_verify(cfd, body, peer_ip);
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/auth/logout") == 0) {
        handle_logout(cfd, hdrs);
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/auth/status") == 0) {
        const char *rkind = g_client_conn.tunnel_kind == TUNNEL_CLOUDFLARE ? "cloudflare" :
                            (g_client_conn.tunnel_kind == TUNNEL_TAILSCALE && g_client_conn.is_funnel) ? "tailscale_funnel" :
                            g_client_conn.tunnel_kind == TUNNEL_TAILSCALE  ? "tailscale"  : "none";
        tfa_cfg_t tc;
        tfa_cfg_load(&tc);
        if (is_authenticated(hdrs)) {
            char stbuf[256];
            snprintf(stbuf, sizeof(stbuf),
                     "{\"authenticated\":true,\"default_password\":%s,\"default_ap_pass\":%s,"
                     "\"remote\":%s,\"remote_kind\":\"%s\",\"twofa_enabled\":%s}",
                     is_default_admin_password() ? "true" : "false",
                     is_default_ap_pass() ? "true" : "false",
                     g_client_conn.is_tunnel ? "true" : "false", rkind,
                     tc.enabled ? "true" : "false");
            send_json(cfd, 200, "OK", stbuf);
        } else {
            send_json(cfd, 200, "OK", "{\"authenticated\":false}");
        }
        return;
    }
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/cloud/oauth/callback") == 0) {
        cloud_handle_oauth_callback(cfd, qs);
        return;
    }

    /* OPDS 1.2 Catalog & KOReader Sync API */
    if (strcmp(target, "/opds") == 0 || strncmp(target, "/opds/", 6) == 0) {
        if (strcmp(method, "GET") == 0) handle_opds(cfd, target, qs, hdrs, peer_ip);
        else send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
        return;
    }
    if (strncmp(target, "/koreader/", 10) == 0) {
        if (!body_ok) { send_json(cfd, 400, "Bad Request", "{}"); return; }
        handle_koreader_sync(cfd, method, target, hdrs, body, peer_ip);
        return;
    }

    /* Sandboxed Lastbook HTML & asset viewer (/lastbook/<rel_path>) */
    if (strncmp(target, "/lastbook/", 10) == 0) {
        if (!is_authenticated(hdrs)) {
            send_http(cfd, 401, "Unauthorized", "text/plain", NULL, "Auth required\n", 14);
            return;
        }
        if (strcmp(method, "GET") == 0) {
            handle_lastbook_view(cfd, target, hdrs);
        } else {
            send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
        }
        return;
    }

    /* Sandboxed OpenZIM article & asset viewer (/zim/<id>/<path>) */
    if (strncmp(target, "/zim/", 5) == 0) {
        if (!is_authenticated(hdrs)) {
            send_http(cfd, 401, "Unauthorized", "text/plain", NULL, "Auth required\n", 14);
            return;
        }
        if (strcmp(method, "GET") == 0) {
            touch_web_activity();
            handle_knowledge_zim_view(cfd, target, hdrs);
        } else {
            send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
        }
        return;
    }

    /* Static UI assets */
    if (strncmp(target, "/api/", 5) != 0) {
        if (strcmp(method, "GET") == 0) serve_static(cfd, target, hdrs);
        else send_http(cfd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed\n", 19);
        return;
    }

    /* Book download & cover allow either session cookie OR HTTP Basic Auth (for OPDS readers) */
    if (strcmp(method, "GET") == 0 && (strcmp(target, "/api/books/download") == 0 || strcmp(target, "/api/books/cover") == 0)) {
        if (g_client_conn.is_tunnel && !is_authenticated(hdrs)) {
            bool allow_media = true;
            remote_load_policy(g_client_conn.tunnel_kind, NULL, &allow_media, NULL);
            if (!allow_media) {
                send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"remote_media_disabled\"}");
                return;
            }
        }
        bool rl = false;
        if (!check_basic_or_cookie_auth(hdrs, peer_ip, "opds", &rl)) {
            if (rl) send_json(cfd, 429, "Too Many Requests", "{\"ok\":false,\"error\":\"too_many_attempts\"}");
            else send_http(cfd, 401, "Unauthorized", "text/plain",
                           "WWW-Authenticate: Basic realm=\"KorraOS Books OPDS\"\r\n", "Auth required\n", 14);
            return;
        }
        if (strcmp(target, "/api/books/cover") == 0) handle_books_cover(cfd, qs);
        else handle_books_download(cfd, qs, hdrs);
        return;
    }

    /* Single-file scoped play tokens for external video players (VLC / IINA / Infuse / mpv) */
    if (((strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) && strcmp(target, "/api/video/direct") == 0) ||
        (strcmp(method, "GET") == 0 && (strcmp(target, "/api/video/playlist.m3u") == 0 || strcmp(target, "/api/video/subtitle") == 0))) {
        bool tok_ok = !is_authenticated(hdrs) && video_request_token_authorized(target, qs);
        if (tok_ok) {
            if (g_client_conn.is_tunnel) {
                bool allow_media = true;
                remote_load_policy(g_client_conn.tunnel_kind, NULL, &allow_media, NULL);
                if (!allow_media) {
                    send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"remote_media_disabled\"}");
                    return;
                }
            }
            if (strcmp(target, "/api/video/direct") == 0) handle_video_direct(cfd, method, qs, hdrs);
            else if (strcmp(target, "/api/video/playlist.m3u") == 0) handle_video_playlist_m3u(cfd, qs, hdrs);
            else handle_video_subtitle(cfd, qs);
            return;
        }
    }

    /* Protected API endpoints */
    if (!is_authenticated(hdrs)) {
        send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
        return;
    }
    if (!strcmp(method, "POST") && !strncmp(target, "/api/sync/", 10)) korra_sync_invalidate();
    if (strcmp(target, "/api/system/overview") && strcmp(target, "/api/system/services") &&
        strcmp(target, "/api/system/resources") && strcmp(target, "/api/sync/status")) {
        touch_web_activity();
    }

    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/overview") == 0) {
        handle_overview(cfd);
    } else if (!strcmp(target, "/api/system/resources") && (!strcmp(method, "GET") || !strcmp(method, "POST"))) {
        handle_resources(cfd, !strcmp(method, "POST") ? body : NULL);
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
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/firewall") == 0) {
        handle_firewall_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/firewall") == 0) {
        handle_firewall_set(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/app-passwords") == 0) {
        handle_app_passwords_list(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/app-passwords") == 0) {
        handle_app_passwords_create(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/app-passwords/revoke") == 0) {
        handle_app_passwords_revoke(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/webdav") == 0) {
        handle_webdav_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/webdav") == 0) {
        handle_webdav_set(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/vault/list") == 0) {
        handle_vault_list(cfd);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/vault/versions")) {
        handle_vault_history(cfd, qs, NULL);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/vault/restore") && body_ok) {
        handle_vault_history(cfd, NULL, body);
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
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/slsk/recs") == 0) {
        handle_slsk_recs_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/recs/refresh") == 0) {
        handle_slsk_recs_refresh(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/slsk/recs/dismiss") == 0) {
        handle_slsk_recs_dismiss(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/search") == 0) {
        handle_debrid_search(cfd, qs, NULL);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/debrid/indexer/test")) {
        handle_debrid_ix_test(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/status") == 0) {
        handle_debrid_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/config") == 0) {
        handle_debrid_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/verify") == 0) {
        handle_debrid_verify(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/tasks") == 0) {
        handle_debrid_proxy_simple(cfd, "tasks\n", 4, "{\"ok\":true,\"tasks\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/add") == 0) {
        handle_debrid_add(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/cancel") == 0) {
        handle_debrid_cancel(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/move") == 0) {
        handle_debrid_move(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/dest") == 0) {
        handle_debrid_dest(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/logs") == 0) {
        handle_debrid_proxy_simple(cfd, "logs\n", 4, "{\"ok\":true,\"lines\":[]}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/logs/clear") == 0) {
        handle_debrid_proxy_simple(cfd, "logs_clear\n", 4, "{\"ok\":true}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/watchlist") == 0) {
        handle_debrid_watchlist_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/watchlist/config") == 0) {
        handle_debrid_watchlist_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/watchlist/refresh") == 0) {
        handle_debrid_watchlist_refresh(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/debrid/recs") == 0) {
        handle_debrid_recs_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/recs/config") == 0) {
        handle_debrid_recs_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/recs/ai/models") == 0) {
        handle_debrid_recs_ai_models(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/recs/ai/test") == 0) {
        handle_debrid_recs_ai_test(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/recs/refresh") == 0) {
        handle_debrid_recs_refresh(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/debrid/recs/dismiss") == 0) {
        handle_debrid_recs_dismiss(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/status") == 0) {
        handle_books_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/config") == 0) {
        handle_books_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/rescan") == 0) {
        books_trigger_scan();
        send_json(cfd, 200, "OK", "{\"ok\":true,\"scanning\":true}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/list") == 0) {
        handle_books_list(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/browse") == 0) {
        handle_books_browse(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/progress") == 0) {
        handle_books_progress_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/progress") == 0) {
        handle_books_progress_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/epub/meta") == 0) {
        handle_books_epub_meta(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/epub/asset") == 0) {
        handle_books_epub_asset(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/fb2/content") == 0) {
        handle_books_fb2_content(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/comic/pages") == 0) {
        handle_books_comic_pages(cfd, qs, false);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/comic/page") == 0) {
        handle_books_comic_page(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/mobi/content") == 0) {
        handle_books_mobi_content(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/mobi/image") == 0) {
        handle_books_mobi_image(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/delete") == 0) {
        handle_books_delete(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/folder/progress") == 0) {
        handle_books_folder_progress(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/books/folder/download") == 0) {
        handle_books_folder_download(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/books/folder/delete") == 0) {
        handle_books_folder_delete(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/status") == 0) {
        handle_music_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/config") == 0) {
        handle_music_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/rescan") == 0) {
        music_trigger_scan();
        send_json(cfd, 200, "OK", "{\"ok\":true,\"scanning\":true}");
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/folders") == 0) {
        handle_music_folders(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/folder/delete") == 0) {
        handle_music_folder_delete(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/tracks") == 0) {
        handle_music_tracks(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/shuffle") == 0) {
        handle_music_shuffle(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/radio/options") == 0) {
        handle_music_radio_options(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/radio") == 0) {
        handle_music_radio(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/radio/enrich/status") == 0) {
        handle_music_radio_enrich_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/radio/enrich") == 0) {
        handle_music_radio_enrich_start(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/radio/enrich/stop") == 0) {
        handle_music_radio_enrich_stop(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/star") == 0) {
        handle_music_star(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/scrobble/status") == 0) {
        handle_music_scrobble_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/config") == 0) {
        handle_music_scrobble_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/flush") == 0) {
        handle_music_scrobble_flush(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/lastfm/config") == 0) {
        handle_music_lfm_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/lastfm/auth-start") == 0) {
        handle_music_lfm_auth_start(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/lastfm/auth-poll") == 0) {
        handle_music_lfm_auth_poll(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble/lastfm/flush") == 0) {
        handle_music_lfm_flush(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/scrobble") == 0) {
        handle_music_scrobble_submit(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/cover") == 0) {
        handle_music_cover(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/cover-proxy") == 0) {
        handle_music_cover_proxy(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/music/stream") == 0) {
        handle_music_stream(cfd, qs, hdrs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/tags") == 0) {
        handle_music_tags(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/lookup") == 0) {
        handle_music_lookup(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/lookup/tracks") == 0) {
        handle_music_lookup_tracks(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/music/rename") == 0) {
        handle_music_rename(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/audiobooks/list") == 0) {
        handle_audiobooks_list(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/audiobooks/tracks") == 0) {
        handle_audiobooks_tracks(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/audiobooks/cover") == 0) {
        handle_audiobooks_cover(cfd, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/audiobooks/stream") == 0) {
        handle_audiobooks_stream(cfd, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/audiobooks/state") == 0) {
        handle_audiobooks_state_get(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/audiobooks/state") == 0) {
        handle_audiobooks_state_post(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/audiobooks/delete") == 0) {
        handle_audiobooks_delete(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/audiobooks/delete-track") == 0) {
        handle_audiobooks_delete_track(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/status") == 0) {
        handle_knowledge_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/knowledge/config") == 0) {
        handle_knowledge_config(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/zim/list") == 0) {
        handle_knowledge_zim_list(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/zim/icon") == 0) {
        handle_knowledge_zim_icon(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/zim/search") == 0) {
        handle_knowledge_zim_search(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/zim/random") == 0) {
        handle_knowledge_zim_random(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/maps/list") == 0) {
        handle_knowledge_maps_list(cfd);
    } else if ((strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) &&
               strcmp(target, "/api/knowledge/maps/pmtiles") == 0) {
        handle_knowledge_maps_pmtiles(cfd, method, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strncmp(target, "/api/knowledge/maps/glyphs/", 27) == 0) {
        handle_knowledge_maps_glyphs(cfd, target);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/maps/pins") == 0) {
        handle_knowledge_maps_pins_get(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/knowledge/maps/pins") == 0) {
        handle_knowledge_maps_pins_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/lastbook/status") == 0) {
        handle_knowledge_lastbook_status(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/lastbook/topics") == 0) {
        handle_knowledge_lastbook_topics(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/lastbook/items") == 0) {
        handle_knowledge_lastbook_items(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/lastbook/search") == 0) {
        handle_knowledge_lastbook_search(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/lastbook/file") == 0) {
        handle_knowledge_lastbook_file(cfd, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/knowledge/packs") == 0) {
        handle_knowledge_packs(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/knowledge/download") == 0) {
        handle_knowledge_download(cfd, body);
    } else if (strcmp(method, "POST") == 0 &&
               (strcmp(target, "/api/knowledge/download/cancel") == 0 ||
                strcmp(target, "/api/knowledge/queue") == 0)) {
        handle_knowledge_download_cancel(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/knowledge/delete") == 0) {
        handle_knowledge_delete(cfd, body);
    } else if (photos_dispatch(cfd, method, target, qs, hdrs, body)) {
        /* handled by korra_photos.inc */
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
    } else if (diskusage_dispatch(cfd, method, target, qs)) {
        /* handled by korra_diskusage.inc */
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/storage/fsck") == 0) {
        char *argv[] = { "/usr/sbin/korra-fsck", "status", NULL };
        handle_exec_json(cfd, argv, "{\"ok\":true,\"running\":false,\"auto_enabled\":true,\"unclean_last_boot\":false,\"scheduled_on_boot\":false,\"last\":{\"status\":\"idle\"},\"partitions\":[],\"log\":\"\"}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/storage/fsck") == 0) {
        handle_storage_fsck(cfd, body);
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
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/network/ap") == 0) {
        handle_network_ap(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/network/ap-pass") == 0) {
        handle_network_ap_pass(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/import/status") == 0) {
        char imp[1024];
        read_file_str("/run/korra-import.json", imp, sizeof(imp), "");
        if (imp[0] == '{') {
            send_json(cfd, 200, "OK", imp);
        } else {
            send_json(cfd, 200, "OK", "{\"state\":\"idle\",\"copied\":0,\"skipped\":0,\"failed\":0,\"percent\":0}");
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/sd/status") == 0) {
        handle_sd_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sd/mount") == 0) {
        handle_sd_mount(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sd/unmount") == 0) {
        handle_sd_unmount(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/import/start") == 0) {
        sd_photos_stop_and_purge();
        if (access("/usr/sbin/korra-import", X_OK) == 0) {
            pid_t p1 = fork();
            if (p1 == 0) {
                pid_t p2 = fork();
                if (p2 == 0) {
                    (void)setsid();
                    umask(0022);
                    close_extra_fds();
                    execl("/usr/sbin/korra-import", "korra-import", "start", (char *)NULL);
                    _exit(127);
                }
                _exit(0);
            }
            if (p1 > 0) (void)waitpid(p1, NULL, 0);
        }
        send_json(cfd, 202, "Accepted", "{\"ok\":true,\"started\":true}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/import/stop") == 0) {
        handle_import_stop(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/import/eject") == 0) {
        handle_import_eject(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/list") == 0) {
        handle_files_list(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/search") == 0) {
        handle_files_search(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/stat") == 0) {
        handle_files_stat(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/raw") == 0) {
        handle_files_raw(cfd, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/thumb") == 0) {
        handle_files_thumb(cfd, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/video-state") == 0) {
        handle_files_video_state_get(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/video-state") == 0) {
        handle_files_video_state_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/download") == 0) {
        handle_files_download(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/mkdir") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_mkdir(cfd, body);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/delete") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_delete(cfd, body);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/files/trash/list") == 0) {
        handle_files_trash_list(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/trash/restore") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_trash_restore(cfd, body);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/trash/delete") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_trash_delete(cfd, body);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/trash/empty") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_trash_empty(cfd);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/move") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_move(cfd, body);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/files/copy") == 0) {
        if (qs_is_sd_root(qs) || body_is_sd_root(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_root\"}");
        } else {
            handle_files_copy(cfd, body);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/memory/status") == 0) {
        handle_memory_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/memory/apply") == 0) {
        handle_memory_apply(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/power") == 0) {
        handle_power(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/battery-protect") == 0) {
        handle_battery_protect(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/idle-poweroff") == 0) {
        handle_idle_poweroff(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/time") == 0) {
        char *argv[] = { "/usr/sbin/korra-timesync", "status", NULL };
        handle_exec_json(cfd, argv, "{\"ok\":true,\"local_time\":\"\",\"utc_time\":\"\",\"tz_abbr\":\"UTC\",\"epoch\":0,\"tz_name\":\"UTC\",\"tz_posix\":\"UTC0\",\"ntp_server\":\"pool.ntp.org\",\"ntp_enabled\":true,\"last_sync_ts\":0,\"last_sync_src\":\"\"}");
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/time") == 0) {
        handle_system_time_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/logs") == 0) {
        handle_system_logs(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/sync/status") == 0) {
        korra_sync_resp_t sr = korra_sync_get_status(g_cfg_dir, g_data_root, qs && !strcmp(qs, "poll=1"));
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sync/config") == 0) {
        korra_sync_resp_t sr = korra_sync_post_config(g_cfg_dir, g_data_root, body);
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sync/device") == 0) {
        korra_sync_resp_t sr = korra_sync_post_device(g_cfg_dir, body);
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sync/folder") == 0) {
        korra_sync_resp_t sr = korra_sync_post_folder(g_cfg_dir, g_data_root, body);
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/sync/ignores") == 0) {
        char fid[96] = "";
        (void)query_param(qs, "folder", fid, sizeof(fid));
        korra_sync_resp_t sr = korra_sync_get_ignores(g_cfg_dir, fid);
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/sync/ignores") == 0) {
        korra_sync_resp_t sr = korra_sync_post_ignores(g_cfg_dir, body);
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/sync/logs") == 0) {
        korra_sync_resp_t sr = korra_sync_get_logs();
        send_json(cfd, sr.status, sr.status == 200 ? "OK" : "Error", sr.json ? sr.json : "{\"ok\":false}");
        free(sr.json);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/system/lang") == 0) {
        handle_system_lang_get(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/system/lang") == 0) {
        handle_system_lang_set(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/telegram/status") == 0) {
        handle_telegram_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/telegram/config") == 0) {
        handle_telegram_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/telegram/test") == 0) {
        handle_telegram_test(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/telegram/detect-chat") == 0) {
        handle_telegram_detect_chat(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/2fa/status") == 0) {
        handle_2fa_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/setup/begin") == 0) {
        handle_2fa_setup_begin(cfd, hdrs, peer_ip);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/setup/poll") == 0) {
        handle_2fa_setup_poll(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/setup/confirm") == 0) {
        handle_2fa_setup_confirm(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/config") == 0) {
        handle_2fa_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/disable") == 0) {
        handle_2fa_disable(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/backup/regenerate") == 0) {
        handle_2fa_backup_regen(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/2fa/trusted/revoke") == 0) {
        handle_2fa_trusted_revoke(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/remote/tailscale/status") == 0) {
        handle_remote_ts_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/tailscale/action") == 0) {
        handle_remote_ts_action(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/tailscale/config") == 0) {
        handle_remote_ts_config(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/remote/cloudflare/status") == 0) {
        handle_remote_cf_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/cloudflare/start") == 0) {
        handle_remote_cf_start(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/cloudflare/stop") == 0) {
        handle_remote_cf_stop(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/cloudflare/config") == 0) {
        handle_remote_cf_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/remote/cloudflare/send-tg") == 0) {
        handle_remote_cf_send_tg(cfd);
    } else if (cloud_dispatch(cfd, method, target, qs, body)) {
        /* handled */
    } else if (video_dispatch(cfd, method, target, qs, hdrs, body)) {
        /* handled */
    } else {
        send_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_endpoint\"}");
    }
}

typedef struct {
    int           fd;
    bool          is_tls;
    bool          is_tunnel;
    bool          is_ts_loopback;
    tunnel_kind_t tunnel_kind;
    bool          ready;        /* TLS handshake done (always true for plain HTTP) */
    uint32_t      peer_ip;
    int           req_count;
    int64_t       deadline_ms;  /* close if no data arrives before this */
    int64_t       last_ms;      /* LRU eviction order */
#ifdef KORRA_TLS
    gnutls_session_t tls;
#endif
} pooled_conn_t;

static pooled_conn_t g_pool[CONN_POOL_MAX];
static int g_pool_n = 0;
static int g_pool_rr = 0;

/* Forked workers must not keep pooled client sockets alive (would suppress FIN after parent closes them) */
static void pool_atfork_child(void) {
    for (int i = 0; i < g_pool_n; i++) close(g_pool[i].fd);
    g_pool_n = 0;
}

static void pool_conn_close(pooled_conn_t *c, bool graceful) {
#ifdef KORRA_TLS
    if (c->is_tls && c->tls) {
        if (c->ready && graceful) (void)gnutls_bye(c->tls, GNUTLS_SHUT_WR);
        gnutls_deinit(c->tls);
        c->tls = NULL;
    }
#endif
    if (graceful) graceful_close_fd(c->fd);
    else close(c->fd);
    c->fd = -1;
}

static void pool_remove_at(int i) {
    if (i < 0 || i >= g_pool_n) return;
    g_pool[i] = g_pool[g_pool_n - 1];
    g_pool_n--;
}

static void pool_add(const pooled_conn_t *c) {
    if (g_pool_n >= CONN_POOL_MAX) {
        int lru = 0;
        for (int i = 1; i < g_pool_n; i++)
            if (g_pool[i].last_ms < g_pool[lru].last_ms) lru = i;
        pooled_conn_t old = g_pool[lru];
        pool_remove_at(lru);
        pool_conn_close(&old, false);
    }
    g_pool[g_pool_n++] = *c;
}

#ifdef KORRA_TLS
static bool fd_readable_now(int fd) {
    struct pollfd p = { .fd = fd, .events = POLLIN };
    return poll(&p, 1, 0) > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR));
}
#endif

/* Serve one connection that has data ready; re-pool it if keep-alive survives */
static void pool_serve(pooled_conn_t c) {
#ifdef KORRA_TLS
    if (c.is_tls && !c.ready) {
        gnutls_handshake_set_timeout(c.tls, CONN_HANDSHAKE_MS);
        int64_t hs_deadline = mono_now_ms() + CONN_HANDSHAKE_MS;
        int hrc;
        do {
            hrc = gnutls_handshake(c.tls);
        } while (hrc < 0 && gnutls_error_is_fatal(hrc) == 0 && mono_now_ms() < hs_deadline);
        if (hrc != GNUTLS_E_SUCCESS) {
            pool_conn_close(&c, false);
            return;
        }
        c.ready = true;
        if (gnutls_record_check_pending(c.tls) == 0 && !fd_readable_now(c.fd)) {
            /* Preconnected socket: park it until the browser actually sends a request */
            c.last_ms = mono_now_ms();
            c.deadline_ms = c.last_ms + CONN_IDLE_MS;
            pool_add(&c);
            return;
        }
    }
#endif
    int one = 1;
    (void)setsockopt(c.fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    for (;;) {
        memset(&g_client_conn, 0, sizeof(g_client_conn));
        g_client_conn.fd = c.fd;
        g_client_conn.is_tls = c.is_tls;
        g_client_conn.is_tunnel = c.is_tunnel;
        g_client_conn.is_funnel = false;
        g_client_conn.is_ts_loopback = c.is_ts_loopback;
        g_client_conn.tunnel_kind = c.tunnel_kind;
#ifdef KORRA_TLS
        g_client_conn.tls = c.tls;
#endif
        g_client_conn.req_count = c.req_count;
        handle_client(c.fd, c.peer_ip);
        c.req_count++;
        bool handed = g_client_conn.handed_off;
        bool ka = g_client_conn.keep_alive && !handed && g_running;
        g_client_conn.fd = -1;
        g_client_conn.is_tls = false;
        if (!ka) {
            if (handed) {
#ifdef KORRA_TLS
                if (c.is_tls && c.tls) { gnutls_deinit(c.tls); c.tls = NULL; }
#endif
                close(c.fd);
            } else {
                pool_conn_close(&c, true);
            }
            return;
        }
#ifdef KORRA_TLS
        if (c.is_tls && gnutls_record_check_pending(c.tls) > 0) continue;
#endif
        break;
    }
    c.last_ms = mono_now_ms();
    c.deadline_ms = c.last_ms + CONN_IDLE_MS;
    pool_add(&c);
}

static void pool_close_all(void) {
    while (g_pool_n > 0) {
        pooled_conn_t c = g_pool[g_pool_n - 1];
        g_pool_n--;
        pool_conn_close(&c, false);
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
    addr.sin_addr.s_addr = htonl(g_no_auth ? INADDR_LOOPBACK : INADDR_ANY);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(sfd, 64) < 0) {
        close(sfd);
        return -1;
    }
    return sfd;
}

int main(int argc, char **argv) {
    int port = 80;
    int tls_port = -1; /* -1 = default (443 when compiled with KORRA_TLS, 0 otherwise) */
    int cf_port_arg = -1;
    bool ts_sock_arg = false, ctl_sock_arg = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--tls-port") == 0 && i + 1 < argc) tls_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--cf-port") == 0 && i + 1 < argc) cf_port_arg = atoi(argv[++i]);
        else if (strcmp(argv[i], "--tunnel-sock") == 0 && i + 1 < argc) { snprintf(g_ts_tunnel_sock, sizeof(g_ts_tunnel_sock), "%s", argv[++i]); ts_sock_arg = true; }
        else if (strcmp(argv[i], "--ctl-sock") == 0 && i + 1 < argc) { snprintf(g_ctl_sock, sizeof(g_ctl_sock), "%s", argv[++i]); ctl_sock_arg = true; }
        else if (strcmp(argv[i], "--tgd-sock") == 0 && i + 1 < argc) snprintf(g_tgd_sock, sizeof(g_tgd_sock), "%s", argv[++i]);
        else if (strcmp(argv[i], "--ts-host-file") == 0 && i + 1 < argc) snprintf(g_ts_host_file, sizeof(g_ts_host_file), "%s", argv[++i]);
        else if (strcmp(argv[i], "--cf-host-file") == 0 && i + 1 < argc) snprintf(g_cf_host_file, sizeof(g_cf_host_file), "%s", argv[++i]);
        else if (strcmp(argv[i], "--web-root") == 0 && i + 1 < argc) snprintf(g_web_root, sizeof(g_web_root), "%s", argv[++i]);
        else if (strcmp(argv[i], "--data-root") == 0 && i + 1 < argc) snprintf(g_data_root, sizeof(g_data_root), "%s", argv[++i]);
        else if (strcmp(argv[i], "--sd-root") == 0 && i + 1 < argc) { snprintf(g_sd_root, sizeof(g_sd_root), "%s", argv[++i]); g_sd_root_override = true; }
        else if (strcmp(argv[i], "--cfg-dir") == 0 && i + 1 < argc) snprintf(g_cfg_dir, sizeof(g_cfg_dir), "%s", argv[++i]);
        else if (strcmp(argv[i], "--hwd-state") == 0 && i + 1 < argc) snprintf(g_hwd_state, sizeof(g_hwd_state), "%s", argv[++i]);
        else if (strcmp(argv[i], "--debrid-sock") == 0 && i + 1 < argc) snprintf(g_debrid_sock, sizeof(g_debrid_sock), "%s", argv[++i]);
        else if (strcmp(argv[i], "--music-api-base") == 0 && i + 1 < argc) {
            snprintf(g_music_api_base, sizeof(g_music_api_base), "%s", argv[++i]);
            korra_music_set_test_api_base(g_music_api_base);
        }
        else if (strcmp(argv[i], "--redirect-http") == 0) g_force_https = true;
        else if (strcmp(argv[i], "--no-auth") == 0) g_no_auth = true;
    }
    if (cf_port_arg >= 0) g_cf_port = cf_port_arg;
    else if (port != 80) g_cf_port = 0; /* Avoid binding :8088 automatically in ephemeral-port host tests */
    if (!ts_sock_arg && port != 80) g_ts_tunnel_sock[0] = '\0';
    if (!ctl_sock_arg && port != 80) g_ctl_sock[0] = '\0';
    tls_load_conf();

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Do NOT set SA_RESTART so poll()/accept() wake immediately on SIGTERM */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    (void)pthread_atfork(NULL, NULL, pool_atfork_child);
    /* Self-pipe SIGCHLD wakeup allows poll(..., -1) with 0 Hz idle wakeups while keeping waitpid() intact */
    if (pipe2(g_sigchld_pipe, O_NONBLOCK | O_CLOEXEC) == 0) {
        struct sigaction sc;
        memset(&sc, 0, sizeof(sc));
        sc.sa_handler = on_sig;
        sigemptyset(&sc.sa_mask);
        sc.sa_flags = SA_NOCLDSTOP | SA_RESTART;
        sigaction(SIGCHLD, &sc, NULL);
    }

    int http_sfd = open_listen_socket(port);
    if (http_sfd < 0) {
        perror("bind/listen HTTP");
        return 1;
    }
    g_http_sfd = http_sfd;

    int tls_sfd = -1;
#ifdef KORRA_TLS
    if (tls_port < 0) tls_port = (port == 80) ? 443 : 0;
    if (tls_port > 0 && tls_init()) {
        tls_sfd = open_listen_socket(tls_port);
        if (tls_sfd >= 0) {
            g_tls_sfd = tls_sfd;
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
    if (g_ts_tunnel_sock[0]) {
        g_ts_tunnel_sfd = open_unix_listener(g_ts_tunnel_sock);
        if (g_ts_tunnel_sfd >= 0)
            fprintf(stderr, "[korra-webd] Tailscale tunnel socket on %s\n", g_ts_tunnel_sock);
    }
    if (g_cf_port > 0) {
        g_cf_tunnel_sfd = open_loopback_listener(g_cf_port);
        if (g_cf_tunnel_sfd >= 0)
            fprintf(stderr, "[korra-webd] Cloudflare loopback tunnel listener on 127.0.0.1:%d\n", g_cf_port);
    }
    if (g_ctl_sock[0]) {
        g_ctl_sfd = open_unix_listener(g_ctl_sock);
        if (g_ctl_sfd >= 0)
            fprintf(stderr, "[korra-webd] Control IPC socket on %s\n", g_ctl_sock);
    }
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
    (void)mallopt(M_ARENA_MAX, 2);
    (void)mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif

    vault_in_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    char vault_root[PATH_MAX];
    if (realpath(g_data_root, vault_root)) {
        vault_scan_t vs = { .deadline = time(NULL) + 2 };
        vault_scan_dir(&vs, vault_root, "/", 0);
    }

    /* Initial Books index check (also rebuilds outdated indexes) + zero-idle inotify auto-watcher */
    {
        web_books_cfg_t bc;
        web_books_cfg_load(&bc);
        char bcache[540];
        web_books_cache_dir(bcache, sizeof(bcache));
        korra_books_stats_t bst;
        if (access(bc.books_dir, R_OK) == 0 && !korra_books_get_stats(bcache, &bst)) {
            if (!access("/run/korra-on-battery", F_OK)) g_books_rescan_at = time(NULL) + 60;
            else books_trigger_scan();
        }
        books_watch_init();
    }
    /* Initial Music index check + zero-idle inotify auto-watcher */
    {
        web_music_cfg_t mc;
        web_music_cfg_load(&mc);
        char mcache[540], midx[600];
        web_music_cache_dir(mcache, sizeof(mcache));
        snprintf(midx, sizeof(midx), "%s/music.idx", mcache);
        if ((access(mc.music_dir, R_OK) == 0 || access(mc.slsk_dir, R_OK) == 0) && access(midx, R_OK) != 0) {
            if (!access("/run/korra-on-battery", F_OK)) g_music_rescan_at = time(NULL) + 60;
            else music_trigger_scan();
        }
        music_watch_init();
        music_enrich_init_resume();
        music_lb_init();
    }
    net_hist_init();

    while (g_running) {
        if (mono_now_ms() - g_net_last_ms >= 30000) net_hist_sample();
        bool reaped_mem = korra_knowledge_zim_reap_idle(60);
        if (korra_radio_meta_reap_idle(180)) reaped_mem = true;
        if (korra_subsonic_reap_idle(180)) reaped_mem = true;
        if (korra_photos_reap_idle(60)) reaped_mem = true;
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
        if (reaped_mem) (void)malloc_trim(0);
#else
        (void)reaped_mem;
#endif
        (void)books_is_scanning();
        (void)music_is_scanning();
        music_enrich_maybe_resume();
        music_lb_poll();
        knowledge_dl_reap();
        photos_scan_reap();
        slsk_recs_reap();
        (void)abs_indexing();
        reap_workers();
        if (g_music_rescan_at > 0) {
            time_t now = time(NULL);
            if (now >= g_music_rescan_at && !access("/run/korra-on-battery", F_OK)) {
                g_music_rescan_at = now + 60;
            } else if (now >= g_music_rescan_at) {
                g_music_rescan_at = 0;
                if (g_music_rewatch) music_watch_init();
                music_trigger_scan();
            }
        }
        if (g_books_rescan_at > 0) {
            time_t now = time(NULL);
            if (now >= g_books_rescan_at && !access("/run/korra-on-battery", F_OK)) {
                g_books_rescan_at = now + 60;
            } else if (now >= g_books_rescan_at) {
                g_books_rescan_at = 0;
                if (g_books_rewatch) books_watch_init();
                books_trigger_scan();
            }
        }
        struct pollfd pfds[10 + CONN_POOL_MAX];
        int nfds = 0;
        pfds[nfds].fd = http_sfd;
        pfds[nfds].events = POLLIN;
        nfds++;
        int tls_idx = -1, chld_idx = -1, in_idx = -1, bin_idx = -1;
        int ts_tun_idx = -1, cf_tun_idx = -1, ctl_idx = -1;
        (void)tls_idx;
        if (tls_sfd >= 0) {
            tls_idx = nfds;
            pfds[nfds].fd = tls_sfd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_ts_tunnel_sfd >= 0) {
            ts_tun_idx = nfds;
            pfds[nfds].fd = g_ts_tunnel_sfd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_cf_tunnel_sfd >= 0) {
            cf_tun_idx = nfds;
            pfds[nfds].fd = g_cf_tunnel_sfd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_ctl_sfd >= 0) {
            ctl_idx = nfds;
            pfds[nfds].fd = g_ctl_sfd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_sigchld_pipe[0] >= 0) {
            chld_idx = nfds;
            pfds[nfds].fd = g_sigchld_pipe[0];
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_music_in_fd >= 0) {
            in_idx = nfds;
            pfds[nfds].fd = g_music_in_fd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }
        if (g_books_in_fd >= 0) {
            bin_idx = nfds;
            pfds[nfds].fd = g_books_in_fd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }

        int vault_idx = nfds;
        pfds[nfds++] = (struct pollfd){ .fd = vault_in_fd, .events = POLLIN };

        /* A reattached supervisor sends SIGCHLD to init, not this process. */
        int poll_ms = (chld_idx < 0 || (g_kn_adopted && g_kn_dl.pid > 0)) ? 1000 : 30000;
        if (g_music_rescan_at > 0) {
            time_t rem = g_music_rescan_at - time(NULL);
            int dms = (rem <= 0) ? 50 : (int)(rem * 1000);
            if (poll_ms < 0 || dms < poll_ms) poll_ms = dms;
        }
        if (g_books_rescan_at > 0) {
            time_t rem = g_books_rescan_at - time(NULL);
            int dms = (rem <= 0) ? 50 : (int)(rem * 1000);
            if (poll_ms < 0 || dms < poll_ms) poll_ms = dms;
        }
        if (g_music_enrich_resume_at > 0) {
            time_t rem = g_music_enrich_resume_at - time(NULL);
            int dms = (rem <= 0) ? 50 : (int)(rem * 1000);
            if (poll_ms < 0 || dms < poll_ms) poll_ms = dms;
        }
        if (g_lb_retry_at > 0) {
            time_t rem = g_lb_retry_at - time(NULL);
            int dms = (rem <= 0) ? 50 : (int)(rem * 1000);
            if (poll_ms < 0 || dms < poll_ms) poll_ms = dms;
        }
        /* Pooled client connections (keep-alive idle, preconnected, awaiting TLS ClientHello) */
        int pool_base = nfds, pool_cnt = g_pool_n;
        {
            int64_t now_ms = mono_now_ms();
            for (int i = 0; i < pool_cnt; i++) {
                pfds[nfds].fd = g_pool[i].fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                nfds++;
                int64_t dms = g_pool[i].deadline_ms - now_ms;
                if (dms < 0) dms = 0;
                if (poll_ms < 0 || dms < poll_ms) poll_ms = (int)dms;
            }
        }
        int rc = poll(pfds, (nfds_t)nfds, poll_ms);
        if (!g_running) break;
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pfds[vault_idx].revents & POLLIN) vault_drain();
        /* Expire stale pooled sockets and pick one ready connection (round-robin) */
        if (pool_cnt > 0) {
            int64_t now_ms = mono_now_ms();
            int pick_fd = -1;
            for (int k = 0; k < pool_cnt; k++) {
                int i = (g_pool_rr + k) % pool_cnt;
                short re = pfds[pool_base + i].revents;
                if ((re & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) && pick_fd < 0) {
                    pick_fd = pfds[pool_base + i].fd;
                    g_pool_rr = i + 1;
                }
            }
            /* Close expired entries with no pending data (descending: swap-removal keeps lower indices aligned with pfds) */
            for (int i = pool_cnt - 1; i >= 0; i--) {
                if (pfds[pool_base + i].revents != 0) continue;
                if (g_pool[i].deadline_ms <= now_ms) {
                    pooled_conn_t c = g_pool[i];
                    pool_remove_at(i);
                    pool_conn_close(&c, false);
                }
            }
            if (pick_fd >= 0) {
                for (int i = 0; i < g_pool_n; i++) {
                    if (g_pool[i].fd != pick_fd) continue;
                    pooled_conn_t c = g_pool[i];
                    pool_remove_at(i);
                    short re = 0;
                    for (int k = 0; k < pool_cnt; k++)
                        if (pfds[pool_base + k].fd == pick_fd) { re = pfds[pool_base + k].revents; break; }
                    if ((re & (POLLERR | POLLNVAL)) || ((re & POLLHUP) && !(re & POLLIN))) {
                        pool_conn_close(&c, false);
                    } else {
                        pool_serve(c);
                    }
                    break;
                }
            }
        }
        if (rc == 0) continue;
        if (chld_idx >= 0 && (pfds[chld_idx].revents & POLLIN)) {
            char drain[64];
            while (read(g_sigchld_pipe[0], drain, sizeof(drain)) > 0) {}
        }
        if (in_idx >= 0 && (pfds[in_idx].revents & POLLIN)) {
            music_watch_drain();
        }
        if (bin_idx >= 0 && (pfds[bin_idx].revents & POLLIN)) {
            books_watch_drain();
        }

        if (ctl_idx >= 0 && (pfds[ctl_idx].revents & POLLIN)) {
            int cfd = accept(g_ctl_sfd, NULL, NULL);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                handle_ctl_connection(cfd);
            }
        }
        if (ts_tun_idx >= 0 && (pfds[ts_tun_idx].revents & POLLIN)) {
            int cfd = accept(g_ts_tunnel_sfd, NULL, NULL);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                pooled_conn_t c;
                memset(&c, 0, sizeof(c));
                c.fd = cfd;
                c.is_tls = false;
                c.is_tunnel = true;
                c.tunnel_kind = TUNNEL_TAILSCALE;
                c.ready = true;
                c.peer_ip = htonl(INADDR_LOOPBACK);
                c.last_ms = mono_now_ms();
                c.deadline_ms = c.last_ms + CONN_HANDSHAKE_MS;
                pool_add(&c);
            }
        }
        if (cf_tun_idx >= 0 && (pfds[cf_tun_idx].revents & POLLIN)) {
            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            memset(&peer, 0, sizeof(peer));
            int cfd = accept(g_cf_tunnel_sfd, (struct sockaddr *)&peer, &plen);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                pooled_conn_t c;
                memset(&c, 0, sizeof(c));
                c.fd = cfd;
                c.is_tls = false;
                c.is_tunnel = true;
                c.tunnel_kind = TUNNEL_CLOUDFLARE;
                c.ready = true;
                c.peer_ip = peer.sin_addr.s_addr;
                c.last_ms = mono_now_ms();
                c.deadline_ms = c.last_ms + CONN_HANDSHAKE_MS;
                pool_add(&c);
            }
        }
        if (pfds[0].revents & POLLIN) {
            struct sockaddr_in peer;
            socklen_t plen = sizeof(peer);
            memset(&peer, 0, sizeof(peer));
            int cfd = accept(http_sfd, (struct sockaddr *)&peer, &plen);
            if (cfd >= 0) {
                (void)fcntl(cfd, F_SETFD, FD_CLOEXEC);
                pooled_conn_t c;
                memset(&c, 0, sizeof(c));
                c.fd = cfd;
                c.is_tls = false;
                c.ready = true;
                c.peer_ip = peer.sin_addr.s_addr;
                if (port == 80 && !g_no_auth && c.peer_ip == htonl(INADDR_LOOPBACK) &&
                    is_pidfile_alive("/run/korra-tailscaled.pid")) {
                    c.is_tunnel = true;
                    c.is_ts_loopback = true;
                    c.tunnel_kind = TUNNEL_TAILSCALE;
                }
                c.last_ms = mono_now_ms();
                c.deadline_ms = c.last_ms + CONN_HANDSHAKE_MS;
                pool_add(&c);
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
                int one = 1;
                (void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
                setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                gnutls_session_t tls = NULL;
                if (gnutls_init(&tls, GNUTLS_SERVER) == GNUTLS_E_SUCCESS) {
                    gnutls_priority_set(tls, g_tls_prio);
                    gnutls_credentials_set(tls, GNUTLS_CRD_CERTIFICATE, g_tls_cred);
                    if (g_tls_ticket_ok) (void)gnutls_session_ticket_enable_server(tls, &g_tls_ticket_key);
                    gnutls_transport_set_int(tls, cfd);
                    /* Handshake runs only once the ClientHello is readable (never blocks on idle preconnects) */
                    pooled_conn_t c;
                    memset(&c, 0, sizeof(c));
                    c.fd = cfd;
                    c.is_tls = true;
                    c.ready = false;
                    c.tls = tls;
                    c.peer_ip = peer.sin_addr.s_addr;
                    if (port == 80 && !g_no_auth && c.peer_ip == htonl(INADDR_LOOPBACK) &&
                        is_pidfile_alive("/run/korra-tailscaled.pid")) {
                        c.is_tunnel = true;
                        c.is_ts_loopback = true;
                        c.tunnel_kind = TUNNEL_TAILSCALE;
                    }
                    c.last_ms = mono_now_ms();
                    c.deadline_ms = c.last_ms + CONN_HANDSHAKE_MS;
                    pool_add(&c);
                } else {
                    close(cfd);
                }
            }
        }
#endif
    }
    pool_close_all();
    video_kill_all();
    books_watch_free();
    music_watch_free();
    /* The transfer supervisor survives webd. The active row is already durable. */
    korra_knowledge_zim_cache_clear();
    korra_photos_close_cache();
    (void)korra_subsonic_reap_idle(0);
    if (tls_sfd >= 0) close(tls_sfd);
    close(http_sfd);
    remote_close_listeners();
    if (g_ts_tunnel_sock[0]) unlink(g_ts_tunnel_sock);
    if (g_ctl_sock[0]) unlink(g_ctl_sock);
#ifdef KORRA_TLS
    if (g_tls_ready) tls_cleanup();
#endif
    return 0;
}
