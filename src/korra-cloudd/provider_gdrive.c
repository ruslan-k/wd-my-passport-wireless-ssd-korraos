#define _GNU_SOURCE
#include "cloud_provider.h"
#include "cloud_crypt.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef KORRA_CLOUD_HTTP_FALLBACK
#include <curl/curl.h>
#endif

#define GDRIVE_CHUNK_DEFAULT (2 * 1024 * 1024) /* 2 MiB = 8 * 256 KiB (Google Drive resumable multiple) */
#define GDRIVE_CHUNK_MIN     (256 * 1024)
#define GDRIVE_CHUNK_MAX     (8 * 1024 * 1024)
#define GDRIVE_MAX_RETRIES   5
#define GDRIVE_RESP_MAX      (512 * 1024)
#define GDRIVE_SCOPE         "https://www.googleapis.com/auth/drive.file"
#define GDRIVE_PKCE_REDIR    "http://127.0.0.1:53682/"

static size_t gdrive_chunk_size(void) {
    const char *e = getenv("KORRA_GDRIVE_CHUNK_SIZE");
    if (e && e[0]) {
        unsigned long v = strtoul(e, NULL, 10);
        v = (v / GDRIVE_CHUNK_MIN) * GDRIVE_CHUNK_MIN;
        if (v >= GDRIVE_CHUNK_MIN && v <= GDRIVE_CHUNK_MAX) return (size_t)v;
    }
    return GDRIVE_CHUNK_DEFAULT;
}

static int gdrive_max_retries(void) {
    const char *e = getenv("KORRA_GDRIVE_MAX_RETRIES");
    if (e && e[0]) {
        int v = atoi(e);
        if (v >= 0 && v <= 10) return v;
    }
    return GDRIVE_MAX_RETRIES;
}

static int gdrive_retry_base_ms(void) {
    const char *e = getenv("KORRA_GDRIVE_RETRY_BASE_MS");
    if (e && e[0]) {
        int v = atoi(e);
        if (v >= 10 && v <= 10000) return v;
    }
    return 1500;
}

static bool gdrive_stop_requested(void) {
    const char *sp = getenv("KORRA_CLOUD_STOP");
    if (!sp || !sp[0]) sp = "/run/korra-cloudd.stop";
    return access(sp, F_OK) == 0;
}

/* Exponential backoff sleep; returns false immediately if Stop was requested. */
static bool gdrive_backoff_sleep(int attempt) {
    int shift = attempt > 4 ? 4 : attempt;
    int ms = gdrive_retry_base_ms() << shift;
    if (ms > 30000) ms = 30000;
    while (ms > 0) {
        if (gdrive_stop_requested()) return false;
        int step = ms > 100 ? 100 : ms;
        struct timespec ts = { .tv_sec = step / 1000, .tv_nsec = (long)(step % 1000) * 1000000L };
        if (nanosleep(&ts, NULL) < 0 && errno == EINTR) {
            if (gdrive_stop_requested()) return false;
        }
        ms -= step;
    }
    return !gdrive_stop_requested();
}

static bool http_status_retryable(long status) {
    return status == 408 || status == 429 ||
           status == 500 || status == 502 || status == 503 || status == 504;
}

static const char *gdrive_api_base(void) {
    const char *e = getenv("KORRA_GDRIVE_API_BASE");
    return (e && e[0]) ? e : "https://www.googleapis.com";
}

static const char *google_oauth_base(void) {
    const char *e = getenv("KORRA_GOOGLE_OAUTH_BASE");
    return (e && e[0]) ? e : "https://oauth2.googleapis.com";
}

/* ---- Shared JSON helpers ---- */

size_t cloud_json_escape(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return 0;
    size_t j = 0;
    if (!src) { dst[0] = '\0'; return 0; }
    for (size_t i = 0; src[i] && j + 7 < dst_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"')       { dst[j++] = '\\'; dst[j++] = '"'; }
        else if (c == '\\') { dst[j++] = '\\'; dst[j++] = '\\'; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (c == '\t') { dst[j++] = '\\'; dst[j++] = 't'; }
        else if (c < 0x20)  { j += (size_t)snprintf(dst + j, dst_sz - j, "\\u%04x", c); }
        else                { dst[j++] = (char)c; }
    }
    dst[j] = '\0';
    return j;
}

static const char *json_skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *json_skip_val(const char *p, const char *end) {
    p = json_skip_ws(p, end);
    if (p >= end) return end;
    if (*p == '"') {
        p++;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) p += 2;
            else p++;
        }
        if (p < end) p++;
        return p;
    }
    if (*p == '{' || *p == '[') {
        char oc = *p, cc = (*p == '{') ? '}' : ']';
        int depth = 1;
        p++;
        while (p < end && depth > 0) {
            if (*p == '"') {
                p++;
                while (p < end && *p != '"') {
                    if (*p == '\\' && p + 1 < end) p += 2;
                    else p++;
                }
                if (p < end) p++;
            } else {
                if (*p == oc) depth++;
                else if (*p == cc) depth--;
                p++;
            }
        }
        return p;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

static const char *json_find_key(const char *obj, const char *end, const char *key) {
    if (!obj || !end || obj >= end) return NULL;
    size_t klen = strlen(key);
    const char *p = obj;
    while (p < end && *p != '{') p++;
    if (p >= end) return NULL;
    p++;
    while (p < end) {
        p = json_skip_ws(p, end);
        if (p < end && *p == ',') { p++; continue; }
        if (p >= end || *p == '}') break;
        if (*p != '"') { p = json_skip_val(p, end); continue; }
        const char *ks = p + 1;
        p++;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) p += 2;
            else p++;
        }
        const char *ke = p;
        if (p < end) p++;
        p = json_skip_ws(p, end);
        if (p >= end || *p != ':') continue;
        p = json_skip_ws(p + 1, end);
        if ((size_t)(ke - ks) == klen && memcmp(ks, key, klen) == 0) return p;
        p = json_skip_val(p, end);
    }
    return NULL;
}

bool cloud_json_get_str(const char *obj, const char *end, const char *key, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return false;
    out[0] = '\0';
    const char *p = json_find_key(obj, end, key);
    if (!p || p >= end || *p != '"') return false;
    p++;
    size_t j = 0;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            p++;
            char c = *p++;
            if (j + 1 >= out_sz) continue;
            if (c == 'n') out[j++] = '\n';
            else if (c == 'r') out[j++] = '\r';
            else if (c == 't') out[j++] = '\t';
            else if (c == '"' || c == '\\' || c == '/') out[j++] = c;
            else if (c == 'u' && p + 4 <= end) {
                unsigned code = 0;
                if (sscanf(p, "%4x", &code) == 1) {
                    if (code < 0x80 && j + 1 < out_sz) out[j++] = (char)code;
                    else if (code < 0x800 && j + 2 < out_sz) {
                        out[j++] = (char)(0xC0 | (code >> 6));
                        out[j++] = (char)(0x80 | (code & 0x3F));
                    } else if (j + 3 < out_sz) {
                        out[j++] = (char)(0xE0 | (code >> 12));
                        out[j++] = (char)(0x80 | ((code >> 6) & 0x3F));
                        out[j++] = (char)(0x80 | (code & 0x3F));
                    }
                }
                p += 4;
            } else {
                out[j++] = c;
            }
        } else {
            if (j + 1 < out_sz) out[j++] = *p;
            p++;
        }
    }
    out[j] = '\0';
    return (p < end && *p == '"');
}

bool cloud_json_get_i64(const char *obj, const char *end, const char *key, int64_t *out) {
    const char *p = json_find_key(obj, end, key);
    if (!p || p >= end) return false;
    if (*p == '"') p++;
    if (!(*p == '-' || isdigit((unsigned char)*p))) return false;
    char *ep = NULL;
    long long v = strtoll(p, &ep, 10);
    if (ep == p) return false;
    *out = (int64_t)v;
    return true;
}

bool cloud_json_get_bool(const char *obj, const char *end, const char *key, bool *out) {
    const char *p = json_find_key(obj, end, key);
    if (!p || p >= end) return false;
    if (end - p >= 4 && memcmp(p, "true", 4) == 0)  { *out = true;  return true; }
    if (end - p >= 5 && memcmp(p, "false", 5) == 0) { *out = false; return true; }
    if (*p == '1') { *out = true; return true; }
    if (*p == '0') { *out = false; return true; }
    return false;
}

bool cloud_json_get_sub(const char *obj, const char *end, const char *key, const char **ss, const char **se) {
    const char *p = json_find_key(obj, end, key);
    if (!p || p >= end || (*p != '{' && *p != '[')) return false;
    const char *e = json_skip_val(p, end);
    if (e <= p) return false;
    *ss = p;
    *se = e;
    return true;
}

static size_t url_encode(const char *src, char *dst, size_t dst_sz) {
    static const char hx[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 4 < dst_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[j++] = (char)c;
        } else {
            dst[j++] = '%';
            dst[j++] = hx[c >> 4];
            dst[j++] = hx[c & 0xf];
        }
    }
    dst[j] = '\0';
    return j;
}

static bool parse_url_query_param(const char *url, const char *key, char *out, size_t out_sz) {
    const char *q = strchr(url, '?');
    if (!q) return false;
    q++;
    size_t klen = strlen(key);
    while (*q) {
        if (strncmp(q, key, klen) == 0 && q[klen] == '=') {
            q += klen + 1;
            size_t j = 0;
            while (*q && *q != '&' && *q != '#' && j + 1 < out_sz) {
                if (*q == '%' && isxdigit((unsigned char)q[1]) && isxdigit((unsigned char)q[2])) {
                    unsigned v = 0;
                    if (sscanf(q + 1, "%2x", &v) == 1) out[j++] = (char)v;
                    q += 3;
                } else if (*q == '+') {
                    out[j++] = ' ';
                    q++;
                } else {
                    out[j++] = *q++;
                }
            }
            out[j] = '\0';
            return j > 0;
        }
        q = strchr(q, '&');
        if (!q) break;
        q++;
    }
    return false;
}

static int64_t parse_rfc3339_utc(const char *s) {
    if (!s || strlen(s) < 19) return 0;
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d",
               &tmv.tm_year, &tmv.tm_mon, &tmv.tm_mday,
               &tmv.tm_hour, &tmv.tm_min, &tmv.tm_sec) != 6) {
        return 0;
    }
    tmv.tm_year -= 1900;
    tmv.tm_mon -= 1;
    time_t t = timegm(&tmv);
    return t > 0 ? (int64_t)t : 0;
}

/* ---- HTTP Transport (libcurl or loopback fallback for host tests) ---- */

typedef struct {
    long   status;
    char  *body;
    size_t body_len;
    size_t body_cap;
    char   location[1024];
    char   range[128];
    cloud_write_fn writer;
    void  *writer_ctx;
    size_t written_bytes;
    bool   writer_failed;
} http_resp_t;

static void parse_hdr_line(const char *line, size_t len, http_resp_t *r) {
    if (len > 9 && strncasecmp(line, "Location:", 9) == 0) {
        const char *v = line + 9;
        size_t vl = len - 9;
        while (vl > 0 && (*v == ' ' || *v == '\t')) { v++; vl--; }
        while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == '\n' || v[vl - 1] == ' ')) vl--;
        if (vl >= sizeof(r->location)) vl = sizeof(r->location) - 1;
        memcpy(r->location, v, vl);
        r->location[vl] = '\0';
    } else if (len > 6 && strncasecmp(line, "Range:", 6) == 0) {
        const char *v = line + 6;
        size_t vl = len - 6;
        while (vl > 0 && (*v == ' ' || *v == '\t')) { v++; vl--; }
        while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == '\n' || v[vl - 1] == ' ')) vl--;
        if (vl >= sizeof(r->range)) vl = sizeof(r->range) - 1;
        memcpy(r->range, v, vl);
        r->range[vl] = '\0';
    }
}

#ifndef KORRA_CLOUD_HTTP_FALLBACK
static CURL *g_curl_handle = NULL;
static bool  g_curl_atexit_set = false;

static void gdrive_curl_drop(void) {
    if (g_curl_handle) {
        curl_easy_cleanup(g_curl_handle);
        g_curl_handle = NULL;
    }
}

static CURL *gdrive_curl_acquire(void) {
    if (!g_curl_handle) {
        g_curl_handle = curl_easy_init();
        if (g_curl_handle && !g_curl_atexit_set) {
            atexit(gdrive_curl_drop);
            g_curl_atexit_set = true;
        }
    } else {
        curl_easy_reset(g_curl_handle);
    }
    return g_curl_handle;
}

static const char *curl_rc_label(CURLcode rc) {
    switch (rc) {
    case CURLE_COULDNT_RESOLVE_PROXY:    return "proxy_resolve_failed";
    case CURLE_COULDNT_RESOLVE_HOST:     return "dns_resolve_failed";
    case CURLE_COULDNT_CONNECT:          return "connect_failed";
    case CURLE_HTTP2:                    return "http2_error";
    case CURLE_PARTIAL_FILE:             return "partial_transfer";
    case CURLE_WRITE_ERROR:              return "write_error";
    case CURLE_READ_ERROR:               return "read_error";
    case CURLE_OPERATION_TIMEDOUT:       return "timeout";
    case CURLE_SSL_CONNECT_ERROR:        return "tls_handshake_failed";
    case CURLE_TOO_MANY_REDIRECTS:       return "too_many_redirects";
    case CURLE_GOT_NOTHING:              return "empty_reply";
    case CURLE_SEND_ERROR:               return "send_failed";
    case CURLE_RECV_ERROR:               return "recv_failed";
    case CURLE_PEER_FAILED_VERIFICATION: return "tls_cert_error";
    case CURLE_AGAIN:                    return "socket_again";
#ifdef CURLE_HTTP2_STREAM
    case CURLE_HTTP2_STREAM:             return "http2_stream_error";
#endif
    default:                             return curl_easy_strerror(rc);
    }
}

static bool curl_rc_retryable(CURLcode rc) {
    switch (rc) {
    case CURLE_COULDNT_RESOLVE_PROXY:
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_HTTP2:
    case CURLE_PARTIAL_FILE:
    case CURLE_OPERATION_TIMEDOUT:
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_GOT_NOTHING:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR:
    case CURLE_AGAIN:
#ifdef CURLE_HTTP2_STREAM
    case CURLE_HTTP2_STREAM:
#endif
        return true;
    default:
        return false;
    }
}

static size_t curl_hdr_cb(char *buf, size_t sz, size_t nm, void *ud) {
    size_t n = sz * nm;
    parse_hdr_line(buf, n, (http_resp_t *)ud);
    return n;
}

static size_t curl_write_cb(void *ptr, size_t sz, size_t nm, void *ud) {
    size_t n = sz * nm;
    http_resp_t *r = (http_resp_t *)ud;
    if (r->writer) {
        if (!r->writer(r->writer_ctx, (const uint8_t *)ptr, n)) {
            r->writer_failed = true;
            return 0;
        }
        r->written_bytes += n;
        return n;
    }
    if (r->body && r->body_cap > 0) {
        size_t avail = r->body_cap > r->body_len + 1 ? r->body_cap - r->body_len - 1 : 0;
        size_t take = n < avail ? n : avail;
        if (take > 0) {
            memcpy(r->body + r->body_len, ptr, take);
            r->body_len += take;
            r->body[r->body_len] = '\0';
        }
    }
    return n;
}

static bool http_request_raw(const char *method, const char *url,
                             const char *bearer_token, const char *content_type,
                             const char *extra_hdr,
                             const uint8_t *req_body, size_t req_len,
                             http_resp_t *resp, int timeout_s,
                             bool *retryable_out, char *err, size_t err_sz) {
    if (retryable_out) *retryable_out = false;
    CURL *curl = gdrive_curl_acquire();
    if (!curl) { snprintf(err, err_sz, "curl_init_failed"); return false; }

    struct curl_slist *hdrs = NULL;
    if (bearer_token && bearer_token[0]) {
        char auth[1200];
        snprintf(auth, sizeof(auth), "Authorization: Bearer %.1020s", bearer_token);
        hdrs = curl_slist_append(hdrs, auth);
    }
    if (content_type && content_type[0]) {
        char ct[160];
        snprintf(ct, sizeof(ct), "Content-Type: %.140s", content_type);
        hdrs = curl_slist_append(hdrs, ct);
    }
    if (extra_hdr && extra_hdr[0]) {
        hdrs = curl_slist_append(hdrs, extra_hdr);
    }
    if (req_len == 0 && (!strcmp(method, "PUT") || !strcmp(method, "POST"))) {
        hdrs = curl_slist_append(hdrs, "Content-Length: 0");
    }
    hdrs = curl_slist_append(hdrs, "Expect:");

    if (resp->body && resp->body_cap > 0) resp->body[0] = '\0';
    resp->body_len = 0;
    resp->status = 0;
    resp->location[0] = '\0';
    resp->range[0] = '\0';
    resp->written_bytes = 0;
    resp->writer_failed = false;

    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, resp);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, curl_hdr_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, resp);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)(timeout_s > 0 ? timeout_s : 30));
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPIDLE, 30L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPINTVL, 15L);
    if (timeout_s >= 60) {
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
    }
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "KorraOS-cloudd/1.0");
    if (req_body && req_len > 0) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req_body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)req_len);
    } else if (!strcmp(method, "POST") || !strcmp(method, "PUT") || !strcmp(method, "PATCH")) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
    }
    if (strncmp(url, "https://", 8) == 0) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        if (access("/etc/ssl/certs/ca-certificates.crt", R_OK) == 0)
            curl_easy_setopt(curl, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    }

    CURLcode rc = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp->status);
    curl_slist_free_all(hdrs);

    if (resp->writer_failed) {
        gdrive_curl_drop();
        snprintf(err, err_sz, "write_aborted");
        return false;
    }
    if (rc != CURLE_OK) {
        gdrive_curl_drop();
        if (retryable_out) *retryable_out = curl_rc_retryable(rc);
        const char *lbl = curl_rc_label(rc);
        if (errbuf[0] && strcmp(errbuf, "Error") != 0 && strcmp(errbuf, "No error") != 0)
            snprintf(err, err_sz, "curl(%d %s): %.80s", (int)rc, lbl, errbuf);
        else
            snprintf(err, err_sz, "curl(%d): %s", (int)rc, lbl);
        return false;
    }
    return true;
}
#else
/* Host-test HTTP/1.1 loopback transport (used when libcurl-devel is absent on host). */
static bool http_request_raw(const char *method, const char *url,
                             const char *bearer_token, const char *content_type,
                             const char *extra_hdr,
                             const uint8_t *req_body, size_t req_len,
                             http_resp_t *resp, int timeout_s,
                             bool *retryable_out, char *err, size_t err_sz) {
    if (retryable_out) *retryable_out = false;
    if (strncmp(url, "http://", 7) != 0) {
        snprintf(err, err_sz, "http_fallback_requires_http_url");
        return false;
    }
    const char *hp = url + 7;
    const char *sl = strchr(hp, '/');
    const char *path = sl ? sl : "/";
    char hostport[256] = "";
    size_t hplen = sl ? (size_t)(sl - hp) : strlen(hp);
    if (hplen == 0 || hplen >= sizeof(hostport)) { snprintf(err, err_sz, "bad_url"); return false; }
    memcpy(hostport, hp, hplen);
    hostport[hplen] = '\0';

    char host[192] = "";
    int port = 80;
    char *col = strchr(hostport, ':');
    if (col) {
        *col = '\0';
        port = atoi(col + 1);
    }
    snprintf(host, sizeof(host), "%.191s", hostport);

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) { snprintf(err, err_sz, "socket_failed"); return false; }
    struct timeval tv = { .tv_sec = timeout_s > 0 ? timeout_s : 20, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) {
        struct addrinfo hints, *ai = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, NULL, &hints, &ai) != 0 || !ai) {
            close(fd);
            if (retryable_out) *retryable_out = true;
            snprintf(err, err_sz, "resolve_failed");
            return false;
        }
        sa.sin_addr = ((struct sockaddr_in *)ai->ai_addr)->sin_addr;
        freeaddrinfo(ai);
    }
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        if (retryable_out) *retryable_out = true;
        snprintf(err, err_sz, "connect_failed");
        return false;
    }

    char hdr[4096];
    int pos = snprintf(hdr, sizeof(hdr), "%s %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\nContent-Length: %zu\r\n",
                       method, path, host, port, req_len);
    if (bearer_token && bearer_token[0])
        pos += snprintf(hdr + pos, sizeof(hdr) - (size_t)pos, "Authorization: Bearer %.1020s\r\n", bearer_token);
    if (content_type && content_type[0])
        pos += snprintf(hdr + pos, sizeof(hdr) - (size_t)pos, "Content-Type: %.140s\r\n", content_type);
    if (extra_hdr && extra_hdr[0])
        pos += snprintf(hdr + pos, sizeof(hdr) - (size_t)pos, "%s\r\n", extra_hdr);
    pos += snprintf(hdr + pos, sizeof(hdr) - (size_t)pos, "\r\n");

    size_t sent = 0;
    while (sent < (size_t)pos) {
        ssize_t w = write(fd, hdr + sent, (size_t)pos - sent);
        if (w <= 0) {
            close(fd);
            if (retryable_out) *retryable_out = true;
            snprintf(err, err_sz, "write_hdr_failed");
            return false;
        }
        sent += (size_t)w;
    }
    sent = 0;
    while (sent < req_len) {
        ssize_t w = write(fd, req_body + sent, req_len - sent);
        if (w <= 0) {
            close(fd);
            if (retryable_out) *retryable_out = true;
            snprintf(err, err_sz, "write_body_failed");
            return false;
        }
        sent += (size_t)w;
    }

    if (resp->body && resp->body_cap > 0) resp->body[0] = '\0';
    resp->body_len = 0;
    resp->status = 0;
    resp->location[0] = '\0';
    resp->range[0] = '\0';
    resp->written_bytes = 0;
    resp->writer_failed = false;

    char hbuf[16384];
    size_t hgot = 0;
    char *sep = NULL;
    while (hgot + 1 < sizeof(hbuf)) {
        ssize_t r = read(fd, hbuf + hgot, sizeof(hbuf) - 1 - hgot);
        if (r <= 0) break;
        hgot += (size_t)r;
        hbuf[hgot] = '\0';
        sep = strstr(hbuf, "\r\n\r\n");
        if (sep) break;
    }
    if (!sep) {
        close(fd);
        if (retryable_out) *retryable_out = true;
        snprintf(err, err_sz, "bad_http_response");
        return false;
    }

    int code = 0;
    (void)sscanf(hbuf, "HTTP/%*s %d", &code);
    resp->status = code;
    const char *lp = hbuf;
    while (lp < sep) {
        const char *le = strstr(lp, "\r\n");
        if (!le || le > sep) le = sep;
        parse_hdr_line(lp, (size_t)(le - lp), resp);
        lp = le + 2;
    }

    const uint8_t *rem = (const uint8_t *)(sep + 4);
    size_t rem_len = hgot - (size_t)(sep + 4 - hbuf);
    if (rem_len > 0) {
        if (resp->writer) {
            if (!resp->writer(resp->writer_ctx, rem, rem_len)) {
                resp->writer_failed = true;
                close(fd);
                snprintf(err, err_sz, "write_aborted");
                return false;
            }
            resp->written_bytes += rem_len;
        } else if (resp->body && resp->body_cap > 0) {
            size_t avail = resp->body_cap > 1 ? resp->body_cap - 1 : 0;
            size_t take = rem_len < avail ? rem_len : avail;
            memcpy(resp->body, rem, take);
            resp->body_len = take;
            resp->body[take] = '\0';
        }
    }
    uint8_t tmp[16384];
    for (;;) {
        ssize_t r = read(fd, tmp, sizeof(tmp));
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            if (retryable_out) *retryable_out = true;
            snprintf(err, err_sz, "read_failed");
            return false;
        }
        if (r == 0) break;
        if (resp->writer) {
            if (!resp->writer(resp->writer_ctx, tmp, (size_t)r)) {
                resp->writer_failed = true;
                close(fd);
                snprintf(err, err_sz, "write_aborted");
                return false;
            }
            resp->written_bytes += (size_t)r;
        } else if (resp->body && resp->body_cap > 0) {
            size_t avail = resp->body_cap > resp->body_len + 1 ? resp->body_cap - resp->body_len - 1 : 0;
            size_t take = (size_t)r < avail ? (size_t)r : avail;
            if (take > 0) {
                memcpy(resp->body + resp->body_len, tmp, take);
                resp->body_len += take;
                resp->body[resp->body_len] = '\0';
            }
        }
    }
    close(fd);
    return true;
}
#endif

static bool http_request(const char *method, const char *url,
                         const char *bearer_token, const char *content_type,
                         const char *extra_hdr,
                         const uint8_t *req_body, size_t req_len,
                         http_resp_t *resp, int timeout_s, char *err, size_t err_sz) {
    int max_ret = gdrive_max_retries();
    for (int att = 0; ; att++) {
        bool retryable = false;
        bool ok = http_request_raw(method, url, bearer_token, content_type, extra_hdr,
                                   req_body, req_len, resp, timeout_s, &retryable, err, err_sz);
        if (ok && !http_status_retryable(resp->status)) return true;
        bool can_retry = (!resp->writer || resp->written_bytes == 0) &&
                         ((!ok && retryable) || (ok && http_status_retryable(resp->status)));
        if (!can_retry || att >= max_ret) return ok;
        if (!gdrive_backoff_sleep(att)) {
            snprintf(err, err_sz, "stopped");
            return false;
        }
    }
}

static void extract_google_error(const http_resp_t *r, char *err, size_t err_sz) {
    if (!r->body || !r->body_len) {
        snprintf(err, err_sz, "http_%ld", r->status);
        return;
    }
    const char *end = r->body + r->body_len;
    char msg[160] = "";
    if (!cloud_json_get_str(r->body, end, "error_description", msg, sizeof(msg))) {
        const char *es = NULL, *ee = NULL;
        if (cloud_json_get_sub(r->body, end, "error", &es, &ee)) {
            (void)cloud_json_get_str(es, ee, "message", msg, sizeof(msg));
        } else {
            (void)cloud_json_get_str(r->body, end, "error", msg, sizeof(msg));
        }
    }
    if (msg[0]) snprintf(err, err_sz, "http_%ld: %.120s", r->status, msg);
    else snprintf(err, err_sz, "http_%ld", r->status);
}

/* ---- Google Drive OAuth 2.0 (Device Flow RFC 8628 + PKCE) ---- */

bool gdrive_oauth_device_start(cloud_account_t *acc, char *err, size_t err_sz) {
    if (!acc->client_id[0]) { snprintf(err, err_sz, "missing_client_id"); return false; }
    char ecid[512], esc[256], body[1024], url[512];
    url_encode(acc->client_id, ecid, sizeof(ecid));
    url_encode(GDRIVE_SCOPE, esc, sizeof(esc));
    snprintf(body, sizeof(body), "client_id=%s&scope=%s", ecid, esc);
    snprintf(url, sizeof(url), "%s/device/code", google_oauth_base());

    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 16384 };
    bool ok = http_request("POST", url, NULL, "application/x-www-form-urlencoded", NULL,
                           (const uint8_t *)body, strlen(body), &r, 20, err, err_sz);
    if (!ok) { free(rbuf); return false; }
    if (r.status != 200) { extract_google_error(&r, err, err_sz); free(rbuf); return false; }

    const char *end = rbuf + r.body_len;
    int64_t exp = 1800, iv = 5;
    if (!cloud_json_get_str(rbuf, end, "device_code", acc->device_code, sizeof(acc->device_code)) ||
        !cloud_json_get_str(rbuf, end, "user_code", acc->user_code, sizeof(acc->user_code))) {
        snprintf(err, err_sz, "invalid_device_response");
        free(rbuf);
        return false;
    }
    if (!cloud_json_get_str(rbuf, end, "verification_url", acc->verification_url, sizeof(acc->verification_url))) {
        (void)cloud_json_get_str(rbuf, end, "verification_uri", acc->verification_url, sizeof(acc->verification_url));
    }
    if (!acc->verification_url[0]) snprintf(acc->verification_url, sizeof(acc->verification_url), "https://www.google.com/device");
    (void)cloud_json_get_i64(rbuf, end, "expires_in", &exp);
    (void)cloud_json_get_i64(rbuf, end, "interval", &iv);
    acc->device_expires = (int64_t)time(NULL) + exp;
    acc->device_interval = (iv >= 2 && iv <= 60) ? (int)iv : 5;
    free(rbuf);
    return true;
}

static bool gdrive_fetch_about(cloud_account_t *acc, cloud_quota_t *q, char *err, size_t err_sz);

bool gdrive_oauth_device_poll(cloud_account_t *acc, bool *pending_out, char *err, size_t err_sz) {
    *pending_out = false;
    if (!acc->device_code[0]) { snprintf(err, err_sz, "no_device_flow"); return false; }
    char ecid[512], esec[512], edev[1024], body[2304], url[512];
    url_encode(acc->client_id, ecid, sizeof(ecid));
    url_encode(acc->client_secret, esec, sizeof(esec));
    url_encode(acc->device_code, edev, sizeof(edev));
    snprintf(body, sizeof(body),
             "client_id=%s&client_secret=%s&device_code=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code",
             ecid, esec, edev);
    snprintf(url, sizeof(url), "%s/token", google_oauth_base());

    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 16384 };
    bool ok = http_request("POST", url, NULL, "application/x-www-form-urlencoded", NULL,
                           (const uint8_t *)body, strlen(body), &r, 20, err, err_sz);
    if (!ok) { free(rbuf); return false; }

    const char *end = rbuf + r.body_len;
    if (r.status != 200) {
        char ecode[64] = "";
        (void)cloud_json_get_str(rbuf, end, "error", ecode, sizeof(ecode));
        if (!strcmp(ecode, "authorization_pending") || !strcmp(ecode, "slow_down")) {
            *pending_out = true;
            if (!strcmp(ecode, "slow_down") && acc->device_interval < 30) acc->device_interval += 2;
            free(rbuf);
            return true;
        }
        extract_google_error(&r, err, err_sz);
        free(rbuf);
        return false;
    }

    int64_t exp = 3600;
    (void)cloud_json_get_str(rbuf, end, "access_token", acc->access_token, sizeof(acc->access_token));
    char rt[1024] = "";
    if (cloud_json_get_str(rbuf, end, "refresh_token", rt, sizeof(rt)) && rt[0])
        snprintf(acc->refresh_token, sizeof(acc->refresh_token), "%.1023s", rt);
    (void)cloud_json_get_i64(rbuf, end, "expires_in", &exp);
    acc->token_expiry = (int64_t)time(NULL) + exp;
    acc->device_code[0] = '\0';
    acc->user_code[0] = '\0';
    free(rbuf);

    cloud_quota_t q;
    memset(&q, 0, sizeof(q));
    char qerr[160] = "";
    if (gdrive_fetch_about(acc, &q, qerr, sizeof(qerr))) {
        acc->quota_total = q.total;
        acc->quota_used = q.used;
        acc->quota_trash = q.trash;
        if (q.email[0]) snprintf(acc->email, sizeof(acc->email), "%.159s", q.email);
    }
    return true;
}

bool gdrive_oauth_pkce_url(cloud_account_t *acc, const char *redirect_uri, const char *state,
                           char *url_out, size_t url_sz, char *err, size_t err_sz) {
    if (!acc->client_id[0]) { snprintf(err, err_sz, "missing_client_id"); return false; }
    uint8_t rnd[32];
    if (!cloud_csprng(rnd, sizeof(rnd))) { snprintf(err, err_sz, "rng_failed"); return false; }
    if (!cloud_base64url_encode(rnd, sizeof(rnd), acc->pkce_verifier, sizeof(acc->pkce_verifier))) {
        snprintf(err, err_sz, "encode_failed");
        return false;
    }
    uint8_t ch_hash[32];
    char ch_b64[64];
    cloud_sha256((const uint8_t *)acc->pkce_verifier, strlen(acc->pkce_verifier), ch_hash);
    cloud_base64url_encode(ch_hash, 32, ch_b64, sizeof(ch_b64));

    const char *redir = (redirect_uri && redirect_uri[0]) ? redirect_uri : GDRIVE_PKCE_REDIR;
    snprintf(acc->pkce_redirect, sizeof(acc->pkce_redirect), "%.255s", redir);

    char ecid[512], ered[512], esc[256], est[128] = "";
    url_encode(acc->client_id, ecid, sizeof(ecid));
    url_encode(redir, ered, sizeof(ered));
    url_encode(GDRIVE_SCOPE, esc, sizeof(esc));
    if (state && state[0]) url_encode(state, est, sizeof(est));
    const char *auth_host = getenv("KORRA_GOOGLE_AUTH_URL");
    if (!auth_host || !auth_host[0]) auth_host = "https://accounts.google.com/o/oauth2/v2/auth";
    snprintf(url_out, url_sz,
             "%s?client_id=%s&redirect_uri=%s&response_type=code&scope=%s"
             "&access_type=offline&prompt=consent&code_challenge=%s&code_challenge_method=S256%s%s",
             auth_host, ecid, ered, esc, ch_b64, est[0] ? "&state=" : "", est);
    return true;
}

bool gdrive_oauth_pkce_exchange(cloud_account_t *acc, const char *code_or_url, char *err, size_t err_sz) {
    if (!code_or_url || !code_or_url[0]) { snprintf(err, err_sz, "missing_code"); return false; }
    char code[1024] = "";
    if (strstr(code_or_url, "code=")) {
        if (!parse_url_query_param(code_or_url, "code", code, sizeof(code))) {
            const char *p = strstr(code_or_url, "code=") + 5;
            size_t j = 0;
            while (p[j] && p[j] != '&' && !isspace((unsigned char)p[j]) && j + 1 < sizeof(code)) {
                code[j] = p[j];
                j++;
            }
            code[j] = '\0';
        }
    } else {
        snprintf(code, sizeof(code), "%.1023s", code_or_url);
        size_t l = strlen(code);
        while (l > 0 && isspace((unsigned char)code[l - 1])) code[--l] = '\0';
    }
    if (!code[0]) { snprintf(err, err_sz, "invalid_code"); return false; }

    const char *redir = acc->pkce_redirect[0] ? acc->pkce_redirect : GDRIVE_PKCE_REDIR;
    char ecid[512], esec[512], ecode[1536], ered[512], ev[256], body[3584], url[512];
    url_encode(acc->client_id, ecid, sizeof(ecid));
    url_encode(acc->client_secret, esec, sizeof(esec));
    url_encode(code, ecode, sizeof(ecode));
    url_encode(redir, ered, sizeof(ered));
    url_encode(acc->pkce_verifier, ev, sizeof(ev));
    snprintf(body, sizeof(body),
             "client_id=%s&client_secret=%s&code=%s&redirect_uri=%s&grant_type=authorization_code%s%s",
             ecid, esec, ecode, ered, ev[0] ? "&code_verifier=" : "", ev);
    snprintf(url, sizeof(url), "%s/token", google_oauth_base());

    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 16384 };
    bool ok = http_request("POST", url, NULL, "application/x-www-form-urlencoded", NULL,
                           (const uint8_t *)body, strlen(body), &r, 20, err, err_sz);
    if (!ok) { free(rbuf); return false; }
    if (r.status != 200) { extract_google_error(&r, err, err_sz); free(rbuf); return false; }

    const char *end = rbuf + r.body_len;
    int64_t exp = 3600;
    (void)cloud_json_get_str(rbuf, end, "access_token", acc->access_token, sizeof(acc->access_token));
    char rt[1024] = "";
    if (cloud_json_get_str(rbuf, end, "refresh_token", rt, sizeof(rt)) && rt[0])
        snprintf(acc->refresh_token, sizeof(acc->refresh_token), "%.1023s", rt);
    (void)cloud_json_get_i64(rbuf, end, "expires_in", &exp);
    acc->token_expiry = (int64_t)time(NULL) + exp;
    acc->pkce_verifier[0] = '\0';
    acc->pkce_redirect[0] = '\0';
    free(rbuf);

    cloud_quota_t q;
    memset(&q, 0, sizeof(q));
    char qerr[160] = "";
    if (gdrive_fetch_about(acc, &q, qerr, sizeof(qerr))) {
        acc->quota_total = q.total;
        acc->quota_used = q.used;
        acc->quota_trash = q.trash;
        if (q.email[0]) snprintf(acc->email, sizeof(acc->email), "%.159s", q.email);
    }
    return true;
}

static bool gdrive_refresh_auth(cloud_account_t *acc, char *err, size_t err_sz) {
    int64_t now = (int64_t)time(NULL);
    if (acc->access_token[0] && acc->token_expiry > now + 120) return true;
    if (!acc->refresh_token[0]) { snprintf(err, err_sz, "account_not_authorized"); return false; }

    char ecid[512], esec[512], ert[1536], body[2800], url[512];
    url_encode(acc->client_id, ecid, sizeof(ecid));
    url_encode(acc->client_secret, esec, sizeof(esec));
    url_encode(acc->refresh_token, ert, sizeof(ert));
    snprintf(body, sizeof(body),
             "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token",
             ecid, esec, ert);
    snprintf(url, sizeof(url), "%s/token", google_oauth_base());

    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 16384 };
    bool ok = http_request("POST", url, NULL, "application/x-www-form-urlencoded", NULL,
                           (const uint8_t *)body, strlen(body), &r, 20, err, err_sz);
    if (!ok) { free(rbuf); return false; }
    if (r.status != 200) { extract_google_error(&r, err, err_sz); free(rbuf); return false; }

    const char *end = rbuf + r.body_len;
    int64_t exp = 3600;
    if (!cloud_json_get_str(rbuf, end, "access_token", acc->access_token, sizeof(acc->access_token))) {
        snprintf(err, err_sz, "missing_access_token");
        free(rbuf);
        return false;
    }
    (void)cloud_json_get_i64(rbuf, end, "expires_in", &exp);
    acc->token_expiry = now + exp;
    free(rbuf);
    return true;
}

static bool gdrive_fetch_about(cloud_account_t *acc, cloud_quota_t *q, char *err, size_t err_sz) {
    memset(q, 0, sizeof(*q));
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
    char url[512];
    snprintf(url, sizeof(url), "%s/drive/v3/about?fields=user(emailAddress,displayName),storageQuota", gdrive_api_base());
    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 16384 };
    bool ok = http_request("GET", url, acc->access_token, NULL, NULL, NULL, 0, &r, 20, err, err_sz);
    if (!ok) { free(rbuf); return false; }
    if (r.status != 200) { extract_google_error(&r, err, err_sz); free(rbuf); return false; }
    const char *end = rbuf + r.body_len;
    const char *us = NULL, *ue = NULL, *qs = NULL, *qe = NULL;
    if (cloud_json_get_sub(rbuf, end, "user", &us, &ue)) {
        (void)cloud_json_get_str(us, ue, "emailAddress", q->email, sizeof(q->email));
    }
    if (cloud_json_get_sub(rbuf, end, "storageQuota", &qs, &qe)) {
        (void)cloud_json_get_i64(qs, qe, "limit", &q->total);
        (void)cloud_json_get_i64(qs, qe, "usage", &q->used);
        (void)cloud_json_get_i64(qs, qe, "usageInDriveTrash", &q->trash);
    }
    free(rbuf);
    return true;
}

static void gdrive_q_escape(const char *in, char *out, size_t out_sz) {
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 3 < out_sz; i++) {
        if (in[i] == '\'' || in[i] == '\\') out[j++] = '\\';
        out[j++] = in[i];
    }
    out[j] = '\0';
}

static bool gdrive_ensure_folder(cloud_account_t *acc, const char *parent_id, const char *name,
                                 char *id_out, size_t id_sz, char *err, size_t err_sz) {
    id_out[0] = '\0';
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;

    const char *pid = (parent_id && parent_id[0]) ? parent_id : "root";
    char qname[600], qraw[900], qenc[1800], search_url[2200], create_url[512];
    gdrive_q_escape(name, qname, sizeof(qname));
    snprintf(qraw, sizeof(qraw),
             "name='%s' and mimeType='application/vnd.google-apps.folder' and '%s' in parents and trashed=false",
             qname, pid);
    url_encode(qraw, qenc, sizeof(qenc));
    snprintf(search_url, sizeof(search_url), "%s/drive/v3/files?q=%s&fields=files(id,name)&pageSize=5", gdrive_api_base(), qenc);
    snprintf(create_url, sizeof(create_url), "%s/drive/v3/files?fields=id", gdrive_api_base());

    char *rbuf = malloc(32768);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }

    int max_ret = gdrive_max_retries();
    bool auth_retried = false;
    for (int att = 0; ; att++) {
        http_resp_t r = { .body = rbuf, .body_cap = 32768 };
        bool ok = http_request("GET", search_url, acc->access_token, NULL, NULL, NULL, 0, &r, 20, err, err_sz);
        if (!ok) { free(rbuf); return false; }
        if (r.status == 401 && !auth_retried) {
            auth_retried = true;
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); return false; }
            continue;
        }
        if (r.status == 200) {
            const char *as = NULL, *ae = NULL;
            if (cloud_json_get_sub(rbuf, rbuf + r.body_len, "files", &as, &ae)) {
                const char *p = as;
                while (p < ae && *p != '{') p++;
                if (p < ae) {
                    const char *oe = json_skip_val(p, ae);
                    if (cloud_json_get_str(p, oe, "id", id_out, id_sz) && id_out[0]) {
                        free(rbuf);
                        return true;
                    }
                }
            }
        } else {
            extract_google_error(&r, err, err_sz);
            free(rbuf);
            return false;
        }

        /* Not found — create folder (single raw POST; on transient drop re-check via GET first to prevent duplicates) */
        char ename[1024], epid[256], body[1536];
        cloud_json_escape(name, ename, sizeof(ename));
        cloud_json_escape(pid, epid, sizeof(epid));
        snprintf(body, sizeof(body),
                 "{\"name\":\"%s\",\"mimeType\":\"application/vnd.google-apps.folder\",\"parents\":[\"%s\"]}",
                 ename, epid);
        r.body_len = 0;
        bool retryable = false;
        ok = http_request_raw("POST", create_url, acc->access_token, "application/json", NULL,
                              (const uint8_t *)body, strlen(body), &r, 20, &retryable, err, err_sz);
        if (ok && (r.status == 200 || r.status == 201)) {
            bool got = cloud_json_get_str(rbuf, rbuf + r.body_len, "id", id_out, id_sz) && id_out[0];
            free(rbuf);
            if (!got) snprintf(err, err_sz, "missing_folder_id");
            return got;
        }
        if (ok && r.status == 401 && !auth_retried) {
            auth_retried = true;
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); return false; }
            continue;
        }
        if (((!ok && retryable) || (ok && http_status_retryable(r.status))) && att < max_ret) {
            if (!gdrive_backoff_sleep(att)) {
                snprintf(err, err_sz, "stopped");
                free(rbuf);
                return false;
            }
            continue;
        }
        if (ok) extract_google_error(&r, err, err_sz);
        free(rbuf);
        return false;
    }
}

static bool gdrive_move_item(cloud_account_t *acc, const char *file_id,
                             const char *old_parent, const char *new_parent,
                             const char *new_name, char *err, size_t err_sz) {
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
    char efid[256], eadd[256], erem[256], url[1200], body[1024] = "{}";
    url_encode(file_id, efid, sizeof(efid));
    url_encode(new_parent ? new_parent : "", eadd, sizeof(eadd));
    url_encode(old_parent ? old_parent : "", erem, sizeof(erem));
    snprintf(url, sizeof(url), "%s/drive/v3/files/%s?addParents=%s&removeParents=%s&fields=id",
             gdrive_api_base(), efid, eadd, erem);
    if (new_name && new_name[0]) {
        char en[900];
        cloud_json_escape(new_name, en, sizeof(en));
        snprintf(body, sizeof(body), "{\"name\":\"%s\"}", en);
    }
    char *rbuf = malloc(16384);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    for (int pass = 0; pass < 2; pass++) {
        http_resp_t r = { .body = rbuf, .body_cap = 16384 };
        bool ok = http_request("PATCH", url, acc->access_token, "application/json", NULL,
                               (const uint8_t *)body, strlen(body), &r, 20, err, err_sz);
        if (!ok) { free(rbuf); return false; }
        if (r.status == 401 && pass == 0) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); return false; }
            continue;
        }
        if (r.status != 200 && r.status != 201) {
            extract_google_error(&r, err, err_sz);
            free(rbuf);
            return false;
        }
        free(rbuf);
        return true;
    }
    free(rbuf);
    return false;
}

static bool gdrive_delete_item(cloud_account_t *acc, const char *file_id, char *err, size_t err_sz) {
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
    char efid[256], url[640];
    url_encode(file_id, efid, sizeof(efid));
    snprintf(url, sizeof(url), "%s/drive/v3/files/%s", gdrive_api_base(), efid);
    char *rbuf = malloc(8192);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }
    for (int pass = 0; pass < 2; pass++) {
        http_resp_t r = { .body = rbuf, .body_cap = 8192 };
        bool ok = http_request("DELETE", url, acc->access_token, NULL, NULL, NULL, 0, &r, 20, err, err_sz);
        if (!ok) { free(rbuf); return false; }
        if (r.status == 401 && pass == 0) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); return false; }
            continue;
        }
        if (r.status != 200 && r.status != 204 && r.status != 404) {
            extract_google_error(&r, err, err_sz);
            free(rbuf);
            return false;
        }
        free(rbuf);
        return true;
    }
    free(rbuf);
    return false;
}

static bool parse_range_end(const char *range_hdr, uint64_t *next_offset) {
    /* Expected: "bytes=0-524287" */
    const char *dash = strchr(range_hdr, '-');
    if (!dash || !isdigit((unsigned char)dash[1])) return false;
    unsigned long long end = strtoull(dash + 1, NULL, 10);
    *next_offset = (uint64_t)(end + 1);
    return true;
}

static bool gdrive_start_resumable_session(cloud_account_t *acc, const char *parent_id, const char *name,
                                           const char *existing_file_id, uint64_t total_size,
                                           char *rbuf, size_t rbuf_cap,
                                           char *session_uri_io, size_t uri_sz,
                                           char *err, size_t err_sz) {
    char url[1024], meta[1536], ename[1024], epid[256], xtot[64];
    cloud_json_escape(name, ename, sizeof(ename));
    if (existing_file_id && existing_file_id[0]) {
        char efid[256];
        url_encode(existing_file_id, efid, sizeof(efid));
        snprintf(url, sizeof(url), "%s/upload/drive/v3/files/%s?uploadType=resumable&fields=id",
                 gdrive_api_base(), efid);
        snprintf(meta, sizeof(meta), "{\"name\":\"%s\"}", ename);
    } else {
        cloud_json_escape((parent_id && parent_id[0]) ? parent_id : "root", epid, sizeof(epid));
        snprintf(url, sizeof(url), "%s/upload/drive/v3/files?uploadType=resumable&fields=id", gdrive_api_base());
        snprintf(meta, sizeof(meta), "{\"name\":\"%s\",\"parents\":[\"%s\"]}", ename, epid);
    }
    snprintf(xtot, sizeof(xtot), "X-Upload-Content-Length: %" PRIu64, total_size);
    for (int pass = 0; pass < 2; pass++) {
        http_resp_t r = { .body = rbuf, .body_cap = rbuf_cap };
        bool ok = http_request((existing_file_id && existing_file_id[0]) ? "PATCH" : "POST",
                               url, acc->access_token, "application/json; charset=UTF-8",
                               xtot, (const uint8_t *)meta, strlen(meta), &r, 30, err, err_sz);
        if (!ok) return false;
        if (r.status == 401 && pass == 0) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
            continue;
        }
        if ((r.status != 200 && r.status != 201) || !r.location[0]) {
            extract_google_error(&r, err, err_sz);
            return false;
        }
        snprintf(session_uri_io, uri_sz, "%s", r.location);
        return true;
    }
    return false;
}

static bool gdrive_upload_stream(cloud_account_t *acc, const char *parent_id, const char *name,
                                 const char *existing_file_id, uint64_t total_size,
                                 char *session_uri_io, size_t uri_sz, uint64_t *uploaded_io,
                                 cloud_read_fn reader, void *reader_ctx,
                                 cloud_progress_fn progress, void *progress_ctx,
                                 char *file_id_out, size_t id_sz,
                                 bool *paused_out, char *err, size_t err_sz) {
    *paused_out = false;
    file_id_out[0] = '\0';
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;

    size_t chunk_sz = gdrive_chunk_size();
    char *rbuf = malloc(32768);
    uint8_t *chunk = malloc(chunk_sz);
    if (!rbuf || !chunk) { free(rbuf); free(chunk); snprintf(err, err_sz, "oom"); return false; }
    http_resp_t r = { .body = rbuf, .body_cap = 32768 };

    /* 1. If we have a persisted session URI, query Google Drive for exact committed offset */
    if (session_uri_io[0]) {
        char cr[96];
        snprintf(cr, sizeof(cr), "Content-Range: bytes */%" PRIu64, total_size);
        bool ok = http_request("PUT", session_uri_io, acc->access_token, NULL, cr, NULL, 0, &r, 25, err, err_sz);
        if (ok && r.status == 401) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); free(chunk); return false; }
            ok = http_request("PUT", session_uri_io, acc->access_token, NULL, cr, NULL, 0, &r, 25, err, err_sz);
        }
        if (!ok) {
            /* Keep persisted session_uri_io intact across network outages */
            if (!strcmp(err, "stopped")) *paused_out = true;
            free(rbuf); free(chunk);
            return false;
        }
        if (r.status == 200 || r.status == 201) {
            (void)cloud_json_get_str(rbuf, rbuf + r.body_len, "id", file_id_out, id_sz);
            *uploaded_io = total_size;
            free(rbuf); free(chunk);
            return file_id_out[0] != '\0';
        } else if (r.status == 308) {
            uint64_t off = 0;
            if (r.range[0] && parse_range_end(r.range, &off) && off <= total_size)
                *uploaded_io = off;
            else
                *uploaded_io = 0;
        } else {
            /* Expired/invalid session URI (404/410/etc.) — start fresh */
            session_uri_io[0] = '\0';
            *uploaded_io = 0;
        }
    }

    /* 2. Initiate a new resumable upload session if needed */
    if (!session_uri_io[0]) {
        if (!gdrive_start_resumable_session(acc, parent_id, name, existing_file_id, total_size,
                                            rbuf, 32768, session_uri_io, uri_sz, err, err_sz)) {
            if (!strcmp(err, "stopped")) *paused_out = true;
            free(rbuf); free(chunk);
            return false;
        }
        *uploaded_io = 0;
        if (progress && !progress(progress_ctx, session_uri_io, 0, total_size)) {
            *paused_out = true;
            free(rbuf); free(chunk);
            return false;
        }
    }

    /* 3. Stream upload chunks (multiples of 256 KiB; 0-byte empty file gets single PUT) */
    if (total_size == 0) {
        bool ok = http_request("PUT", session_uri_io, acc->access_token, "application/octet-stream",
                               "Content-Range: bytes */0", NULL, 0, &r, 30, err, err_sz);
        if (ok && r.status == 401) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); free(chunk); return false; }
            ok = http_request("PUT", session_uri_io, acc->access_token, "application/octet-stream",
                              "Content-Range: bytes */0", NULL, 0, &r, 30, err, err_sz);
        }
        if (!ok) {
            if (!strcmp(err, "stopped")) *paused_out = true;
            free(rbuf); free(chunk);
            return false;
        }
        if (r.status != 200 && r.status != 201) {
            extract_google_error(&r, err, err_sz);
            free(rbuf); free(chunk);
            return false;
        }
        (void)cloud_json_get_str(rbuf, rbuf + r.body_len, "id", file_id_out, id_sz);
        free(rbuf); free(chunk);
        return file_id_out[0] != '\0';
    }

    int chunk_retries = 0;
    int session_restarts = 0;
    int max_ret = gdrive_max_retries();

    while (*uploaded_io < total_size) {
        if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); free(chunk); return false; }
        uint64_t rem = total_size - *uploaded_io;
        size_t want = rem > chunk_sz ? chunk_sz : (size_t)rem;
        size_t filled = 0;
        while (filled < want) {
            ssize_t n = reader(reader_ctx, *uploaded_io + filled, chunk + filled, want - filled);
            if (n < 0) {
                snprintf(err, err_sz, "local_read_error");
                free(rbuf); free(chunk);
                return false;
            }
            if (n == 0) break;
            filled += (size_t)n;
        }
        if (filled == 0) {
            snprintf(err, err_sz, "unexpected_eof");
            free(rbuf); free(chunk);
            return false;
        }
        char cr[128];
        snprintf(cr, sizeof(cr), "Content-Range: bytes %" PRIu64 "-%" PRIu64 "/%" PRIu64,
                 *uploaded_io, *uploaded_io + filled - 1, total_size);
        bool retryable = false;
        bool ok = http_request_raw("PUT", session_uri_io, acc->access_token, "application/octet-stream",
                                   cr, chunk, filled, &r, 180, &retryable, err, err_sz);

        if (ok && (r.status == 200 || r.status == 201)) {
            *uploaded_io += filled;
            (void)cloud_json_get_str(rbuf, rbuf + r.body_len, "id", file_id_out, id_sz);
            free(rbuf); free(chunk);
            return file_id_out[0] != '\0';
        }
        if (ok && r.status == 308) {
            chunk_retries = 0;
            uint64_t next_off = *uploaded_io + filled;
            if (r.range[0]) (void)parse_range_end(r.range, &next_off);
            *uploaded_io = next_off;
            if (progress && !progress(progress_ctx, session_uri_io, *uploaded_io, total_size)) {
                *paused_out = true;
                free(rbuf); free(chunk);
                return false;
            }
            continue;
        }
        if (ok && r.status == 401 && chunk_retries < max_ret) {
            chunk_retries++;
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); free(chunk); return false; }
            continue;
        }

        /* Transient transport error or HTTP 408/429/5xx: exponential backoff + 308 offset resync */
        bool should_retry = ((!ok && retryable) || (ok && http_status_retryable(r.status))) &&
                            (chunk_retries < max_ret);
        if (should_retry) {
            bool recovered = false;
            while (chunk_retries < max_ret) {
                if (!gdrive_backoff_sleep(chunk_retries)) {
                    *paused_out = true;
                    free(rbuf); free(chunk);
                    return false;
                }
                chunk_retries++;
                (void)gdrive_refresh_auth(acc, err, err_sz);

                char qcr[96];
                snprintf(qcr, sizeof(qcr), "Content-Range: bytes */%" PRIu64, total_size);
                bool q_ret = false;
                bool qok = http_request_raw("PUT", session_uri_io, acc->access_token, NULL,
                                            qcr, NULL, 0, &r, 25, &q_ret, err, err_sz);
                if (qok && r.status == 401) {
                    acc->token_expiry = 0;
                    if (gdrive_refresh_auth(acc, err, err_sz)) {
                        qok = http_request_raw("PUT", session_uri_io, acc->access_token, NULL,
                                               qcr, NULL, 0, &r, 25, &q_ret, err, err_sz);
                    }
                }
                ok = qok;
                if (qok && (r.status == 200 || r.status == 201)) {
                    (void)cloud_json_get_str(rbuf, rbuf + r.body_len, "id", file_id_out, id_sz);
                    *uploaded_io = total_size;
                    free(rbuf); free(chunk);
                    return file_id_out[0] != '\0';
                }
                if (qok && r.status == 308) {
                    uint64_t off = 0;
                    if (r.range[0] && parse_range_end(r.range, &off) && off <= total_size)
                        *uploaded_io = off;
                    else
                        *uploaded_io = 0;
                    if (progress && !progress(progress_ctx, session_uri_io, *uploaded_io, total_size)) {
                        *paused_out = true;
                        free(rbuf); free(chunk);
                        return false;
                    }
                    recovered = true;
                    break;
                }
                if (qok && (r.status == 404 || r.status == 410) && session_restarts < 1) {
                    session_restarts++;
                    session_uri_io[0] = '\0';
                    *uploaded_io = 0;
                    if (!gdrive_start_resumable_session(acc, parent_id, name, existing_file_id, total_size,
                                                        rbuf, 32768, session_uri_io, uri_sz, err, err_sz)) {
                        if (!strcmp(err, "stopped")) *paused_out = true;
                        free(rbuf); free(chunk);
                        return false;
                    }
                    if (progress && !progress(progress_ctx, session_uri_io, 0, total_size)) {
                        *paused_out = true;
                        free(rbuf); free(chunk);
                        return false;
                    }
                    recovered = true;
                    break;
                }
                if (qok && !http_status_retryable(r.status)) {
                    extract_google_error(&r, err, err_sz);
                    free(rbuf); free(chunk);
                    return false;
                }
                if (!qok && !q_ret) {
                    free(rbuf); free(chunk);
                    return false;
                }
                /* Query itself hit a transient error — loop and back off again */
            }
            if (recovered) continue;
        }

        if (ok) extract_google_error(&r, err, err_sz);
        free(rbuf); free(chunk);
        return false;
    }

    free(rbuf); free(chunk);
    return file_id_out[0] != '\0';
}

static bool gdrive_download_stream(cloud_account_t *acc, const char *file_id,
                                   cloud_write_fn writer, void *writer_ctx,
                                   char *err, size_t err_sz) {
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
    char efid[256], url[640];
    url_encode(file_id, efid, sizeof(efid));
    snprintf(url, sizeof(url), "%s/drive/v3/files/%s?alt=media", gdrive_api_base(), efid);

    for (int pass = 0; pass < 2; pass++) {
        http_resp_t r = { .writer = writer, .writer_ctx = writer_ctx };
        bool ok = http_request("GET", url, acc->access_token, NULL, NULL, NULL, 0, &r, 300, err, err_sz);
        if (!ok) return false;
        if (r.status == 401 && r.written_bytes == 0 && pass == 0) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) return false;
            continue;
        }
        if (r.status != 200) {
            snprintf(err, err_sz, "http_%ld", r.status);
            return false;
        }
        return true;
    }
    return false;
}

static bool gdrive_list_folder(cloud_account_t *acc, const char *folder_id,
                               cloud_remote_item_t **items_out, size_t *count_out,
                               char *err, size_t err_sz) {
    *items_out = NULL;
    *count_out = 0;
    if (!gdrive_refresh_auth(acc, err, err_sz)) return false;

    const char *fid = (folder_id && folder_id[0]) ? folder_id : "root";
    char *rbuf = malloc(GDRIVE_RESP_MAX);
    if (!rbuf) { snprintf(err, err_sz, "oom"); return false; }

    cloud_remote_item_t *items = NULL;
    size_t cnt = 0, cap = 0;
    char page_tok[512] = "";

    for (int page = 0; page < 50; page++) {
        char qraw[512], qenc[1024], ptok_enc[768], url[2400];
        snprintf(qraw, sizeof(qraw), "'%s' in parents and trashed=false", fid);
        url_encode(qraw, qenc, sizeof(qenc));
        if (page_tok[0]) {
            url_encode(page_tok, ptok_enc, sizeof(ptok_enc));
            snprintf(url, sizeof(url),
                     "%s/drive/v3/files?q=%s&pageSize=200&pageToken=%s&fields=nextPageToken,files(id,name,mimeType,size,modifiedTime)",
                     gdrive_api_base(), qenc, ptok_enc);
        } else {
            snprintf(url, sizeof(url),
                     "%s/drive/v3/files?q=%s&pageSize=200&fields=nextPageToken,files(id,name,mimeType,size,modifiedTime)",
                     gdrive_api_base(), qenc);
        }

        http_resp_t r = { .body = rbuf, .body_cap = GDRIVE_RESP_MAX };
        bool ok = http_request("GET", url, acc->access_token, NULL, NULL, NULL, 0, &r, 30, err, err_sz);
        if (ok && r.status == 401) {
            acc->token_expiry = 0;
            if (!gdrive_refresh_auth(acc, err, err_sz)) { free(rbuf); free(items); return false; }
            ok = http_request("GET", url, acc->access_token, NULL, NULL, NULL, 0, &r, 30, err, err_sz);
        }
        if (!ok) { free(rbuf); free(items); return false; }
        if (r.status != 200) { extract_google_error(&r, err, err_sz); free(rbuf); free(items); return false; }

        const char *end = rbuf + r.body_len;
        const char *as = NULL, *ae = NULL;
        if (cloud_json_get_sub(rbuf, end, "files", &as, &ae)) {
            const char *p = as + 1;
            while (p < ae) {
                while (p < ae && *p != '{') p++;
                if (p >= ae) break;
                const char *oe = json_skip_val(p, ae);
                if (cnt == cap) {
                    size_t ncap = cap ? cap * 2 : 64;
                    cloud_remote_item_t *ni = realloc(items, ncap * sizeof(*ni));
                    if (!ni) { free(rbuf); free(items); snprintf(err, err_sz, "oom"); return false; }
                    items = ni;
                    cap = ncap;
                }
                cloud_remote_item_t *it = &items[cnt];
                memset(it, 0, sizeof(*it));
                (void)cloud_json_get_str(p, oe, "id", it->id, sizeof(it->id));
                (void)cloud_json_get_str(p, oe, "name", it->name, sizeof(it->name));
                char mime[160] = "", mt[64] = "";
                (void)cloud_json_get_str(p, oe, "mimeType", mime, sizeof(mime));
                it->is_dir = (strcmp(mime, "application/vnd.google-apps.folder") == 0);
                int64_t szv = 0;
                if (cloud_json_get_i64(p, oe, "size", &szv) && szv > 0) it->size = (uint64_t)szv;
                if (cloud_json_get_str(p, oe, "modifiedTime", mt, sizeof(mt))) it->mtime = parse_rfc3339_utc(mt);
                if (it->id[0] && it->name[0]) cnt++;
                p = oe;
            }
        }
        page_tok[0] = '\0';
        (void)cloud_json_get_str(rbuf, end, "nextPageToken", page_tok, sizeof(page_tok));
        if (!page_tok[0]) break;
    }

    free(rbuf);
    *items_out = items;
    *count_out = cnt;
    return true;
}

static const cloud_provider_ops_t GDRIVE_OPS = {
    .id              = "gdrive",
    .display_name    = "Google Drive",
    .refresh_auth    = gdrive_refresh_auth,
    .get_quota       = gdrive_fetch_about,
    .ensure_folder   = gdrive_ensure_folder,
    .move_item       = gdrive_move_item,
    .delete_item     = gdrive_delete_item,
    .upload_stream   = gdrive_upload_stream,
    .download_stream = gdrive_download_stream,
    .list_folder     = gdrive_list_folder,
};

static const cloud_provider_ops_t *const PROVIDERS[] = {
    &GDRIVE_OPS,
    NULL
};

const cloud_provider_ops_t *cloud_find_provider(const char *id) {
    if (!id || !id[0]) return NULL;
    for (int i = 0; PROVIDERS[i]; i++) {
        if (strcmp(PROVIDERS[i]->id, id) == 0) return PROVIDERS[i];
    }
    return NULL;
}
