/*
 * debrid_http.c — Native C HTTP/HTTPS client using GnuTLS (TLS 1.2/1.3)
 *
 * - Zero external binaries (no curl/openssl required)
 * - Strict TLS certificate validation against /etc/ssl/certs/ca-certificates.crt
 *   or system trust store, with SNI
 * - Supports HTTP/1.1 GET/POST/PUT, multipart/form-data, chunked transfer encoding,
 *   3xx redirects (stripping Authorization across hosts), and Range resume streaming
 */

#define _GNU_SOURCE
#include "debrid_http.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/falloc.h>
#ifdef KORRA_TLS
#include <gnutls/gnutls.h>
#include <gnutls/x509.h>
#endif
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef KORRA_TLS
static pthread_mutex_t g_tls_mu = PTHREAD_MUTEX_INITIALIZER;
static gnutls_certificate_credentials_t g_tls_cred = NULL;
static gnutls_priority_t g_tls_prio = NULL;
static bool g_tls_inited = false;

typedef struct {
    char           host[256];
    uint16_t       port;
    gnutls_datum_t data;
    time_t         saved_at;
} tls_sess_slot_t;

#define TLS_SESS_SLOTS 8
static tls_sess_slot_t g_tls_sess[TLS_SESS_SLOTS];
static int g_tls_sess_next = 0;

static void tls_sess_load(gnutls_session_t tls, const char *host, uint16_t port) {
    time_t now = time(NULL);
    pthread_mutex_lock(&g_tls_mu);
    for (int i = 0; i < TLS_SESS_SLOTS; i++) {
        tls_sess_slot_t *s = &g_tls_sess[i];
        if (s->data.data && s->port == port && (now - s->saved_at) <= 600 &&
            strcasecmp(s->host, host) == 0) {
            (void)gnutls_session_set_data(tls, s->data.data, s->data.size);
            break;
        }
    }
    pthread_mutex_unlock(&g_tls_mu);
}

static void tls_sess_store(gnutls_session_t tls, const char *host, uint16_t port) {
    if (!host || !host[0]) return;
    gnutls_datum_t d = { NULL, 0 };
    if (gnutls_session_get_data2(tls, &d) != GNUTLS_E_SUCCESS || !d.data || d.size == 0) return;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_tls_mu);
    int slot = -1;
    for (int i = 0; i < TLS_SESS_SLOTS; i++) {
        if (!g_tls_sess[i].data.data ||
            (g_tls_sess[i].port == port && strcasecmp(g_tls_sess[i].host, host) == 0)) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = g_tls_sess_next % TLS_SESS_SLOTS;
        g_tls_sess_next = (g_tls_sess_next + 1) % TLS_SESS_SLOTS;
    }
    if (g_tls_sess[slot].data.data) gnutls_free(g_tls_sess[slot].data.data);
    snprintf(g_tls_sess[slot].host, sizeof(g_tls_sess[slot].host), "%s", host);
    g_tls_sess[slot].port = port;
    g_tls_sess[slot].data = d;
    g_tls_sess[slot].saved_at = now;
    pthread_mutex_unlock(&g_tls_mu);
}

bool dhttp_global_init(void) {
    pthread_mutex_lock(&g_tls_mu);
    if (g_tls_inited) { pthread_mutex_unlock(&g_tls_mu); return true; }
    if (gnutls_global_init() != GNUTLS_E_SUCCESS) { pthread_mutex_unlock(&g_tls_mu); return false; }
    if (gnutls_certificate_allocate_credentials(&g_tls_cred) != GNUTLS_E_SUCCESS) {
        gnutls_global_deinit();
        pthread_mutex_unlock(&g_tls_mu);
        return false;
    }
    int n = 0;
    if (access("/etc/ssl/certs/ca-certificates.crt", R_OK) == 0) {
        n = gnutls_certificate_set_x509_trust_file(g_tls_cred, "/etc/ssl/certs/ca-certificates.crt", GNUTLS_X509_FMT_PEM);
    }
    if (n <= 0) {
        (void)gnutls_certificate_set_x509_system_trust(g_tls_cred);
    }
    /* Prefer ChaCha20-Poly1305 on ARMv7 Cortex-A7 (no ARMv8 AES instructions -> faster TLS & lower CPU) */
    if (gnutls_priority_init(&g_tls_prio,
            "NORMAL:-VERS-ALL:+VERS-TLS1.3:+VERS-TLS1.2:-CIPHER-ALL:+CHACHA20-POLY1305:+AES-128-GCM:+AES-256-GCM:+AES-128-CBC:+AES-256-CBC",
            NULL) != GNUTLS_E_SUCCESS) {
        g_tls_prio = NULL;
    }
    g_tls_inited = true;
    pthread_mutex_unlock(&g_tls_mu);
    return true;
}

void dhttp_global_cleanup(void) {
    pthread_mutex_lock(&g_tls_mu);
    if (!g_tls_inited) { pthread_mutex_unlock(&g_tls_mu); return; }
    for (int i = 0; i < TLS_SESS_SLOTS; i++) {
        if (g_tls_sess[i].data.data) gnutls_free(g_tls_sess[i].data.data);
        memset(&g_tls_sess[i], 0, sizeof(g_tls_sess[i]));
    }
    if (g_tls_prio) { gnutls_priority_deinit(g_tls_prio); g_tls_prio = NULL; }
    if (g_tls_cred) { gnutls_certificate_free_credentials(g_tls_cred); g_tls_cred = NULL; }
    gnutls_global_deinit();
    g_tls_inited = false;
    pthread_mutex_unlock(&g_tls_mu);
}
#else
bool dhttp_global_init(void) { return true; }
void dhttp_global_cleanup(void) {}
#endif

void dhttp_resp_free(dhttp_resp_t *r) {
    if (!r) return;
    free(r->body);
    memset(r, 0, sizeof(*r));
}

void dhttp_url_encode(const char *in, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && w + 4 < osz; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[w++] = (char)*p;
        } else {
            out[w++] = '%';
            out[w++] = hex[*p >> 4];
            out[w++] = hex[*p & 0x0F];
        }
    }
    if (osz) out[w] = '\0';
}

typedef struct {
    bool     is_https;
    char     host[256];
    uint16_t port;
    char     path[1024];
} parsed_url_t;

static bool parse_url(const char *url, parsed_url_t *u) {
    memset(u, 0, sizeof(*u));
    const char *p = url;
    if (strncasecmp(p, "https://", 8) == 0) {
        u->is_https = true;
        u->port = 443;
        p += 8;
    } else if (strncasecmp(p, "http://", 7) == 0) {
        u->is_https = false;
        u->port = 80;
        p += 7;
    } else {
        return false;
    }
    const char *slash = strchr(p, '/');
    const char *host_end = slash ? slash : (p + strlen(p));
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    if (colon) {
        size_t hl = (size_t)(colon - p);
        if (hl == 0 || hl >= sizeof(u->host)) return false;
        memcpy(u->host, p, hl); u->host[hl] = '\0';
        int prt = atoi(colon + 1);
        if (prt <= 0 || prt > 65535) return false;
        u->port = (uint16_t)prt;
    } else {
        size_t hl = (size_t)(host_end - p);
        if (hl == 0 || hl >= sizeof(u->host)) return false;
        memcpy(u->host, p, hl); u->host[hl] = '\0';
    }
    snprintf(u->path, sizeof(u->path), "%s", slash ? slash : "/");
    return true;
}

typedef struct {
    int              fd;
    bool             is_tls;
#ifdef KORRA_TLS
    gnutls_session_t tls;
    char             host[256];
    uint16_t         port;
#endif
} conn_t;

static void conn_close(conn_t *c) {
#ifdef KORRA_TLS
    if (c->is_tls && c->tls) {
        if (c->host[0]) tls_sess_store(c->tls, c->host, c->port);
        (void)gnutls_bye(c->tls, GNUTLS_SHUT_WR);
        gnutls_deinit(c->tls);
        c->tls = NULL;
    }
#endif
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
    c->is_tls = false;
}

static bool g_dhttp_strict_ssrf = false;

void dhttp_set_strict_ssrf(bool enable) {
    g_dhttp_strict_ssrf = enable;
}

typedef enum {
    IP_CLS_PUBLIC = 0,
    IP_CLS_PRIVATE_LAN = 1,
    IP_CLS_BLOCKED_ALWAYS = 2
} ip_cls_t;

static ip_cls_t classify_ipv4_host(uint32_t h) {
    if ((h >> 24) == 0 || (h >> 24) == 127) return IP_CLS_BLOCKED_ALWAYS;          /* 0.0.0.0/8, 127.0.0.0/8 */
    if ((h & 0xFFFF0000U) == 0xA9FE0000U) return IP_CLS_BLOCKED_ALWAYS;            /* 169.254.0.0/16 */
    if ((h & 0xF0000000U) >= 0xE0000000U) return IP_CLS_BLOCKED_ALWAYS;            /* 224.0.0.0/4 + reserved */
    if ((h >> 24) == 10) return IP_CLS_PRIVATE_LAN;                                /* 10.0.0.0/8 */
    if ((h & 0xFFF00000U) == 0xAC100000U) return IP_CLS_PRIVATE_LAN;               /* 172.16.0.0/12 */
    if ((h & 0xFFFF0000U) == 0xC0A80000U) return IP_CLS_PRIVATE_LAN;               /* 192.168.0.0/16 */
    if ((h & 0xFFC00000U) == 0x64400000U) return IP_CLS_PRIVATE_LAN;               /* 100.64.0.0/10 */
    return IP_CLS_PUBLIC;
}

static ip_cls_t classify_sockaddr_ip(const struct sockaddr *sa) {
    if (!sa) return IP_CLS_BLOCKED_ALWAYS;
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *s4 = (const struct sockaddr_in *)sa;
        return classify_ipv4_host(ntohl(s4->sin_addr.s_addr));
    }
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
        const uint8_t *b = s6->sin6_addr.s6_addr;
        bool all_zero = true;
        for (int i = 0; i < 15; i++) if (b[i] != 0) { all_zero = false; break; }
        if (all_zero && (b[15] == 0 || b[15] == 1)) return IP_CLS_BLOCKED_ALWAYS;  /* ::, ::1 */
        /* ::ffff:a.b.c.d IPv4-mapped IPv6 */
        bool v4_mapped = true;
        for (int i = 0; i < 10; i++) if (b[i] != 0) { v4_mapped = false; break; }
        if (v4_mapped && b[10] == 0xFF && b[11] == 0xFF) {
            uint32_t h = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) | ((uint32_t)b[14] << 8) | b[15];
            return classify_ipv4_host(h);
        }
        if (b[0] == 0xFF) return IP_CLS_BLOCKED_ALWAYS;                            /* ff00::/8 multicast */
        if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return IP_CLS_BLOCKED_ALWAYS;   /* fe80::/10 link-local */
        if ((b[0] & 0xFE) == 0xFC) return IP_CLS_PRIVATE_LAN;                      /* fc00::/7 ULA */
        return IP_CLS_PUBLIC;
    }
    return IP_CLS_BLOCKED_ALWAYS;
}

static bool conn_open_ex(const parsed_url_t *u, int timeout_sec,
                         bool disallow_private_redirect, bool *connected_public_out,
                         conn_t *c, char *err, size_t esz) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    if (connected_public_out) *connected_public_out = false;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_ADDRCONFIG;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%u", u->port);
    int fd = -1;
    bool tried_v4 = false;
    bool blocked_ssrf = false;
    /* A broken dual-stack reply can leave only AAAA on link-local-only Wi-Fi. */
resolve:
    res = NULL;
    int gai = getaddrinfo(u->host, pstr, &hints, &res);
    if (gai || !res) {
        if (hints.ai_family == AF_UNSPEC && (gai == EAI_AGAIN || gai == EAI_FAIL)) {
            hints.ai_family = AF_INET;
            goto resolve;
        }
        snprintf(err, esz, "dns_failed");
        return false;
    }
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family == AF_INET) tried_v4 = true;
        ip_cls_t cls = classify_sockaddr_ip(ai->ai_addr);
        if (disallow_private_redirect && cls != IP_CLS_PUBLIC) {
            blocked_ssrf = true;
            continue;
        }
        if (g_dhttp_strict_ssrf && cls == IP_CLS_BLOCKED_ALWAYS) {
            blocked_ssrf = true;
            continue;
        }
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { .tv_sec = timeout_sec, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        /* Leave SO_RCVBUF unset so Linux TCP dynamic autotuning scales cleanly up to tcp_rmem max (4 MiB) */
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            if (connected_public_out && cls == IP_CLS_PUBLIC) *connected_public_out = true;
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0 && blocked_ssrf) {
        snprintf(err, esz, disallow_private_redirect ? "ssrf_redirect_blocked" : "ssrf_blocked");
        return false;
    }
    if (fd < 0 && !tried_v4 && hints.ai_family == AF_UNSPEC && !strchr(u->host, ':')) {
        hints.ai_family = AF_INET;
        goto resolve;
    }
    if (fd < 0) {
        snprintf(err, esz, "connect_failed");
        return false;
    }
    c->fd = fd;
    if (u->is_https) {
#ifdef KORRA_TLS
        /* If device RTC is unset (e.g. cold boot before background sync), sync clock at most once per 300s */
        if (time(NULL) < 1735689600) {
            static pthread_mutex_t s_ts_mu = PTHREAD_MUTEX_INITIALIZER;
            static time_t s_last_ts_mono = 0;
            struct timespec ts_m = {0, 0};
            (void)clock_gettime(CLOCK_MONOTONIC, &ts_m);
            pthread_mutex_lock(&s_ts_mu);
            bool do_sync = (time(NULL) < 1735689600) &&
                           (s_last_ts_mono == 0 || ts_m.tv_sec - s_last_ts_mono >= 300) &&
                           access("/usr/sbin/korra-timesync", X_OK) == 0;
            if (do_sync) {
                s_last_ts_mono = ts_m.tv_sec ? ts_m.tv_sec : 1;
                pid_t pid = fork();
                if (pid == 0) {
                    execl("/usr/sbin/korra-timesync", "korra-timesync", (char *)NULL);
                    _exit(127);
                } else if (pid > 0) {
                    (void)waitpid(pid, NULL, 0);
                }
            }
            pthread_mutex_unlock(&s_ts_mu);
        }
        if (!g_tls_inited && !dhttp_global_init()) {
            conn_close(c);
            snprintf(err, esz, "tls_init_failed");
            return false;
        }
        if (gnutls_init(&c->tls, GNUTLS_CLIENT) != GNUTLS_E_SUCCESS) {
            conn_close(c);
            snprintf(err, esz, "tls_init_failed");
            return false;
        }
        c->is_tls = true;
        if (g_tls_prio) gnutls_priority_set(c->tls, g_tls_prio);
        else gnutls_set_default_priority(c->tls);
        gnutls_credentials_set(c->tls, GNUTLS_CRD_CERTIFICATE, g_tls_cred);
        gnutls_server_name_set(c->tls, GNUTLS_NAME_DNS, u->host, strlen(u->host));
        gnutls_session_set_verify_cert(c->tls, u->host, 0);
        tls_sess_load(c->tls, u->host, u->port);
        gnutls_transport_set_int(c->tls, fd);
        gnutls_handshake_set_timeout(c->tls, (unsigned int)(timeout_sec * 1000));
        int rc;
        do {
            rc = gnutls_handshake(c->tls);
        } while (rc < 0 && gnutls_error_is_fatal(rc) == 0);
        if (rc < 0) {
            snprintf(err, esz, "tls_handshake: %.96s", gnutls_strerror(rc));
            conn_close(c);
            return false;
        }
        snprintf(c->host, sizeof(c->host), "%s", u->host);
        c->port = u->port;
        tls_sess_store(c->tls, u->host, u->port);
#else
        conn_close(c);
        snprintf(err, esz, "tls_not_compiled");
        return false;
#endif
    }
    return true;
}

static __attribute__((unused)) bool conn_open(const parsed_url_t *u, int timeout_sec, conn_t *c, char *err, size_t esz) {
    return conn_open_ex(u, timeout_sec, false, NULL, c, err, esz);
}

static ssize_t conn_write_all(conn_t *c, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n;
#ifdef KORRA_TLS
        if (c->is_tls) {
            n = gnutls_record_send(c->tls, p + sent, len - sent);
            if (n == GNUTLS_E_INTERRUPTED || n == GNUTLS_E_AGAIN) continue;
        } else
#endif
        {
            n = write(c->fd, p + sent, len - sent);
            if (n < 0 && errno == EINTR) continue;
        }
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return (ssize_t)sent;
}

static ssize_t conn_read(conn_t *c, void *buf, size_t len) {
    for (;;) {
        ssize_t n;
#ifdef KORRA_TLS
        if (c->is_tls) {
            n = gnutls_record_recv(c->tls, buf, len);
            if (n == GNUTLS_E_INTERRUPTED || n == GNUTLS_E_AGAIN) continue;
            if (n == GNUTLS_E_REHANDSHAKE) continue;
            if (n < 0) return -1;
            return n;
        } else
#endif
        {
            n = read(c->fd, buf, len);
            if (n < 0 && errno == EINTR) continue;
            return n;
        }
    }
}

static void extract_hdr(const char *hdrs, const char *name, char *out, size_t osz) {
    out[0] = '\0';
    char pat[80];
    snprintf(pat, sizeof(pat), "\r\n%s:", name);
    const char *p = strcasestr(hdrs, pat);
    if (!p) return;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t') p++;
    const char *eol = strstr(p, "\r\n");
    size_t n = eol ? (size_t)(eol - p) : strlen(p);
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
    if (n >= osz) n = osz - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static bool decode_chunked(const uint8_t *in, size_t ilen, char **out, size_t *olen) {
    char *dst = malloc(ilen + 1);
    if (!dst) return false;
    size_t pos = 0, w = 0;
    while (pos < ilen) {
        const uint8_t *eol = memmem(in + pos, ilen - pos, "\r\n", 2);
        if (!eol) break;
        char hbuf[32];
        size_t hl = (size_t)(eol - (in + pos));
        if (hl >= sizeof(hbuf)) hl = sizeof(hbuf) - 1;
        memcpy(hbuf, in + pos, hl);
        hbuf[hl] = '\0';
        size_t chunk_sz = (size_t)strtoull(hbuf, NULL, 16);
        pos = (size_t)((eol - in) + 2);
        if (chunk_sz == 0) break;
        if (pos + chunk_sz > ilen) chunk_sz = ilen - pos;
        memcpy(dst + w, in + pos, chunk_sz);
        w += chunk_sz;
        pos += chunk_sz;
        if (pos + 2 <= ilen && in[pos] == '\r' && in[pos + 1] == '\n') pos += 2;
    }
    dst[w] = '\0';
    *out = dst;
    *olen = w;
    return true;
}

static void resolve_redirect_url(const parsed_url_t *base, const char *loc, char *out, size_t osz) {
    if (strncasecmp(loc, "http://", 7) == 0 || strncasecmp(loc, "https://", 8) == 0) {
        snprintf(out, osz, "%s", loc);
    } else if (loc[0] == '/') {
        snprintf(out, osz, "%s://%s:%u%s", base->is_https ? "https" : "http", base->host, base->port, loc);
    } else {
        snprintf(out, osz, "%s://%s:%u/%s", base->is_https ? "https" : "http", base->host, base->port, loc);
    }
}

bool dhttp_request(const char *method, const char *url,
                   const char *extra_headers,
                   const char *content_type,
                   const void *body, size_t body_len,
                   size_t max_resp_bytes,
                   dhttp_resp_t *out) {
    memset(out, 0, sizeof(*out));
    char cur_url[1024];
    snprintf(cur_url, sizeof(cur_url), "%s", url);
    char cur_method[16];
    snprintf(cur_method, sizeof(cur_method), "%s", method);
    bool keep_auth = true;
    const void *cur_body = body;
    size_t cur_blen = body_len;

    for (int hop = 0; hop < 6; hop++) {
        parsed_url_t u;
        if (!parse_url(cur_url, &u)) {
            snprintf(out->error, sizeof(out->error), "bad_url");
            return false;
        }
        conn_t c;
        static __thread bool s_req_saw_public = false;
        if (hop == 0) s_req_saw_public = false;
        bool hop_public = false;
        if (!conn_open_ex(&u, 25, hop > 0 && s_req_saw_public, &hop_public, &c, out->error, sizeof(out->error))) return false;
        if (hop_public) s_req_saw_public = true;

        char host_hdr[300];
        if ((u.is_https && u.port == 443) || (!u.is_https && u.port == 80)) {
            snprintf(host_hdr, sizeof(host_hdr), "%s", u.host);
        } else {
            snprintf(host_hdr, sizeof(host_hdr), "%s:%u", u.host, u.port);
        }
        char req_hdr[2048];
        int hlen = snprintf(req_hdr, sizeof(req_hdr),
            "%s %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: KorraOS-Debrid/1.0\r\n"
            "Accept: application/json, */*\r\n"
            "Connection: close\r\n"
            "%s%s%s"
            "%s"
            "%s",
            cur_method, u.path,
            host_hdr,
            (content_type && content_type[0] && cur_blen > 0) ? "Content-Type: " : "",
            (content_type && content_type[0] && cur_blen > 0) ? content_type : "",
            (content_type && content_type[0] && cur_blen > 0) ? "\r\n" : "",
            (keep_auth && extra_headers) ? extra_headers : "",
            (cur_blen > 0) ? "" : "\r\n");
        if (cur_blen > 0 && hlen > 0 && (size_t)hlen + 64 < sizeof(req_hdr)) {
            hlen += snprintf(req_hdr + hlen, sizeof(req_hdr) - (size_t)hlen,
                             "Content-Length: %zu\r\n\r\n", cur_blen);
        }
        if (hlen <= 0 || conn_write_all(&c, req_hdr, (size_t)hlen) < 0 ||
            (cur_blen > 0 && conn_write_all(&c, cur_body, cur_blen) < 0)) {
            conn_close(&c);
            snprintf(out->error, sizeof(out->error), "write_failed");
            return false;
        }

        size_t cap = 16384, got = 0;
        uint8_t *raw = malloc(cap);
        if (!raw) { conn_close(&c); snprintf(out->error, sizeof(out->error), "oom"); return false; }
        size_t hard_lim = max_resp_bytes + 16384;
        for (;;) {
            if (got + 4096 > cap) {
                if (cap >= hard_lim) break;
                size_t nc = cap * 2;
                if (nc > hard_lim) nc = hard_lim;
                uint8_t *nr = realloc(raw, nc);
                if (!nr) break;
                raw = nr; cap = nc;
            }
            ssize_t n = conn_read(&c, raw + got, cap - got - 1);
            if (n <= 0) break;
            got += (size_t)n;
        }
        conn_close(&c);
        raw[got] = '\0';

        uint8_t *sep = memmem(raw, got, "\r\n\r\n", 4);
        if (!sep) {
            free(raw);
            snprintf(out->error, sizeof(out->error), "bad_http_response");
            return false;
        }
        *sep = '\0';
        const char *rhdrs = (const char *)raw;
        int code = 0;
        (void)sscanf(rhdrs, "HTTP/%*d.%*d %d", &code);
        out->status = code;
        extract_hdr(rhdrs, "Location", out->location, sizeof(out->location));
        extract_hdr(rhdrs, "Content-Disposition", out->content_disp, sizeof(out->content_disp));
        char te[64];
        extract_hdr(rhdrs, "Transfer-Encoding", te, sizeof(te));
        bool is_chunked = (strcasestr(te, "chunked") != NULL);

        if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) && out->location[0]) {
            char next_url[1024];
            resolve_redirect_url(&u, out->location, next_url, sizeof(next_url));
            parsed_url_t u2;
            if (!parse_url(next_url, &u2) ||
                strcasecmp(u2.host, u.host) != 0 ||
                u2.is_https != u.is_https ||
                u2.port != u.port) {
                keep_auth = false;
            }
            snprintf(cur_url, sizeof(cur_url), "%s", next_url);
            if (code == 303 || (code != 307 && code != 308 && strcmp(cur_method, "GET") != 0)) {
                snprintf(cur_method, sizeof(cur_method), "GET");
                cur_body = NULL;
                cur_blen = 0;
            }
            free(raw);
            continue;
        }

        uint8_t *bstart = sep + 4;
        size_t blen = got - (size_t)(bstart - raw);
        if (is_chunked) {
            if (!decode_chunked(bstart, blen, &out->body, &out->body_len)) {
                free(raw);
                snprintf(out->error, sizeof(out->error), "chunk_decode_failed");
                return false;
            }
        } else {
            out->body = malloc(blen + 1);
            if (!out->body) { free(raw); snprintf(out->error, sizeof(out->error), "oom"); return false; }
            memcpy(out->body, bstart, blen);
            out->body[blen] = '\0';
            out->body_len = blen;
        }
        free(raw);
        return true;
    }
    snprintf(out->error, sizeof(out->error), "too_many_redirects");
    return false;
}

static void sanitize_multipart_token(const char *in, const char *def_val, char *out, size_t osz) {
    if (!osz) return;
    size_t w = 0;
    const char *src = (in && in[0]) ? in : def_val;
    for (const unsigned char *p = (const unsigned char *)src; p && *p && w + 1 < osz; p++) {
        if (*p < 0x20 || *p == 0x7F || *p == '"' || *p == '\\') out[w++] = '_';
        else out[w++] = (char)*p;
    }
    out[w] = '\0';
    if (!out[0] && def_val) snprintf(out, osz, "%s", def_val);
}

uint8_t *dhttp_build_multipart(const char *boundary,
                               const dhttp_form_field_t *fields, size_t nfields,
                               const char *file_field, const char *filename,
                               const uint8_t *file_data, size_t file_len,
                               size_t *out_len) {
    *out_len = 0;
    size_t est = 1024 + file_len;
    for (size_t i = 0; i < nfields; i++) {
        est += strlen(fields[i].name) + strlen(fields[i].value) + 128;
    }
    uint8_t *buf = malloc(est);
    if (!buf) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < nfields; i++) {
        char sname[128];
        sanitize_multipart_token(fields[i].name, "field", sname, sizeof(sname));
        int n = snprintf((char *)buf + pos, est - pos,
            "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n",
            boundary, sname, fields[i].value);
        if (n <= 0 || pos + (size_t)n >= est) { free(buf); return NULL; }
        pos += (size_t)n;
    }
    if (file_field && file_data && file_len > 0) {
        char sfield[128], sfn[256];
        sanitize_multipart_token(file_field, "file", sfield, sizeof(sfield));
        sanitize_multipart_token(filename, "upload.bin", sfn, sizeof(sfn));
        int n = snprintf((char *)buf + pos, est - pos,
            "--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n",
            boundary, sfield, sfn);
        if (n <= 0 || pos + (size_t)n + file_len + 64 >= est) { free(buf); return NULL; }
        pos += (size_t)n;
        memcpy(buf + pos, file_data, file_len);
        pos += file_len;
        memcpy(buf + pos, "\r\n", 2);
        pos += 2;
    }
    int tail = snprintf((char *)buf + pos, est - pos, "--%s--\r\n", boundary);
    if (tail <= 0 || pos + (size_t)tail >= est) { free(buf); return NULL; }
    pos += (size_t)tail;
    *out_len = pos;
    return buf;
}

static void parse_cd_filename(const char *cd, char *out, size_t osz) {
    if (!cd || !cd[0] || !out || osz == 0) return;
    const char *p = strcasestr(cd, "filename=");
    if (!p) return;
    p += 9;
    while (*p == ' ' || *p == '"') p++;
    size_t w = 0;
    while (*p && *p != '"' && *p != ';' && w + 1 < osz) {
        if (*p != '/' && *p != '\\') out[w++] = *p;
        p++;
    }
    out[w] = '\0';
}

bool dhttp_download_file(const char *url, const char *extra_headers,
                         const char *part_path,
                         dhttp_prog_cb prog_cb, void *prog_ctx,
                         char *out_filename, size_t fn_sz,
                         char *err_out, size_t err_sz) {
    if (out_filename && fn_sz) out_filename[0] = '\0';
    if (err_out && err_sz) err_out[0] = '\0';

    char cur_url[1024];
    snprintf(cur_url, sizeof(cur_url), "%s", url);
    bool keep_auth = true;

    struct stat st;
    uint64_t existing = 0;
    if (stat(part_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        existing = (uint64_t)st.st_size;
    }

    for (int hop = 0; hop < 8; hop++) {
        parsed_url_t u;
        if (!parse_url(cur_url, &u)) {
            snprintf(err_out, err_sz, "bad_url");
            return false;
        }
        conn_t c;
        static __thread bool s_dl_saw_public = false;
        if (hop == 0) s_dl_saw_public = false;
        bool hop_public = false;
        if (!conn_open_ex(&u, 30, hop > 0 && s_dl_saw_public, &hop_public, &c, err_out, err_sz)) return false;
        if (hop_public) s_dl_saw_public = true;

        char host_hdr[300];
        if ((u.is_https && u.port == 443) || (!u.is_https && u.port == 80)) {
            snprintf(host_hdr, sizeof(host_hdr), "%s", u.host);
        } else {
            snprintf(host_hdr, sizeof(host_hdr), "%s:%u", u.host, u.port);
        }
        char range_hdr[64] = "";
        if (existing > 0) snprintf(range_hdr, sizeof(range_hdr), "Range: bytes=%llu-\r\n", (unsigned long long)existing);
        char req_hdr[2048];
        int hlen = snprintf(req_hdr, sizeof(req_hdr),
            "GET %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: KorraOS-Debrid/1.0\r\n"
            "Connection: close\r\n"
            "%s%s\r\n",
            u.path, host_hdr,
            (keep_auth && extra_headers) ? extra_headers : "",
            range_hdr);
        if (hlen <= 0 || conn_write_all(&c, req_hdr, (size_t)hlen) < 0) {
            conn_close(&c);
            snprintf(err_out, err_sz, "write_failed");
            return false;
        }

        /* Read response headers */
        uint8_t hbuf[16384];
        size_t hgot = 0;
        uint8_t *sep = NULL;
        while (hgot + 1 < sizeof(hbuf)) {
            ssize_t n = conn_read(&c, hbuf + hgot, sizeof(hbuf) - 1 - hgot);
            if (n <= 0) break;
            hgot += (size_t)n;
            hbuf[hgot] = '\0';
            sep = memmem(hbuf, hgot, "\r\n\r\n", 4);
            if (sep) break;
        }
        if (!sep) {
            conn_close(&c);
            snprintf(err_out, err_sz, "bad_download_headers");
            return false;
        }
        *sep = '\0';
        const char *rhdrs = (const char *)hbuf;
        int code = 0;
        (void)sscanf(rhdrs, "HTTP/%*d.%*d %d", &code);

        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            char loc[1024];
            extract_hdr(rhdrs, "Location", loc, sizeof(loc));
            conn_close(&c);
            if (!loc[0]) { snprintf(err_out, err_sz, "empty_redirect"); return false; }
            char next_url[1024];
            resolve_redirect_url(&u, loc, next_url, sizeof(next_url));
            parsed_url_t u2;
            if (!parse_url(next_url, &u2) ||
                strcasecmp(u2.host, u.host) != 0 ||
                u2.is_https != u.is_https ||
                u2.port != u.port) {
                keep_auth = false;
            }
            snprintf(cur_url, sizeof(cur_url), "%s", next_url);
            continue;
        }

        if (code == 416 && existing > 0) {
            /* Already fully downloaded */
            conn_close(&c);
            return true;
        }
        if (code != 200 && code != 206) {
            conn_close(&c);
            snprintf(err_out, err_sz, "http_%d", code);
            return false;
        }

        char cd[256], cl_s[64];
        extract_hdr(rhdrs, "Content-Disposition", cd, sizeof(cd));
        if (cd[0] && out_filename) parse_cd_filename(cd, out_filename, fn_sz);
        extract_hdr(rhdrs, "Content-Length", cl_s, sizeof(cl_s));
        uint64_t content_len = cl_s[0] ? strtoull(cl_s, NULL, 10) : 0;

        bool append = (code == 206 && existing > 0);
        uint64_t done = append ? existing : 0;
        uint64_t total = content_len ? (done + content_len) : 0;

        int ffd = open(part_path, O_WRONLY | O_CREAT | O_NOFOLLOW | (append ? O_APPEND : O_TRUNC), 0644);
        if (ffd < 0) {
            conn_close(&c);
            snprintf(err_out, err_sz, "open_part_failed");
            return false;
        }
        if (total > 0 && total > done && total <= (uint64_t)0x7fffffffffffffffULL) {
            /* Preallocate EXT4 extents without changing logical st_size (preserves Range resume) */
            (void)fallocate(ffd, FALLOC_FL_KEEP_SIZE, 0, (off_t)total);
        }

        const size_t wbuf_cap = 262144; /* 256 KiB write coalescing buffer */
        const off_t evict_win = 8 * 1024 * 1024; /* 8 MiB sliding writeback + page-cache eviction window */
        uint8_t *wbuf = malloc(wbuf_cap);
        if (!wbuf) { close(ffd); conn_close(&c); snprintf(err_out, err_sz, "oom"); return false; }

        size_t wbuf_len = 0;
        off_t flushed_off = (off_t)done;
        off_t win_start = (off_t)(done & ~(uint64_t)4095);
        off_t prev_start = 0, prev_len = 0;

        uint8_t *init_data = sep + 4;
        size_t init_len = hgot - (size_t)(init_data - hbuf);
        if (init_len > 0) {
            if (init_len > wbuf_cap) init_len = wbuf_cap;
            memcpy(wbuf, init_data, init_len);
            wbuf_len = init_len;
            done += init_len;
        }

        time_t last_tick = time(NULL);
        uint64_t tick_bytes = init_len;
        uint32_t speed = 0;
        bool cancelled = false;
        bool disk_err = false;
        if (prog_cb && !prog_cb(done, total, 0, prog_ctx)) {
            cancelled = true;
        }

        for (; !cancelled;) {
            if (total > 0 && done >= total) break;
            size_t avail = wbuf_cap - wbuf_len;
            if (total > 0 && done < total && (total - done) < (uint64_t)avail) {
                avail = (size_t)(total - done);
            }
            ssize_t n = conn_read(&c, wbuf + wbuf_len, avail);
            if (n < 0) {
                /* Network read error before EOF */
                if (total > 0 && done < total) {
                    snprintf(err_out, err_sz, "network_read_error");
                    disk_err = true;
                }
                break;
            }
            if (n == 0) break;
            wbuf_len += (size_t)n;
            done += (uint64_t)n;
            tick_bytes += (uint64_t)n;

            if (wbuf_len >= wbuf_cap) {
                size_t w = 0;
                while (w < wbuf_len) {
                    ssize_t wn = write(ffd, wbuf + w, wbuf_len - w);
                    if (wn <= 0) { snprintf(err_out, err_sz, "disk_write_failed"); disk_err = true; break; }
                    w += (size_t)wn;
                }
                if (disk_err) break;
                flushed_off += (off_t)wbuf_len;
                wbuf_len = 0;

                if (flushed_off - win_start >= evict_win) {
                    off_t cur_end = flushed_off & ~(off_t)4095;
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

            time_t now = time(NULL);
            if (now > last_tick) {
                speed = (uint32_t)(tick_bytes / (uint64_t)(now - last_tick));
                tick_bytes = 0;
                last_tick = now;
                if (prog_cb && !prog_cb(done, total, speed, prog_ctx)) {
                    cancelled = true;
                    break;
                }
            }
        }

        if (!disk_err && wbuf_len > 0) {
            size_t w = 0;
            while (w < wbuf_len) {
                ssize_t wn = write(ffd, wbuf + w, wbuf_len - w);
                if (wn <= 0) { snprintf(err_out, err_sz, "disk_write_failed"); disk_err = true; break; }
                w += (size_t)wn;
            }
        }

        free(wbuf);
        (void)fsync(ffd);
        (void)posix_fadvise(ffd, 0, 0, POSIX_FADV_DONTNEED);
        close(ffd);
        conn_close(&c);

        if (cancelled) { snprintf(err_out, err_sz, "cancelled"); return false; }
        if (disk_err) return false;
        if (total > 0 && done < total) { snprintf(err_out, err_sz, "truncated_download"); return false; }
        if (prog_cb) (void)prog_cb(done, total ? total : done, speed, prog_ctx);
        return true;
    }
    snprintf(err_out, err_sz, "too_many_redirects");
    return false;
}
