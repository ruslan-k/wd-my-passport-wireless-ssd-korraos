/* korra_abs.inc — Audiobookshelf-compatible REST API over /mnt/data/Audiobooks.
 *
 * Included into korra-webd.c (single translation unit, shares static helpers).
 * Shared library and resume state; access only via revocable ABS app passwords.
 * API subset: discovery, direct play, individual downloads, progress and bookmarks.
 */

#define ABS_SERVER_VERSION  "2.39.0"
#define ABS_MAX_SESSIONS    32
#define ABS_MAX_PROGRESS    1024
#define ABS_MAX_BOOKMARKS   2048
#define ABS_CACHE_MAGIC     "KABS4"

/* ---------- tiny growable string builder (no 4 MiB cap: large books produce multi-MB JSON) ---------- */

typedef struct { char *b; size_t len, cap; bool oom; } abs_sb_t;

static void abs_sb_init(abs_sb_t *s, size_t cap) {
    s->b = malloc(cap);
    s->len = 0;
    s->cap = s->b ? cap : 0;
    s->oom = (s->b == NULL);
    if (s->b) s->b[0] = '\0';
}

static bool abs_sb_reserve(abs_sb_t *s, size_t add) {
    if (s->oom) return false;
    if (s->len + add + 1 <= s->cap) return true;
    size_t nc = s->cap ? s->cap : 1024;
    while (nc < s->len + add + 1) nc *= 2;
    if (nc > 48U * 1024U * 1024U) { s->oom = true; return false; }
    char *nb = realloc(s->b, nc);
    if (!nb) { s->oom = true; return false; }
    s->b = nb;
    s->cap = nc;
    return true;
}

static void abs_sb_putn(abs_sb_t *s, const char *p, size_t n) {
    if (!abs_sb_reserve(s, n)) return;
    memcpy(s->b + s->len, p, n);
    s->len += n;
    s->b[s->len] = '\0';
}

static void abs_sb_puts(abs_sb_t *s, const char *p) { abs_sb_putn(s, p, strlen(p)); }

static void abs_sb_printf(abs_sb_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void abs_sb_printf(abs_sb_t *s, const char *fmt, ...) {
    if (s->oom) return;
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(s->b + s->len, s->cap - s->len, fmt, ap);
    va_end(ap);
    if (need < 0) return;
    if (s->len + (size_t)need < s->cap) { s->len += (size_t)need; return; }
    if (!abs_sb_reserve(s, (size_t)need)) return;
    va_start(ap, fmt);
    vsnprintf(s->b + s->len, s->cap - s->len, fmt, ap);
    va_end(ap);
    s->len += (size_t)need;
}

/* JSON string literal (or null) with full escaping; invalid UTF-8 bytes are replaced */
static void abs_sb_jstr(abs_sb_t *s, const char *v) {
    if (!v) { abs_sb_puts(s, "null"); return; }
    abs_sb_putn(s, "\"", 1);
    const unsigned char *p = (const unsigned char *)v;
    while (*p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { char e[2] = { '\\', (char)c }; abs_sb_putn(s, e, 2); p++; }
        else if (c == '\n') { abs_sb_putn(s, "\\n", 2); p++; }
        else if (c == '\r') { abs_sb_putn(s, "\\r", 2); p++; }
        else if (c == '\t') { abs_sb_putn(s, "\\t", 2); p++; }
        else if (c < 0x20 || c == 0x7F) { abs_sb_printf(s, "\\u%04x", c); p++; }
        else if (c < 0x80) { abs_sb_putn(s, (const char *)p, 1); p++; }
        else {
            size_t n = ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : ((c & 0xF8) == 0xF0) ? 4 : 0;
            bool ok = n > 0;
            for (size_t i = 1; ok && i < n; i++) if ((p[i] & 0xC0) != 0x80) ok = false;
            if (ok) { abs_sb_putn(s, (const char *)p, n); p += n; }
            else { abs_sb_puts(s, "\\ufffd"); p++; }
        }
    }
    abs_sb_putn(s, "\"", 1);
}

static void abs_sb_jstr_or_null(abs_sb_t *s, const char *v) { abs_sb_jstr(s, (v && v[0]) ? v : NULL); }

static void abs_sb_num(abs_sb_t *s, double v) {
    if (v != v || v > 1e15 || v < -1e15) v = 0;
    char t[48];
    snprintf(t, sizeof(t), "%.3f", v);
    /* trim trailing zeros for compactness */
    char *dot = strchr(t, '.');
    if (dot) {
        char *e = t + strlen(t) - 1;
        while (e > dot && *e == '0') *e-- = '\0';
        if (e == dot) *e = '\0';
    }
    abs_sb_puts(s, t);
}

static void abs_send_sb(int fd, abs_sb_t *s) {
    if (s->oom || !s->b) {
        send_http(fd, 500, "Error", "text/plain; charset=utf-8", NULL, "Out of memory", 13);
    } else {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, s->b, s->len);
    }
    free(s->b);
    s->b = NULL;
}

static void abs_send_text(int fd, int code, const char *status, const char *text) {
    send_http(fd, code, status, "text/plain; charset=utf-8", NULL, text, strlen(text));
}

/* UTF-8 safe bounded copy */
static void abs_cpy(char *dst, size_t dsz, const char *src) {
    if (!dst || dsz == 0) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= dsz) {
        n = dsz - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static double abs_fabs(double x) { return x < 0 ? -x : x; }

static int64_t abs_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------- minimal JSON reader (top-level key lookup, arrays, string unescape) ---------- */

static const char *abs_jws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *abs_jskip(const char *p) {
    p = abs_jws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
        return *p ? p + 1 : NULL;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { p = abs_jskip(p); if (!p) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { depth--; if (depth == 0) return p + 1; }
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
    return p;
}

/* Value pointer for key in the object starting at obj ('{'), only at that object's top level */
static const char *abs_jget(const char *obj, const char *key) {
    const char *p = abs_jws(obj);
    if (!p || *p != '{') return NULL;
    p++;
    size_t kl = strlen(key);
    for (;;) {
        p = abs_jws(p);
        if (!p || !*p || *p == '}') return NULL;
        if (*p != '"') return NULL;
        const char *ks = p + 1;
        const char *ke = abs_jskip(p);
        if (!ke) return NULL;
        bool match = ((size_t)(ke - 1 - ks) == kl && memcmp(ks, key, kl) == 0);
        p = abs_jws(ke);
        if (*p != ':') return NULL;
        p = abs_jws(p + 1);
        if (match) return p;
        p = abs_jskip(p);
        if (!p) return NULL;
        p = abs_jws(p);
        if (*p == ',') p++;
    }
}

static bool abs_jstr(const char *v, char *out, size_t osz) {
    if (!out || osz == 0) return false;
    out[0] = '\0';
    v = abs_jws(v);
    if (!v || *v != '"') return false;
    v++;
    size_t o = 0;
    while (*v && *v != '"') {
        uint32_t cp;
        if (*v == '\\' && v[1]) {
            v++;
            switch (*v) {
                case 'n': cp = '\n'; v++; break;
                case 't': cp = '\t'; v++; break;
                case 'r': cp = '\r'; v++; break;
                case 'b': cp = '\b'; v++; break;
                case 'f': cp = '\f'; v++; break;
                case 'u': {
                    char hx[5] = {0};
                    for (int i = 0; i < 4 && v[1 + i]; i++) hx[i] = v[1 + i];
                    cp = (uint32_t)strtoul(hx, NULL, 16);
                    v += 1 + strlen(hx);
                    if (cp >= 0xD800 && cp <= 0xDBFF && v[0] == '\\' && v[1] == 'u') {
                        char hx2[5] = {0};
                        for (int i = 0; i < 4 && v[2 + i]; i++) hx2[i] = v[2 + i];
                        uint32_t lo = (uint32_t)strtoul(hx2, NULL, 16);
                        if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); v += 2 + strlen(hx2); }
                    }
                    break;
                }
                default: cp = (unsigned char)*v; v++; break;
            }
            char u[4];
            size_t n = 0;
            if (cp < 0x80) u[n++] = (char)cp;
            else if (cp < 0x800) { u[n++] = (char)(0xC0 | (cp >> 6)); u[n++] = (char)(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { u[n++] = (char)(0xE0 | (cp >> 12)); u[n++] = (char)(0x80 | ((cp >> 6) & 0x3F)); u[n++] = (char)(0x80 | (cp & 0x3F)); }
            else { u[n++] = (char)(0xF0 | (cp >> 18)); u[n++] = (char)(0x80 | ((cp >> 12) & 0x3F)); u[n++] = (char)(0x80 | ((cp >> 6) & 0x3F)); u[n++] = (char)(0x80 | (cp & 0x3F)); }
            if (o + n < osz) { memcpy(out + o, u, n); o += n; }
        } else {
            if (o + 1 < osz) out[o++] = *v;
            v++;
        }
    }
    out[o] = '\0';
    return true;
}

static bool abs_jnum(const char *v, double *out) {
    v = abs_jws(v);
    if (!v) return false;
    if (*v == '"') { /* tolerate numeric strings */
        char t[48];
        if (!abs_jstr(v, t, sizeof(t))) return false;
        char *e;
        double d = strtod(t, &e);
        if (e == t || *e || !(d >= -1e15 && d <= 1e15)) return false;
        *out = d;
        return true;
    }
    char *e;
    double d = strtod(v, &e);
    if (e == v || (*e && !strchr(",}] \t\r\n", *e)) || !(d >= -1e15 && d <= 1e15)) return false;
    *out = d;
    return true;
}

static bool abs_jbool(const char *v, bool *out) {
    v = abs_jws(v);
    if (!v) return false;
    if (!strncmp(v, "true", 4)) { *out = true; return true; }
    if (!strncmp(v, "false", 5)) { *out = false; return true; }
    if (*v == '1') { *out = true; return true; }
    if (*v == '0') { *out = false; return true; }
    return false;
}

static bool abs_jget_str(const char *obj, const char *key, char *out, size_t osz) {
    const char *v = abs_jget(obj, key);
    return v && abs_jstr(v, out, osz);
}

static bool abs_jget_num(const char *obj, const char *key, double *out) {
    const char *v = abs_jget(obj, key);
    return v && abs_jnum(v, out);
}

static bool abs_jget_bool(const char *obj, const char *key, bool *out) {
    const char *v = abs_jget(obj, key);
    return v && abs_jbool(v, out);
}

static const char *abs_jarr_first(const char *arr) {
    const char *p = abs_jws(arr);
    if (!p || *p != '[') return NULL;
    p = abs_jws(p + 1);
    return (*p && *p != ']') ? p : NULL;
}

static const char *abs_jarr_next(const char *elem) {
    const char *p = abs_jskip(elem);
    if (!p) return NULL;
    p = abs_jws(p);
    if (*p != ',') return NULL;
    p = abs_jws(p + 1);
    return (*p && *p != ']') ? p : NULL;
}

/* ---------- ids ---------- */

static void abs_uuid(const char *seed, char out[37]) {
    uint8_t h[32];
    if (!sha256_compute((const uint8_t *)seed, strlen(seed), h)) { out[0] = 0; return; }
    h[6] = (uint8_t)((h[6] & 0x0F) | 0x40);
    h[8] = (uint8_t)((h[8] & 0x3F) | 0x80);
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14], h[15]);
}

static bool abs_uuid_random(char out[37]) {
    uint8_t r[16];
    if (!read_urandom(r, sizeof(r))) return false;
    r[6] = (uint8_t)((r[6] & 0x0F) | 0x40);
    r[8] = (uint8_t)((r[8] & 0x3F) | 0x80);
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
    return true;
}

static bool abs_valid_id(const char *s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; }
        else if (!isxdigit((unsigned char)c)) return false;
    }
    return true;
}

static void abs_library_id(char out[37]) { abs_uuid("korra-abs:library:Audiobooks", out); }
static void abs_folder_id(char out[37])  { abs_uuid("korra-abs:folder:Audiobooks", out); }
static void abs_item_id(const char *book, char out[37]) {
    char seed[300];
    snprintf(seed, sizeof(seed), "korra-abs:item:%s", book);
    abs_uuid(seed, out);
}
static void abs_media_id(const char *book, char out[37]) {
    char seed[300];
    snprintf(seed, sizeof(seed), "korra-abs:book:%s", book);
    abs_uuid(seed, out);
}
static void abs_author_id(const char *name, char out[37]) {
    char seed[300];
    snprintf(seed, sizeof(seed), "korra-abs:author:%s", name);
    abs_uuid(seed, out);
}

/* HS256: each random app password has its own revocable signing key. */

static void abs_b64url(const uint8_t *in, size_t n, char *out, size_t osz) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0;
    for (size_t i = 0; i < n && o + 5 < osz; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        if (i + 1 < n) out[o++] = T[(v >> 6) & 63];
        if (i + 2 < n) out[o++] = T[v & 63];
    }
    out[o] = '\0';
}

static size_t abs_b64url_dec(const char *in, size_t n, uint8_t *out, size_t osz) {
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '-' || c == '+') v = 62;
        else if (c == '_' || c == '/') v = 63;
        else if (c == '=') break;
        else return 0;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o + 1 >= osz) return 0;
            out[o++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    out[o] = '\0';
    return o;
}

static bool abs_sign(const char *tid, const char *msg, size_t len, char sig[64]) {
    if (len > 1024 || !tid[0]) return false;
    app_token_rec_t apps[MAX_APP_TOKENS];
    int count = load_app_tokens(apps, MAX_APP_TOKENS);
    uint8_t key[32], buf[64 + 1024], mac[32];
    bool ok = false;
    for (int i = 0; i < count; i++) {
        if (strcmp(apps[i].id, tid) || strcmp(apps[i].scope, "abs")) continue;
        ok = sha256_compute((const uint8_t *)apps[i].hash, strlen(apps[i].hash), key);
        break;
    }
    secure_zero(apps, sizeof(apps));
    if (!ok) return false;
    for (int i = 0; i < 64; i++) buf[i] = (i < 32 ? key[i] : 0) ^ 0x36;
    memcpy(buf + 64, msg, len);
    ok = sha256_compute(buf, 64 + len, mac);
    for (int i = 0; i < 64; i++) buf[i] = (i < 32 ? key[i] : 0) ^ 0x5c;
    memcpy(buf + 64, mac, 32);
    ok = ok && sha256_compute(buf, 96, mac);
    secure_zero(buf, sizeof(buf));
    secure_zero(key, sizeof(key));
    if (ok) abs_b64url(mac, sizeof(mac), sig, 64);
    return ok;
}
static bool abs_make_token(const char *username, const char *tid, const char *type, int64_t ttl_s, char *out, size_t osz) {
    char uid[37];
    char useed[160];
    snprintf(useed, sizeof(useed), "korra-abs:user:%s", username);
    abs_uuid(useed, uid);
    time_t now = time(NULL);
    char payload[512];
    int pl = snprintf(payload, sizeof(payload),
                      "{\"userId\":\"%s\",\"username\":\"%s\",\"type\":\"%s\",\"tid\":\"%s\",\"iat\":%lld,\"exp\":%lld}",
                      uid, username, type, tid, (long long)now, (long long)now + ttl_s);
    if (pl <= 0 || (size_t)pl >= sizeof(payload)) return false;
    char h64[64], p64[720];
    const char *hdr = "{\"alg\":\"HS256\",\"typ\":\"JWT\"}";
    abs_b64url((const uint8_t *)hdr, strlen(hdr), h64, sizeof(h64));
    abs_b64url((const uint8_t *)payload, (size_t)pl, p64, sizeof(p64));
    char signing[800];
    int sl = snprintf(signing, sizeof(signing), "%s.%s", h64, p64);
    char s64[64];
    if (sl <= 0 || (size_t)sl >= sizeof(signing) || !abs_sign(tid, signing, (size_t)sl, s64)) return false;
    int n = snprintf(out, osz, "%s.%s", signing, s64);
    return n > 0 && (size_t)n < osz;
}

typedef struct {
    char username[64];
    char user_id[37];
    char type[16];
    char tid[32];
} abs_principal_t;

static bool abs_verify_token(const char *tok, const char *want_type, abs_principal_t *pr) {
    if (!tok || strlen(tok) > 1024) return false;
    const char *d1 = strchr(tok, '.');
    if (!d1) return false;
    const char *d2 = strchr(d1 + 1, '.');
    if (!d2 || strchr(d2 + 1, '.')) return false;
    char payload[600];
    if (!abs_b64url_dec(d1 + 1, (size_t)(d2 - d1 - 1), (uint8_t *)payload, sizeof(payload))) return false;
    abs_principal_t p;
    memset(&p, 0, sizeof(p));
    if (!abs_jget_str(payload, "username", p.username, sizeof(p.username)) || !p.username[0]) return false;
    (void)abs_jget_str(payload, "userId", p.user_id, sizeof(p.user_id));
    (void)abs_jget_str(payload, "type", p.type, sizeof(p.type));
    (void)abs_jget_str(payload, "tid", p.tid, sizeof(p.tid));
    char sig[64];
    double exp;
    if (!abs_sign(p.tid, tok, (size_t)(d2 - tok), sig) || !ct_streq(sig, d2 + 1) ||
        !abs_jget_num(payload, "exp", &exp) || !(exp > (double)time(NULL))) return false;
    if (strcmp(p.type, want_type) && (strcmp(want_type, "access") || strcmp(p.type, "legacy"))) return false;
    if (pr) *pr = p;
    return true;
}

/* No web cookie fallback: a web session must not mint app tokens. */
static bool abs_authenticate(const char *hdrs, const char *qs, abs_principal_t *pr) {
    char auth[1200] = "";
    if (extract_header_val(hdrs, "Authorization", auth, sizeof(auth)) && strncasecmp(auth, "Bearer ", 7) == 0) {
        const char *t = auth + 7;
        while (*t == ' ') t++;
        if (abs_verify_token(t, "access", pr)) return true;
    }
    char qt[1200] = "";
    if (query_param(qs, "token", qt, sizeof(qt)) && qt[0] && abs_verify_token(qt, "access", pr)) return true;
    return false;
}

/* ---------- library model & per-book index cache ---------- */

typedef struct {
    uint64_t ino;
    uint64_t size;
    int64_t  mtime_ms;
    double   dur;
    uint32_t br;
    uint32_t sr;
    uint8_t  ch;
    char     codec[12];
    char     rel[640];
    char     title[192];
} abs_file_t;

typedef struct {
    double start, end;
    char   title[160];
} abs_chap_t;

typedef struct {
    char     name[256];
    char     id[37];
    char     media_id[37];
    bool     is_dir;
    uint64_t ino;
    int64_t  mtime_ms;
    int64_t  ctime_ms;
    int64_t  added_ms;
    char     title[256];
    char     author[256];
    char     narrator[192];
    char     year[8];
    char     genre[64];
    char     desc[1024];
    uint32_t sig_tracks;
    uint64_t sig_size;
    int64_t  sig_mtime;
    size_t   nfiles;
    size_t   nchaps;
    double   duration;
    uint64_t size;
    int      cover;        /* 0 none, 1 folder image, 2 embedded (cached) */
    char     cover_path[PATH_MAX];
    abs_file_t *files;
    abs_chap_t *chaps;
} abs_book_t;

static void abs_book_free(abs_book_t *b) {
    if (!b) return;
    free(b->files);
    free(b->chaps);
    b->files = NULL;
    b->chaps = NULL;
}

static void abs_cache_dir(char *out, size_t osz) {
    char sd[540];
    web_audiobooks_state_dir(sd, sizeof(sd));
    snprintf(out, osz, "%.540s/abs-cache", sd);
}

static void abs_field_clean(char *s) {
    for (char *p = s; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}

/* Fast signature walk (same as the web list): number of audio tracks, total size, newest mtime */
static void abs_book_signature(const char *full, bool is_dir, const struct stat *st, uint32_t *tracks, uint64_t *size, int64_t *mtime) {
    if (!is_dir) {
        *tracks = 1;
        *size = (uint64_t)st->st_size;
        *mtime = (int64_t)st->st_mtime;
        return;
    }
    ab_book_item_t bi;
    memset(&bi, 0, sizeof(bi));
    ab_count_book_rec(full, &bi, 0);
    *tracks = bi.tracks;
    *size = bi.size;
    *mtime = bi.mtime;
}

static void abs_split_author_title(const char *name, const char *tag_author, char *title, size_t tsz, char *author, size_t asz) {
    snprintf(author, asz, "%s", tag_author ? tag_author : "");
    snprintf(title, tsz, "%s", name);
    const char *dash = strstr(name, " - ");
    if (dash && dash > name && dash[3]) {
        size_t al = (size_t)(dash - name);
        if (!author[0]) {
            snprintf(author, asz, "%.*s", (int)(al < asz - 1 ? al : asz - 1), name);
            snprintf(title, tsz, "%s", dash + 3);
        } else if (strncasecmp(name, author, strlen(author)) == 0 && strlen(author) == al) {
            snprintf(title, tsz, "%s", dash + 3);
        }
    }
}

/* Build (probe) a book index and write it atomically to the cache dir. Returns loaded book in *out if non-NULL. */
static bool abs_index_build(const char *book, const char *full, const struct stat *bst, abs_book_t *out) {
    abs_book_t b;
    memset(&b, 0, sizeof(b));
    snprintf(b.name, sizeof(b.name), "%s", book);
    abs_item_id(book, b.id);
    abs_media_id(b.id, b.media_id);
    b.is_dir = S_ISDIR(bst->st_mode);
    b.ino = (uint64_t)bst->st_ino;
    b.mtime_ms = (int64_t)bst->st_mtime * 1000;
    b.ctime_ms = (int64_t)bst->st_ctime * 1000;
    abs_book_signature(full, b.is_dir, bst, &b.sig_tracks, &b.sig_size, &b.sig_mtime);

    ab_track_vec_t vec;
    memset(&vec, 0, sizeof(vec));
    if (b.is_dir) {
        ab_collect_tracks_rec(full, "", &vec, 0);
        if (vec.cnt > 1) qsort(vec.items, vec.cnt, sizeof(*vec.items), cmp_ab_track);
    } else {
        const char *fmt = ab_audio_fmt(book);
        vec.items = calloc(1, sizeof(*vec.items));
        if (!vec.items || !fmt) { free(vec.items); return false; }
        vec.cnt = 1;
        snprintf(vec.items[0].rel, sizeof(vec.items[0].rel), "%s", book);
        snprintf(vec.items[0].name, sizeof(vec.items[0].name), "%s", book);
        snprintf(vec.items[0].fmt, sizeof(vec.items[0].fmt), "%s", fmt);
        vec.items[0].size = (uint64_t)bst->st_size;
        vec.items[0].mtime = (int64_t)bst->st_mtime;
    }
    if (vec.cnt == 0) { free(vec.items); return false; }

    b.files = calloc(vec.cnt, sizeof(*b.files));
    if (!b.files) { free(vec.items); return false; }
    size_t chap_cap = 0;
    char tag_author[256] = "", tag_narr[192] = "";
    size_t distinct_titles = 0;
    double off = 0;
    for (size_t i = 0; i < vec.cnt; i++) {
        abs_file_t *f = &b.files[b.nfiles];
        char fp[PATH_MAX];
        if (!ab_valid_track_path(vec.items[i].rel)) continue;
        if (b.is_dir) snprintf(fp, sizeof(fp), "%.3400s/%.640s", full, vec.items[i].rel);
        else snprintf(fp, sizeof(fp), "%s", full);
        struct stat fst;
        if (lstat(fp, &fst) != 0 || !S_ISREG(fst.st_mode)) continue;
        korra_am_info_t in;
        if (!korra_am_probe(fp, vec.items[i].fmt, &in)) continue;
        f->ino = (uint64_t)fst.st_ino;
        f->size = (uint64_t)fst.st_size;
        f->mtime_ms = (int64_t)fst.st_mtime * 1000;
        f->dur = in.duration;
        f->br = in.bit_rate;
        f->sr = in.sample_rate;
        f->ch = in.channels;
        snprintf(f->codec, sizeof(f->codec), "%s", in.codec[0] ? in.codec : vec.items[i].fmt);
        snprintf(f->rel, sizeof(f->rel), "%s", vec.items[i].rel);
        snprintf(f->title, sizeof(f->title), "%s", in.title);
        abs_field_clean(f->title);
        if (b.nfiles == 0) {
            snprintf(tag_author, sizeof(tag_author), "%s", in.album_artist[0] ? in.album_artist : in.artist);
            snprintf(tag_narr, sizeof(tag_narr), "%s", in.composer);
            snprintf(b.year, sizeof(b.year), "%s", in.year);
            snprintf(b.genre, sizeof(b.genre), "%s", in.genre);
            snprintf(b.desc, sizeof(b.desc), "%s", in.description);
        }
        if (f->title[0]) {
            bool dup = false;
            for (size_t k = 0; k < b.nfiles && k < 64; k++) if (strcmp(b.files[k].title, f->title) == 0) { dup = true; break; }
            if (!dup) distinct_titles++;
        }
        /* embedded chapters (m4b / CHAP / CHAPTERxxx) shifted by file offset */
        for (size_t c = 0; c < in.nchapters && b.nchaps < AB_MAX_TRACKS; c++) {
            if (b.nchaps >= chap_cap) {
                size_t nc = chap_cap ? chap_cap * 2 : 64;
                abs_chap_t *na = realloc(b.chaps, nc * sizeof(*na));
                if (!na) break;
                b.chaps = na;
                chap_cap = nc;
            }
            abs_chap_t *ch = &b.chaps[b.nchaps++];
            ch->start = off + in.chapters[c].start;
            ch->end = off + in.chapters[c].end;
            snprintf(ch->title, sizeof(ch->title), "%s", in.chapters[c].title);
            abs_field_clean(ch->title);
        }
        off += f->dur;
        b.size += f->size;
        b.nfiles++;
        korra_am_free(&in);
    }
    free(vec.items);
    if (b.nfiles == 0) { abs_book_free(&b); return false; }
    b.duration = off;

    /* No embedded chapters: one chapter per file (tag title when distinct, else filename stem) */
    if (b.nchaps == 0) {
        b.chaps = calloc(b.nfiles, sizeof(*b.chaps));
        if (b.chaps) {
            bool use_tags = distinct_titles * 2 >= (b.nfiles < 64 ? b.nfiles : 64);
            double o = 0;
            for (size_t i = 0; i < b.nfiles; i++) {
                abs_chap_t *ch = &b.chaps[b.nchaps++];
                ch->start = o;
                ch->end = o + b.files[i].dur;
                o = ch->end;
                if (use_tags && b.files[i].title[0]) {
                    abs_cpy(ch->title, sizeof(ch->title), b.files[i].title);
                } else {
                    const char *base = strrchr(b.files[i].rel, '/');
                    base = base ? base + 1 : b.files[i].rel;
                    abs_cpy(ch->title, sizeof(ch->title), base);
                    char *dot = strrchr(ch->title, '.');
                    if (dot && dot != ch->title) *dot = '\0';
                }
            }
        }
    }

    /* Title / author: folder name with "Author - Title" split; tags as fallback */
    char base_name[256];
    snprintf(base_name, sizeof(base_name), "%s", book);
    if (!b.is_dir) { char *dot = strrchr(base_name, '.'); if (dot && dot != base_name) *dot = '\0'; }
    abs_split_author_title(base_name, tag_author, b.title, sizeof(b.title), b.author, sizeof(b.author));
    snprintf(b.narrator, sizeof(b.narrator), "%s", tag_narr);
    abs_field_clean(b.title); abs_field_clean(b.author); abs_field_clean(b.narrator);
    abs_field_clean(b.genre); abs_field_clean(b.desc);

    /* Cover: folder image first, else embedded art of the first file cached next to the index */
    char cdir[600];
    abs_cache_dir(cdir, sizeof(cdir));
    mkdir_p_simple(cdir, 0700);
    if (b.is_dir && ab_find_cover_in_dir(full, b.cover_path, sizeof(b.cover_path), 0)) {
        b.cover = 1;
    } else {
        char fp0[PATH_MAX];
        if (b.is_dir) snprintf(fp0, sizeof(fp0), "%.3400s/%.640s", full, b.files[0].rel);
        else snprintf(fp0, sizeof(fp0), "%s", full);
        uint8_t *img = NULL;
        size_t ilen = 0;
        char mime[24];
        if (korra_am_extract_cover(fp0, &img, &ilen, mime)) {
            const char *ext = strstr(mime, "png") ? "png" : (strstr(mime, "webp") ? "webp" : "jpg");
            char cp[700], tmp[720];
            snprintf(cp, sizeof(cp), "%s/%s.cover.%s", cdir, b.id, ext);
            snprintf(tmp, sizeof(tmp), "%s.tmp.%d", cp, (int)getpid());
            int cfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
            if (cfd >= 0) {
                bool ok = write(cfd, img, ilen) == (ssize_t)ilen;
                close(cfd);
                if (ok && rename(tmp, cp) == 0) { b.cover = 2; snprintf(b.cover_path, sizeof(b.cover_path), "%s", cp); }
                else unlink(tmp);
            }
            free(img);
        }
    }

    /* Preserve first-seen time across rebuilds */
    char ipath[700];
    snprintf(ipath, sizeof(ipath), "%s/%s.idx", cdir, b.id);
    b.added_ms = abs_now_ms();
    FILE *of = fopen(ipath, "r");
    if (of) {
        char line[512];
        while (fgets(line, sizeof(line), of)) {
            if (!strncmp(line, "SUM\t", 4)) {
                char *p = line + 4;
                for (int k = 0; k < 5 && p; k++) { p = strchr(p, '\t'); if (p) p++; }
                if (p) { long long a = atoll(p); if (a > 0) b.added_ms = a; }
                break;
            }
        }
        fclose(of);
    }

    char tmp[720];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", ipath, (int)getpid());
    int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    FILE *wf = wfd >= 0 ? fdopen(wfd, "w") : NULL;
    if (!wf) {
        if (wfd >= 0) close(wfd);
    } else {
        fprintf(wf, "%s\nNAME\t%s\n", ABS_CACHE_MAGIC, book);
        fprintf(wf, "SIG\t%u\t%llu\t%lld\n", b.sig_tracks, (unsigned long long)b.sig_size, (long long)b.sig_mtime);
        fprintf(wf, "SUM\t%zu\t%zu\t%.3f\t%llu\t%d\t%lld\t%lld\n", b.nfiles, b.nchaps, b.duration,
                (unsigned long long)b.size, b.cover, (long long)b.added_ms, (long long)b.ino);
        fprintf(wf, "META\t%s\t%s\t%s\t%s\t%s\n", b.title, b.author, b.narrator, b.year, b.genre);
        fprintf(wf, "COVER\t%s\n", b.cover ? b.cover_path : "");
        fprintf(wf, "DESC\t%s\n", b.desc);
        for (size_t i = 0; i < b.nfiles; i++) {
            const abs_file_t *f = &b.files[i];
            fprintf(wf, "F\t%llu\t%llu\t%lld\t%.3f\t%u\t%u\t%u\t%s\t%s\t%s\n",
                    (unsigned long long)f->ino, (unsigned long long)f->size, (long long)f->mtime_ms, f->dur,
                    f->br, f->sr, (unsigned)f->ch, f->codec, f->rel, f->title);
        }
        for (size_t i = 0; i < b.nchaps; i++)
            fprintf(wf, "C\t%.3f\t%.3f\t%s\n", b.chaps[i].start, b.chaps[i].end, b.chaps[i].title);
        bool ok = !ferror(wf);
        if (fclose(wf) != 0) ok = false;
        if (!ok || rename(tmp, ipath) != 0) unlink(tmp);
    }
    if (out) *out = b;
    else abs_book_free(&b);
    return true;
}

static char *abs_tab_next(char **p) {
    char *s = *p;
    if (!s) return NULL;
    char *t = strchr(s, '\t');
    if (t) { *t = '\0'; *p = t + 1; }
    else { *p = NULL; }
    return s;
}

/* Load cached index; full=false only reads the header (summary/meta/cover) */
static bool abs_index_load(const char *book_id, abs_book_t *b, bool full) {
    memset(b, 0, sizeof(*b));
    char cdir[600], ipath[700];
    abs_cache_dir(cdir, sizeof(cdir));
    snprintf(ipath, sizeof(ipath), "%s/%s.idx", cdir, book_id);
    FILE *f = fopen(ipath, "r");
    if (!f) return false;
    char *line = malloc(4096);
    if (!line) { fclose(f); return false; }
    bool magic = false;
    size_t fcap = 0, ccap = 0;
    snprintf(b->id, sizeof(b->id), "%s", book_id);
    while (fgets(line, 4096, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!magic) { if (strcmp(line, ABS_CACHE_MAGIC) != 0) break; magic = true; continue; }
        char *p = line;
        char *tag = abs_tab_next(&p);
        if (!tag) continue;
        if (!strcmp(tag, "NAME")) { snprintf(b->name, sizeof(b->name), "%s", p ? p : ""); }
        else if (!strcmp(tag, "SIG")) {
            char *a = abs_tab_next(&p), *s = abs_tab_next(&p), *m = abs_tab_next(&p);
            b->sig_tracks = a ? (uint32_t)strtoul(a, NULL, 10) : 0;
            b->sig_size = s ? strtoull(s, NULL, 10) : 0;
            b->sig_mtime = m ? strtoll(m, NULL, 10) : 0;
        } else if (!strcmp(tag, "SUM")) {
            char *nf = abs_tab_next(&p), *nc = abs_tab_next(&p), *du = abs_tab_next(&p), *sz = abs_tab_next(&p);
            char *cv = abs_tab_next(&p), *ad = abs_tab_next(&p), *in = abs_tab_next(&p);
            b->nfiles = nf ? (size_t)strtoul(nf, NULL, 10) : 0;
            b->nchaps = nc ? (size_t)strtoul(nc, NULL, 10) : 0;
            if (b->nfiles > AB_MAX_TRACKS || b->nchaps > AB_MAX_TRACKS || fcap || ccap) { magic = false; break; }
            b->duration = du ? strtod(du, NULL) : 0;
            b->size = sz ? strtoull(sz, NULL, 10) : 0;
            b->cover = cv ? atoi(cv) : 0;
            b->added_ms = ad ? strtoll(ad, NULL, 10) : 0;
            b->ino = in ? strtoull(in, NULL, 10) : 0;
        } else if (!strcmp(tag, "META")) {
            char *t = abs_tab_next(&p), *a = abs_tab_next(&p), *n = abs_tab_next(&p), *y = abs_tab_next(&p), *g = abs_tab_next(&p);
            snprintf(b->title, sizeof(b->title), "%s", t ? t : "");
            snprintf(b->author, sizeof(b->author), "%s", a ? a : "");
            snprintf(b->narrator, sizeof(b->narrator), "%s", n ? n : "");
            snprintf(b->year, sizeof(b->year), "%s", y ? y : "");
            snprintf(b->genre, sizeof(b->genre), "%s", g ? g : "");
        } else if (!strcmp(tag, "COVER")) {
            snprintf(b->cover_path, sizeof(b->cover_path), "%s", p ? p : "");
        } else if (!strcmp(tag, "DESC")) {
            snprintf(b->desc, sizeof(b->desc), "%s", p ? p : "");
            if (!full) break;
        } else if (full && !strcmp(tag, "F")) {
            if (fcap == 0) {
                fcap = b->nfiles ? b->nfiles : 16;
                b->files = calloc(fcap, sizeof(*b->files));
                if (!b->files) break;
                b->nfiles = 0;
            }
            if (b->nfiles >= fcap) {
                size_t nc = fcap * 2;
                abs_file_t *na = realloc(b->files, nc * sizeof(*na));
                if (!na) break;
                b->files = na;
                fcap = nc;
            }
            abs_file_t *fl = &b->files[b->nfiles];
            memset(fl, 0, sizeof(*fl));
            char *ino = abs_tab_next(&p), *sz = abs_tab_next(&p), *mt = abs_tab_next(&p), *du = abs_tab_next(&p);
            char *br = abs_tab_next(&p), *sr = abs_tab_next(&p), *ch = abs_tab_next(&p), *co = abs_tab_next(&p);
            char *rel = abs_tab_next(&p), *ti = abs_tab_next(&p);
            if (!rel || !ab_valid_track_path(rel) || !ab_audio_fmt(rel)) continue;
            fl->ino = strtoull(ino, NULL, 10);
            fl->size = strtoull(sz, NULL, 10);
            fl->mtime_ms = strtoll(mt, NULL, 10);
            fl->dur = strtod(du, NULL);
            fl->br = (uint32_t)strtoul(br, NULL, 10);
            fl->sr = (uint32_t)strtoul(sr, NULL, 10);
            fl->ch = (uint8_t)atoi(ch);
            snprintf(fl->codec, sizeof(fl->codec), "%s", co ? co : "");
            snprintf(fl->rel, sizeof(fl->rel), "%s", rel);
            snprintf(fl->title, sizeof(fl->title), "%s", ti ? ti : "");
            b->nfiles++;
        } else if (full && !strcmp(tag, "C")) {
            if (ccap == 0) {
                ccap = b->nchaps ? b->nchaps : 16;
                b->chaps = calloc(ccap, sizeof(*b->chaps));
                if (!b->chaps) break;
                b->nchaps = 0;
            }
            if (b->nchaps >= ccap) {
                size_t nc = ccap * 2;
                abs_chap_t *na = realloc(b->chaps, nc * sizeof(*na));
                if (!na) break;
                b->chaps = na;
                ccap = nc;
            }
            char *s = abs_tab_next(&p), *e = abs_tab_next(&p);
            if (!e) continue;
            abs_chap_t *c = &b->chaps[b->nchaps++];
            c->start = strtod(s, NULL);
            c->end = strtod(e, NULL);
            snprintf(c->title, sizeof(c->title), "%s", p ? p : "");
        }
    }
    free(line);
    fclose(f);
    if (!magic || !b->name[0]) { abs_book_free(b); return false; }
    if (full && (!b->nfiles || !b->files || (b->nchaps && !b->chaps))) {
        abs_book_free(b);
        return false;
    }
    abs_media_id(b->id, b->media_id);
    return true;
}

/* Root scan entry: book name + stat; resolves stale caches */
typedef struct {
    char     name[256];
    char     id[37];
    bool     is_dir;
    struct stat st;
    uint32_t sig_tracks;
    uint64_t sig_size;
    int64_t  sig_mtime;
} abs_root_ent_t;

static size_t abs_scan_root(abs_root_ent_t **out, bool with_sig) {
    *out = NULL;
    char root[540];
    web_audiobooks_dir(root, sizeof(root));
    DIR *d = opendir(root);
    if (!d) return 0;
    size_t cnt = 0, cap = 0;
    abs_root_ent_t *arr = NULL;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL && cnt < AB_MAX_BOOKS) {
        if (!ab_valid_book_name(de->d_name)) continue;
        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        if (!is_dir && !(S_ISREG(st.st_mode) && st.st_size > 0 && ab_audio_fmt(de->d_name))) continue;
        if (cnt >= cap) {
            size_t nc = cap ? cap * 2 : 64;
            abs_root_ent_t *na = realloc(arr, nc * sizeof(*na));
            if (!na) break;
            arr = na;
            cap = nc;
        }
        abs_root_ent_t *e = &arr[cnt];
        memset(e, 0, sizeof(*e));
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        abs_item_id(e->name, e->id);
        e->is_dir = is_dir;
        e->st = st;
        if (with_sig) {
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%.530s/%.255s", root, de->d_name);
            abs_book_signature(full, is_dir, &st, &e->sig_tracks, &e->sig_size, &e->sig_mtime);
            if (is_dir && e->sig_tracks == 0) continue;
        }
        cnt++;
    }
    closedir(d);
    *out = arr;
    return cnt;
}

static bool abs_find_book(const char *id, abs_root_ent_t *ent) {
    if (!abs_valid_id(id)) return false;
    abs_root_ent_t *arr = NULL;
    size_t n = abs_scan_root(&arr, false);
    bool found = false;
    for (size_t i = 0; i < n; i++) {
        if (strcmp(arr[i].id, id) == 0) { *ent = arr[i]; found = true; break; }
    }
    free(arr);
    return found;
}

static bool abs_cache_fresh(const abs_book_t *b, uint32_t tracks, uint64_t size, int64_t mtime) {
    return b->sig_tracks == tracks && b->sig_size == size && b->sig_mtime == mtime;
}

/* Full book (cached or freshly probed). Synchronous probe only for this one book. */
static bool abs_get_book(const char *id, abs_book_t *b) {
    memset(b, 0, sizeof(*b));
    abs_root_ent_t ent;
    if (!abs_find_book(id, &ent)) return false;
    char root[540], full[PATH_MAX];
    web_audiobooks_dir(root, sizeof(root));
    snprintf(full, sizeof(full), "%.530s/%.255s", root, ent.name);
    uint32_t t; uint64_t s; int64_t m;
    abs_book_signature(full, ent.is_dir, &ent.st, &t, &s, &m);
    if (abs_index_load(id, b, true)) {
        if (abs_cache_fresh(b, t, s, m) && strcmp(b->name, ent.name) == 0) {
            b->is_dir = ent.is_dir;
            b->mtime_ms = (int64_t)ent.st.st_mtime * 1000;
            b->ctime_ms = (int64_t)ent.st.st_ctime * 1000;
            return true;
        }
        abs_book_free(b);
    }
    if (!abs_index_build(ent.name, full, &ent.st, b)) return false;
    return true;
}

/* ---------- background indexer (forked, low priority) ---------- */

static pid_t g_abs_index_pid = -1;

static bool abs_indexing(void) {
    if (g_abs_index_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_abs_index_pid, &st, WNOHANG);
    if (r == g_abs_index_pid || (r < 0 && errno == ECHILD)) { g_abs_index_pid = -1; return false; }
    return true;
}

static void abs_index_kick(void) {
    if (abs_indexing()) return;
    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        if (nice(10) == -1) { /* best effort */ }
        abs_root_ent_t *arr = NULL;
        size_t n = abs_scan_root(&arr, true);
        char root[540];
        web_audiobooks_dir(root, sizeof(root));
        for (size_t i = 0; i < n; i++) {
            abs_book_t b;
            bool fresh = false;
            if (abs_index_load(arr[i].id, &b, false)) {
                fresh = abs_cache_fresh(&b, arr[i].sig_tracks, arr[i].sig_size, arr[i].sig_mtime) && strcmp(b.name, arr[i].name) == 0;
                abs_book_free(&b);
            }
            if (fresh) continue;
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%.530s/%.255s", root, arr[i].name);
            (void)abs_index_build(arr[i].name, full, &arr[i].st, NULL);
        }
        free(arr);
        _exit(0);
    } else if (pid > 0) {
        g_abs_index_pid = pid;
    }
}

/* ---------- progress store (shared with the web player state.conf) ---------- */

typedef struct {
    char    item[37];
    double  cur;
    double  dur;
    bool    fin;
    bool    hide;
    int64_t started;
    int64_t finished;
    int64_t updated;
} abs_prog_t;

typedef struct {
    abs_prog_t *v;
    size_t n;
} abs_progs_t;

static void abs_state_path(const char *name, char *out, size_t osz) {
    char sd[540];
    web_audiobooks_state_dir(sd, sizeof(sd));
    snprintf(out, osz, "%.540s/%s", sd, name);
}

static void abs_progs_load(abs_progs_t *ps) {
    ps->v = calloc(ABS_MAX_PROGRESS, sizeof(*ps->v));
    ps->n = 0;
    if (!ps->v) return;
    char path[640];
    abs_state_path("abs-progress.tsv", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f) && ps->n < ABS_MAX_PROGRESS) {
        abs_prog_t *p = &ps->v[ps->n];
        char id[64];
        double cur, dur;
        int fin, hide;
        long long st, fi, up;
        if (sscanf(line, "%63s %lf %lf %d %d %lld %lld %lld", id, &cur, &dur, &fin, &hide, &st, &fi, &up) == 8 && abs_valid_id(id)) {
            memcpy(p->item, id, sizeof(p->item));
            p->cur = cur; p->dur = dur; p->fin = fin != 0; p->hide = hide != 0;
            p->started = st; p->finished = fi; p->updated = up;
            ps->n++;
        }
    }
    fclose(f);
}

static bool abs_progs_save(const abs_progs_t *ps) {
    if (!ps->v) return false;
    char path[640], tmp[680], dir[540];
    web_audiobooks_state_dir(dir, sizeof(dir));
    mkdir_p_simple(dir, 0700);
    abs_state_path("abs-progress.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) { if (fd >= 0) close(fd); return false; }
    for (size_t i = 0; i < ps->n; i++) {
        const abs_prog_t *p = &ps->v[i];
        fprintf(f, "%s\t%.3f\t%.3f\t%d\t%d\t%lld\t%lld\t%lld\n", p->item, p->cur, p->dur, p->fin ? 1 : 0, p->hide ? 1 : 0,
                (long long)p->started, (long long)p->finished, (long long)p->updated);
    }
    bool ok = !ferror(f);
    if (fflush(f) != 0) ok = false;
    static int64_t s_last_abs_sync_ms = 0;
    int64_t now_ms = mono_now_ms();
    if (now_ms - s_last_abs_sync_ms >= 60000) {
        (void)fsync(fileno(f));
        s_last_abs_sync_ms = now_ms;
    }
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

static abs_prog_t *abs_progs_find(abs_progs_t *ps, const char *item) {
    for (size_t i = 0; i < ps->n; i++) if (strcmp(ps->v[i].item, item) == 0) return &ps->v[i];
    return NULL;
}

static abs_prog_t *abs_progs_upsert(abs_progs_t *ps, const char *item) {
    abs_prog_t *p = abs_progs_find(ps, item);
    if (p) return p;
    if (!ps->v) return NULL;
    if (ps->n >= ABS_MAX_PROGRESS) {
        size_t old = 0;
        for (size_t i = 1; i < ps->n; i++) if (ps->v[i].updated < ps->v[old].updated) old = i;
        ps->v[old] = ps->v[--ps->n];
    }
    p = &ps->v[ps->n++];
    memset(p, 0, sizeof(*p));
    snprintf(p->item, sizeof(p->item), "%s", item);
    return p;
}

/* Track index + in-track position for a global time */
static size_t abs_track_at(const abs_book_t *b, double t, double *pos_in_track, double *start_off) {
    double off = 0;
    for (size_t i = 0; i < b->nfiles; i++) {
        if (t < off + b->files[i].dur || i + 1 == b->nfiles) {
            if (pos_in_track) *pos_in_track = t - off < 0 ? 0 : t - off;
            if (start_off) *start_off = off;
            return i;
        }
        off += b->files[i].dur;
    }
    if (pos_in_track) *pos_in_track = 0;
    if (start_off) *start_off = 0;
    return 0;
}

/* Web player -> ABS: import web positions that are newer than the ABS record */
static void abs_merge_web_state(abs_progs_t *ps) {
    static ino_t  s_merged_ino  = 0;
    static time_t s_merged_sec  = 0;
    static long   s_merged_nsec = 0;
    static off_t  s_merged_sz   = 0;

    char sdir[540], spath[600], ppath[600];
    web_audiobooks_state_dir(sdir, sizeof(sdir));
    snprintf(spath, sizeof(spath), "%s/state.conf", sdir);
    struct stat sst;
    if (stat(spath, &sst) != 0) {
        s_merged_ino = 0;
        return;
    }
    abs_state_path("abs-progress.tsv", ppath, sizeof(ppath));
    struct stat pst;
    bool has_prog_file = (stat(ppath, &pst) == 0);
    if (has_prog_file && sst.st_ino == s_merged_ino &&
        sst.st_mtim.tv_sec == s_merged_sec && sst.st_mtim.tv_nsec == s_merged_nsec &&
        sst.st_size == s_merged_sz) {
        return;
    }

    ab_state_t *st = malloc(sizeof(*st));
    if (!st) return;
    ab_state_load(st);
    bool changed = false;
    for (size_t i = 0; i < st->nbooks; i++) {
        const ab_prog_t *wp = &st->books[i];
        if (!wp->book[0] || wp->updated <= 0) continue;
        char id[37];
        abs_item_id(wp->book, id);
        abs_prog_t *p = abs_progs_find(ps, id);
        int64_t wms = (int64_t)wp->updated * 1000;
        if (p && p->updated / 1000 > wp->updated) continue;
        abs_book_t b;
        if (!abs_index_load(id, &b, true)) continue;
        size_t idx = (size_t)(wp->idx >= 0 ? wp->idx : 0);
        for (size_t k = 0; k < b.nfiles; k++) if (wp->track[0] && strcmp(b.files[k].rel, wp->track) == 0) { idx = k; break; }
        if (idx >= b.nfiles) idx = b.nfiles ? b.nfiles - 1 : 0;
        double off = 0;
        for (size_t k = 0; k < idx && k < b.nfiles; k++) off += b.files[k].dur;
        double cur = off + wp->pos;
        /* Web state has second resolution: compare positions for same-second edits. */
        if (p && abs_fabs(p->cur - cur) < 0.01) { abs_book_free(&b); continue; }
        p = abs_progs_upsert(ps, id);
        if (p) {
            p->cur = cur;
            p->dur = b.duration;
            if (!p->started) p->started = wms;
            p->updated = wms;
            p->fin = b.duration > 0 && cur > 0 && (cur >= b.duration || (b.duration > 10 && cur >= b.duration - 10));
            p->finished = p->fin ? wms : 0;
            changed = true;
        }
        abs_book_free(&b);
    }
    free(st);
    if (!changed || abs_progs_save(ps)) {
        s_merged_ino  = sst.st_ino;
        s_merged_sec  = sst.st_mtim.tv_sec;
        s_merged_nsec = sst.st_mtim.tv_nsec;
        s_merged_sz   = sst.st_size;
    }
}

/* ABS -> web player: write track/position into state.conf so the web UI resumes at the same spot */
static bool abs_push_web_state(const abs_book_t *b, double cur, int64_t when) {
    if (!b || b->nfiles == 0) return false;
    ab_state_t *st = malloc(sizeof(*st));
    if (!st) return false;
    ab_state_load(st);
    double pos = 0;
    size_t idx = abs_track_at(b, cur, &pos, NULL);
    size_t slot = st->nbooks;
    for (size_t i = 0; i < st->nbooks; i++) if (strcmp(st->books[i].book, b->name) == 0) { slot = i; break; }
    if (slot == st->nbooks) {
        if (st->nbooks < AB_MAX_STATE) slot = st->nbooks++;
        else {
            slot = 0;
            for (size_t i = 1; i < st->nbooks; i++) if (st->books[i].updated < st->books[slot].updated) slot = i;
        }
        memset(&st->books[slot], 0, sizeof(st->books[slot]));
    }
    ab_prog_t *wp = &st->books[slot];
    snprintf(wp->book, sizeof(wp->book), "%s", b->name);
    snprintf(wp->track, sizeof(wp->track), "%s", b->files[idx].rel);
    wp->pos = pos;
    wp->dur = b->files[idx].dur;
    wp->idx = (int)idx;
    wp->total = (int)b->nfiles;
    wp->updated = (long)(when / 1000);
    snprintf(st->last_book, sizeof(st->last_book), "%s", b->name);
    bool ok = ab_state_save(st);
    free(st);
    return ok;
}

static bool abs_progress_apply(abs_progs_t *ps, const abs_book_t *b, double cur, double dur, int fin_flag, int64_t when_ms, bool push_web) {
    abs_prog_t *p = abs_progs_upsert(ps, b->id);
    if (!p) return false;
    int64_t now = when_ms > 0 ? when_ms : abs_now_ms();
    if (dur <= 0) dur = b->duration;
    if (cur < 0) cur = 0;
    if (dur > 0 && cur > dur) cur = dur;
    p->cur = cur;
    p->dur = dur;
    if (!p->started) p->started = now;
    p->updated = now;
    bool fin = fin_flag == 1 || (fin_flag < 0 && dur > 0 && cur > 0 && (cur >= dur || (dur > 10 && cur >= dur - 10)));
    if (fin && !p->fin) p->finished = now;
    if (!fin) p->finished = 0;
    p->fin = fin;
    if (fin) p->hide = false;
    return !push_web || abs_push_web_state(b, cur, now);
}

static void abs_prog_json(abs_sb_t *s, const abs_prog_t *p, const char *user_id) {
    char pid[37], seed[120];
    snprintf(seed, sizeof(seed), "korra-abs:progress:%s:%s", user_id, p->item);
    abs_uuid(seed, pid);
    double progress = p->fin ? 1.0 : (p->dur > 0 ? p->cur / p->dur : 0);
    if (progress > 1) progress = 1;
    char mid[37];
    abs_media_id(p->item, mid);
    abs_sb_puts(s, "{\"id\":");
    abs_sb_jstr(s, pid);
    abs_sb_puts(s, ",\"userId\":");
    abs_sb_jstr(s, user_id);
    abs_sb_puts(s, ",\"libraryItemId\":");
    abs_sb_jstr(s, p->item);
    abs_sb_puts(s, ",\"episodeId\":null,\"mediaItemId\":");
    abs_sb_jstr(s, mid);
    abs_sb_puts(s, ",\"mediaItemType\":\"book\",\"duration\":");
    abs_sb_num(s, p->dur);
    abs_sb_puts(s, ",\"progress\":");
    abs_sb_printf(s, "%.6f", progress);
    abs_sb_puts(s, ",\"currentTime\":");
    abs_sb_num(s, p->cur);
    abs_sb_printf(s, ",\"isFinished\":%s,\"hideFromContinueListening\":%s,\"ebookLocation\":null,\"ebookProgress\":null,"
                     "\"lastUpdate\":%lld,\"startedAt\":%lld,\"finishedAt\":",
                  p->fin ? "true" : "false", p->hide ? "true" : "false", (long long)p->updated, (long long)p->started);
    if (p->fin && p->finished) abs_sb_printf(s, "%lld}", (long long)p->finished);
    else abs_sb_puts(s, "null}");
}

/* ---------- bookmarks ---------- */

typedef struct {
    char    item[37];
    double  time;
    int64_t created;
    char    title[200];
} abs_bm_t;

static size_t abs_bms_load(abs_bm_t **out) {
    *out = calloc(ABS_MAX_BOOKMARKS, sizeof(**out));
    if (!*out) return 0;
    char path[640];
    abs_state_path("abs-bookmarks.tsv", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = 0;
    char line[512];
    while (fgets(line, sizeof(line), f) && n < ABS_MAX_BOOKMARKS) {
        line[strcspn(line, "\r\n")] = '\0';
        char *p = line;
        char *id = abs_tab_next(&p), *tm = abs_tab_next(&p), *cr = abs_tab_next(&p);
        if (!id || !tm || !cr || !abs_valid_id(id)) continue;
        abs_bm_t *b = &(*out)[n++];
        snprintf(b->item, sizeof(b->item), "%s", id);
        b->time = strtod(tm, NULL);
        b->created = strtoll(cr, NULL, 10);
        snprintf(b->title, sizeof(b->title), "%s", p ? p : "");
    }
    fclose(f);
    return n;
}

static bool abs_bms_save(const abs_bm_t *v, size_t n) {
    char path[640], tmp[680], dir[540];
    web_audiobooks_state_dir(dir, sizeof(dir));
    mkdir_p_simple(dir, 0700);
    abs_state_path("abs-bookmarks.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) { if (fd >= 0) close(fd); return false; }
    for (size_t i = 0; i < n; i++) fprintf(f, "%s\t%.3f\t%lld\t%s\n", v[i].item, v[i].time, (long long)v[i].created, v[i].title);
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

static void abs_bm_json(abs_sb_t *s, const abs_bm_t *b) {
    abs_sb_puts(s, "{\"libraryItemId\":");
    abs_sb_jstr(s, b->item);
    abs_sb_puts(s, ",\"title\":");
    abs_sb_jstr(s, b->title);
    abs_sb_puts(s, ",\"time\":");
    abs_sb_num(s, b->time);
    abs_sb_printf(s, ",\"createdAt\":%lld}", (long long)b->created);
}

/* ---------- playback sessions ---------- */

typedef struct {
    bool    used;
    bool    closed;
    char    id[37];
    char    item[37];
    char    username[64];
    char    user_id[37];
    int64_t started;
    int64_t updated;
    double  start_time;
    double  cur;
    double  listened;
    double  duration;
    char    device_id[96];
    char    client_name[64];
    char    client_ver[32];
    char    manufacturer[64];
    char    model[64];
    int     sdk;
    char    media_player[32];
    char    ip[48];
} abs_session_t;

static abs_session_t g_abs_sess[ABS_MAX_SESSIONS];
static abs_session_t *abs_sess_find(const char *id, const char *user_id) {
    if (!abs_valid_id(id)) return NULL;
    for (int i = 0; i < ABS_MAX_SESSIONS; i++) {
        abs_session_t *se = &g_abs_sess[i];
        if (se->used && !se->closed && !strcmp(se->id, id) && !strcmp(se->user_id, user_id)) return se;
    }
    return NULL;
}

static abs_session_t *abs_sess_alloc(void) {
    int slot = -1;
    for (int i = 0; i < ABS_MAX_SESSIONS; i++) if (!g_abs_sess[i].used || g_abs_sess[i].closed) { slot = i; break; }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < ABS_MAX_SESSIONS; i++) if (g_abs_sess[i].updated < g_abs_sess[slot].updated) slot = i;
    }
    memset(&g_abs_sess[slot], 0, sizeof(g_abs_sess[slot]));
    g_abs_sess[slot].used = true;
    return &g_abs_sess[slot];
}

static void abs_clean_str(char *s) {
    for (char *p = s; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';
}

/* ---------- JSON builders ---------- */

static const char *abs_mime_for(const abs_file_t *f) {
    const char *ext = strrchr(f->rel, '.');
    if (ext && !strcasecmp(ext, ".webm")) return "audio/webm";
    if (!strcmp(f->codec, "opus") || !strcmp(f->codec, "vorbis") || !strcmp(f->codec, "ogg")) return "audio/ogg";
    if (!strcmp(f->codec, "flac")) return "audio/flac";
    if (!strncmp(f->codec, "pcm", 3)) return "audio/wav";
    if (ext) {
        if (!strcasecmp(ext, ".m4b") || !strcasecmp(ext, ".m4a") || !strcasecmp(ext, ".mp4")) return "audio/mp4";
        if (!strcasecmp(ext, ".aac")) return "audio/aac";
    }
    if (!strcmp(f->codec, "aac") || !strcmp(f->codec, "alac")) return "audio/mp4";
    return "audio/mpeg";
}

static const char *abs_format_name(const abs_file_t *f) {
    const char *m = abs_mime_for(f);
    if (!strcmp(m, "audio/webm")) return "Matroska / WebM";
    if (!strcmp(m, "audio/ogg")) return "Ogg";
    if (!strcmp(m, "audio/flac")) return "FLAC";
    if (!strcmp(m, "audio/mp4")) return "QuickTime / MOV";
    if (!strcmp(m, "audio/wav")) return "WAV / WAVE (Waveform Audio)";
    if (!strcmp(m, "audio/aac")) return "raw ADTS AAC (Advanced Audio Coding)";
    return "MP2/3 (MPEG audio layer 2/3)";
}

static void abs_full_path(const abs_book_t *b, const char *rel, char *out, size_t osz) {
    char root[540];
    web_audiobooks_dir(root, sizeof(root));
    if (b->is_dir) snprintf(out, osz, "%.530s/%.255s/%.640s", root, b->name, rel);
    else snprintf(out, osz, "%.530s/%.255s", root, b->name);
}

static void abs_file_meta_json(abs_sb_t *s, const abs_book_t *b, const abs_file_t *f) {
    char full[PATH_MAX];
    abs_full_path(b, f->rel, full, sizeof(full));
    const char *base = strrchr(f->rel, '/');
    base = base ? base + 1 : f->rel;
    const char *ext = strrchr(base, '.');
    char lext[16] = "";
    if (ext) { snprintf(lext, sizeof(lext), "%s", ext); for (char *p = lext; *p; p++) *p = (char)tolower((unsigned char)*p); }
    char relp[1000];
    if (b->is_dir) snprintf(relp, sizeof(relp), "%s", f->rel);
    else snprintf(relp, sizeof(relp), "%s", b->name);
    abs_sb_puts(s, "{\"filename\":");
    abs_sb_jstr(s, base);
    abs_sb_puts(s, ",\"ext\":");
    abs_sb_jstr(s, lext);
    abs_sb_puts(s, ",\"path\":");
    abs_sb_jstr(s, full);
    abs_sb_puts(s, ",\"relPath\":");
    abs_sb_jstr(s, relp);
    abs_sb_printf(s, ",\"size\":%llu,\"mtimeMs\":%lld,\"ctimeMs\":%lld,\"birthtimeMs\":0}",
                  (unsigned long long)f->size, (long long)f->mtime_ms, (long long)f->mtime_ms);
}

static void abs_authors_json(abs_sb_t *s, const char *author) {
    abs_sb_puts(s, "[");
    if (author && author[0]) {
        /* split on ", " / " & " / ";" into separate authors */
        char tmp[256];
        snprintf(tmp, sizeof(tmp), "%s", author);
        bool first = true;
        char *p = tmp;
        while (p && *p) {
            char *sep = NULL;
            char *c1 = strstr(p, ", "), *c2 = strstr(p, " & "), *c3 = strchr(p, ';');
            sep = c1;
            if (c2 && (!sep || c2 < sep)) sep = c2;
            if (c3 && (!sep || c3 < sep)) sep = c3;
            size_t sl = sep ? (sep == c3 ? 1 : 2 + (sep == c2 ? 1 : 0)) : 0;
            if (sep) *sep = '\0';
            while (*p == ' ') p++;
            if (*p) {
                char aid[37];
                abs_author_id(p, aid);
                abs_sb_printf(s, "%s{\"id\":", first ? "" : ",");
                abs_sb_jstr(s, aid);
                abs_sb_puts(s, ",\"name\":");
                abs_sb_jstr(s, p);
                abs_sb_puts(s, "}");
                first = false;
            }
            p = sep ? sep + sl : NULL;
        }
    }
    abs_sb_puts(s, "]");
}

static void abs_author_lf(const char *author, char *out, size_t osz) {
    /* "First Last" -> "Last, First" (first author only) */
    char one[256];
    snprintf(one, sizeof(one), "%s", author ? author : "");
    char *c = strstr(one, ", ");
    if (c) *c = '\0';
    char *amp = strstr(one, " & ");
    if (amp) *amp = '\0';
    char *sp = strrchr(one, ' ');
    if (sp && sp[1]) { *sp = '\0'; snprintf(out, osz, "%s, %s", sp + 1, one); }
    else snprintf(out, osz, "%s", one);
}

static void abs_metadata_json(abs_sb_t *s, const abs_book_t *b, bool expanded) {
    char lf[300];
    abs_author_lf(b->author, lf, sizeof(lf));
    abs_sb_puts(s, "{\"title\":");
    abs_sb_jstr(s, b->title);
    abs_sb_puts(s, ",\"titleIgnorePrefix\":");
    abs_sb_jstr(s, b->title);
    abs_sb_puts(s, ",\"subtitle\":null,\"authors\":");
    abs_authors_json(s, b->author);
    abs_sb_puts(s, ",\"narrators\":[");
    if (b->narrator[0]) abs_sb_jstr(s, b->narrator);
    abs_sb_puts(s, "],\"series\":[],\"genres\":[");
    if (b->genre[0]) abs_sb_jstr(s, b->genre);
    abs_sb_puts(s, "],\"publishedYear\":");
    abs_sb_jstr_or_null(s, b->year);
    abs_sb_puts(s, ",\"publishedDate\":null,\"publisher\":null,\"description\":");
    abs_sb_jstr_or_null(s, b->desc);
    abs_sb_puts(s, ",\"isbn\":null,\"asin\":null,\"language\":null,\"explicit\":false,\"abridged\":false,\"authorName\":");
    abs_sb_jstr(s, b->author);
    abs_sb_puts(s, ",\"authorNameLF\":");
    abs_sb_jstr(s, lf);
    abs_sb_puts(s, ",\"narratorName\":");
    abs_sb_jstr(s, b->narrator);
    abs_sb_puts(s, ",\"seriesName\":\"\"");
    if (expanded) {
        abs_sb_puts(s, ",\"descriptionPlain\":");
        abs_sb_jstr_or_null(s, b->desc);
    }
    abs_sb_puts(s, "}");
}

static void abs_cover_path_json(abs_sb_t *s, const abs_book_t *b) {
    if (b->cover && b->cover_path[0]) abs_sb_jstr(s, b->cover_path);
    else abs_sb_puts(s, "null");
}

static void abs_item_common_json(abs_sb_t *s, const abs_book_t *b) {
    char lib[37], fol[37], root[540], full[PATH_MAX];
    abs_library_id(lib);
    abs_folder_id(fol);
    web_audiobooks_dir(root, sizeof(root));
    snprintf(full, sizeof(full), "%.530s/%.255s", root, b->name);
    abs_sb_puts(s, "{\"id\":");
    abs_sb_jstr(s, b->id);
    abs_sb_printf(s, ",\"ino\":\"%llu\",\"oldLibraryItemId\":null,\"libraryId\":", (unsigned long long)b->ino);
    abs_sb_jstr(s, lib);
    abs_sb_puts(s, ",\"folderId\":");
    abs_sb_jstr(s, fol);
    abs_sb_puts(s, ",\"path\":");
    abs_sb_jstr(s, full);
    abs_sb_puts(s, ",\"relPath\":");
    abs_sb_jstr(s, b->name);
    int64_t mt = b->mtime_ms ? b->mtime_ms : b->added_ms;
    abs_sb_printf(s, ",\"isFile\":%s,\"mtimeMs\":%lld,\"ctimeMs\":%lld,\"birthtimeMs\":0,\"addedAt\":%lld,\"updatedAt\":%lld,"
                     "\"isMissing\":false,\"isInvalid\":false,\"mediaType\":\"book\"",
                  b->is_dir ? "false" : "true", (long long)mt, (long long)(b->ctime_ms ? b->ctime_ms : mt),
                  (long long)b->added_ms, (long long)(mt > b->added_ms ? mt : b->added_ms));
}

static void abs_item_minified_json(abs_sb_t *s, const abs_book_t *b, const abs_prog_t *prog, const char *user_id, bool with_prog_last) {
    abs_item_common_json(s, b);
    abs_sb_puts(s, ",\"media\":{\"id\":");
    abs_sb_jstr(s, b->media_id);
    abs_sb_puts(s, ",\"metadata\":");
    abs_metadata_json(s, b, false);
    abs_sb_puts(s, ",\"coverPath\":");
    abs_cover_path_json(s, b);
    abs_sb_printf(s, ",\"tags\":[],\"numTracks\":%zu,\"numAudioFiles\":%zu,\"numChapters\":%zu,\"duration\":",
                  b->nfiles, b->nfiles, b->nchaps);
    abs_sb_num(s, b->duration);
    abs_sb_printf(s, ",\"size\":%llu,\"ebookFormat\":null},\"numFiles\":%zu,\"size\":%llu",
                  (unsigned long long)b->size, b->nfiles + (b->cover == 1 ? 1 : 0), (unsigned long long)b->size);
    if (prog) {
        abs_sb_puts(s, ",\"mediaProgress\":");
        abs_prog_json(s, prog, user_id);
        if (with_prog_last) abs_sb_printf(s, ",\"progressLastUpdate\":%lld", (long long)prog->updated);
    }
    abs_sb_puts(s, "}");
}

static void abs_tracks_json(abs_sb_t *s, const abs_book_t *b) {
    abs_sb_puts(s, "[");
    double off = 0;
    for (size_t i = 0; i < b->nfiles; i++) {
        const abs_file_t *f = &b->files[i];
        const char *base = strrchr(f->rel, '/');
        base = base ? base + 1 : f->rel;
        abs_sb_printf(s, "%s{\"index\":%zu,\"startOffset\":", i ? "," : "", i + 1);
        abs_sb_num(s, off);
        abs_sb_puts(s, ",\"duration\":");
        abs_sb_num(s, f->dur);
        abs_sb_puts(s, ",\"title\":");
        abs_sb_jstr(s, base);
        abs_sb_printf(s, ",\"contentUrl\":\"/api/items/%s/file/%llu\",\"mimeType\":\"%s\",\"codec\":", b->id,
                      (unsigned long long)f->ino, abs_mime_for(f));
        abs_sb_jstr(s, f->codec);
        abs_sb_puts(s, ",\"metadata\":");
        abs_file_meta_json(s, b, f);
        abs_sb_puts(s, "}");
        off += f->dur;
    }
    abs_sb_puts(s, "]");
}

static void abs_chapters_json(abs_sb_t *s, const abs_book_t *b) {
    abs_sb_puts(s, "[");
    for (size_t i = 0; i < b->nchaps; i++) {
        abs_sb_printf(s, "%s{\"id\":%zu,\"start\":", i ? "," : "", i);
        abs_sb_num(s, b->chaps[i].start);
        abs_sb_puts(s, ",\"end\":");
        abs_sb_num(s, b->chaps[i].end);
        abs_sb_puts(s, ",\"title\":");
        abs_sb_jstr(s, b->chaps[i].title);
        abs_sb_puts(s, "}");
    }
    abs_sb_puts(s, "]");
}

static void abs_item_expanded_json(abs_sb_t *s, const abs_book_t *b, const abs_prog_t *prog, const char *user_id, bool include_prog) {
    int64_t now = abs_now_ms();
    abs_item_common_json(s, b);
    abs_sb_printf(s, ",\"lastScan\":%lld,\"scanVersion\":\"%s\"", (long long)now, ABS_SERVER_VERSION);
    abs_sb_puts(s, ",\"media\":{\"id\":");
    abs_sb_jstr(s, b->media_id);
    abs_sb_puts(s, ",\"libraryItemId\":");
    abs_sb_jstr(s, b->id);
    abs_sb_puts(s, ",\"metadata\":");
    abs_metadata_json(s, b, true);
    abs_sb_puts(s, ",\"coverPath\":");
    abs_cover_path_json(s, b);
    abs_sb_puts(s, ",\"tags\":[],\"audioFiles\":[");
    for (size_t i = 0; i < b->nfiles; i++) {
        const abs_file_t *f = &b->files[i];
        abs_sb_printf(s, "%s{\"index\":%zu,\"ino\":\"%llu\",\"metadata\":", i ? "," : "", i + 1, (unsigned long long)f->ino);
        abs_file_meta_json(s, b, f);
        abs_sb_printf(s, ",\"addedAt\":%lld,\"updatedAt\":%lld,\"trackNumFromMeta\":%zu,\"discNumFromMeta\":null,"
                         "\"trackNumFromFilename\":%zu,\"discNumFromFilename\":null,\"manuallyVerified\":false,\"exclude\":false,"
                         "\"error\":null,\"format\":\"%s\",\"duration\":",
                      (long long)b->added_ms, (long long)f->mtime_ms, i + 1, i + 1, abs_format_name(f));
        abs_sb_num(s, f->dur);
        abs_sb_printf(s, ",\"bitRate\":%u,\"language\":null,\"codec\":", f->br);
        abs_sb_jstr(s, f->codec);
        abs_sb_printf(s, ",\"timeBase\":\"1/%u\",\"channels\":%u,\"channelLayout\":\"%s\",\"chapters\":[],\"embeddedCoverArt\":null,"
                         "\"metaTags\":{",
                      f->sr ? f->sr : 44100, (unsigned)(f->ch ? f->ch : 2), f->ch == 1 ? "mono" : "stereo");
        if (f->title[0]) { abs_sb_puts(s, "\"tagTitle\":"); abs_sb_jstr(s, f->title); }
        abs_sb_printf(s, "},\"mimeType\":\"%s\"}", abs_mime_for(f));
    }
    abs_sb_puts(s, "],\"chapters\":");
    abs_chapters_json(s, b);
    abs_sb_puts(s, ",\"duration\":");
    abs_sb_num(s, b->duration);
    abs_sb_printf(s, ",\"size\":%llu,\"tracks\":", (unsigned long long)b->size);
    abs_tracks_json(s, b);
    abs_sb_puts(s, ",\"ebookFile\":null},\"libraryFiles\":[");
    for (size_t i = 0; i < b->nfiles; i++) {
        abs_sb_printf(s, "%s{\"ino\":\"%llu\",\"metadata\":", i ? "," : "", (unsigned long long)b->files[i].ino);
        abs_file_meta_json(s, b, &b->files[i]);
        abs_sb_printf(s, ",\"isSupplementary\":false,\"addedAt\":%lld,\"updatedAt\":%lld,\"fileType\":\"audio\"}",
                      (long long)b->added_ms, (long long)b->files[i].mtime_ms);
    }
    if (b->cover == 1 && b->cover_path[0]) {
        struct stat cst;
        if (stat(b->cover_path, &cst) == 0) {
            const char *base = strrchr(b->cover_path, '/');
            base = base ? base + 1 : b->cover_path;
            char root[540];
            web_audiobooks_dir(root, sizeof(root));
            size_t rl = strlen(root);
            const char *rel = (strncmp(b->cover_path, root, rl) == 0 && b->cover_path[rl] == '/') ? b->cover_path + rl + 1 : base;
            const char *slash = strchr(rel, '/');
            const char *item_rel = slash ? slash + 1 : rel;
            const char *ext = strrchr(base, '.');
            char lext[16] = "";
            if (ext) { snprintf(lext, sizeof(lext), "%s", ext); for (char *p = lext; *p; p++) *p = (char)tolower((unsigned char)*p); }
            abs_sb_printf(s, "%s{\"ino\":\"%llu\",\"metadata\":{\"filename\":", b->nfiles ? "," : "", (unsigned long long)cst.st_ino);
            abs_sb_jstr(s, base);
            abs_sb_puts(s, ",\"ext\":");
            abs_sb_jstr(s, lext);
            abs_sb_puts(s, ",\"path\":");
            abs_sb_jstr(s, b->cover_path);
            abs_sb_puts(s, ",\"relPath\":");
            abs_sb_jstr(s, item_rel);
            abs_sb_printf(s, ",\"size\":%lld,\"mtimeMs\":%lld,\"ctimeMs\":%lld,\"birthtimeMs\":0},\"isSupplementary\":false,"
                             "\"addedAt\":%lld,\"updatedAt\":%lld,\"fileType\":\"image\"}",
                          (long long)cst.st_size, (long long)cst.st_mtime * 1000, (long long)cst.st_mtime * 1000,
                          (long long)b->added_ms, (long long)cst.st_mtime * 1000);
        }
    }
    abs_sb_printf(s, "],\"size\":%llu", (unsigned long long)b->size);
    if (include_prog) {
        abs_sb_puts(s, ",\"userMediaProgress\":");
        if (prog) abs_prog_json(s, prog, user_id);
        else abs_sb_puts(s, "null");
    }
    abs_sb_puts(s, "}");
}

static void abs_library_json(abs_sb_t *s) {
    char lib[37], fol[37], root[540];
    abs_library_id(lib);
    abs_folder_id(fol);
    web_audiobooks_dir(root, sizeof(root));
    struct stat st;
    int64_t created = stat(root, &st) == 0 ? (int64_t)st.st_ctime * 1000 : 0;
    int64_t now = created;
    abs_sb_puts(s, "{\"id\":");
    abs_sb_jstr(s, lib);
    abs_sb_puts(s, ",\"name\":\"Audiobooks\",\"folders\":[{\"id\":");
    abs_sb_jstr(s, fol);
    abs_sb_puts(s, ",\"fullPath\":");
    abs_sb_jstr(s, root);
    abs_sb_puts(s, ",\"libraryId\":");
    abs_sb_jstr(s, lib);
    abs_sb_printf(s, ",\"addedAt\":%lld}],\"displayOrder\":1,\"icon\":\"audiobookshelf\",\"mediaType\":\"book\",\"provider\":\"google\","
                     "\"settings\":{\"coverAspectRatio\":1,\"disableWatcher\":true,\"autoScanCronExpression\":null,"
                     "\"skipMatchingMediaWithAsin\":false,\"skipMatchingMediaWithIsbn\":false,\"audiobooksOnly\":true,"
                     "\"hideSingleBookSeries\":false,\"onlyShowLaterBooksInContinueSeries\":false,"
                     "\"metadataPrecedence\":[\"folderStructure\",\"audioMetatags\"],\"markAsFinishedPercentComplete\":null,"
                     "\"markAsFinishedTimeRemaining\":10,\"epubsAllowScriptedContent\":false},"
                     "\"lastScan\":%lld,\"lastScanVersion\":\"%s\",\"createdAt\":%lld,\"lastUpdate\":%lld}",
                  (long long)created, (long long)now, ABS_SERVER_VERSION, (long long)created, (long long)now);
}

static void abs_server_settings_json(abs_sb_t *s) {
    abs_sb_printf(s, "{\"id\":\"server-settings\",\"scannerFindCovers\":false,\"scannerCoverProvider\":\"google\","
                     "\"scannerParseSubtitle\":false,\"scannerPreferMatchedMetadata\":false,\"scannerDisableWatcher\":true,"
                     "\"storeCoverWithItem\":false,\"storeMetadataWithItem\":false,\"metadataFileFormat\":\"json\","
                     "\"rateLimitLoginRequests\":10,\"rateLimitLoginWindow\":600000,\"allowIframe\":false,"
                     "\"backupSchedule\":false,\"backupsToKeep\":2,\"maxBackupSize\":1,\"loggerDailyLogsToKeep\":7,"
                     "\"loggerScannerLogsToKeep\":2,\"homeBookshelfView\":1,\"bookshelfView\":1,"
                     "\"podcastEpisodeSchedule\":\"0 * * * *\",\"sortingIgnorePrefix\":false,\"sortingPrefixes\":[\"the\",\"a\"],"
                     "\"chromecastEnabled\":false,\"dateFormat\":\"MM/dd/yyyy\",\"timeFormat\":\"HH:mm\",\"language\":\"en-us\","
                     "\"logLevel\":2,\"version\":\"%s\",\"buildNumber\":0,\"authLoginCustomMessage\":null,"
                     "\"authActiveAuthMethods\":[\"local\"]}",
                  ABS_SERVER_VERSION);
}

static void abs_user_json(abs_sb_t *s, const abs_principal_t *pr, const char *token, const char *access, const char *refresh) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_bm_t *bms = NULL;
    size_t nbm = abs_bms_load(&bms);
    int64_t now = abs_now_ms();
    abs_sb_puts(s, "{\"id\":");
    abs_sb_jstr(s, pr->user_id);
    abs_sb_puts(s, ",\"username\":");
    abs_sb_jstr(s, pr->username);
    abs_sb_puts(s, ",\"email\":null,\"type\":\"user\",\"token\":");
    char legacy_tok[900] = "";
    if (!token && abs_make_token(pr->username, pr->tid, "legacy", 365 * 86400, legacy_tok, sizeof(legacy_tok))) token = legacy_tok;
    abs_sb_jstr(s, token);
    abs_sb_puts(s, ",\"mediaProgress\":[");
    for (size_t i = 0; i < ps.n; i++) {
        if (i) abs_sb_puts(s, ",");
        abs_prog_json(s, &ps.v[i], pr->user_id);
    }
    abs_sb_puts(s, "],\"seriesHideFromContinueListening\":[],\"bookmarks\":[");
    for (size_t i = 0; i < nbm; i++) {
        if (i) abs_sb_puts(s, ",");
        abs_bm_json(s, &bms[i]);
    }
    abs_sb_printf(s, "],\"isActive\":true,\"isLocked\":false,\"lastSeen\":%lld,\"createdAt\":0,"
                     "\"permissions\":{\"download\":true,\"update\":false,\"delete\":false,\"upload\":false,\"createEreader\":false,"
                     "\"accessAllLibraries\":true,\"accessAllTags\":true,\"accessExplicitContent\":true,"
                     "\"selectedTagsNotAccessible\":false},\"librariesAccessible\":[],\"itemTagsSelected\":[],\"hasOpenIDLink\":false",
                  (long long)now);
    if (access) { abs_sb_puts(s, ",\"accessToken\":"); abs_sb_jstr(s, access); }
    if (access) { abs_sb_puts(s, ",\"refreshToken\":"); abs_sb_jstr(s, refresh); }
    abs_sb_puts(s, "}");
    free(ps.v);
    free(bms);
}

static void abs_login_payload(abs_sb_t *s, const abs_principal_t *pr, const char *token, const char *access, const char *refresh) {
    char lib[37];
    abs_library_id(lib);
    abs_sb_puts(s, "{\"user\":");
    abs_user_json(s, pr, token, access, refresh);
    abs_sb_puts(s, ",\"userDefaultLibraryId\":");
    abs_sb_jstr(s, lib);
    abs_sb_puts(s, ",\"serverSettings\":");
    abs_server_settings_json(s);
    abs_sb_puts(s, ",\"ereaderDevices\":[],\"Source\":\"korraos\"}");
}

/* ---------- streaming ---------- */

static void abs_send_file(int fd, const char *full, const char *mime, const char *hdrs, bool head_only, const char *dl_name, bool immutable) {
    /* Cached paths may outlive a renamed directory. Never follow symlinks, even in parents. */
    char root[540], cache[600], path[PATH_MAX];
    web_audiobooks_dir(root, sizeof(root));
    abs_cache_dir(cache, sizeof(cache));
    size_t rlen = strlen(root), clen = strlen(cache);
    bool in_library = !strncmp(full, root, rlen) && full[rlen] == '/' && ab_valid_track_path(full + rlen + 1);
    bool in_cache = immutable && !strncmp(full, cache, clen) && full[clen] == '/' && !strchr(full + clen + 1, '/');
    int afd = -1;
    if ((in_library || in_cache) && (immutable ? ab_img_mime(full) != NULL : ab_audio_fmt(full) != NULL)) {
        snprintf(path, sizeof(path), "%s", full + strlen(g_data_root) + 1);
        afd = open(g_data_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        char *part = path, *next;
        while (afd >= 0) {
            next = strchr(part, '/');
            if (next) *next++ = 0;
            int child = openat(afd, part, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (next ? O_DIRECTORY : O_NONBLOCK));
            close(afd);
            afd = child;
            if (!next) break;
            part = next;
        }
    }
    struct stat st;
    if (afd < 0 || fstat(afd, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (afd >= 0) close(afd);
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return;
    }
    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool is_range = false;
    char rng[128] = "";
    if (extract_header_val(hdrs, "Range", rng, sizeof(rng)) && strncasecmp(rng, "bytes=", 6) == 0 && !strchr(rng, ',')) {
        const char *p = rng + 6;
        const char *dash = strchr(p, '-');
        if (dash) {
            if (dash == p) { /* suffix range */
                int64_t suf = strtoll(dash + 1, NULL, 10);
                if (suf > 0) { start = total > suf ? total - suf : 0; end = total - 1; }
                else start = total;
            } else {
                start = strtoll(p, NULL, 10);
                if (dash[1] != '\0') end = strtoll(dash + 1, NULL, 10);
            }
            if (end >= total) end = total - 1;
            if (start >= 0 && start <= end && total > 0) is_range = true;
            else {
                close(afd);
                char eh[96];
                snprintf(eh, sizeof(eh), "Content-Range: bytes */%lld\r\n", (long long)total);
                send_http(fd, 416, "Range Not Satisfiable", "text/plain", eh, "Bad Range", 9);
                return;
            }
        }
    }
    int64_t send_len = total > 0 ? end - start + 1 : 0;
    char disp[1100] = "";
    if (dl_name && dl_name[0]) {
        char enc[900];
        size_t o = 0;
        for (const unsigned char *q = (const unsigned char *)dl_name; *q && o + 4 < sizeof(enc); q++) {
            if (isalnum(*q) || *q == '.' || *q == '-' || *q == '_') enc[o++] = (char)*q;
            else o += (size_t)snprintf(enc + o, sizeof(enc) - o, "%%%02X", *q);
        }
        enc[o] = '\0';
        snprintf(disp, sizeof(disp), "Content-Disposition: attachment; filename=\"download%s\"; filename*=UTF-8''%s\r\n",
                 strrchr(dl_name, '.') ? strrchr(dl_name, '.') : "", enc);
    }
    char rhdr[1800];
    int hn = is_range
        ? snprintf(rhdr, sizeof(rhdr),
                   "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\n"
                   "Content-Range: bytes %lld-%lld/%lld\r\nContent-Length: %lld\r\nCache-Control: %s\r\n%sConnection: close\r\n\r\n",
                   mime, (long long)start, (long long)end, (long long)total, (long long)send_len,
                   immutable ? "private, max-age=86400" : "no-store", disp)
        : snprintf(rhdr, sizeof(rhdr),
                   "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Length: %lld\r\n"
                   "Cache-Control: %s\r\n%sConnection: close\r\n\r\n",
                   mime, (long long)send_len, immutable ? "private, max-age=86400" : "no-store", disp);
    if (hn <= 0 || (size_t)hn >= sizeof(rhdr)) { close(afd); abs_send_text(fd, 500, "Error", "Header overflow"); return; }
    if (head_only) {
        (void)net_write_all(fd, rhdr, (size_t)hn);
        close(afd);
        return;
    }
    if (send_len > 65536) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(afd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (net_write_all(fd, rhdr, (size_t)hn) == hn) stream_fd_to_client(fd, afd, start, send_len);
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
    if (net_write_all(fd, rhdr, (size_t)hn) == hn) stream_fd_to_client(fd, afd, start, send_len);
    close(afd);
}

static const abs_file_t *abs_find_file_ino(const abs_book_t *b, const char *ino_s) {
    char *e;
    unsigned long long ino = strtoull(ino_s, &e, 10);
    if (e == ino_s || *e) return NULL;
    for (size_t i = 0; i < b->nfiles; i++) if (b->files[i].ino == ino) return &b->files[i];
    return NULL;
}

/* ---------- route handlers ---------- */

static void abs_handle_status(int fd) {
    abs_sb_t s;
    abs_sb_init(&s, 512);
    abs_sb_printf(&s, "{\"app\":\"audiobookshelf\",\"serverVersion\":\"%s\",\"isInit\":true,\"language\":\"en-us\","
                      "\"authMethods\":[\"local\"],\"authFormData\":{\"authLoginCustomMessage\":null,"
                      "\"authOpenIDButtonText\":\"Login with OpenId\",\"authOpenIDAutoLaunch\":false}}",
                  ABS_SERVER_VERSION);
    abs_send_sb(fd, &s);
}

static void abs_issue_and_send(int fd, const abs_principal_t *pr, bool with_refresh) {
    char legacy[900], access[900], refresh[900];
    if (!abs_make_token(pr->username, pr->tid, "legacy", 365 * 86400, legacy, sizeof(legacy)) ||
        !abs_make_token(pr->username, pr->tid, "access", 7 * 86400, access, sizeof(access)) ||
        !abs_make_token(pr->username, pr->tid, "refresh", 365 * 86400, refresh, sizeof(refresh))) {
        abs_send_text(fd, 500, "Error", "Token generation failed");
        return;
    }
    abs_sb_t s;
    abs_sb_init(&s, 8192);
    abs_login_payload(&s, pr, legacy, access, with_refresh ? refresh : NULL);
    abs_send_sb(fd, &s);
    abs_index_kick();
}

static void abs_handle_login(int fd, const char *body, uint32_t peer_ip) {
    time_t now = time(NULL);
    login_rate_t *lr = get_login_slot(peer_ip);
    if (lr->locked_until > now) { abs_send_text(fd, 429, "Too Many Requests", "Too many login attempts"); return; }
    char user[64] = "", pw[160] = "";
    (void)abs_jget_str(body, "username", user, sizeof(user));
    (void)abs_jget_str(body, "password", pw, sizeof(pw));
    abs_principal_t pr;
    memset(&pr, 0, sizeof(pr));
    bool ok = strlen(user) == 14 && strlen(pw) == 24 && verify_app_token(user, pw, "abs");
    secure_zero(pw, sizeof(pw));
    if (!ok) {
        if (now - lr->window_start > LOGIN_WINDOW_S) { lr->window_start = now; lr->fails = 0; }
        if (++lr->fails >= LOGIN_MAX_FAILS) { lr->locked_until = now + LOGIN_LOCKOUT_S; lr->fails = 0; }
        abs_send_text(fd, 401, "Unauthorized", "Unauthorized");
        return;
    }
    lr->fails = 0;
    lr->locked_until = 0;
    snprintf(pr.username, sizeof(pr.username), "%s", user);
    snprintf(pr.tid, sizeof(pr.tid), "%.8s", user + 6);
    char seed[96];
    snprintf(seed, sizeof(seed), "korra-abs:user:%s", user);
    abs_uuid(seed, pr.user_id);
    snprintf(pr.type, sizeof(pr.type), "access");
    abs_issue_and_send(fd, &pr, true);
}

static void abs_handle_refresh(int fd, const char *hdrs, const char *body) {
    char rt[1200] = "";
    if (!extract_header_val(hdrs, "x-refresh-token", rt, sizeof(rt)))
        (void)abs_jget_str(body, "refreshToken", rt, sizeof(rt));
    abs_principal_t pr;
    if (!rt[0] || !abs_verify_token(rt, "refresh", &pr)) { abs_send_text(fd, 401, "Unauthorized", "Unauthorized"); return; }
    abs_issue_and_send(fd, &pr, true);
}

typedef struct {
    abs_book_t *v;
    size_t n;
} abs_books_t;

static int abs_cmp_title(const void *a, const void *b) {
    const abs_book_t *x = a, *y = b;
    return ab_natcmp_seg(x->title, strlen(x->title), y->title, strlen(y->title));
}

/* All books with cached summaries; kicks background indexing for missing/stale ones */
static void abs_books_summary(abs_books_t *out) {
    out->v = NULL;
    out->n = 0;
    abs_root_ent_t *arr = NULL;
    size_t n = abs_scan_root(&arr, true);
    if (n == 0) { free(arr); return; }
    out->v = calloc(n, sizeof(*out->v));
    if (!out->v) { free(arr); return; }
    bool stale = false;
    for (size_t i = 0; i < n; i++) {
        abs_book_t b;
        bool have = abs_index_load(arr[i].id, &b, false);
        if (!have || !abs_cache_fresh(&b, arr[i].sig_tracks, arr[i].sig_size, arr[i].sig_mtime) || strcmp(b.name, arr[i].name)) {
            stale = true;
            if (!have) {
                /* placeholder until indexed: folder name, track count, size */
                memset(&b, 0, sizeof(b));
                snprintf(b.name, sizeof(b.name), "%s", arr[i].name);
                snprintf(b.id, sizeof(b.id), "%s", arr[i].id);
                abs_media_id(b.id, b.media_id);
                char base[256];
                snprintf(base, sizeof(base), "%s", arr[i].name);
                if (!arr[i].is_dir) { char *dot = strrchr(base, '.'); if (dot && dot != base) *dot = '\0'; }
                abs_split_author_title(base, "", b.title, sizeof(b.title), b.author, sizeof(b.author));
                b.nfiles = arr[i].sig_tracks;
                b.size = arr[i].sig_size;
                b.ino = (uint64_t)arr[i].st.st_ino;
                b.added_ms = (int64_t)arr[i].st.st_mtime * 1000;
            }
        }
        b.is_dir = arr[i].is_dir;
        b.mtime_ms = (int64_t)arr[i].st.st_mtime * 1000;
        b.ctime_ms = (int64_t)arr[i].st.st_ctime * 1000;
        out->v[out->n++] = b;
    }
    free(arr);
    if (stale) abs_index_kick();
    qsort(out->v, out->n, sizeof(*out->v), abs_cmp_title);
}

static void abs_books_free(abs_books_t *bs) {
    for (size_t i = 0; i < bs->n; i++) abs_book_free(&bs->v[i]);
    free(bs->v);
    bs->v = NULL;
    bs->n = 0;
}

typedef struct { const abs_book_t *b; const abs_prog_t *p; double key_d; int64_t key_i; } abs_sort_ent_t;
static int g_abs_sort_desc = 0;
static int g_abs_sort_mode = 0; /* 0 title,1 author,2 added,3 size,4 duration,5 mtime,6 progress */

static int abs_cmp_sort(const void *a, const void *b) {
    const abs_sort_ent_t *x = a, *y = b;
    int r = 0;
    switch (g_abs_sort_mode) {
        case 1: r = ab_natcmp_seg(x->b->author, strlen(x->b->author), y->b->author, strlen(y->b->author)); break;
        case 2: case 5: case 6: r = (x->key_i < y->key_i) ? -1 : (x->key_i > y->key_i); break;
        case 3: case 4: r = (x->key_d < y->key_d) ? -1 : (x->key_d > y->key_d); break;
        default: break;
    }
    if (r == 0) r = ab_natcmp_seg(x->b->title, strlen(x->b->title), y->b->title, strlen(y->b->title));
    return g_abs_sort_desc ? -r : r;
}

static void abs_handle_items(int fd, const char *qs, const abs_principal_t *pr) {
    char sort[64] = "media.metadata.title", desc_s[8] = "0", filter[512] = "", lim_s[16] = "0", page_s[16] = "0", inc[128] = "";
    (void)query_param(qs, "sort", sort, sizeof(sort));
    (void)query_param(qs, "desc", desc_s, sizeof(desc_s));
    (void)query_param(qs, "filter", filter, sizeof(filter));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    (void)query_param(qs, "page", page_s, sizeof(page_s));
    (void)query_param(qs, "include", inc, sizeof(inc));
    long limit = atol(lim_s), page = atol(page_s);
    if (limit < 0) limit = 0;
    if (page < 0) page = 0;
    bool include_prog = strstr(inc, "progress") != NULL;

    abs_books_t bs;
    abs_books_summary(&bs);
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);

    /* filter: "<group>.<base64(value)>" */
    char fgroup[32] = "", fval[256] = "";
    if (filter[0]) {
        char *dot = strchr(filter, '.');
        if (dot) {
            snprintf(fgroup, sizeof(fgroup), "%.*s", (int)(dot - filter), filter);
            char tmp[300];
            snprintf(tmp, sizeof(tmp), "%s", dot + 1);
            web_b64_decode(tmp, fval, sizeof(fval));
        }
    }
    abs_sort_ent_t *ents = calloc(bs.n ? bs.n : 1, sizeof(*ents));
    size_t ne = 0;
    for (size_t i = 0; ents && i < bs.n; i++) {
        const abs_book_t *b = &bs.v[i];
        const abs_prog_t *p = abs_progs_find(&ps, b->id);
        if (fgroup[0]) {
            if (!strcmp(fgroup, "progress")) {
                bool fin = p && p->fin, inprog = p && !p->fin && p->cur > 0;
                if (!strcmp(fval, "finished") && !fin) continue;
                if (!strcmp(fval, "in-progress") && !inprog) continue;
                if (!strcmp(fval, "not-started") && (fin || inprog)) continue;
                if (!strcmp(fval, "not-finished") && fin) continue;
            } else if (!strcmp(fgroup, "authors")) {
                char aid[37];
                abs_author_id(b->author, aid);
                if (strcmp(aid, fval) != 0 && !strstr(b->author, fval)) {
                    /* match any of multiple authors */
                    abs_sb_t tmp;
                    abs_sb_init(&tmp, 256);
                    abs_authors_json(&tmp, b->author);
                    bool hit = tmp.b && strstr(tmp.b, fval);
                    free(tmp.b);
                    if (!hit) continue;
                }
            } else if (!strcmp(fgroup, "narrators")) {
                if (strcmp(b->narrator, fval) != 0) continue;
            } else if (!strcmp(fgroup, "genres")) {
                if (strcmp(b->genre, fval) != 0) continue;
            } else if (!strcmp(fgroup, "series") || !strcmp(fgroup, "tags") || !strcmp(fgroup, "publishers") ||
                       !strcmp(fgroup, "languages") || !strcmp(fgroup, "collections")) {
                continue; /* no series/tags in a folder library */
            }
        }
        abs_sort_ent_t *e = &ents[ne++];
        e->b = b;
        e->p = p;
        e->key_d = 0;
        e->key_i = 0;
    }
    g_abs_sort_desc = (desc_s[0] == '1' || !strcmp(desc_s, "true"));
    g_abs_sort_mode = 0;
    if (strstr(sort, "authorName")) g_abs_sort_mode = 1;
    else if (!strcmp(sort, "addedAt")) g_abs_sort_mode = 2;
    else if (!strcmp(sort, "size")) g_abs_sort_mode = 3;
    else if (!strcmp(sort, "media.duration")) g_abs_sort_mode = 4;
    else if (!strcmp(sort, "mtimeMs") || !strcmp(sort, "birthtimeMs")) g_abs_sort_mode = 5;
    else if (!strcmp(sort, "progress")) g_abs_sort_mode = 6;
    for (size_t i = 0; i < ne; i++) {
        abs_sort_ent_t *e = &ents[i];
        if (g_abs_sort_mode == 2) e->key_i = e->b->added_ms;
        else if (g_abs_sort_mode == 3) e->key_d = (double)e->b->size;
        else if (g_abs_sort_mode == 4) e->key_d = e->b->duration;
        else if (g_abs_sort_mode == 5) e->key_i = e->b->mtime_ms;
        else if (g_abs_sort_mode == 6) e->key_i = e->p ? e->p->updated : 0;
    }
    if (!strcmp(sort, "random")) {
        for (size_t i = ne; i > 1; i--) { size_t j = (size_t)rand() % i; abs_sort_ent_t t = ents[i - 1]; ents[i - 1] = ents[j]; ents[j] = t; }
    } else if (ne > 1) {
        qsort(ents, ne, sizeof(*ents), abs_cmp_sort);
    }
    size_t start = limit > 0 && (size_t)page > ne / (size_t)limit ? ne : (size_t)page * (size_t)limit;
    size_t stop = limit > 0 ? start + (size_t)limit : ne;
    if (stop > ne) stop = ne;
    abs_sb_t s;
    abs_sb_init(&s, 65536);
    abs_sb_puts(&s, "{\"results\":[");
    for (size_t i = start; i < stop; i++) {
        if (i > start) abs_sb_puts(&s, ",");
        abs_item_minified_json(&s, ents[i].b, include_prog ? ents[i].p : NULL, pr->user_id, false);
    }
    abs_sb_printf(&s, "],\"total\":%zu,\"limit\":%ld,\"page\":%ld,\"sortBy\":", ne, limit, page);
    abs_sb_jstr(&s, sort);
    abs_sb_printf(&s, ",\"sortDesc\":%s,\"filterBy\":", g_abs_sort_desc ? "true" : "false");
    abs_sb_jstr_or_null(&s, filter);
    abs_sb_printf(&s, ",\"mediaType\":\"book\",\"minified\":true,\"collapseseries\":false,\"include\":");
    abs_sb_jstr(&s, inc);
    abs_sb_printf(&s, ",\"offset\":%zu}", start);
    abs_send_sb(fd, &s);
    free(ents);
    free(ps.v);
    abs_books_free(&bs);
}

static int abs_cmp_prog_upd(const void *a, const void *b) {
    const abs_sort_ent_t *x = a, *y = b;
    return (x->key_i > y->key_i) ? -1 : (x->key_i < y->key_i);
}

static void abs_handle_personalized(int fd, const abs_principal_t *pr) {
    abs_books_t bs;
    abs_books_summary(&bs);
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_sort_ent_t *cont = calloc(bs.n ? bs.n : 1, sizeof(*cont));
    abs_sort_ent_t *recent = calloc(bs.n ? bs.n : 1, sizeof(*recent));
    abs_sort_ent_t *again = calloc(bs.n ? bs.n : 1, sizeof(*again));
    size_t nc = 0, nr = 0, na = 0;
    for (size_t i = 0; cont && recent && again && i < bs.n; i++) {
        const abs_prog_t *p = abs_progs_find(&ps, bs.v[i].id);
        if (p && !p->fin && !p->hide && p->cur > 0) { cont[nc].b = &bs.v[i]; cont[nc].p = p; cont[nc].key_i = p->updated; nc++; }
        if (p && p->fin) { again[na].b = &bs.v[i]; again[na].p = p; again[na].key_i = p->finished; na++; }
        recent[nr].b = &bs.v[i]; recent[nr].p = p; recent[nr].key_i = bs.v[i].added_ms; nr++;
    }
    if (nc > 1) qsort(cont, nc, sizeof(*cont), abs_cmp_prog_upd);
    if (nr > 1) qsort(recent, nr, sizeof(*recent), abs_cmp_prog_upd);
    if (na > 1) qsort(again, na, sizeof(*again), abs_cmp_prog_upd);
    abs_sb_t s;
    abs_sb_init(&s, 32768);
    abs_sb_puts(&s, "[");
    bool first = true;
    struct { const char *id, *label, *key; abs_sort_ent_t *v; size_t n; bool last; } shelves[3] = {
        { "continue-listening", "Continue Listening", "LabelContinueListening", cont, nc, true },
        { "recently-added", "Recently Added", "LabelRecentlyAdded", recent, nr > 12 ? 12 : nr, false },
        { "listen-again", "Listen Again", "LabelListenAgain", again, na > 12 ? 12 : na, true },
    };
    for (int k = 0; k < 3; k++) {
        if (shelves[k].n == 0) continue;
        abs_sb_printf(&s, "%s{\"id\":\"%s\",\"label\":\"%s\",\"labelStringKey\":\"%s\",\"type\":\"book\",\"entities\":[",
                      first ? "" : ",", shelves[k].id, shelves[k].label, shelves[k].key);
        for (size_t i = 0; i < shelves[k].n; i++) {
            if (i) abs_sb_puts(&s, ",");
            abs_item_minified_json(&s, shelves[k].v[i].b, shelves[k].v[i].p, pr->user_id, shelves[k].last && shelves[k].v[i].p);
        }
        abs_sb_printf(&s, "],\"total\":%zu}", shelves[k].n);
        first = false;
    }
    abs_sb_puts(&s, "]");
    abs_send_sb(fd, &s);
    free(cont); free(recent); free(again);
    free(ps.v);
    abs_books_free(&bs);
}

static void abs_handle_items_in_progress(int fd, const abs_principal_t *pr) {
    abs_books_t bs;
    abs_books_summary(&bs);
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_sort_ent_t *v = calloc(bs.n ? bs.n : 1, sizeof(*v));
    size_t n = 0;
    for (size_t i = 0; v && i < bs.n; i++) {
        const abs_prog_t *p = abs_progs_find(&ps, bs.v[i].id);
        if (p && !p->fin && !p->hide && p->cur > 0) { v[n].b = &bs.v[i]; v[n].p = p; v[n].key_i = p->updated; n++; }
    }
    if (n > 1) qsort(v, n, sizeof(*v), abs_cmp_prog_upd);
    abs_sb_t s;
    abs_sb_init(&s, 16384);
    abs_sb_puts(&s, "{\"libraryItems\":[");
    for (size_t i = 0; i < n && i < 25; i++) {
        if (i) abs_sb_puts(&s, ",");
        abs_item_minified_json(&s, v[i].b, v[i].p, pr->user_id, true);
    }
    abs_sb_puts(&s, "]}");
    abs_send_sb(fd, &s);
    free(v);
    free(ps.v);
    abs_books_free(&bs);
}

static void abs_handle_authors(int fd) {
    abs_books_t bs;
    abs_books_summary(&bs);
    char lib[37];
    abs_library_id(lib);
    /* aggregate distinct author names */
    char (*names)[128] = calloc(bs.n ? bs.n * 4 : 1, 128);
    int *counts = calloc(bs.n ? bs.n * 4 : 1, sizeof(int));
    size_t na = 0;
    for (size_t i = 0; names && counts && i < bs.n; i++) {
        abs_sb_t tmp;
        abs_sb_init(&tmp, 256);
        abs_authors_json(&tmp, bs.v[i].author);
        /* reuse parser to iterate the generated author array */
        for (const char *e = abs_jarr_first(tmp.b); e; e = abs_jarr_next(e)) {
            char nm[128];
            if (!abs_jget_str(e, "name", nm, sizeof(nm)) || !nm[0]) continue;
            size_t k;
            for (k = 0; k < na; k++) if (!strcmp(names[k], nm)) break;
            if (k == na && na < bs.n * 4) { snprintf(names[na], 128, "%s", nm); counts[na] = 0; na++; }
            if (k < na) counts[k]++;
        }
        free(tmp.b);
    }
    abs_sb_t s;
    abs_sb_init(&s, 8192);
    abs_sb_puts(&s, "{\"authors\":[");
    int64_t now = abs_now_ms();
    for (size_t k = 0; k < na; k++) {
        char aid[37];
        abs_author_id(names[k], aid);
        abs_sb_printf(&s, "%s{\"id\":", k ? "," : "");
        abs_sb_jstr(&s, aid);
        abs_sb_puts(&s, ",\"asin\":null,\"name\":");
        abs_sb_jstr(&s, names[k]);
        abs_sb_puts(&s, ",\"description\":null,\"imagePath\":null,\"libraryId\":");
        abs_sb_jstr(&s, lib);
        abs_sb_printf(&s, ",\"addedAt\":%lld,\"updatedAt\":%lld,\"numBooks\":%d}", (long long)now, (long long)now, counts[k]);
    }
    abs_sb_puts(&s, "]}");
    abs_send_sb(fd, &s);
    free(names);
    free(counts);
    abs_books_free(&bs);
}

static void abs_handle_filterdata(int fd, bool wrap_library) {
    abs_books_t bs;
    abs_books_summary(&bs);
    abs_sb_t s;
    abs_sb_init(&s, 8192);
    if (wrap_library) abs_sb_puts(&s, "{\"filterdata\":");
    abs_sb_puts(&s, "{\"authors\":[");
    size_t na = 0;
    char (*seen)[128] = calloc(bs.n ? bs.n * 4 : 1, 128);
    for (size_t i = 0; seen && i < bs.n; i++) {
        abs_sb_t tmp;
        abs_sb_init(&tmp, 256);
        abs_authors_json(&tmp, bs.v[i].author);
        for (const char *e = abs_jarr_first(tmp.b); e; e = abs_jarr_next(e)) {
            char nm[128];
            if (!abs_jget_str(e, "name", nm, sizeof(nm)) || !nm[0]) continue;
            bool dup = false;
            for (size_t k = 0; k < na; k++) if (!strcmp(seen[k], nm)) { dup = true; break; }
            if (dup || na >= bs.n * 4) continue;
            snprintf(seen[na], 128, "%s", nm);
            char aid[37];
            abs_author_id(nm, aid);
            abs_sb_printf(&s, "%s{\"id\":", na ? "," : "");
            abs_sb_jstr(&s, aid);
            abs_sb_puts(&s, ",\"name\":");
            abs_sb_jstr(&s, nm);
            abs_sb_puts(&s, "}");
            na++;
        }
        free(tmp.b);
    }
    free(seen);
    abs_sb_printf(&s, "],\"genres\":[],\"tags\":[],\"series\":[],\"narrators\":[],\"languages\":[],\"publishers\":[],"
                      "\"publishedDecades\":[],\"bookCount\":%zu,\"authorCount\":%zu,\"seriesCount\":0,\"podcastCount\":0,"
                      "\"numIssues\":0,\"loadedAt\":%lld}",
                  bs.n, na, (long long)abs_now_ms());
    if (wrap_library) {
        abs_sb_puts(&s, ",\"issues\":0,\"numUserPlaylists\":0,\"customMetadataProviders\":[],\"library\":");
        abs_library_json(&s);
        abs_sb_puts(&s, "}");
    }
    abs_send_sb(fd, &s);
    abs_books_free(&bs);
}

static bool abs_utf8_icontains(const char *hay, const char *needle) {
    /* ASCII + basic Cyrillic case folding */
    char h[600], n[200];
    size_t hi = 0, ni = 0;
    for (const unsigned char *p = (const unsigned char *)hay; *p && hi + 3 < sizeof(h); p++) {
        if (p[0] == 0xD0 && p[1] >= 0x90 && p[1] <= 0x9F) { h[hi++] = (char)0xD0; h[hi++] = (char)(p[1] + 0x20); p++; }
        else if (p[0] == 0xD0 && p[1] >= 0xA0 && p[1] <= 0xAF) { h[hi++] = (char)0xD1; h[hi++] = (char)(p[1] - 0x20); p++; }
        else if (p[0] == 0xD0 && p[1] == 0x81) { h[hi++] = (char)0xD1; h[hi++] = (char)0x91; p++; }
        else h[hi++] = (char)tolower(*p);
    }
    h[hi] = '\0';
    for (const unsigned char *p = (const unsigned char *)needle; *p && ni + 3 < sizeof(n); p++) {
        if (p[0] == 0xD0 && p[1] >= 0x90 && p[1] <= 0x9F) { n[ni++] = (char)0xD0; n[ni++] = (char)(p[1] + 0x20); p++; }
        else if (p[0] == 0xD0 && p[1] >= 0xA0 && p[1] <= 0xAF) { n[ni++] = (char)0xD1; n[ni++] = (char)(p[1] - 0x20); p++; }
        else if (p[0] == 0xD0 && p[1] == 0x81) { n[ni++] = (char)0xD1; n[ni++] = (char)0x91; p++; }
        else n[ni++] = (char)tolower(*p);
    }
    n[ni] = '\0';
    return strstr(h, n) != NULL;
}

static void abs_handle_search(int fd, const char *qs, const abs_principal_t *pr) {
    char q[200] = "", lim_s[16] = "12";
    (void)query_param(qs, "q", q, sizeof(q));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    long limit = atol(lim_s);
    if (limit <= 0 || limit > 100) limit = 12;
    abs_books_t bs;
    abs_books_summary(&bs);
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_sb_t s;
    abs_sb_init(&s, 16384);
    abs_sb_puts(&s, "{\"book\":[");
    long hits = 0;
    for (size_t i = 0; q[0] && i < bs.n && hits < limit; i++) {
        bool t = abs_utf8_icontains(bs.v[i].title, q), a = abs_utf8_icontains(bs.v[i].author, q);
        if (!t && !a) continue;
        if (hits++) abs_sb_puts(&s, ",");
        abs_sb_puts(&s, "{\"libraryItem\":");
        abs_item_minified_json(&s, &bs.v[i], abs_progs_find(&ps, bs.v[i].id), pr->user_id, false);
        abs_sb_printf(&s, ",\"matchKey\":\"%s\",\"matchText\":", t ? "title" : "authorName");
        abs_sb_jstr(&s, t ? bs.v[i].title : bs.v[i].author);
        abs_sb_puts(&s, "}");
    }
    abs_sb_puts(&s, "],\"podcast\":[],\"narrators\":[],\"tags\":[],\"genres\":[],\"series\":[],\"authors\":[],\"episodes\":[]}");
    abs_send_sb(fd, &s);
    free(ps.v);
    abs_books_free(&bs);
}

static void abs_handle_item_get(int fd, const char *id, const char *qs, const abs_principal_t *pr) {
    abs_book_t b;
    if (!abs_get_book(id, &b)) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    char inc[128] = "";
    (void)query_param(qs, "include", inc, sizeof(inc));
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_sb_t s;
    abs_sb_init(&s, 65536 + b.nfiles * 2400);
    abs_item_expanded_json(&s, &b, abs_progs_find(&ps, b.id), pr->user_id, strstr(inc, "progress") != NULL);
    abs_send_sb(fd, &s);
    free(ps.v);
    abs_book_free(&b);
}

static void abs_handle_batch_get(int fd, const char *body, const abs_principal_t *pr) {
    const char *arr = abs_jget(body, "libraryItemIds");
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_sb_t s;
    abs_sb_init(&s, 65536);
    abs_sb_puts(&s, "{\"libraryItems\":[");
    int n = 0;
    for (const char *e = abs_jarr_first(arr); e && n < 50; e = abs_jarr_next(e)) {
        char id[64];
        if (!abs_jstr(e, id, sizeof(id))) continue;
        abs_book_t b;
        if (!abs_get_book(id, &b)) continue;
        if (n++) abs_sb_puts(&s, ",");
        abs_item_expanded_json(&s, &b, abs_progs_find(&ps, b.id), pr->user_id, true);
        abs_book_free(&b);
    }
    abs_sb_puts(&s, "]}");
    abs_send_sb(fd, &s);
    free(ps.v);
}

static void abs_handle_cover(int fd, const char *id, const char *hdrs, bool head_only) {
    abs_root_ent_t ent;
    if (!abs_find_book(id, &ent)) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    abs_book_t b;
    char path[PATH_MAX] = "";
    if (abs_index_load(id, &b, false)) {
        if (b.cover && b.cover_path[0]) snprintf(path, sizeof(path), "%s", b.cover_path);
        abs_book_free(&b);
    }
    if (!path[0] && ent.is_dir) {
        char root[540], full[PATH_MAX];
        web_audiobooks_dir(root, sizeof(root));
        snprintf(full, sizeof(full), "%.530s/%.255s", root, ent.name);
        if (!ab_find_cover_in_dir(full, path, sizeof(path), 0)) path[0] = '\0';
    }
    if (!path[0]) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    const char *mime = ab_img_mime(path);
    if (!mime) mime = "image/jpeg";
    abs_send_file(fd, path, mime, hdrs, head_only, NULL, true);
}

static void abs_handle_file(int fd, const char *id, const char *ino, const char *hdrs, bool head_only, bool download) {
    abs_book_t b;
    if (!abs_get_book(id, &b)) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    const abs_file_t *f = abs_find_file_ino(&b, ino);
    if (!f) {
        /* also serve the folder cover by ino */
        if (b.cover == 1 && b.cover_path[0]) {
            struct stat cst;
            if (stat(b.cover_path, &cst) == 0 && (unsigned long long)cst.st_ino == strtoull(ino, NULL, 10)) {
                const char *m = ab_img_mime(b.cover_path);
                const char *base = strrchr(b.cover_path, '/');
                char cp[PATH_MAX];
                snprintf(cp, sizeof(cp), "%s", b.cover_path);
                abs_book_free(&b);
                abs_send_file(fd, cp, m ? m : "image/jpeg", hdrs, head_only, download ? (base ? base + 1 : cp) : NULL, true);
                return;
            }
        }
        abs_book_free(&b);
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return;
    }
    char full[PATH_MAX];
    abs_full_path(&b, f->rel, full, sizeof(full));
    const char *mime = abs_mime_for(f);
    const char *base = strrchr(f->rel, '/');
    char dl[300];
    abs_cpy(dl, sizeof(dl), base ? base + 1 : f->rel);
    abs_book_free(&b);
    abs_send_file(fd, full, mime, hdrs, head_only, download ? dl : NULL, false);
}

static void abs_session_json(abs_sb_t *s, const abs_session_t *se, const abs_book_t *b) {
    char lib[37];
    abs_library_id(lib);
    time_t st = (time_t)(se->started / 1000);
    struct tm tmv;
    localtime_r(&st, &tmv);
    static const char *dow[7] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    abs_sb_puts(s, "{\"id\":");
    abs_sb_jstr(s, se->id);
    abs_sb_puts(s, ",\"userId\":");
    abs_sb_jstr(s, se->user_id);
    abs_sb_puts(s, ",\"libraryId\":");
    abs_sb_jstr(s, lib);
    abs_sb_puts(s, ",\"libraryItemId\":");
    abs_sb_jstr(s, b->id);
    abs_sb_puts(s, ",\"bookId\":");
    abs_sb_jstr(s, b->media_id);
    abs_sb_puts(s, ",\"episodeId\":null,\"mediaType\":\"book\",\"mediaMetadata\":");
    abs_metadata_json(s, b, true);
    abs_sb_puts(s, ",\"chapters\":");
    abs_chapters_json(s, b);
    abs_sb_puts(s, ",\"displayTitle\":");
    abs_sb_jstr(s, b->title);
    abs_sb_puts(s, ",\"displayAuthor\":");
    abs_sb_jstr(s, b->author);
    abs_sb_puts(s, ",\"coverPath\":");
    abs_cover_path_json(s, b);
    abs_sb_puts(s, ",\"duration\":");
    abs_sb_num(s, b->duration);
    abs_sb_puts(s, ",\"playMethod\":0,\"mediaPlayer\":");
    abs_sb_jstr(s, se->media_player[0] ? se->media_player : "exo-player");
    abs_sb_puts(s, ",\"deviceInfo\":{\"id\":");
    char did[37], seed[200];
    snprintf(seed, sizeof(seed), "korra-abs:device:%s", se->device_id);
    abs_uuid(seed, did);
    abs_sb_jstr(s, did);
    abs_sb_puts(s, ",\"userId\":");
    abs_sb_jstr(s, se->user_id);
    abs_sb_puts(s, ",\"deviceId\":");
    abs_sb_jstr(s, se->device_id);
    abs_sb_puts(s, ",\"ipAddress\":");
    abs_sb_jstr(s, se->ip);
    abs_sb_puts(s, ",\"clientName\":");
    abs_sb_jstr(s, se->client_name);
    abs_sb_puts(s, ",\"clientVersion\":");
    abs_sb_jstr(s, se->client_ver);
    abs_sb_puts(s, ",\"manufacturer\":");
    abs_sb_jstr(s, se->manufacturer);
    abs_sb_puts(s, ",\"model\":");
    abs_sb_jstr(s, se->model);
    abs_sb_printf(s, ",\"sdkVersion\":%d},\"serverVersion\":\"%s\",\"date\":\"%04d-%02d-%02d\",\"dayOfWeek\":\"%s\",\"timeListening\":%lld,\"startTime\":",
                  se->sdk, ABS_SERVER_VERSION, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, dow[tmv.tm_wday % 7],
                  (long long)se->listened);
    abs_sb_num(s, se->start_time);
    abs_sb_puts(s, ",\"currentTime\":");
    abs_sb_num(s, se->cur);
    abs_sb_printf(s, ",\"startedAt\":%lld,\"updatedAt\":%lld,\"audioTracks\":", (long long)se->started, (long long)se->updated);
    abs_tracks_json(s, b);
    abs_sb_puts(s, ",\"libraryItem\":");
    abs_item_expanded_json(s, b, NULL, se->user_id, false);
    abs_sb_puts(s, "}");
}

static void abs_handle_play(int fd, const char *id, const char *body, const abs_principal_t *pr, uint32_t peer_ip) {
    abs_book_t b;
    if (!abs_get_book(id, &b)) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    const abs_prog_t *p = abs_progs_find(&ps, b.id);
    const char *dev = abs_jget(body, "deviceInfo");
    char device_id[96] = "";
    if (dev) (void)abs_jget_str(dev, "deviceId", device_id, sizeof(device_id));
    /* close any open session for the same device + user */
    for (int i = 0; i < ABS_MAX_SESSIONS; i++) {
        abs_session_t *o = &g_abs_sess[i];
        if (o->used && !o->closed && device_id[0] && !strcmp(o->device_id, device_id) && !strcmp(o->username, pr->username)) o->closed = true;
    }
    abs_session_t *se = abs_sess_alloc();
    if (!abs_uuid_random(se->id)) {
        se->used = false;
        free(ps.v);
        abs_book_free(&b);
        abs_send_text(fd, 500, "Error", "Random source unavailable");
        return;
    }
    snprintf(se->item, sizeof(se->item), "%s", b.id);
    snprintf(se->username, sizeof(se->username), "%s", pr->username);
    snprintf(se->user_id, sizeof(se->user_id), "%s", pr->user_id);
    se->started = se->updated = abs_now_ms();
    se->start_time = se->cur = (p && !p->fin) ? p->cur : 0;
    se->duration = b.duration;
    snprintf(se->device_id, sizeof(se->device_id), "%s", device_id);
    if (dev) {
        (void)abs_jget_str(dev, "clientName", se->client_name, sizeof(se->client_name));
        (void)abs_jget_str(dev, "clientVersion", se->client_ver, sizeof(se->client_ver));
        (void)abs_jget_str(dev, "manufacturer", se->manufacturer, sizeof(se->manufacturer));
        (void)abs_jget_str(dev, "model", se->model, sizeof(se->model));
        double sdk = 0;
        if (abs_jget_num(dev, "sdkVersion", &sdk) && sdk >= 0 && sdk <= 1000) se->sdk = (int)sdk;
    }
    (void)abs_jget_str(body, "mediaPlayer", se->media_player, sizeof(se->media_player));
    abs_clean_str(se->device_id); abs_clean_str(se->client_name); abs_clean_str(se->client_ver);
    abs_clean_str(se->manufacturer); abs_clean_str(se->model); abs_clean_str(se->media_player);
    struct in_addr ia = { .s_addr = peer_ip };
    snprintf(se->ip, sizeof(se->ip), "%s", inet_ntoa(ia));
    abs_sb_t s;
    abs_sb_init(&s, 65536 + b.nfiles * 4000);
    abs_session_json(&s, se, &b);
    abs_send_sb(fd, &s);
    free(ps.v);
    abs_book_free(&b);
}

static void abs_handle_session_sync(int fd, abs_session_t *se, const char *body, bool close_it) {
    double cur = -1, listened = 0, dur = 0;
    bool have = abs_jget_num(body, "currentTime", &cur);
    (void)abs_jget_num(body, "timeListened", &listened);
    (void)abs_jget_num(body, "duration", &dur);
    if (have && cur >= 0) {
        se->cur = cur;
        if (listened > 0 && listened < 86400) se->listened += listened;
        se->updated = abs_now_ms();
        abs_book_t b;
        if (abs_get_book(se->item, &b)) {
            abs_progs_t ps;
            abs_progs_load(&ps);
            bool saved = abs_progress_apply(&ps, &b, cur, dur, -1, 0, true) && abs_progs_save(&ps);
            free(ps.v);
            abs_book_free(&b);
            if (!saved) { abs_send_text(fd, 500, "Error", "Progress not saved"); return; }
        } else { abs_send_text(fd, 404, "Not Found", "Item missing"); return; }
    }
    if (close_it) se->closed = true;
    abs_send_text(fd, 200, "OK", "OK");
}

static void abs_handle_session_get(int fd, const abs_session_t *se) {
    abs_book_t b;
    if (!abs_get_book(se->item, &b)) { abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    abs_sb_t s;
    abs_sb_init(&s, 65536 + b.nfiles * 4000);
    abs_session_json(&s, se, &b);
    abs_send_sb(fd, &s);
    abs_book_free(&b);
}

/* Offline session from client: apply if newer than stored progress */
static bool abs_apply_local_session(const char *obj, char *err, size_t esz) {
    char item[64] = "";
    if (!abs_jget_str(obj, "libraryItemId", item, sizeof(item)) || !abs_valid_id(item)) { snprintf(err, esz, "Library item not found"); return false; }
    double cur = -1, dur = 0, upd = 0;
    (void)abs_jget_num(obj, "currentTime", &cur);
    (void)abs_jget_num(obj, "duration", &dur);
    (void)abs_jget_num(obj, "updatedAt", &upd);
    if (cur < 0) { snprintf(err, esz, "Invalid currentTime"); return false; }
    abs_book_t b;
    if (!abs_get_book(item, &b)) { snprintf(err, esz, "Library item not found"); return false; }
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_prog_t *p = abs_progs_find(&ps, item);
    int64_t now = abs_now_ms();
    int64_t when = upd > 0 && upd < now ? (int64_t)upd : now;
    bool ok = true;
    if (!p || when > p->updated) {
        ok = abs_progress_apply(&ps, &b, cur, dur, -1, when, true) && abs_progs_save(&ps);
        if (!ok) snprintf(err, esz, "Progress not saved");
    }
    free(ps.v);
    abs_book_free(&b);
    return ok;
}

static void abs_handle_session_local(int fd, const char *body) {
    char err[96] = "";
    if (!abs_apply_local_session(body, err, sizeof(err))) { abs_send_text(fd, 500, "Error", err); return; }
    abs_send_text(fd, 200, "OK", "OK");
}

static void abs_handle_session_local_all(int fd, const char *body) {
    const char *arr = abs_jget(body, "sessions");
    abs_sb_t s;
    abs_sb_init(&s, 4096);
    abs_sb_puts(&s, "{\"results\":[");
    int n = 0;
    for (const char *e = abs_jarr_first(arr); e && n < 500; e = abs_jarr_next(e)) {
        char sid[64] = "", err[96] = "";
        (void)abs_jget_str(e, "id", sid, sizeof(sid));
        bool ok = abs_apply_local_session(e, err, sizeof(err));
        if (n++) abs_sb_puts(&s, ",");
        abs_sb_puts(&s, "{\"id\":");
        abs_sb_jstr(&s, sid);
        if (ok) abs_sb_puts(&s, ",\"success\":true,\"progressSynced\":true}");
        else { abs_sb_puts(&s, ",\"success\":false,\"error\":"); abs_sb_jstr(&s, err); abs_sb_puts(&s, "}"); }
    }
    abs_sb_puts(&s, "]}");
    abs_send_sb(fd, &s);
}

static void abs_handle_progress_get(int fd, const char *item, const abs_principal_t *pr) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_prog_t *p = abs_progs_find(&ps, item);
    if (!p) { free(ps.v); abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    abs_sb_t s;
    abs_sb_init(&s, 1024);
    abs_prog_json(&s, p, pr->user_id);
    abs_send_sb(fd, &s);
    free(ps.v);
}

/* Apply a progress PATCH object (with libraryItemId either given or from URL) */
static bool abs_progress_patch_obj(abs_progs_t *ps, const char *item, const char *obj) {
    abs_book_t b;
    if (!abs_get_book(item, &b)) return false;
    abs_prog_t *p = abs_progs_find(ps, item);
    double cur = p ? p->cur : 0, dur = p && p->dur > 0 ? p->dur : b.duration, progress = -1;
    bool fin = p ? p->fin : false, has_fin = false, hide = p ? p->hide : false;
    bool has_cur = abs_jget_num(obj, "currentTime", &cur);
    (void)abs_jget_num(obj, "duration", &dur);
    bool has_prog = abs_jget_num(obj, "progress", &progress);
    has_fin = abs_jget_bool(obj, "isFinished", &fin);
    bool has_hide = abs_jget_bool(obj, "hideFromContinueListening", &hide);
    if ((!has_cur && !has_prog && !has_fin && !has_hide) ||
        (abs_jget(obj, "currentTime") && (!has_cur || cur < 0)) ||
        (abs_jget(obj, "progress") && (!has_prog || progress < 0 || progress > 1))) {
        abs_book_free(&b);
        return false;
    }
    if (!has_cur && has_prog && progress >= 0 && dur > 0) cur = progress * dur;
    if (has_fin && !has_cur && !has_prog) cur = fin ? dur : 0;
    int fin_flag = has_fin ? fin : (!has_cur && !has_prog && p ? p->fin : -1);
    bool ok = abs_progress_apply(ps, &b, cur, dur, fin_flag, 0, has_cur || has_prog || has_fin);
    abs_prog_t *np = abs_progs_find(ps, item);
    if (np) np->hide = hide;
    abs_book_free(&b);
    return ok;
}

static void abs_handle_progress_patch(int fd, const char *item, const char *body) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    abs_root_ent_t ent;
    if (!abs_find_book(item, &ent)) { free(ps.v); abs_send_text(fd, 404, "Not Found", "Not Found"); return; }
    if (!abs_progress_patch_obj(&ps, item, body)) {
        free(ps.v); abs_send_text(fd, 400, "Bad Request", "Invalid progress"); return;
    }
    bool ok = abs_progs_save(&ps);
    free(ps.v);
    if (ok) abs_send_text(fd, 200, "OK", "OK");
    else abs_send_text(fd, 500, "Error", "Progress not saved");
}

static void abs_handle_progress_batch(int fd, const char *body) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    const char *arr = abs_jws(body);
    if (arr && *arr == '{') arr = abs_jget(body, "items");
    bool ok = abs_jarr_first(arr) != NULL;
    for (const char *e = abs_jarr_first(arr); e && ok; e = abs_jarr_next(e)) {
        char item[64];
        ok = abs_jget_str(e, "libraryItemId", item, sizeof(item)) && abs_valid_id(item) && abs_progress_patch_obj(&ps, item, e);
    }
    if (!ok) abs_send_text(fd, 400, "Bad Request", "Invalid batch");
    else if (!abs_progs_save(&ps)) abs_send_text(fd, 500, "Error", "Progress not saved");
    else abs_send_text(fd, 200, "OK", "OK");
    free(ps.v);
}

static void abs_handle_progress_delete(int fd, const char *pid_or_item, const abs_principal_t *pr) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    abs_merge_web_state(&ps);
    bool removed = false;
    for (size_t i = 0; i < ps.n; i++) {
        char pid[37], seed[120];
        snprintf(seed, sizeof(seed), "korra-abs:progress:%s:%s", pr->user_id, ps.v[i].item);
        abs_uuid(seed, pid);
        if (!strcmp(pid, pid_or_item) || !strcmp(ps.v[i].item, pid_or_item)) {
            abs_root_ent_t ent;
            if (abs_find_book(ps.v[i].item, &ent) && !ab_clear_resume(ent.name)) {
                free(ps.v); abs_send_text(fd, 500, "Error", "Resume not cleared"); return;
            }
            ps.v[i] = ps.v[--ps.n];
            removed = true;
            break;
        }
    }
    bool ok = !removed || abs_progs_save(&ps);
    free(ps.v);
    if (ok) abs_send_text(fd, 200, "OK", "OK");
    else abs_send_text(fd, 500, "Error", "Progress not saved");
}

static void abs_handle_hide_continue(int fd, const char *pid_or_item, const abs_principal_t *pr) {
    abs_progs_t ps;
    abs_progs_load(&ps);
    for (size_t i = 0; i < ps.n; i++) {
        char pid[37], seed[120];
        snprintf(seed, sizeof(seed), "korra-abs:progress:%s:%s", pr->user_id, ps.v[i].item);
        abs_uuid(seed, pid);
        if (!strcmp(pid, pid_or_item) || !strcmp(ps.v[i].item, pid_or_item)) { ps.v[i].hide = true; break; }
    }
    if (!abs_progs_save(&ps)) { free(ps.v); abs_send_text(fd, 500, "Error", "Progress not saved"); return; }
    free(ps.v);
    abs_sb_t s;
    abs_sb_init(&s, 8192);
    abs_user_json(&s, pr, NULL, NULL, NULL);
    abs_send_sb(fd, &s);
}

static void abs_handle_bookmark(int fd, const char *method, const char *item, const char *time_s, const char *body) {
    abs_root_ent_t ent;
    if (item && !abs_find_book(item, &ent)) { abs_send_text(fd, 404, "Not Found", "Item missing"); return; }
    abs_bm_t *v = NULL;
    size_t n = abs_bms_load(&v);
    if (!v) { abs_send_text(fd, 500, "Error", "Out of memory"); return; }
    if (!strcmp(method, "GET")) {
        abs_sb_t s;
        abs_sb_init(&s, 512);
        abs_sb_puts(&s, "{\"bookmarks\":[");
        bool first = true;
        for (size_t i = 0; i < n; i++) {
            if (item && strcmp(v[i].item, item)) continue;
            if (!first) abs_sb_puts(&s, ",");
            abs_bm_json(&s, &v[i]);
            first = false;
        }
        free(v);
        abs_sb_puts(&s, "]}");
        abs_send_sb(fd, &s);
        return;
    }
    if (!strcmp(method, "DELETE")) {
        double t;
        if (!abs_jnum(time_s, &t) || t < 0) { free(v); abs_send_text(fd, 400, "Bad Request", "Invalid time"); return; }
        for (size_t i = 0; i < n; i++) {
            if (!strcmp(v[i].item, item) && abs_fabs(v[i].time - t) < 0.5) { v[i] = v[--n]; break; }
        }
        if (!abs_bms_save(v, n)) { free(v); abs_send_text(fd, 500, "Error", "Bookmarks not saved"); return; }
        free(v);
        abs_send_text(fd, 200, "OK", "OK");
        return;
    }
    double t = -1;
    char title[200] = "";
    (void)abs_jget_num(body, "time", &t);
    (void)abs_jget_str(body, "title", title, sizeof(title));
    abs_clean_str(title);
    for (char *p = title; *p; p++) if (*p == '\t') *p = ' ';
    if (t < 0 || !title[0]) { free(v); abs_send_text(fd, 400, "Bad Request", "Invalid bookmark"); return; }
    abs_bm_t *bm = NULL;
    for (size_t i = 0; i < n; i++) if (!strcmp(v[i].item, item) && abs_fabs(v[i].time - t) < 0.5) { bm = &v[i]; break; }
    if (!strcmp(method, "PATCH")) {
        if (!bm) { free(v); abs_send_text(fd, 404, "Not Found", "Bookmark not found"); return; }
        snprintf(bm->title, sizeof(bm->title), "%s", title);
    } else {
        if (!bm) {
            if (n >= ABS_MAX_BOOKMARKS) { free(v); abs_send_text(fd, 409, "Conflict", "Bookmark limit"); return; }
            bm = &v[n++];
            memset(bm, 0, sizeof(*bm));
            snprintf(bm->item, sizeof(bm->item), "%s", item);
            bm->time = t;
            bm->created = abs_now_ms();
        }
        snprintf(bm->title, sizeof(bm->title), "%s", title);
    }
    abs_bm_t out = *bm;
    if (!abs_bms_save(v, n)) { free(v); abs_send_text(fd, 500, "Error", "Bookmarks not saved"); return; }
    free(v);
    abs_sb_t s;
    abs_sb_init(&s, 512);
    abs_bm_json(&s, &out);
    abs_send_sb(fd, &s);
}

/* Path segment helper: copies segment idx (0-based, after leading '/') of path into out */
static bool abs_seg(const char *path, int idx, char *out, size_t osz) {
    const char *p = path;
    if (*p == '/') p++;
    for (int i = 0; i < idx; i++) {
        p = strchr(p, '/');
        if (!p) return false;
        p++;
    }
    size_t n = strcspn(p, "/");
    if (n == 0 || n >= osz) return false;
    memcpy(out, p, n);
    out[n] = '\0';
    return true;
}

static int abs_nsegs(const char *path) {
    int n = 0;
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        n++;
        while (*p && *p != '/') p++;
    }
    return n;
}

static bool abs_is_route(const char *target) {
    if (!strcmp(target, "/ping") || !strcmp(target, "/status") || !strcmp(target, "/healthcheck") ||
        !strcmp(target, "/login") || !strcmp(target, "/logout") || !strcmp(target, "/auth/refresh") ||
        !strcmp(target, "/api/authorize"))
        return true;
    static const char *pref[] = { "/api/libraries", "/api/items", "/api/me", "/api/session", "/api/authors", NULL };
    for (int i = 0; pref[i]; i++) {
        size_t l = strlen(pref[i]);
        if (!strncmp(target, pref[i], l) && (target[l] == '\0' || target[l] == '/')) return true;
    }
    return false;
}

/* Main ABS dispatcher. Returns true if the request was handled. */
static bool abs_dispatch(int fd, const char *method, const char *target, const char *qs, const char *hdrs,
                         const char *body, uint32_t peer_ip) {
    if (!abs_is_route(target)) return false;
    bool get = !strcmp(method, "GET"), head = !strcmp(method, "HEAD"), post = !strcmp(method, "POST");
    bool patch = !strcmp(method, "PATCH"), del = !strcmp(method, "DELETE");
    /* ---- public ---- */
    if ((get || head) && !strcmp(target, "/ping")) { send_json(fd, 200, "OK", "{\"success\":true}"); return true; }
    if ((get || head) && !strcmp(target, "/healthcheck")) { abs_send_text(fd, 200, "OK", "OK"); return true; }
    if ((get || head) && !strcmp(target, "/status")) { abs_handle_status(fd); return true; }
    if (post && !strcmp(target, "/login")) { abs_handle_login(fd, body, peer_ip); return true; }
    if (post && !strcmp(target, "/auth/refresh")) { abs_handle_refresh(fd, hdrs, body); return true; }
    if (post && !strcmp(target, "/logout")) { send_json(fd, 200, "OK", "{\"redirect_url\":null}"); return true; }
    char seg2[64], seg3[64], seg4[64], seg5[64];
    int ns = abs_nsegs(target);
    abs_principal_t pr;
    if (!abs_authenticate(hdrs, qs, &pr)) { abs_send_text(fd, 401, "Unauthorized", "Unauthorized"); return true; }
    touch_web_activity();
    if ((get || head) && ns == 4 && !strncmp(target, "/api/items/", 11) && abs_seg(target, 2, seg2, sizeof(seg2)) &&
        abs_seg(target, 3, seg3, sizeof(seg3)) && !strcmp(seg3, "cover")) {
        abs_handle_cover(fd, seg2, hdrs, head);
        return true;
    }
    if (post && !strcmp(target, "/api/authorize")) {
        char legacy[900];
        if (!abs_make_token(pr.username, pr.tid, "legacy", 365 * 86400, legacy, sizeof(legacy))) { abs_send_text(fd, 500, "Error", "Token"); return true; }
        abs_sb_t s;
        abs_sb_init(&s, 8192);
        abs_login_payload(&s, &pr, legacy, NULL, NULL);
        abs_send_sb(fd, &s);
        abs_index_kick();
        return true;
    }
    if (!strncmp(target, "/api/libraries", 14)) {
        if (get && (!strcmp(target, "/api/libraries") || !strcmp(target, "/api/libraries/"))) {
            abs_sb_t s;
            abs_sb_init(&s, 2048);
            abs_sb_puts(&s, "{\"libraries\":[");
            abs_library_json(&s);
            abs_sb_puts(&s, "]}");
            abs_send_sb(fd, &s);
            return true;
        }
        char lib[37];
        abs_library_id(lib);
        if (!abs_seg(target, 2, seg2, sizeof(seg2)) || strcmp(seg2, lib) != 0) { abs_send_text(fd, 404, "Not Found", "Library not found"); return true; }
        if (get && ns == 3) {
            char inc[64] = "";
            (void)query_param(qs, "include", inc, sizeof(inc));
            if (strstr(inc, "filterdata")) abs_handle_filterdata(fd, true);
            else { abs_sb_t s; abs_sb_init(&s, 2048); abs_library_json(&s); abs_send_sb(fd, &s); }
            return true;
        }
        if (get && ns == 4 && abs_seg(target, 3, seg3, sizeof(seg3))) {
            if (!strcmp(seg3, "items")) abs_handle_items(fd, qs, &pr);
            else if (!strcmp(seg3, "personalized")) abs_handle_personalized(fd, &pr);
            else if (!strcmp(seg3, "authors")) abs_handle_authors(fd);
            else if (!strcmp(seg3, "filterdata")) abs_handle_filterdata(fd, false);
            else if (!strcmp(seg3, "search")) abs_handle_search(fd, qs, &pr);
            else if (!strcmp(seg3, "series") || !strcmp(seg3, "collections") || !strcmp(seg3, "playlists"))
                send_json(fd, 200, "OK", "{\"results\":[],\"total\":0,\"limit\":0,\"page\":0,\"offset\":0}");
            else { abs_send_text(fd, 404, "Not Found", "Not Found"); return true; }
            return true;
        }
        if (post && ns == 4 && abs_seg(target, 3, seg3, sizeof(seg3)) && !strcmp(seg3, "scan")) {
            abs_index_kick();
            abs_send_text(fd, 200, "OK", "OK");
            return true;
        }
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return true;
    }
    if (!strncmp(target, "/api/items/", 11)) {
        if (post && !strcmp(target, "/api/items/batch/get")) { abs_handle_batch_get(fd, body, &pr); return true; }
        if (!abs_seg(target, 2, seg2, sizeof(seg2))) { abs_send_text(fd, 404, "Not Found", "Not Found"); return true; }
        if (get && ns == 3) { abs_handle_item_get(fd, seg2, qs, &pr); return true; }
        if (ns >= 4 && abs_seg(target, 3, seg3, sizeof(seg3))) {
            if (post && !strcmp(seg3, "play")) { abs_handle_play(fd, seg2, body, &pr, peer_ip); return true; }
            if ((get || head) && !strcmp(seg3, "file") && abs_seg(target, 4, seg4, sizeof(seg4))) {
                bool dl = (ns == 6 && abs_seg(target, 5, seg5, sizeof(seg5)) && !strcmp(seg5, "download"));
                abs_handle_file(fd, seg2, seg4, hdrs, head, dl);
                return true;
            }
            if ((get || head) && !strcmp(seg3, "download") && ns == 4) {
                /* single-file books stream directly; multi-file zip not supported (clients download per file) */
                abs_book_t b;
                if (abs_get_book(seg2, &b) && b.nfiles == 1) {
                    char ino[32];
                    snprintf(ino, sizeof(ino), "%llu", (unsigned long long)b.files[0].ino);
                    abs_book_free(&b);
                    abs_handle_file(fd, seg2, ino, hdrs, head, true);
                } else {
                    if (b.files) abs_book_free(&b);
                    abs_send_text(fd, 501, "Not Implemented", "Zip download not supported; download files individually");
                }
                return true;
            }
            if (get && !strcmp(seg3, "ebook")) { abs_send_text(fd, 404, "Not Found", "No ebook"); return true; }
        }
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return true;
    }
    if (!strncmp(target, "/api/me", 7)) {
        if (get && !strcmp(target, "/api/me")) {
            abs_sb_t s;
            abs_sb_init(&s, 8192);
            abs_user_json(&s, &pr, NULL, NULL, NULL);
            abs_send_sb(fd, &s);
            return true;
        }
        if (get && (!strcmp(target, "/api/me/bookmarks") ||
            (ns == 4 && !strncmp(target, "/api/me/bookmarks/", sizeof("/api/me/bookmarks/") - 1) && abs_seg(target, 3, seg3, sizeof(seg3))))) {
            abs_handle_bookmark(fd, method, ns == 4 ? seg3 : NULL, NULL, body);
            return true;
        }
        if (get && !strcmp(target, "/api/me/items-in-progress")) { abs_handle_items_in_progress(fd, &pr); return true; }
        if (patch && !strcmp(target, "/api/me/progress/batch/update")) { abs_handle_progress_batch(fd, body); return true; }
        if (!strncmp(target, "/api/me/progress/", 17) && abs_seg(target, 3, seg3, sizeof(seg3))) {
            if (get && ns == 5 && abs_seg(target, 4, seg4, sizeof(seg4)) && !strcmp(seg4, "remove-from-continue-listening")) {
                abs_handle_hide_continue(fd, seg3, &pr);
                return true;
            }
            if (get && ns == 4) { abs_handle_progress_get(fd, seg3, &pr); return true; }
            if (patch && ns == 4) { abs_handle_progress_patch(fd, seg3, body); return true; }
            if (del && ns == 4) { abs_handle_progress_delete(fd, seg3, &pr); return true; }
        }
        if (!strncmp(target, "/api/me/item/", 13) && abs_seg(target, 3, seg3, sizeof(seg3)) && abs_seg(target, 4, seg4, sizeof(seg4)) &&
            !strcmp(seg4, "bookmark") && abs_valid_id(seg3)) {
            if ((post || patch) && ns == 5) { abs_handle_bookmark(fd, method, seg3, NULL, body); return true; }
            if (del && ns == 6 && abs_seg(target, 5, seg5, sizeof(seg5))) { abs_handle_bookmark(fd, method, seg3, seg5, body); return true; }
        }
        if (patch && !strcmp(target, "/api/me/password")) { abs_send_text(fd, 403, "Forbidden", "Change the password in the KorraOS web UI"); return true; }
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return true;
    }
    if (!strncmp(target, "/api/session", 12)) {
        if (post && !strcmp(target, "/api/session/local")) { abs_handle_session_local(fd, body); return true; }
        if (post && !strcmp(target, "/api/session/local-all")) { abs_handle_session_local_all(fd, body); return true; }
        if (abs_seg(target, 2, seg2, sizeof(seg2))) {
            abs_session_t *se = abs_sess_find(seg2, pr.user_id);
            if (!se) { abs_send_text(fd, 404, "Not Found", "Not Found"); return true; }
            if (get && ns == 3) { abs_handle_session_get(fd, se); return true; }
            if (post && ns == 4 && abs_seg(target, 3, seg3, sizeof(seg3))) {
                if (!strcmp(seg3, "sync")) { abs_handle_session_sync(fd, se, body, false); return true; }
                if (!strcmp(seg3, "close")) { abs_handle_session_sync(fd, se, body, true); return true; }
            }
        }
        abs_send_text(fd, 404, "Not Found", "Not Found");
        return true;
    }
    if (get && !strncmp(target, "/api/authors/", 13) && ns == 3 && abs_seg(target, 2, seg2, sizeof(seg2))) {
        /* author details with items */
        abs_books_t bs;
        abs_books_summary(&bs);
        abs_progs_t ps;
        abs_progs_load(&ps);
        char name[128] = "";
        abs_sb_t items;
        abs_sb_init(&items, 8192);
        int nb = 0;
        for (size_t i = 0; i < bs.n; i++) {
            abs_sb_t tmp;
            abs_sb_init(&tmp, 256);
            abs_authors_json(&tmp, bs.v[i].author);
            bool hit = false;
            for (const char *e = abs_jarr_first(tmp.b); e; e = abs_jarr_next(e)) {
                char aid[64];
                if (abs_jget_str(e, "id", aid, sizeof(aid)) && !strcmp(aid, seg2)) { hit = true; if (!name[0]) abs_jget_str(e, "name", name, sizeof(name)); }
            }
            free(tmp.b);
            if (!hit) continue;
            if (nb++) abs_sb_puts(&items, ",");
            abs_item_minified_json(&items, &bs.v[i], abs_progs_find(&ps, bs.v[i].id), pr.user_id, false);
        }
        if (!name[0]) {
            free(items.b); free(ps.v); abs_books_free(&bs);
            abs_send_text(fd, 404, "Not Found", "Not Found");
            return true;
        }
        char lib[37];
        abs_library_id(lib);
        int64_t now = abs_now_ms();
        abs_sb_t s;
        abs_sb_init(&s, items.len + 1024);
        abs_sb_puts(&s, "{\"id\":");
        abs_sb_jstr(&s, seg2);
        abs_sb_puts(&s, ",\"asin\":null,\"name\":");
        abs_sb_jstr(&s, name);
        abs_sb_puts(&s, ",\"description\":null,\"imagePath\":null,\"libraryId\":");
        abs_sb_jstr(&s, lib);
        abs_sb_printf(&s, ",\"addedAt\":%lld,\"updatedAt\":%lld,\"numBooks\":%d,\"libraryItems\":[", (long long)now, (long long)now, nb);
        abs_sb_putn(&s, items.b ? items.b : "", items.len);
        abs_sb_puts(&s, "],\"series\":[]}");
        abs_send_sb(fd, &s);
        free(items.b);
        free(ps.v);
        abs_books_free(&bs);
        return true;
    }
    abs_send_text(fd, 404, "Not Found", "Not Found");
    return true;
}
