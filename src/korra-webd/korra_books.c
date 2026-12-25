/*
 * korra_books.c — Ultra-lightweight native C Book Library Indexer for KorraOS
 *
 * - Zero external dependencies beyond zlib (already present in KorraOS)
 * - Parses EPUB (OPF + cover), FB2 / FB2.zip (metadata + base64 cover),
 *   CBZ (first image cover), PDF (/Title, /Author), MOBI/AZW3/DJVU
 * - Excludes hidden files/folders (.*), symlinks, and OS metadata
 * - Zip-bomb protected (strict per-entry decompression caps)
 * - Stores compact binary index (books.idx) + cover cache on disk
 */

#define _GNU_SOURCE
#include "korra_books.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#ifdef KORRA_TLS
#include <gnutls/crypto.h>
#endif
/* Rebuild once to cache comic counts and KOReader document IDs outside the HTTP loop. */
#define KBOOK_MAGIC       "KBOOK04"
#define KBOOK_MAX_BOOKS   65536
#define KBOOK_MAX_XML     (512 * 1024)
#define KBOOK_MAX_ZENT    4096
#define KBOOK_MAX_DOC     (16 * 1024 * 1024)
#define KBOOK_MAX_ASSET   (16 * 1024 * 1024)

typedef struct __attribute__((packed)) {
    char     magic[8];
    uint32_t count;
    uint32_t str_bytes;
    uint64_t total_bytes;
    int64_t  built_at;
} idx_hdr_t;

typedef struct __attribute__((packed)) {
    char     id[17];
    char     fmt[12];
    char     cover_ext[8];
    char     lang[16];
    char koreader_hash[33];
    uint32_t pages;
    uint64_t size;
    int64_t  mtime;
    uint32_t rel_off;
    uint32_t title_off;
    uint32_t author_off;
    uint32_t series_off;
} idx_rec_t;

/* ---- Utility helpers ---- */

static uint64_t fnv1a_64(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    return h;
}

static void mkdir_p_books(const char *dir, mode_t mode) {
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

static bool ci_strstr_b(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    return strcasestr(hay, needle) != NULL;
}

static void trim_ws(char *s) {
    if (!s) return;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    /* Collapse internal runs of whitespace/newlines to single space */
    size_t w = 0;
    bool prev_sp = false;
    for (size_t i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_sp) { s[w++] = ' '; prev_sp = true; }
        } else if (c >= 0x20) {
            s[w++] = (char)c;
            prev_sp = false;
        }
    }
    s[w] = '\0';
}

static size_t encode_utf8(uint32_t cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static void xml_unescape(const char *in, char *out, size_t osz) {
    if (!in || osz == 0) return;
    size_t w = 0;
    for (size_t i = 0; in[i] && w + 5 < osz; ) {
        if (in[i] == '&') {
            if (strncmp(in + i, "&amp;", 5) == 0) { out[w++] = '&'; i += 5; continue; }
            if (strncmp(in + i, "&lt;", 4) == 0) { out[w++] = '<'; i += 4; continue; }
            if (strncmp(in + i, "&gt;", 4) == 0) { out[w++] = '>'; i += 4; continue; }
            if (strncmp(in + i, "&quot;", 6) == 0) { out[w++] = '"'; i += 6; continue; }
            if (strncmp(in + i, "&apos;", 6) == 0) { out[w++] = '\''; i += 6; continue; }
            if (strncmp(in + i, "&nbsp;", 6) == 0) { out[w++] = ' '; i += 6; continue; }
            if (in[i + 1] == '#') {
                char *endp = NULL;
                unsigned long cp = (in[i + 2] == 'x' || in[i + 2] == 'X')
                    ? strtoul(in + i + 3, &endp, 16)
                    : strtoul(in + i + 2, &endp, 10);
                if (endp && *endp == ';' && cp > 0 && cp <= 0x10FFFF) {
                    w += encode_utf8((uint32_t)cp, out + w);
                    i = (size_t)(endp - in) + 1;
                    continue;
                }
            }
        }
        out[w++] = in[i++];
    }
    out[w] = '\0';
    trim_ws(out);
}

void korra_xml_escape(const char *in, char *out, size_t osz) {
    if (!out || osz == 0) return;
    if (!in) { out[0] = '\0'; return; }
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && w + 7 < osz; p++) {
        if (*p == '&')      { memcpy(out + w, "&amp;", 5); w += 5; }
        else if (*p == '<') { memcpy(out + w, "&lt;", 4); w += 4; }
        else if (*p == '>') { memcpy(out + w, "&gt;", 4); w += 4; }
        else if (*p == '"') { memcpy(out + w, "&quot;", 6); w += 6; }
        else if (*p == '\''){ memcpy(out + w, "&apos;", 6); w += 6; }
        else if (*p >= 0x20 || *p == '\t' || *p == '\n') { out[w++] = (char)*p; }
    }
    out[w] = '\0';
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16be(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Portable case-insensitive natural string comparison (e.g. page2 < page10) */
static int natural_cmp_ci(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    while (*pa && *pb) {
        if (isdigit(*pa) && isdigit(*pb)) {
            const unsigned char *sa = pa, *sb = pb;
            while (*pa == '0') pa++;
            while (*pb == '0') pb++;
            const unsigned char *da = pa, *db = pb;
            while (isdigit(*pa)) pa++;
            while (isdigit(*pb)) pb++;
            size_t la = (size_t)(pa - da), lb = (size_t)(pb - db);
            if (la != lb) return (la < lb) ? -1 : 1;
            int cmp = memcmp(da, db, la);
            if (cmp != 0) return cmp;
            size_t ta = (size_t)(pa - sa), tb = (size_t)(pb - sb);
            if (ta != tb) return (ta < tb) ? -1 : 1;
            continue;
        }
        int ca = tolower(*pa), cb = tolower(*pb);
        if (ca != cb) return ca - cb;
        pa++;
        pb++;
    }
    if (*pa != *pb) return (*pa < *pb) ? -1 : 1;
    return strcmp(a, b);
}

static void kb_json_escape(const char *src, char *dst, size_t dsz) {
    if (!dst || dsz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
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

static bool kb_sb_append(char **buf, size_t *len, size_t *cap, const char *s, size_t slen, size_t max_cap) {
    if (slen > max_cap || *len > max_cap - slen) return false;
    if (*len + slen + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 4096;
        while (nc < *len + slen + 1) {
            if (nc > max_cap / 2) { nc = max_cap + 1; break; }
            nc *= 2;
        }
        if (nc > max_cap + 1) nc = max_cap + 1;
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

static bool kb_sb_puts(char **buf, size_t *len, size_t *cap, const char *s, size_t max_cap) {
    return kb_sb_append(buf, len, cap, s, strlen(s), max_cap);
}

/* Windows-1251 -> UTF-8 (for Russian FB2 files) */
static const uint16_t k_cp1251_tbl[128] = {
    0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,
    0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
    0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
    0x0020,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
    0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,
    0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
    0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,
    0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
    0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,
    0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
    0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,
    0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
    0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,
    0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
    0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,
    0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F
};

/* Windows-1252 0x80..0x9F -> Unicode (for Latin MOBI files) */
static const uint16_t k_cp1252_80_9f[32] = {
    0x20AC,0x0020,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,
    0x02C6,0x2030,0x0160,0x2039,0x0152,0x0020,0x017D,0x0020,
    0x0020,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
    0x02DC,0x2122,0x0161,0x203A,0x0153,0x0020,0x017E,0x0178
};

static char *transcode_cp1251_utf8(const uint8_t *in, size_t ilen, size_t *olen) {
    if (ilen > KBOOK_MAX_DOC) return NULL;
    /* Worst case 3 bytes per input byte (e.g., 0x80..0x9F punctuation -> 3-byte UTF-8) */
    size_t cap = ilen * 3 + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < ilen; i++) {
        uint8_t c = in[i];
        if (c < 0x80) out[w++] = (char)c;
        else w += encode_utf8(k_cp1251_tbl[c - 0x80], out + w);
    }
    out[w] = '\0';
    if (olen) *olen = w;
    return out;
}

static char *transcode_cp1252_utf8(const uint8_t *in, size_t ilen, size_t *olen) {
    if (ilen > KBOOK_MAX_DOC) return NULL;
    size_t cap = ilen * 3 + 1;
    char *out = malloc(cap);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t i = 0; i < ilen; i++) {
        uint8_t c = in[i];
        if (c < 0x80) out[w++] = (char)c;
        else if (c < 0xA0) w += encode_utf8(k_cp1252_80_9f[c - 0x80], out + w);
        else w += encode_utf8((uint32_t)c, out + w);
    }
    out[w] = '\0';
    if (olen) *olen = w;
    return out;
}

static bool xml_decl_is_cp1251(const char *xml, size_t xlen) {
    size_t head = xlen < 256 ? xlen : 256;
    char hdr[257];
    memcpy(hdr, xml, head);
    hdr[head] = '\0';
    const char *enc = strcasestr(hdr, "encoding");
    if (!enc) return false;
    return strcasestr(enc, "windows-1251") != NULL ||
           strcasestr(enc, "cp1251") != NULL ||
           strcasestr(enc, "win-1251") != NULL;
}

/* Rewrite <?xml ... encoding="windows-1251" ...?> -> encoding="utf-8" in-place (shorter) */
static void xml_decl_fix_utf8(char *xml, size_t *xlen) {
    char *end = strstr(xml, "?>");
    if (!end || (size_t)(end - xml) > 256) return;
    char saved = *end;
    *end = '\0';
    char *enc = strcasestr(xml, "encoding");
    if (enc) {
        char *q1 = strpbrk(enc, "\"'");
        if (q1) {
            char q = *q1;
            char *q2 = strchr(q1 + 1, q);
            if (q2 && (size_t)(q2 - q1 - 1) >= 5) {
                size_t old_vlen = (size_t)(q2 - (q1 + 1));
                memcpy(q1 + 1, "utf-8", 5);
                if (old_vlen > 5) {
                    size_t tail_len = *xlen - (size_t)(q2 - xml);
                    *end = saved;
                    memmove(q1 + 6, q2, tail_len + 1);
                    *xlen -= (old_vlen - 5);
                    return;
                }
            }
        }
    }
    *end = saved;
}

/* ---- Minimal Safe ZIP Reader (zlib raw deflate) ---- */

typedef struct {
    char     name[256];
    uint16_t method;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t lfh_off;
} zip_ent_t;

typedef struct {
    int        fd;
    uint64_t   fsize;
    zip_ent_t *ents;
    size_t     cnt;
} zip_ctx_t;

static void zip_close(zip_ctx_t *z) {
    if (z->fd >= 0) close(z->fd);
    free(z->ents);
    z->fd = -1;
    z->ents = NULL;
    z->cnt = 0;
}

static bool zip_open_file(const char *path, zip_ctx_t *z) {
    memset(z, 0, sizeof(*z));
    z->fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (z->fd < 0) return false;
    struct stat st;
    if (fstat(z->fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 22) {
        zip_close(z);
        return false;
    }
    z->fsize = (uint64_t)st.st_size;

    size_t tail_sz = (z->fsize < 65557) ? (size_t)z->fsize : 65557;
    uint8_t *tail = malloc(tail_sz);
    if (!tail) { zip_close(z); return false; }
    if (pread(z->fd, tail, tail_sz, (off_t)(z->fsize - tail_sz)) != (ssize_t)tail_sz) {
        free(tail); zip_close(z); return false;
    }

    ssize_t eocd = -1;
    for (ssize_t i = (ssize_t)tail_sz - 22; i >= 0; i--) {
        if (rd32(tail + i) == 0x06054b50U) { eocd = i; break; }
    }
    if (eocd < 0) { free(tail); zip_close(z); return false; }

    uint16_t total_ents = rd16(tail + eocd + 10);
    uint32_t cd_size = rd32(tail + eocd + 12);
    uint32_t cd_off = rd32(tail + eocd + 16);
    free(tail);

    if (total_ents == 0 || cd_size == 0 || cd_size > 8 * 1024 * 1024 ||
        (uint64_t)cd_off + cd_size > z->fsize) {
        zip_close(z);
        return false;
    }

    uint8_t *cd = malloc(cd_size);
    if (!cd) { zip_close(z); return false; }
    if (pread(z->fd, cd, cd_size, (off_t)cd_off) != (ssize_t)cd_size) {
        free(cd); zip_close(z); return false;
    }

    size_t cap = total_ents < KBOOK_MAX_ZENT ? total_ents : KBOOK_MAX_ZENT;
    z->ents = calloc(cap, sizeof(zip_ent_t));
    if (!z->ents) { free(cd); zip_close(z); return false; }

    size_t pos = 0;
    while (cd_size - pos >= 46 && z->cnt < cap) {
        if (rd32(cd + pos) != 0x02014b50U) break;
        uint16_t method = rd16(cd + pos + 10);
        uint32_t csz = rd32(cd + pos + 20);
        uint32_t usz = rd32(cd + pos + 24);
        uint16_t nlen = rd16(cd + pos + 28);
        uint16_t elen = rd16(cd + pos + 30);
        uint16_t clen = rd16(cd + pos + 32);
        uint32_t lfh = rd32(cd + pos + 42);
        size_t rec = 46 + (size_t)nlen + (size_t)elen + (size_t)clen;
        if (rec > cd_size - pos) break;
        zip_ent_t *e = &z->ents[z->cnt++];
        size_t cp = nlen < sizeof(e->name) - 1 ? nlen : sizeof(e->name) - 1;
        memcpy(e->name, cd + pos + 46, cp);
        e->name[cp] = '\0';
        e->method = method;
        e->comp_size = csz;
        e->uncomp_size = usz;
        e->lfh_off = lfh;
        pos += rec;
    }
    free(cd);
    return z->cnt > 0;
}

static const zip_ent_t *zip_find(const zip_ctx_t *z, const char *name) {
    for (size_t i = 0; i < z->cnt; i++) {
        if (strcmp(z->ents[i].name, name) == 0) return &z->ents[i];
    }
    for (size_t i = 0; i < z->cnt; i++) {
        if (strcasecmp(z->ents[i].name, name) == 0) return &z->ents[i];
    }
    return NULL;
}

static uint8_t *zip_extract(const zip_ctx_t *z, const zip_ent_t *e, size_t max_bytes, size_t *out_len) {
    *out_len = 0;
    if (!e || e->comp_size == 0 || e->comp_size > max_bytes * 2) return NULL;
    if (e->uncomp_size > max_bytes) return NULL;
    uint8_t lfh[30];
    if ((uint64_t)e->lfh_off + 30 > z->fsize) return NULL;
    if (pread(z->fd, lfh, 30, (off_t)e->lfh_off) != 30) return NULL;
    if (rd32(lfh) != 0x04034b50U) return NULL;
    uint16_t nlen = rd16(lfh + 26);
    uint16_t elen = rd16(lfh + 28);
    uint64_t data_off = (uint64_t)e->lfh_off + 30 + nlen + elen;
    if (data_off + e->comp_size > z->fsize) return NULL;

    uint8_t *cbuf = malloc(e->comp_size + 1);
    if (!cbuf) return NULL;
    if (pread(z->fd, cbuf, e->comp_size, (off_t)data_off) != (ssize_t)e->comp_size) {
        free(cbuf); return NULL;
    }

    if (e->method == 0) {
        if (e->comp_size > max_bytes) { free(cbuf); return NULL; }
        cbuf[e->comp_size] = '\0';
        *out_len = e->comp_size;
        return cbuf;
    }
    if (e->method != 8) { free(cbuf); return NULL; }

    size_t cap = (e->uncomp_size > 0) ? (size_t)e->uncomp_size
                 : ((e->comp_size <= max_bytes / 4) ? ((size_t)e->comp_size * 4) : max_bytes);
    if (cap < 4096) cap = 4096;
    if (cap > max_bytes) cap = max_bytes;
    uint8_t *obuf = malloc(cap + 1);
    if (!obuf) { free(cbuf); return NULL; }

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        free(cbuf); free(obuf); return NULL;
    }
    zs.next_in = cbuf;
    zs.avail_in = e->comp_size;
    size_t got = 0;
    int rc = Z_OK;
    for (;;) {
        zs.next_out = obuf + got;
        zs.avail_out = (uInt)(cap - got);
        rc = inflate(&zs, Z_NO_FLUSH);
        got = (size_t)zs.total_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK && rc != Z_BUF_ERROR) break;
        if (got >= max_bytes) { rc = Z_BUF_ERROR; break; }
        if (zs.avail_in == 0 && zs.avail_out > 0) break;
        if (got == cap) {
            size_t ncap = (cap <= max_bytes / 2) ? cap * 2 : max_bytes;
            if (ncap <= cap) { rc = Z_BUF_ERROR; break; }
            uint8_t *nb = realloc(obuf, ncap + 1);
            if (!nb) { rc = Z_MEM_ERROR; break; }
            obuf = nb;
            cap = ncap;
        } else {
            break;
        }
    }
    inflateEnd(&zs);
    free(cbuf);

    /* Reject incomplete/corrupt streams and Zip Bombs exceeding max_bytes */
    if (rc != Z_STREAM_END || got == 0) {
        free(obuf);
        return NULL;
    }
    obuf[got] = '\0';
    *out_len = got;
    return obuf;
}

/* Extract up to want_bytes from the start of a ZIP entry (for image header dimension probes)
 * without requiring Z_STREAM_END on large deflate-compressed comic pages. */
static uint8_t *zip_extract_prefix(const zip_ctx_t *z, const zip_ent_t *e, size_t want_bytes, size_t *out_len) {
    *out_len = 0;
    if (!e || e->comp_size == 0 || want_bytes == 0) return NULL;
    uint8_t lfh[30];
    if ((uint64_t)e->lfh_off + 30 > z->fsize) return NULL;
    if (pread(z->fd, lfh, 30, (off_t)e->lfh_off) != 30) return NULL;
    if (rd32(lfh) != 0x04034b50U) return NULL;
    uint16_t nlen = rd16(lfh + 26);
    uint16_t elen = rd16(lfh + 28);
    uint64_t data_off = (uint64_t)e->lfh_off + 30 + nlen + elen;
    if (data_off + e->comp_size > z->fsize) return NULL;

    size_t read_comp = e->comp_size < 65536 ? (size_t)e->comp_size : 65536;
    if (e->method == 0 && read_comp > want_bytes) read_comp = want_bytes;
    uint8_t *cbuf = malloc(read_comp + 1);
    if (!cbuf) return NULL;
    if (pread(z->fd, cbuf, read_comp, (off_t)data_off) != (ssize_t)read_comp) {
        free(cbuf);
        return NULL;
    }
    if (e->method == 0) {
        cbuf[read_comp] = '\0';
        *out_len = read_comp;
        return cbuf;
    }
    if (e->method != 8) { free(cbuf); return NULL; }

    uint8_t *obuf = malloc(want_bytes + 1);
    if (!obuf) { free(cbuf); return NULL; }
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        free(cbuf); free(obuf); return NULL;
    }
    zs.next_in = cbuf;
    zs.avail_in = (uInt)read_comp;
    zs.next_out = obuf;
    zs.avail_out = (uInt)want_bytes;
    int rc = inflate(&zs, Z_NO_FLUSH);
    size_t got = (size_t)zs.total_out;
    inflateEnd(&zs);
    free(cbuf);
    if ((rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) || got == 0) {
        free(obuf);
        return NULL;
    }
    obuf[got] = '\0';
    *out_len = got;
    return obuf;
}

/* ---- Lightweight XML Tag & Attribute Extractors ---- */

static bool xml_tag_text(const char *xml, const char *tag, char *out, size_t osz) {
    char pat[80];
    snprintf(pat, sizeof(pat), "<%s", tag);
    size_t plen = strlen(pat);
    const char *p = xml;
    while ((p = strcasestr(p, pat)) != NULL) {
        char next = p[plen];
        if (next != '>' && next != ' ' && next != '\t' && next != '\r' && next != '\n' && next != '/') {
            p += plen;
            continue;
        }
        const char *gt = strchr(p + plen, '>');
        if (!gt) return false;
        if (gt > p && *(gt - 1) == '/') { p = gt + 1; continue; }
        char close_pat[80];
        snprintf(close_pat, sizeof(close_pat), "</%s>", tag);
        const char *end = strcasestr(gt + 1, close_pat);
        if (!end) return false;
        size_t n = (size_t)(end - (gt + 1));
        char raw[512];
        if (n >= sizeof(raw)) n = sizeof(raw) - 1;
        /* Strip inner nested tags if any */
        size_t rw = 0;
        bool in_tag = false;
        for (size_t i = 0; i < n && rw + 1 < sizeof(raw); i++) {
            char c = gt[1 + i];
            if (c == '<') in_tag = true;
            else if (c == '>') in_tag = false;
            else if (!in_tag) raw[rw++] = c;
        }
        raw[rw] = '\0';
        xml_unescape(raw, out, osz);
        return out[0] != '\0';
    }
    return false;
}

static bool xml_attr_val(const char *tag_start, const char *tag_end, const char *attr, char *out, size_t osz) {
    size_t alen = strlen(attr);
    const char *p = tag_start;
    while (p < tag_end) {
        const char *hit = strcasestr(p, attr);
        if (!hit || hit >= tag_end) return false;
        if (hit > tag_start && (isalnum((unsigned char)hit[-1]) || hit[-1] == '_' || hit[-1] == '-' || hit[-1] == ':')) {
            p = hit + alen;
            continue;
        }
        const char *q = hit + alen;
        while (q < tag_end && isspace((unsigned char)*q)) q++;
        if (q >= tag_end || *q != '=') { p = hit + alen; continue; }
        q++;
        while (q < tag_end && isspace((unsigned char)*q)) q++;
        if (q >= tag_end || (*q != '"' && *q != '\'')) { p = hit + alen; continue; }
        char quote = *q++;
        const char *v_end = memchr(q, quote, (size_t)(tag_end - q));
        if (!v_end) return false;
        size_t n = (size_t)(v_end - q);
        char raw[512];
        if (n >= sizeof(raw)) n = sizeof(raw) - 1;
        memcpy(raw, q, n);
        raw[n] = '\0';
        xml_unescape(raw, out, osz);
        return out[0] != '\0';
    }
    return false;
}

static const char *detect_img_ext(const uint8_t *buf, size_t len) {
    if (len >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF) return "jpg";
    if (len >= 8 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') return "png";
    if (len >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0) return "webp";
    return NULL;
}

static const char *detect_img_ext_any(const uint8_t *buf, size_t len) {
    const char *e = detect_img_ext(buf, len);
    if (e) return e;
    if (len >= 6 && (memcmp(buf, "GIF87a", 6) == 0 || memcmp(buf, "GIF89a", 6) == 0)) return "gif";
    return NULL;
}

static const char *img_mime_from_ext(const char *ext) {
    if (!ext) return "application/octet-stream";
    if (strcmp(ext, "png") == 0) return "image/png";
    if (strcmp(ext, "webp") == 0) return "image/webp";
    if (strcmp(ext, "gif") == 0) return "image/gif";
    return "image/jpeg";
}

static bool is_comic_img_name(const char *nm) {
    if (!nm || !nm[0]) return false;
    if (strncasecmp(nm, "__MACOSX/", 9) == 0 || strcasestr(nm, "/__MACOSX/") != NULL) return false;
    const char *base = strrchr(nm, '/');
    base = base ? base + 1 : nm;
    if (base[0] == '.' || base[0] == '\0') return false;
    const char *dot = strrchr(base, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0 ||
           strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".webp") == 0 ||
           strcasecmp(dot, ".gif") == 0;
}

static bool norm_rel_zip_path(const char *base_dir, const char *href, char *out, size_t osz) {
    if (!href || !href[0] || osz < 2) return false;
    char clean[512];
    size_t hlen = 0;
    while (href[hlen] && href[hlen] != '#' && href[hlen] != '?' && hlen + 1 < sizeof(clean)) {
        unsigned char c = (unsigned char)href[hlen];
        if (c < 0x20 || c == 0x7f || c == '\\') return false;
        clean[hlen] = href[hlen];
        hlen++;
    }
    clean[hlen] = '\0';
    /* URL-decode %XX while rejecting NUL (%00) */
    char dec[512];
    size_t dw = 0;
    for (size_t i = 0; clean[i] && dw + 1 < sizeof(dec); ) {
        if (clean[i] == '%' && isxdigit((unsigned char)clean[i + 1]) && isxdigit((unsigned char)clean[i + 2])) {
            char hx[3] = { clean[i + 1], clean[i + 2], '\0' };
            long v = strtol(hx, NULL, 16);
            if (v <= 0 || v < 0x20 || v == 0x7f || v == '\\') return false;
            dec[dw++] = (char)v;
            i += 3;
        } else {
            dec[dw++] = clean[i++];
        }
    }
    dec[dw] = '\0';

    char comb[768];
    if (dec[0] == '/') {
        snprintf(comb, sizeof(comb), "%s", dec + 1);
    } else if (base_dir && base_dir[0]) {
        size_t bl = strlen(base_dir);
        if (base_dir[bl - 1] == '/') snprintf(comb, sizeof(comb), "%s%s", base_dir, dec);
        else snprintf(comb, sizeof(comb), "%s/%s", base_dir, dec);
    } else {
        snprintf(comb, sizeof(comb), "%s", dec);
    }

    /* Normalize path segments (reject climbing above root) */
    const char *segs[64];
    size_t seg_lens[64];
    size_t nseg = 0;
    const char *p = comb;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != '/') p++;
        size_t sl = (size_t)(p - s);
        if (sl == 1 && s[0] == '.') continue;
        if (sl == 2 && s[0] == '.' && s[1] == '.') {
            if (nseg == 0) return false;
            nseg--;
            continue;
        }
        if (nseg >= 64) return false;
        segs[nseg] = s;
        seg_lens[nseg] = sl;
        nseg++;
    }
    if (nseg == 0) return false;

    size_t w = 0;
    for (size_t i = 0; i < nseg; i++) {
        if (i > 0) {
            if (w + 1 >= osz) return false;
            out[w++] = '/';
        }
        if (seg_lens[i] >= osz - w) return false;
        memcpy(out + w, segs[i], seg_lens[i]);
        w += seg_lens[i];
    }
    out[w] = '\0';
    return true;
}

static bool save_cover_bytes(const char *covers_dir, const char *book_id,
                             const uint8_t *buf, size_t len, char *out_ext, size_t esz) {
    const char *ext = detect_img_ext(buf, len);
    if (!ext || len < 64 || len > KBOOK_MAX_COVER) return false;
    char path[640];
    snprintf(path, sizeof(path), "%s/%s.%s", covers_dir, book_id, ext);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return false;
    size_t written = 0;
    while (written < len) {
        ssize_t w = write(fd, buf + written, len - written);
        if (w <= 0) { close(fd); unlink(path); return false; }
        written += (size_t)w;
    }
    close(fd);
    snprintf(out_ext, esz, "%s", ext);
    return true;
}

static void url_decode_inplace(char *s) {
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hx[3] = { r[1], r[2], '\0' };
            *w++ = (char)strtol(hx, NULL, 16);
            r += 3;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* ---- Format-specific Metadata + Cover Extractors ---- */

static void parse_epub(const char *full_path, const char *covers_dir, korra_book_t *b) {
    zip_ctx_t z;
    if (!zip_open_file(full_path, &z)) return;

    char opf_path[256] = "";
    const zip_ent_t *ce = zip_find(&z, "META-INF/container.xml");
    if (ce) {
        size_t clen = 0;
        uint8_t *cdata = zip_extract(&z, ce, 65536, &clen);
        if (cdata) {
            const char *rf = strcasestr((const char *)cdata, "rootfile");
            if (rf) {
                const char *gt = strchr(rf, '>');
                if (gt) xml_attr_val(rf, gt, "full-path", opf_path, sizeof(opf_path));
            }
            free(cdata);
        }
    }
    if (!opf_path[0]) {
        for (size_t i = 0; i < z.cnt; i++) {
            size_t nl = strlen(z.ents[i].name);
            if (nl > 4 && strcasecmp(z.ents[i].name + nl - 4, ".opf") == 0) {
                snprintf(opf_path, sizeof(opf_path), "%.255s", z.ents[i].name);
                break;
            }
        }
    }

    char opf_dir[200] = "";
    char *sl = strrchr(opf_path, '/');
    if (sl) {
        size_t dl = (size_t)(sl - opf_path) + 1;
        if (dl < sizeof(opf_dir)) { memcpy(opf_dir, opf_path, dl); opf_dir[dl] = '\0'; }
    }

    char cover_href[256] = "";
    if (opf_path[0]) {
        const zip_ent_t *oe = zip_find(&z, opf_path);
        if (oe) {
            size_t olen = 0;
            uint8_t *odata = zip_extract(&z, oe, KBOOK_MAX_XML, &olen);
            if (odata) {
                const char *xml = (const char *)odata;
                xml_tag_text(xml, "dc:title", b->title, sizeof(b->title));
                if (!b->title[0]) xml_tag_text(xml, "title", b->title, sizeof(b->title));
                xml_tag_text(xml, "dc:creator", b->author, sizeof(b->author));
                if (!b->author[0]) xml_tag_text(xml, "creator", b->author, sizeof(b->author));
                xml_tag_text(xml, "dc:language", b->lang, sizeof(b->lang));

                /* Series & Cover ID from <meta ...> */
                char cover_id[128] = "";
                const char *mp = xml;
                while ((mp = strcasestr(mp, "<meta")) != NULL) {
                    const char *gt = strchr(mp, '>');
                    if (!gt) break;
                    char mname[96] = "", mcontent[160] = "", mprop[96] = "";
                    xml_attr_val(mp, gt, "name", mname, sizeof(mname));
                    xml_attr_val(mp, gt, "content", mcontent, sizeof(mcontent));
                    xml_attr_val(mp, gt, "property", mprop, sizeof(mprop));
                    if (strcasecmp(mname, "cover") == 0 && mcontent[0]) {
                        snprintf(cover_id, sizeof(cover_id), "%.127s", mcontent);
                    } else if (strcasecmp(mname, "calibre:series") == 0 && mcontent[0] && !b->series[0]) {
                        snprintf(b->series, sizeof(b->series), "%s", mcontent);
                    } else if (strcasecmp(mprop, "belongs-to-collection") == 0 && !b->series[0]) {
                        const char *me = strcasestr(gt + 1, "</meta>");
                        if (me && me > gt + 1) {
                            char raw[160];
                            size_t n = (size_t)(me - (gt + 1));
                            if (n >= sizeof(raw)) n = sizeof(raw) - 1;
                            memcpy(raw, gt + 1, n); raw[n] = '\0';
                            xml_unescape(raw, b->series, sizeof(b->series));
                        }
                    }
                    mp = gt + 1;
                }

                /* Find cover href in <manifest><item ...> */
                const char *ip = xml;
                while ((ip = strcasestr(ip, "<item")) != NULL) {
                    if (!isspace((unsigned char)ip[5])) { ip += 5; continue; }
                    const char *gt = strchr(ip, '>');
                    if (!gt) break;
                    char iid[128] = "", ihref[256] = "", iprops[128] = "", imtype[64] = "";
                    xml_attr_val(ip, gt, "id", iid, sizeof(iid));
                    xml_attr_val(ip, gt, "href", ihref, sizeof(ihref));
                    xml_attr_val(ip, gt, "properties", iprops, sizeof(iprops));
                    xml_attr_val(ip, gt, "media-type", imtype, sizeof(imtype));
                    if (ihref[0]) {
                        if (strcasestr(iprops, "cover-image") != NULL ||
                            (cover_id[0] && strcmp(iid, cover_id) == 0 && strncasecmp(imtype, "image/", 6) == 0)) {
                            snprintf(cover_href, sizeof(cover_href), "%s", ihref);
                            break;
                        }
                        if (!cover_href[0] && strncasecmp(imtype, "image/", 6) == 0 &&
                            (strcasestr(iid, "cover") || strcasestr(ihref, "cover"))) {
                            snprintf(cover_href, sizeof(cover_href), "%s", ihref);
                        }
                    }
                    ip = gt + 1;
                }
                free(odata);
            }
        }
    }

    const zip_ent_t *cov_ent = NULL;
    if (cover_href[0]) {
        url_decode_inplace(cover_href);
        char full_cov[480];
        if (cover_href[0] == '/') snprintf(full_cov, sizeof(full_cov), "%s", cover_href + 1);
        else snprintf(full_cov, sizeof(full_cov), "%s%s", opf_dir, cover_href);
        cov_ent = zip_find(&z, full_cov);
        if (!cov_ent) cov_ent = zip_find(&z, cover_href);
    }
    if (!cov_ent) {
        for (size_t i = 0; i < z.cnt; i++) {
            const char *nm = z.ents[i].name;
            if (strcasestr(nm, "cover") && (strcasestr(nm, ".jpg") || strcasestr(nm, ".jpeg") || strcasestr(nm, ".png"))) {
                cov_ent = &z.ents[i];
                break;
            }
        }
    }
    if (cov_ent) {
        size_t ilen = 0;
        uint8_t *idata = zip_extract(&z, cov_ent, KBOOK_MAX_COVER, &ilen);
        if (idata) {
            save_cover_bytes(covers_dir, b->id, idata, ilen, b->cover_ext, sizeof(b->cover_ext));
            free(idata);
        }
    }
    zip_close(&z);
}

static size_t b64_decode(const char *in, size_t ilen, uint8_t *out, size_t max_out) {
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
    for (size_t i = 0; i < ilen && w < max_out; i++) {
        int8_t v = T[(unsigned char)in[i]];
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[w++] = (uint8_t)((acc >> bits) & 0xFF);
        }
    }
    return w;
}

static void parse_fb2_buf(const char *xml, size_t xlen, const char *covers_dir, korra_book_t *b) {
    bool is_1251 = xml_decl_is_cp1251(xml, xlen);
    const char *ti = strcasestr(xml, "<title-info");
    if (ti) {
        const char *tie = strcasestr(ti, "</title-info>");
        size_t tilen = tie ? (size_t)(tie - ti + 13) : (xlen > 65536 ? 65536 : xlen);
        char *sub = NULL;
        if (is_1251) {
            size_t ulen = 0;
            sub = transcode_cp1251_utf8((const uint8_t *)ti, tilen, &ulen);
        } else {
            sub = malloc(tilen + 1);
            if (sub) {
                memcpy(sub, ti, tilen);
                sub[tilen] = '\0';
            }
        }
        if (sub) {
            xml_tag_text(sub, "book-title", b->title, sizeof(b->title));
            xml_tag_text(sub, "lang", b->lang, sizeof(b->lang));
            char fn[80] = "", ln[80] = "";
            xml_tag_text(sub, "first-name", fn, sizeof(fn));
            xml_tag_text(sub, "last-name", ln, sizeof(ln));
            if (fn[0] && ln[0]) snprintf(b->author, sizeof(b->author), "%.75s %.75s", fn, ln);
            else if (ln[0]) snprintf(b->author, sizeof(b->author), "%s", ln);
            else if (fn[0]) snprintf(b->author, sizeof(b->author), "%s", fn);
            const char *sq = strcasestr(sub, "<sequence");
            if (sq) {
                const char *gt = strchr(sq, '>');
                if (gt) xml_attr_val(sq, gt, "name", b->series, sizeof(b->series));
            }
            char cov_id[128] = "";
            const char *cp = strcasestr(sub, "<coverpage");
            if (cp) {
                const char *img = strcasestr(cp, "<image");
                if (img) {
                    const char *gt = strchr(img, '>');
                    if (gt) {
                        if (!xml_attr_val(img, gt, "l:href", cov_id, sizeof(cov_id)))
                            xml_attr_val(img, gt, "xlink:href", cov_id, sizeof(cov_id));
                        if (!cov_id[0]) xml_attr_val(img, gt, "href", cov_id, sizeof(cov_id));
                    }
                }
            }
            free(sub);

            if (cov_id[0]) {
                const char *cid = (cov_id[0] == '#') ? cov_id + 1 : cov_id;
                const char *bp = xml;
                while ((bp = strcasestr(bp, "<binary")) != NULL) {
                    const char *gt = strchr(bp, '>');
                    if (!gt) break;
                    char bid[128] = "";
                    xml_attr_val(bp, gt, "id", bid, sizeof(bid));
                    if (strcmp(bid, cid) == 0) {
                        const char *be = strcasestr(gt + 1, "</binary>");
                        if (be && be > gt + 1 && (size_t)(be - (gt + 1)) <= (KBOOK_MAX_COVER * 4) / 3 + 1024) {
                            uint8_t *raw = malloc(KBOOK_MAX_COVER);
                            if (raw) {
                                size_t rlen = b64_decode(gt + 1, (size_t)(be - (gt + 1)), raw, KBOOK_MAX_COVER);
                                save_cover_bytes(covers_dir, b->id, raw, rlen, b->cover_ext, sizeof(b->cover_ext));
                                free(raw);
                            }
                        }
                        break;
                    }
                    bp = gt + 1;
                }
            }
        }
    }
}

static void parse_fb2(const char *full_path, bool is_zip, const char *covers_dir, korra_book_t *b) {
    if (is_zip) {
        zip_ctx_t z;
        if (!zip_open_file(full_path, &z)) return;
        for (size_t i = 0; i < z.cnt; i++) {
            size_t nl = strlen(z.ents[i].name);
            if (nl > 4 && strcasecmp(z.ents[i].name + nl - 4, ".fb2") == 0) {
                size_t len = 0;
                uint8_t *buf = zip_extract(&z, &z.ents[i], 4 * 1024 * 1024, &len);
                if (buf) {
                    parse_fb2_buf((const char *)buf, len, covers_dir, b);
                    free(buf);
                }
                break;
            }
        }
        zip_close(&z);
        return;
    }
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size <= 8 * 1024 * 1024) {
        size_t sz = (size_t)st.st_size;
        char *buf = malloc(sz + 1);
        if (buf) {
            ssize_t r = read(fd, buf, sz);
            if (r > 0) {
                buf[r] = '\0';
                parse_fb2_buf(buf, (size_t)r, covers_dir, b);
            }
            free(buf);
        }
    }
    close(fd);
}

static void parse_cbz(const char *full_path, const char *covers_dir, korra_book_t *b) {
    zip_ctx_t z;
    if (!zip_open_file(full_path, &z)) return;
    const zip_ent_t *best = NULL;
    for (size_t i = 0; i < z.cnt; i++) {
        const char *nm = z.ents[i].name;
        if (is_comic_img_name(nm)) {
            b->pages++;
            if (!best || natural_cmp_ci(nm, best->name) < 0) best = &z.ents[i];
        }
    }
    if (best) {
        size_t ilen = 0;
        uint8_t *idata = zip_extract(&z, best, KBOOK_MAX_COVER, &ilen);
        if (idata) {
            save_cover_bytes(covers_dir, b->id, idata, ilen, b->cover_ext, sizeof(b->cover_ext));
            free(idata);
        }
    }
    zip_close(&z);
}

/* ---- Safe CBR (RAR4/RAR5 via unrar, plus ZIP-renamed CBR fallback) ---- */

static bool file_is_rar_magic(const char *path) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    uint8_t hdr[8];
    ssize_t n = read(fd, hdr, sizeof(hdr));
    close(fd);
    return n >= 7 && memcmp(hdr, "Rar!\x1A\x07", 6) == 0;
}

static int64_t kb_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Spawn unrar without shell, with strict timeout (ms) and output cap (max_bytes). */
static uint8_t *run_unrar_capture_ex(char *const argv[], size_t max_bytes, int timeout_ms,
                                     bool prefix_only, size_t *out_len) {
    *out_len = 0;
    int pfd[2];
    if (pipe(pfd) < 0) return NULL;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return NULL; }
    if (pid == 0) {
        close(pfd[0]);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            dup2(dn, STDERR_FILENO);
            if (dn > 2) close(dn);
        }
        dup2(pfd[1], STDOUT_FILENO);
        if (pfd[1] > 2) close(pfd[1]);
        long mfd = sysconf(_SC_OPEN_MAX);
        if (mfd < 0 || mfd > 1024) mfd = 1024;
        for (int fd = 3; fd < (int)mfd; fd++) close(fd);
        execvp("unrar", argv);
        _exit(127);
    }
    close(pfd[1]);

    int fl = fcntl(pfd[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);

    size_t cap = prefix_only && max_bytes < 4096 ? max_bytes : 4096, len = 0;
    uint8_t *buf = malloc(cap + 1);
    if (!buf) {
        close(pfd[0]);
        kill(pid, SIGKILL);
        (void)waitpid(pid, NULL, 0);
        return NULL;
    }

    int64_t deadline = kb_mono_ms() + timeout_ms;
    bool aborted = false, got_prefix = false;
    for (;;) {
        int64_t rem = deadline - kb_mono_ms();
        if (rem <= 0) { aborted = true; break; }
        struct pollfd pf = { .fd = pfd[0], .events = POLLIN };
        int pr = poll(&pf, 1, (int)(rem > 1000 ? 1000 : rem));
        if (pr < 0) {
            if (errno == EINTR) continue;
            aborted = true;
            break;
        }
        if (pr == 0) continue;
        if (pf.revents & (POLLIN | POLLHUP)) {
            if (len >= cap) {
                if (cap >= max_bytes) {
                    if (prefix_only) { got_prefix = true; break; }
                    aborted = true;
                    break;
                }
                size_t ncap = (cap <= max_bytes / 2) ? cap * 2 : max_bytes;
                uint8_t *nb = realloc(buf, ncap + 1);
                if (!nb) { aborted = true; break; }
                buf = nb;
                cap = ncap;
            }
            ssize_t r = read(pfd[0], buf + len, cap - len);
            if (r > 0) {
                len += (size_t)r;
                if (prefix_only && len >= max_bytes) { got_prefix = true; break; }
                if (len > max_bytes) { aborted = true; break; }
            } else if (r == 0) {
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                aborted = true;
                break;
            }
        } else if (pf.revents & (POLLERR | POLLNVAL)) {
            break;
        }
    }
    close(pfd[0]);
    if (aborted || got_prefix) kill(pid, SIGKILL);
    int st = 0;
    (void)waitpid(pid, &st, 0);
    if (aborted || len == 0 || (!got_prefix && (!WIFEXITED(st) || WEXITSTATUS(st) != 0))) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

static uint8_t *run_unrar_capture(char *const argv[], size_t max_bytes, int timeout_ms, size_t *out_len) {
    return run_unrar_capture_ex(argv, max_bytes, timeout_ms, false, out_len);
}

static int cmp_str_natural_ptr(const void *a, const void *b) {
    return natural_cmp_ci(*(const char *const *)a, *(const char *const *)b);
}

static bool comic_list_zip(const char *full_path, char ***names_out, size_t *cnt_out) {
    *names_out = NULL;
    *cnt_out = 0;
    zip_ctx_t z;
    if (!zip_open_file(full_path, &z)) return false;
    char **arr = NULL;
    size_t cnt = 0, cap = 0;
    for (size_t i = 0; i < z.cnt && cnt < KBOOK_MAX_ZENT; i++) {
        if (!is_comic_img_name(z.ents[i].name)) continue;
        if (cnt >= cap) {
            size_t nc = cap ? cap * 2 : 32;
            char **na = realloc(arr, nc * sizeof(char *));
            if (!na) break;
            arr = na;
            cap = nc;
        }
        char *dup = strdup(z.ents[i].name);
        if (!dup) break;
        arr[cnt++] = dup;
    }
    zip_close(&z);
    if (cnt > 1) qsort(arr, cnt, sizeof(char *), cmp_str_natural_ptr);
    *names_out = arr;
    *cnt_out = cnt;
    return true;
}

static bool comic_list_rar(const char *full_path, char ***names_out, size_t *cnt_out) {
    *names_out = NULL;
    *cnt_out = 0;
    if (!file_is_rar_magic(full_path)) return false;
    char *argv[] = { "unrar", "lb", "-p-", "--", (char *)full_path, NULL };
    size_t olen = 0;
    uint8_t *out = run_unrar_capture(argv, 512 * 1024, 15000, &olen);
    if (!out) return false;
    char **arr = NULL;
    size_t cnt = 0, cap = 0;
    char *p = (char *)out;
    while (*p && cnt < KBOOK_MAX_ZENT) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t l = strlen(p);
        while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == '\n')) p[--l] = '\0';
        if (l > 0 && l < 256 && p[0] != '/' && strstr(p, "..") == NULL && is_comic_img_name(p)) {
            if (cnt >= cap) {
                size_t nc = cap ? cap * 2 : 32;
                char **na = realloc(arr, nc * sizeof(char *));
                if (!na) break;
                arr = na;
                cap = nc;
            }
            char *dup = strdup(p);
            if (!dup) break;
            arr[cnt++] = dup;
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(out);
    if (cnt > 1) qsort(arr, cnt, sizeof(char *), cmp_str_natural_ptr);
    *names_out = arr;
    *cnt_out = cnt;
    return true;
}

static void free_str_list(char **arr, size_t cnt) {
    for (size_t i = 0; i < cnt; i++) free(arr[i]);
    free(arr);
}

static void parse_cbr(const char *full_path, const char *covers_dir, korra_book_t *b) {
    if (!file_is_rar_magic(full_path)) {
        parse_cbz(full_path, covers_dir, b);
        return;
    }
    char **names = NULL;
    size_t cnt = 0;
    if (!comic_list_rar(full_path, &names, &cnt) || cnt == 0) {
        free_str_list(names, cnt);
        return;
    }
    b->pages = (uint32_t)cnt;
    char *argv[] = { "unrar", "p", "-inul", "-p-", "--", (char *)full_path, names[0], NULL };
    size_t ilen = 0;
    /* Leave room to observe EOF at the inclusive limit; save_cover_bytes checks the size. */
    uint8_t *idata = run_unrar_capture(argv, KBOOK_MAX_COVER + 1, 15000, &ilen);
    if (idata) {
        save_cover_bytes(covers_dir, b->id, idata, ilen, b->cover_ext, sizeof(b->cover_ext));
        free(idata);
    }
    free_str_list(names, cnt);
}

/* ---- Native PalmDB / PalmDOC / MOBI Parser (32-bit bounds-safe) ---- */

typedef struct {
    int       fd;
    uint64_t  fsize;
    uint16_t  num_recs;
    uint32_t *rec_offs;        /* length num_recs + 1, sentinel = fsize */
    uint16_t  compression;     /* 1 = none, 2 = PalmDOC LZ77, 17480 = Huff/CDIC */
    uint32_t  text_length;
    uint16_t  text_rec_cnt;
    uint16_t  encryption;
    bool      has_mobi;
    uint32_t  encoding;        /* 1252 or 65001 */
    uint32_t  first_img_idx;
    uint16_t  extra_flags;
    bool      has_cover;
    uint32_t  cover_rec_idx;
    char      pdb_name[36];
    char      title[256];
    char      author[160];
    char      lang[16];
} mobi_ctx_t;

static void mobi_close(mobi_ctx_t *m) {
    if (m->fd >= 0) close(m->fd);
    free(m->rec_offs);
    m->fd = -1;
    m->rec_offs = NULL;
}

static uint8_t *mobi_read_rec(const mobi_ctx_t *m, uint32_t idx, size_t max_bytes, size_t *out_len) {
    *out_len = 0;
    if (idx >= m->num_recs) return NULL;
    uint32_t off = m->rec_offs[idx];
    uint32_t next = m->rec_offs[idx + 1];
    if (next <= off) return NULL;
    size_t rlen = (size_t)(next - off);
    if (rlen > max_bytes) return NULL;
    uint8_t *buf = malloc(rlen + 1);
    if (!buf) return NULL;
    if (pread(m->fd, buf, rlen, (off_t)off) != (ssize_t)rlen) {
        free(buf);
        return NULL;
    }
    buf[rlen] = '\0';
    *out_len = rlen;
    return buf;
}

static void mobi_copy_str(const uint8_t *src, size_t slen, uint32_t encoding, char *dst, size_t dsz) {
    if (!src || slen == 0 || dsz == 0) return;
    if (slen > 512) slen = 512;
    if (encoding == 1252) {
        size_t ulen = 0;
        char *u = transcode_cp1252_utf8(src, slen, &ulen);
        if (u) {
            snprintf(dst, dsz, "%s", u);
            free(u);
        }
    } else {
        size_t cp = slen < dsz - 1 ? slen : dsz - 1;
        memcpy(dst, src, cp);
        dst[cp] = '\0';
    }
    trim_ws(dst);
}

static bool mobi_open_file(const char *path, mobi_ctx_t *m) {
    memset(m, 0, sizeof(*m));
    m->fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (m->fd < 0) return false;
    struct stat st;
    if (fstat(m->fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 96 || st.st_size > 256 * 1024 * 1024) {
        mobi_close(m);
        return false;
    }
    m->fsize = (uint64_t)st.st_size;

    uint8_t hdr[78];
    if (pread(m->fd, hdr, sizeof(hdr), 0) != (ssize_t)sizeof(hdr)) { mobi_close(m); return false; }
    if (memcmp(hdr + 60, "BOOKMOBI", 8) != 0 && memcmp(hdr + 60, "TEXtREAd", 8) != 0) {
        mobi_close(m);
        return false;
    }
    memcpy(m->pdb_name, hdr, 32);
    m->pdb_name[32] = '\0';
    trim_ws(m->pdb_name);

    uint16_t nrecs = rd16be(hdr + 76);
    if (nrecs < 2 || nrecs > 32768) { mobi_close(m); return false; }
    uint64_t tbl_bytes = (uint64_t)nrecs * 8;
    if (tbl_bytes > m->fsize - 78) { mobi_close(m); return false; }

    uint8_t *tbl = malloc((size_t)tbl_bytes);
    m->rec_offs = malloc(((size_t)nrecs + 1) * sizeof(uint32_t));
    if (!tbl || !m->rec_offs) { free(tbl); mobi_close(m); return false; }
    if (pread(m->fd, tbl, (size_t)tbl_bytes, 78) != (ssize_t)tbl_bytes) {
        free(tbl); mobi_close(m); return false;
    }
    for (uint16_t i = 0; i < nrecs; i++) {
        uint32_t ro = rd32be(tbl + (size_t)i * 8);
        if ((uint64_t)ro > m->fsize) { free(tbl); mobi_close(m); return false; }
        if (i > 0 && ro < m->rec_offs[i - 1]) { free(tbl); mobi_close(m); return false; }
        m->rec_offs[i] = ro;
    }
    m->rec_offs[nrecs] = (uint32_t)m->fsize;
    m->num_recs = nrecs;
    free(tbl);

    size_t r0len = 0;
    uint8_t *r0 = mobi_read_rec(m, 0, 512 * 1024, &r0len);
    if (!r0 || r0len < 16) { free(r0); mobi_close(m); return false; }

    m->compression = rd16be(r0 + 0);
    m->text_length = rd32be(r0 + 4);
    m->text_rec_cnt = rd16be(r0 + 8);
    m->encoding = 1252;
    m->first_img_idx = 0xFFFFFFFFU;

    if (r0len >= 24 && memcmp(r0 + 16, "MOBI", 4) == 0) {
        m->has_mobi = true;
        m->encryption = rd16be(r0 + 12);
        uint32_t mhlen = rd32be(r0 + 20);
        if (r0len >= 32) m->encoding = rd32be(r0 + 28);
        if (r0len >= 92) {
            uint32_t fnoff = rd32be(r0 + 84);
            uint32_t fnlen = rd32be(r0 + 88);
            if (fnlen > 0 && fnoff <= r0len && fnlen <= r0len - fnoff) {
                mobi_copy_str(r0 + fnoff, fnlen, m->encoding, m->title, sizeof(m->title));
            }
        }
        if (r0len >= 112) m->first_img_idx = rd32be(r0 + 108);
        if (mhlen >= 228 && r0len >= 244) m->extra_flags = rd16be(r0 + 242);

        uint32_t exth_flags = (r0len >= 132) ? rd32be(r0 + 128) : 0;
        if ((exth_flags & 0x40U) && mhlen <= r0len - 16) {
            size_t ex_off = 16 + (size_t)mhlen;
            if (r0len - ex_off >= 12 && memcmp(r0 + ex_off, "EXTH", 4) == 0) {
                uint32_t ex_cnt = rd32be(r0 + ex_off + 8);
                if (ex_cnt > 1024) ex_cnt = 1024;
                size_t p = ex_off + 12;
                uint32_t cov_off = 0xFFFFFFFFU, thumb_off = 0xFFFFFFFFU;
                for (uint32_t i = 0; i < ex_cnt; i++) {
                    if (r0len - p < 8) break;
                    uint32_t etype = rd32be(r0 + p);
                    uint32_t elen = rd32be(r0 + p + 4);
                    if (elen < 8 || elen > r0len - p) break;
                    const uint8_t *v = r0 + p + 8;
                    size_t vlen = (size_t)(elen - 8);
                    if (etype == 100 && !m->author[0]) {
                        mobi_copy_str(v, vlen, m->encoding, m->author, sizeof(m->author));
                    } else if (etype == 503 && vlen > 0) {
                        mobi_copy_str(v, vlen, m->encoding, m->title, sizeof(m->title));
                    } else if (etype == 524 && !m->lang[0] && vlen > 0) {
                        mobi_copy_str(v, vlen, m->encoding, m->lang, sizeof(m->lang));
                    } else if (etype == 201 && vlen == 4) {
                        cov_off = rd32be(v);
                    } else if (etype == 202 && vlen == 4) {
                        thumb_off = rd32be(v);
                    }
                    p += elen;
                }
                uint32_t chosen = (cov_off != 0xFFFFFFFFU) ? cov_off : thumb_off;
                if (chosen != 0xFFFFFFFFU && m->first_img_idx != 0xFFFFFFFFU &&
                    m->first_img_idx <= m->num_recs && chosen < m->num_recs - m->first_img_idx) {
                    m->has_cover = true;
                    m->cover_rec_idx = m->first_img_idx + chosen;
                }
            }
        }
    }
    if (!m->title[0] && m->pdb_name[0]) {
        snprintf(m->title, sizeof(m->title), "%s", m->pdb_name);
    }
    free(r0);
    return true;
}

/* Strip MOBI extra trailing record bytes according to extra_record_data_flags */
static size_t mobi_strip_trailing(const uint8_t *rec, size_t len, uint16_t extra_flags) {
    if (extra_flags == 0 || len == 0) return len;
    for (int bit = 15; bit >= 1; bit--) {
        if (!(extra_flags & (1U << bit))) continue;
        /* Backward variable-width integer at end of record (up to 4 bytes) */
        size_t pos = len;
        uint32_t val = 0;
        uint32_t shift = 0;
        for (int k = 0; k < 4 && pos > 0; k++) {
            uint8_t b = rec[--pos];
            val |= ((uint32_t)(b & 0x7FU)) << shift;
            shift += 7;
            if (b & 0x80U) break;
        }
        if (val == 0 || val > len) return len;
        len -= val;
    }
    if ((extra_flags & 1U) && len > 0) {
        size_t mb = (size_t)(rec[len - 1] & 0x03U) + 1;
        if (mb <= len) len -= mb;
    }
    return len;
}

static bool palmdoc_decompress_rec(const uint8_t *src, size_t slen,
                                   uint8_t **out, size_t *olen, size_t *ocap, size_t max_out) {
    size_t i = 0;
    while (i < slen) {
        if (*olen + 16 > *ocap) {
            size_t nc = *ocap ? *ocap * 2 : 16384;
            if (nc > max_out) nc = max_out;
            if (nc < *olen + 16) return false;
            uint8_t *nb = realloc(*out, nc + 1);
            if (!nb) return false;
            *out = nb;
            *ocap = nc;
        }
        uint8_t c = src[i++];
        if (c == 0x00 || (c >= 0x09 && c <= 0x7F)) {
            (*out)[(*olen)++] = c;
        } else if (c >= 0x01 && c <= 0x08) {
            if (c > slen - i) break;
            if (*olen + c > max_out) return false;
            if (*olen + c > *ocap) {
                size_t nc = *olen + c + 4096;
                if (nc > max_out) nc = max_out;
                uint8_t *nb = realloc(*out, nc + 1);
                if (!nb) return false;
                *out = nb;
                *ocap = nc;
            }
            memcpy(*out + *olen, src + i, c);
            *olen += c;
            i += c;
        } else if (c >= 0x80 && c <= 0xBF) {
            if (i >= slen) break;
            uint8_t b2 = src[i++];
            uint16_t pair = (uint16_t)((((uint16_t)c << 8) | b2) & 0x3FFFU);
            size_t dist = (size_t)(pair >> 3);
            size_t clen = (size_t)(pair & 7U) + 3;
            if (dist == 0 || dist > *olen) continue;
            if (*olen + clen > max_out) return false;
            if (*olen + clen > *ocap) {
                size_t nc = *olen + clen + 4096;
                if (nc > max_out) nc = max_out;
                uint8_t *nb = realloc(*out, nc + 1);
                if (!nb) return false;
                *out = nb;
                *ocap = nc;
            }
            for (size_t k = 0; k < clen; k++) {
                (*out)[*olen] = (*out)[*olen - dist];
                (*olen)++;
            }
        } else { /* 0xC0..0xFF: space + (c ^ 0x80) */
            if (*olen + 2 > max_out) return false;
            (*out)[(*olen)++] = ' ';
            (*out)[(*olen)++] = (uint8_t)(c ^ 0x80U);
        }
    }
    return true;
}

static void parse_mobi(const char *full_path, const char *covers_dir, korra_book_t *b) {
    mobi_ctx_t m;
    if (!mobi_open_file(full_path, &m)) return;
    if (m.title[0]) snprintf(b->title, sizeof(b->title), "%s", m.title);
    if (m.author[0]) snprintf(b->author, sizeof(b->author), "%s", m.author);
    if (m.lang[0]) snprintf(b->lang, sizeof(b->lang), "%s", m.lang);
    if (m.has_cover) {
        size_t ilen = 0;
        uint8_t *idata = mobi_read_rec(&m, m.cover_rec_idx, KBOOK_MAX_COVER, &ilen);
        if (idata) {
            save_cover_bytes(covers_dir, b->id, idata, ilen, b->cover_ext, sizeof(b->cover_ext));
            free(idata);
        }
    }
    mobi_close(&m);
}

static void pdf_extract_field(const uint8_t *buf, size_t len, const char *key, char *out, size_t osz) {
    if (out[0]) return;
    size_t klen = strlen(key);
    for (size_t i = 0; i + klen + 2 < len; i++) {
        if (memcmp(buf + i, key, klen) != 0) continue;
        size_t p = i + klen;
        while (p < len && (buf[p] == ' ' || buf[p] == '\t' || buf[p] == '\r' || buf[p] == '\n')) p++;
        if (p >= len || buf[p] != '(') continue;
        p++;
        /* Handle UTF-16BE BOM (\xFE\xFF) or plain ASCII/UTF-8 */
        if (p + 2 < len && buf[p] == 0xFE && buf[p + 1] == 0xFF) {
            p += 2;
            size_t w = 0;
            while (p + 1 < len && buf[p] != ')' && w + 4 < osz) {
                if (buf[p] == '\\' && p + 2 < len) p++;
                uint16_t cp = (uint16_t)(((uint16_t)buf[p] << 8) | buf[p + 1]);
                p += 2;
                if (cp >= 0x20) w += encode_utf8(cp, out + w);
            }
            out[w] = '\0';
            trim_ws(out);
            return;
        }
        size_t w = 0;
        int depth = 1;
        while (p < len && depth > 0 && w + 1 < osz) {
            uint8_t c = buf[p++];
            if (c == '\\' && p < len) { out[w++] = (char)buf[p++]; continue; }
            if (c == '(') depth++;
            else if (c == ')') { depth--; if (depth == 0) break; }
            if (c >= 0x20 && c < 0x7F) out[w++] = (char)c;
        }
        out[w] = '\0';
        trim_ws(out);
        if (out[0]) return;
    }
}

static void parse_pdf(const char *full_path, korra_book_t *b) {
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 16) {
        uint8_t chunk[32768];
        ssize_t n1 = pread(fd, chunk, sizeof(chunk), 0);
        if (n1 > 0) {
            pdf_extract_field(chunk, (size_t)n1, "/Title", b->title, sizeof(b->title));
            pdf_extract_field(chunk, (size_t)n1, "/Author", b->author, sizeof(b->author));
        }
        if ((!b->title[0] || !b->author[0]) && st.st_size > (off_t)sizeof(chunk)) {
            ssize_t n2 = pread(fd, chunk, sizeof(chunk), st.st_size - (off_t)sizeof(chunk));
            if (n2 > 0) {
                pdf_extract_field(chunk, (size_t)n2, "/Title", b->title, sizeof(b->title));
                pdf_extract_field(chunk, (size_t)n2, "/Author", b->author, sizeof(b->author));
            }
        }
    }
    close(fd);
}

static const char *detect_book_fmt(const char *name) {
    size_t n = strlen(name);
    if (n > 8 && strcasecmp(name + n - 8, ".fb2.zip") == 0) return "fb2.zip";
    const char *dot = strrchr(name, '.');
    if (!dot) return NULL;
    if (strcasecmp(dot, ".epub") == 0) return "epub";
    if (strcasecmp(dot, ".fb2") == 0)  return "fb2";
    if (strcasecmp(dot, ".pdf") == 0)  return "pdf";
    if (strcasecmp(dot, ".cbz") == 0)  return "cbz";
    if (strcasecmp(dot, ".cbr") == 0)  return "cbr";
    if (strcasecmp(dot, ".mobi") == 0) return "mobi";
    if (strcasecmp(dot, ".azw3") == 0) return "azw3";
    if (strcasecmp(dot, ".djvu") == 0) return "djvu";
    return NULL;
}

static void fill_fallback_meta(const char *rel_path, korra_book_t *b) {
    const char *slash = strrchr(rel_path, '/');
    const char *base = slash ? slash + 1 : rel_path;
    if (!b->title[0]) {
        snprintf(b->title, sizeof(b->title), "%.255s", base);
        size_t tl = strlen(b->title);
        if (tl > 8 && strcasecmp(b->title + tl - 8, ".fb2.zip") == 0) {
            b->title[tl - 8] = '\0';
        } else {
            char *dot = strrchr(b->title, '.');
            if (dot && dot > b->title) *dot = '\0';
        }
        for (char *p = b->title; *p; p++) if (*p == '_') *p = ' ';
        trim_ws(b->title);
    }
    if (!b->author[0] && slash && slash > rel_path) {
        char pbuf[256];
        size_t plen = (size_t)(slash - rel_path);
        if (plen >= sizeof(pbuf)) plen = sizeof(pbuf) - 1;
        memcpy(pbuf, rel_path, plen);
        pbuf[plen] = '\0';
        const char *ps = strrchr(pbuf, '/');
        snprintf(b->author, sizeof(b->author), "%.159s", ps ? ps + 1 : pbuf);
        trim_ws(b->author);
    }
    if (!b->author[0]) snprintf(b->author, sizeof(b->author), "Unknown");
}

/* KOReader partialMD5: a document identifier, never used to authenticate content. */
static void comic_digest(const char *path, char out[33]) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    unsigned char sample[12 * 1024];
    size_t used = 0;
    for (int i = -1; i <= 10; i++) {
        off_t offset = i < 0 ? 0 : ((off_t)1024 << (2 * i));
        ssize_t n = pread(fd, sample + used, 1024, offset);
        if (n < 0) { close(fd); return; }
        if (!n) break;
        used += (size_t)n;
    }
    close(fd);
    if (!used) return;
#ifdef KORRA_TLS
    unsigned char md[16];
    if (gnutls_hash_fast(GNUTLS_DIG_MD5, sample, used, md) == 0)
        for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", md[i]);
#else
    korra_md5_hex_digest(sample, used, out);
#endif
}

/* ---- Recursive Directory Scanner & Binary Index Writer ---- */

typedef struct {
    char     id[17];
    uint32_t idx;
} book_old_slot_t;

typedef struct {
    const idx_rec_t *recs;
    const char      *sp;
    uint32_t         count;
    uint32_t         str_bytes;
    int64_t          built_at;
    book_old_slot_t *slots;
} book_old_idx_t;

static int cmp_book_old_slot(const void *a, const void *b) {
    return strcmp(((const book_old_slot_t *)a)->id, ((const book_old_slot_t *)b)->id);
}

static const idx_rec_t *book_old_find(const book_old_idx_t *old, const char *id) {
    if (!old || !old->slots || old->count == 0) return NULL;
    book_old_slot_t key;
    memcpy(key.id, id, 17);
    key.idx = 0;
    const book_old_slot_t *hit = bsearch(&key, old->slots, old->count, sizeof(book_old_slot_t), cmp_book_old_slot);
    return hit ? &old->recs[hit->idx] : NULL;
}

static const char *book_old_str(const book_old_idx_t *old, uint32_t off) {
    if (!old || !old->sp || off >= old->str_bytes) return "";
    return old->sp + off;
}

typedef struct {
    korra_book_t         *items;
    size_t                cnt;
    size_t                cap;
    uint64_t              total_bytes;
    char                  covers_dir[560];
    const book_old_idx_t *old;
} scan_ctx_t;

static void scan_books_rec(scan_ctx_t *sc, const char *root, const char *rel_dir) {
    if (sc->cnt >= KBOOK_MAX_BOOKS) return;
    char full_dir[1024];
    if (rel_dir[0]) snprintf(full_dir, sizeof(full_dir), "%s/%s", root, rel_dir);
    else            snprintf(full_dir, sizeof(full_dir), "%s", root);

    DIR *d = opendir(full_dir);
    if (!d) return;
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL && sc->cnt < KBOOK_MAX_BOOKS) {
        if (de->d_name[0] == '.') continue;
        if (strcmp(de->d_name, "lost+found") == 0 ||
            strcmp(de->d_name, "@eaDir") == 0 ||
            strcmp(de->d_name, "$RECYCLE.BIN") == 0 ||
            strcmp(de->d_name, "System Volume Information") == 0 ||
            strcasecmp(de->d_name, "Thumbs.db") == 0 ||
            strcasecmp(de->d_name, "desktop.ini") == 0) continue;

        char full[1400], rel[1024];
        if (rel_dir[0]) snprintf(rel, sizeof(rel), "%s/%s", rel_dir, de->d_name);
        else            snprintf(rel, sizeof(rel), "%s", de->d_name);

        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;

        if (S_ISDIR(st.st_mode)) {
            scan_books_rec(sc, root, rel);
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            const char *fmt = detect_book_fmt(de->d_name);
            if (!fmt) continue;

            if (sc->cnt >= sc->cap) {
                size_t nc = sc->cap ? sc->cap * 2 : 128;
                korra_book_t *np = realloc(sc->items, nc * sizeof(korra_book_t));
                if (!np) continue;
                sc->items = np;
                sc->cap = nc;
            }
            korra_book_t *b = &sc->items[sc->cnt];
            memset(b, 0, sizeof(*b));
            uint64_t h = fnv1a_64(rel);
            snprintf(b->id, sizeof(b->id), "%016llx", (unsigned long long)h);

            /* Incremental fast-path: reuse parsed metadata when (id, size, mtime) unchanged */
            const idx_rec_t *prev = book_old_find(sc->old, b->id);
            if (prev &&
                prev->size == (uint64_t)st.st_size &&
                prev->mtime == (int64_t)st.st_mtime &&
                prev->mtime < sc->old->built_at &&
                strcmp(book_old_str(sc->old, prev->rel_off), rel) == 0) {
                memcpy(b->fmt, prev->fmt, sizeof(b->fmt));
                memcpy(b->cover_ext, prev->cover_ext, sizeof(b->cover_ext));
                memcpy(b->lang, prev->lang, sizeof(b->lang));
                b->size = prev->size;
                b->mtime = prev->mtime;
                snprintf(b->rel_path, sizeof(b->rel_path), "%.511s", book_old_str(sc->old, prev->rel_off));
                snprintf(b->title, sizeof(b->title), "%.255s", book_old_str(sc->old, prev->title_off));
                snprintf(b->author, sizeof(b->author), "%.159s", book_old_str(sc->old, prev->author_off));
                snprintf(b->series, sizeof(b->series), "%.159s", book_old_str(sc->old, prev->series_off));
                b->pages = prev->pages;
                memcpy(b->koreader_hash, prev->koreader_hash, sizeof(b->koreader_hash));
                if (b->cover_ext[0]) {
                    char cp[640];
                    snprintf(cp, sizeof(cp), "%s/%s.%s", sc->covers_dir, b->id, b->cover_ext);
                    if (access(cp, R_OK) != 0) b->cover_ext[0] = '\0';
                }
                sc->total_bytes += b->size;
                sc->cnt++;
                continue;
            }

            snprintf(full, sizeof(full), "%s/%s", full_dir, de->d_name);
            snprintf(b->rel_path, sizeof(b->rel_path), "%.511s", rel);
            snprintf(b->fmt, sizeof(b->fmt), "%s", strcmp(fmt, "fb2.zip") == 0 ? "fb2" : fmt);
            b->size = (uint64_t)st.st_size;
            b->mtime = (int64_t)st.st_mtime;

            if (strcmp(fmt, "epub") == 0)         parse_epub(full, sc->covers_dir, b);
            else if (strcmp(fmt, "fb2") == 0)     parse_fb2(full, false, sc->covers_dir, b);
            else if (strcmp(fmt, "fb2.zip") == 0) parse_fb2(full, true, sc->covers_dir, b);
            else if (strcmp(fmt, "cbz") == 0)     parse_cbz(full, sc->covers_dir, b);
            else if (strcmp(fmt, "cbr") == 0)     parse_cbr(full, sc->covers_dir, b);
            else if (strcmp(fmt, "mobi") == 0)    parse_mobi(full, sc->covers_dir, b);
            else if (strcmp(fmt, "pdf") == 0)     parse_pdf(full, b);

            if (b->pages) comic_digest(full, b->koreader_hash);
            fill_fallback_meta(rel, b);
            sc->total_bytes += b->size;
            sc->cnt++;
        }
    }
    closedir(d);
}

static int cmp_book_title(const void *a, const void *b) {
    const korra_book_t *ba = (const korra_book_t *)a;
    const korra_book_t *bb = (const korra_book_t *)b;
    int r = strcasecmp(ba->title, bb->title);
    return r ? r : strcmp(ba->id, bb->id);
}

static int cmp_book_recent(const void *a, const void *b) {
    const korra_book_t *ba = (const korra_book_t *)a;
    const korra_book_t *bb = (const korra_book_t *)b;
    if (bb->mtime != ba->mtime) return (bb->mtime > ba->mtime) ? 1 : -1;
    return cmp_book_title(a, b);
}

bool korra_books_scan_build(const char *books_dir, const char *cache_dir) {
    mkdir_p_books(cache_dir, 0700);
    scan_ctx_t sc;
    memset(&sc, 0, sizeof(sc));
    snprintf(sc.covers_dir, sizeof(sc.covers_dir), "%s/covers", cache_dir);
    mkdir_p_books(sc.covers_dir, 0700);

    char tmp_path[620], fin_path[600];
    snprintf(tmp_path, sizeof(tmp_path), "%s/books.idx.tmp.%d", cache_dir, (int)getpid());
    snprintf(fin_path, sizeof(fin_path), "%s/books.idx", cache_dir);

    /* Load previous index via read-only mmap for incremental rescan */
    uint8_t *old_map = NULL;
    size_t old_map_sz = 0;
    book_old_idx_t old = {0};
    {
        int ofd = open(fin_path, O_RDONLY | O_NOFOLLOW);
        if (ofd >= 0) {
            struct stat ost;
            if (fstat(ofd, &ost) == 0 && ost.st_size >= (off_t)sizeof(idx_hdr_t) &&
                ost.st_size <= 64 * 1024 * 1024) {
                void *m = mmap(NULL, (size_t)ost.st_size, PROT_READ, MAP_PRIVATE, ofd, 0);
                if (m != MAP_FAILED) {
                    const idx_hdr_t *oh = (const idx_hdr_t *)m;
                    size_t need = sizeof(idx_hdr_t) + (size_t)oh->count * sizeof(idx_rec_t) + (size_t)oh->str_bytes;
                    if (memcmp(oh->magic, KBOOK_MAGIC, sizeof(KBOOK_MAGIC)) == 0 &&
                        oh->count > 0 && oh->count <= KBOOK_MAX_BOOKS &&
                        oh->str_bytes > 0 && (size_t)ost.st_size >= need &&
                        ((const char *)m)[sizeof(idx_hdr_t) + (size_t)oh->count * sizeof(idx_rec_t) + (size_t)oh->str_bytes - 1] == '\0') {
                        old_map = (uint8_t *)m;
                        old_map_sz = (size_t)ost.st_size;
                        old.recs = (const idx_rec_t *)(old_map + sizeof(idx_hdr_t));
                        old.sp = (const char *)(old_map + sizeof(idx_hdr_t) + (size_t)oh->count * sizeof(idx_rec_t));
                        old.count = oh->count;
                        old.str_bytes = oh->str_bytes;
                        old.built_at = oh->built_at;
                        old.slots = malloc(old.count * sizeof(book_old_slot_t));
                        if (old.slots) {
                            for (uint32_t i = 0; i < old.count; i++) {
                                memcpy(old.slots[i].id, old.recs[i].id, 16);
                                old.slots[i].id[16] = '\0';
                                old.slots[i].idx = i;
                            }
                            qsort(old.slots, old.count, sizeof(book_old_slot_t), cmp_book_old_slot);
                        }
                    } else {
                        munmap(m, (size_t)ost.st_size);
                    }
                }
            }
            close(ofd);
        }
    }
    sc.old = &old;
    if (old.count > 0) {
        sc.cap = old.count + 32;
        sc.items = malloc(sc.cap * sizeof(korra_book_t));
        if (!sc.items) sc.cap = 0;
    }

    scan_books_rec(&sc, books_dir, "");
    free(old.slots);
    if (old_map) munmap(old_map, old_map_sz);

    if (sc.cnt > 1) qsort(sc.items, sc.cnt, sizeof(korra_book_t), cmp_book_title);

    /* Pack string pool */
    size_t sp_cap = 4096, sp_len = 0;
    char *sp = malloc(sp_cap);
    idx_rec_t *recs = sc.cnt ? calloc(sc.cnt, sizeof(idx_rec_t)) : NULL;
    if (!sp || (sc.cnt && !recs)) { free(sp); free(recs); free(sc.items); return false; }

    for (size_t i = 0; i < sc.cnt; i++) {
        const korra_book_t *b = &sc.items[i];
        idx_rec_t *r = &recs[i];
        memcpy(r->id, b->id, sizeof(r->id));
        memcpy(r->fmt, b->fmt, sizeof(r->fmt));
        memcpy(r->cover_ext, b->cover_ext, sizeof(r->cover_ext));
        memcpy(r->lang, b->lang, sizeof(r->lang));
        r->pages = b->pages;
        memcpy(r->koreader_hash, b->koreader_hash, sizeof(r->koreader_hash));
        r->size = b->size;
        r->mtime = b->mtime;

        const char *fields[4] = { b->rel_path, b->title, b->author, b->series };
        uint32_t foffs[4] = { 0, 0, 0, 0 };
        for (int k = 0; k < 4; k++) {
            size_t fl = strlen(fields[k]) + 1;
            if (sp_len + fl > sp_cap) {
                while (sp_len + fl > sp_cap) sp_cap *= 2;
                char *nsp = realloc(sp, sp_cap);
                if (!nsp) { free(sp); free(recs); free(sc.items); return false; }
                sp = nsp;
            }
            foffs[k] = (uint32_t)sp_len;
            memcpy(sp + sp_len, fields[k], fl);
            sp_len += fl;
        }
        r->rel_off = foffs[0];
        r->title_off = foffs[1];
        r->author_off = foffs[2];
        r->series_off = foffs[3];
    }

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) { free(sp); free(recs); free(sc.items); return false; }

    idx_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, KBOOK_MAGIC, sizeof(KBOOK_MAGIC));
    hdr.count = (uint32_t)sc.cnt;
    hdr.str_bytes = (uint32_t)sp_len;
    hdr.total_bytes = sc.total_bytes;
    hdr.built_at = (int64_t)time(NULL);

    bool ok = (write(fd, &hdr, sizeof(hdr)) == (ssize_t)sizeof(hdr));
    if (ok && sc.cnt > 0) {
        size_t rbytes = sc.cnt * sizeof(idx_rec_t);
        size_t w = 0;
        while (w < rbytes) {
            ssize_t n = write(fd, ((const uint8_t *)recs) + w, rbytes - w);
            if (n <= 0) { ok = false; break; }
            w += (size_t)n;
        }
    }
    if (ok && sp_len > 0) {
        size_t w = 0;
        while (w < sp_len) {
            ssize_t n = write(fd, sp + w, sp_len - w);
            if (n <= 0) { ok = false; break; }
            w += (size_t)n;
        }
    }
    if (ok) (void)fsync(fd);
    close(fd);

    free(sp);
    free(recs);
    free(sc.items);

    if (!ok || rename(tmp_path, fin_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

/* ---- Index Readers (Cached Read-Only mmap, Zero Per-Request Heap Churn) ---- */

typedef struct {
    char              path[600];
    uint8_t          *base;
    size_t            map_sz;
    ino_t             ino;
    time_t            mtime_s;
    long              mtime_ns;
    off_t             file_sz;
    idx_hdr_t         hdr;
    const idx_rec_t  *recs;
    const char       *sp;
    bool              stats_cached;
    korra_books_stats_t cached_stats;
} books_mmap_t;

static books_mmap_t s_bmap = {0};

static void books_mmap_clear(void) {
    if (s_bmap.base && s_bmap.base != MAP_FAILED) {
        munmap(s_bmap.base, s_bmap.map_sz);
    }
    memset(&s_bmap, 0, sizeof(s_bmap));
}

typedef struct {
    idx_hdr_t        hdr;
    const idx_rec_t *recs;
    const char      *sp;
} loaded_idx_t;

static bool load_index(const char *cache_dir, loaded_idx_t *li) {
    memset(li, 0, sizeof(*li));
    char path[600];
    snprintf(path, sizeof(path), "%s/books.idx", cache_dir);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)sizeof(idx_hdr_t) ||
        st.st_size > 64 * 1024 * 1024) {
        books_mmap_clear();
        return false;
    }
    if (s_bmap.base && strcmp(s_bmap.path, path) == 0 &&
        s_bmap.ino == st.st_ino && s_bmap.mtime_s == st.st_mtim.tv_sec &&
        s_bmap.mtime_ns == st.st_mtim.tv_nsec && s_bmap.file_sz == st.st_size) {
        li->hdr = s_bmap.hdr;
        li->recs = s_bmap.recs;
        li->sp = s_bmap.sp;
        return true;
    }

    books_mmap_clear();
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(idx_hdr_t) || st.st_size > 64 * 1024 * 1024) {
        close(fd);
        return false;
    }
    uint8_t *base = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (base == MAP_FAILED) return false;

    idx_hdr_t hdr;
    memcpy(&hdr, base, sizeof(hdr));
    size_t recs_bytes = (size_t)hdr.count * sizeof(idx_rec_t);
    size_t need = sizeof(idx_hdr_t) + recs_bytes + (size_t)hdr.str_bytes;
    if (memcmp(hdr.magic, KBOOK_MAGIC, 7) != 0 ||
        hdr.count > KBOOK_MAX_BOOKS ||
        hdr.str_bytes > 32 * 1024 * 1024 ||
        need > (size_t)st.st_size ||
        (hdr.str_bytes > 0 && base[sizeof(idx_hdr_t) + recs_bytes + hdr.str_bytes - 1] != '\0')) {
        munmap(base, (size_t)st.st_size);
        return false;
    }

    snprintf(s_bmap.path, sizeof(s_bmap.path), "%s", path);
    s_bmap.base = base;
    s_bmap.map_sz = (size_t)st.st_size;
    s_bmap.ino = st.st_ino;
    s_bmap.mtime_s = st.st_mtim.tv_sec;
    s_bmap.mtime_ns = st.st_mtim.tv_nsec;
    s_bmap.file_sz = st.st_size;
    s_bmap.hdr = hdr;
    s_bmap.recs = hdr.count ? (const idx_rec_t *)(base + sizeof(idx_hdr_t)) : NULL;
    s_bmap.sp = hdr.str_bytes ? (const char *)(base + sizeof(idx_hdr_t) + recs_bytes) : NULL;
    s_bmap.stats_cached = false;

    li->hdr = s_bmap.hdr;
    li->recs = s_bmap.recs;
    li->sp = s_bmap.sp;
    return true;
}

static void free_index(loaded_idx_t *li) {
    /* Backed by persistent read-only mmap in s_bmap; nothing to free per-request */
    memset(li, 0, sizeof(*li));
}

static const char *sp_str(const loaded_idx_t *li, uint32_t off) {
    if (!li->sp || off >= li->hdr.str_bytes) return "";
    return li->sp + off;
}

static void rec_to_book(const loaded_idx_t *li, const idx_rec_t *r, korra_book_t *b) {
    memset(b, 0, sizeof(*b));
    memcpy(b->id, r->id, sizeof(b->id));
    b->id[16] = '\0';
    snprintf(b->fmt, sizeof(b->fmt), "%.11s", r->fmt);
    snprintf(b->cover_ext, sizeof(b->cover_ext), "%.7s", r->cover_ext);
    snprintf(b->lang, sizeof(b->lang), "%.15s", r->lang);
    b->pages = r->pages <= KBOOK_MAX_ZENT ? r->pages : 0;
    snprintf(b->koreader_hash, sizeof(b->koreader_hash), "%.32s", r->koreader_hash);
    b->size = r->size;
    b->mtime = r->mtime;
    snprintf(b->rel_path, sizeof(b->rel_path), "%.511s", sp_str(li, r->rel_off));
    snprintf(b->title, sizeof(b->title), "%.255s", sp_str(li, r->title_off));
    snprintf(b->author, sizeof(b->author), "%.159s", sp_str(li, r->author_off));
    snprintf(b->series, sizeof(b->series), "%.159s", sp_str(li, r->series_off));
}

bool korra_books_by_digest(const char *cache_dir, const char *digest, korra_book_t *out) {
    loaded_idx_t li;
    if (strlen(digest) != 32 || !load_index(cache_dir, &li)) return false;
    const idx_rec_t *hit = NULL;
    for (uint32_t i = 0; i < li.hdr.count; i++) {
        if (memcmp(li.recs[i].koreader_hash, digest, 32)) continue;
        if (hit) return false; /* Identical samples: do not change an arbitrary copy. */
        hit = &li.recs[i];
    }
    if (!hit) return false;
    rec_to_book(&li, hit, out);
    return out->pages > 0;
}

static int cmp_str_ci(const void *a, const void *b) {
    return strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

bool korra_books_get_stats(const char *cache_dir, korra_books_stats_t *st) {
    memset(st, 0, sizeof(*st));
    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return false;
    if (s_bmap.stats_cached) {
        *st = s_bmap.cached_stats;
        free_index(&li);
        return true;
    }
    st->total_books = li.hdr.count;
    st->total_bytes = li.hdr.total_bytes;
    st->built_at = li.hdr.built_at;

    const char **auths = li.hdr.count ? malloc(li.hdr.count * sizeof(char *)) : NULL;
    for (uint32_t i = 0; i < li.hdr.count; i++) {
        const char *fmt = li.recs[i].fmt;
        if (strcmp(fmt, "epub") == 0) st->fmt_epub++;
        else if (strcmp(fmt, "fb2") == 0) st->fmt_fb2++;
        else if (strcmp(fmt, "pdf") == 0) st->fmt_pdf++;
        else if (strcmp(fmt, "cbz") == 0) st->fmt_cbz++;
        else if (strcmp(fmt, "cbr") == 0) st->fmt_cbr++;
        else if (strcmp(fmt, "mobi") == 0) st->fmt_mobi++;
        else st->fmt_other++;
        if (auths) auths[i] = sp_str(&li, li.recs[i].author_off);
    }
    if (auths && li.hdr.count > 0) {
        qsort(auths, li.hdr.count, sizeof(char *), cmp_str_ci);
        uint32_t u = 1;
        for (uint32_t i = 1; i < li.hdr.count; i++) {
            if (strcasecmp(auths[i], auths[i - 1]) != 0) u++;
        }
        st->total_authors = u;
    }
    free(auths);
    s_bmap.cached_stats = *st;
    s_bmap.stats_cached = true;
    free_index(&li);
    return true;
}

size_t korra_books_query(const char *cache_dir, const char *q, const char *fmt,
                         const char *author, bool sort_recent,
                         const char *read_status, korra_book_progress_fn progress,
                         size_t offset, size_t limit,
                         korra_book_t *out, size_t *total_matched) {
    if (total_matched) *total_matched = 0;
    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return 0;

    korra_book_t *matched = NULL;
    size_t mcnt = 0, mcap = 0;

    for (uint32_t i = 0; i < li.hdr.count; i++) {
        const idx_rec_t *r = &li.recs[i];
        if (fmt && fmt[0] && (!strcmp(fmt, "komga") ? (!r->pages && strcasecmp(r->fmt, "pdf") != 0)
                              : !strcmp(fmt, "comic") ? !r->pages
                              : strcasecmp(r->fmt, fmt) != 0)) continue;
        if (progress && read_status && *read_status) {
            bool done = false;
            double pct = progress(r->id, &done, NULL);
            const char *state = done ? "READ" : pct > 0 ? "IN_PROGRESS" : "UNREAD";
            if (strcmp(read_status, state)) continue;
        }
        const char *at = sp_str(&li, r->author_off);
        if (author && author[0] && strcasecmp(at, author) != 0) continue;
        const char *tt = sp_str(&li, r->title_off);
        const char *sr = sp_str(&li, r->series_off);
        if (q && q[0]) {
            if (!ci_strstr_b(tt, q) && !ci_strstr_b(at, q) && !ci_strstr_b(sr, q)) continue;
        }
        if (sort_recent) {
            if (mcnt >= mcap) {
                size_t nc = mcap ? mcap * 2 : 64;
                korra_book_t *np = realloc(matched, nc * sizeof(korra_book_t));
                if (!np) break;
                matched = np; mcap = nc;
            }
            rec_to_book(&li, r, &matched[mcnt++]);
        } else {
            if (mcnt >= offset && (mcnt - offset) < limit) {
                rec_to_book(&li, r, &out[mcnt - offset]);
            }
            mcnt++;
        }
    }

    size_t emitted = 0;
    if (sort_recent) {
        if (mcnt > 1) qsort(matched, mcnt, sizeof(korra_book_t), cmp_book_recent);
        for (size_t i = offset; i < mcnt && emitted < limit; i++) {
            out[emitted++] = matched[i];
        }
        free(matched);
    } else {
        if (mcnt > offset) {
            emitted = mcnt - offset;
            if (emitted > limit) emitted = limit;
        }
    }

    if (total_matched) *total_matched = mcnt;
    free_index(&li);
    return emitted;
}

bool korra_books_get_by_id(const char *cache_dir, const char *id, korra_book_t *out) {
    if (!id || strlen(id) != 16) return false;
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)id[i])) return false;
    }
    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return false;
    bool found = false;
    for (uint32_t i = 0; i < li.hdr.count; i++) {
        if (strncmp(li.recs[i].id, id, 16) == 0) {
            rec_to_book(&li, &li.recs[i], out);
            found = true;
            break;
        }
    }
    free_index(&li);
    return found;
}

size_t korra_books_list_authors(const char *cache_dir, korra_book_author_t *out, size_t max_out) {
    loaded_idx_t li;
    if (!load_index(cache_dir, &li) || li.hdr.count == 0) { free_index(&li); return 0; }
    const char **auths = malloc(li.hdr.count * sizeof(char *));
    if (!auths) { free_index(&li); return 0; }
    for (uint32_t i = 0; i < li.hdr.count; i++) auths[i] = sp_str(&li, li.recs[i].author_off);
    qsort(auths, li.hdr.count, sizeof(char *), cmp_str_ci);

    size_t cnt = 0;
    for (uint32_t i = 0; i < li.hdr.count && cnt < max_out; ) {
        uint32_t j = i + 1;
        while (j < li.hdr.count && strcasecmp(auths[j], auths[i]) == 0) j++;
        snprintf(out[cnt].name, sizeof(out[cnt].name), "%s", auths[i]);
        out[cnt].count = j - i;
        cnt++;
        i = j;
    }
    free(auths);
    free_index(&li);
    return cnt;
}

const char *korra_books_mime(const char *fmt) {
    if (!fmt) return "application/octet-stream";
    if (strcasecmp(fmt, "epub") == 0) return "application/epub+zip";
    if (strcasecmp(fmt, "fb2") == 0)  return "application/x-fictionbook+xml";
    if (strcasecmp(fmt, "pdf") == 0)  return "application/pdf";
    if (strcasecmp(fmt, "cbz") == 0)  return "application/vnd.comicbook+zip";
    if (strcasecmp(fmt, "cbr") == 0)  return "application/vnd.comicbook-rar";
    if (strcasecmp(fmt, "mobi") == 0) return "application/x-mobipocket-ebook";
    if (strcasecmp(fmt, "azw3") == 0) return "application/vnd.amazon.ebook";
    if (strcasecmp(fmt, "djvu") == 0) return "image/vnd.djvu";
    return "application/octet-stream";
}

/* ---- Hierarchical Folder Browsing (with recursive counts & progress) ---- */

static int cmp_folder_name(const void *a, const void *b) {
    const korra_book_folder_t *fa = (const korra_book_folder_t *)a;
    const korra_book_folder_t *fb = (const korra_book_folder_t *)b;
    return natural_cmp_ci(fa->name, fb->name);
}

static int cmp_folder_recent(const void *a, const void *b) {
    const korra_book_folder_t *fa = (const korra_book_folder_t *)a;
    const korra_book_folder_t *fb = (const korra_book_folder_t *)b;
    if (fb->latest_mtime != fa->latest_mtime) return (fb->latest_mtime > fa->latest_mtime) ? 1 : -1;
    return natural_cmp_ci(fa->name, fb->name);
}

static int cmp_book_natural(const void *a, const void *b) {
    const korra_book_t *ba = (const korra_book_t *)a;
    const korra_book_t *bb = (const korra_book_t *)b;
    int r = natural_cmp_ci(ba->title, bb->title);
    return r ? r : strcmp(ba->id, bb->id);
}

bool korra_books_browse(const char *cache_dir, const char *dir, bool sort_recent,
                        korra_book_progress_fn prog_fn, void *prog_ud,
                        korra_book_folder_t **folders_out, size_t *folders_cnt,
                        korra_book_t **books_out, size_t *books_cnt) {
    *folders_out = NULL;
    *folders_cnt = 0;
    *books_out = NULL;
    *books_cnt = 0;

    char ndir[512] = "";
    if (dir && dir[0]) {
        const char *p = dir;
        while (*p == '/') p++;
        size_t l = strlen(p);
        while (l > 0 && p[l - 1] == '/') l--;
        if (l >= sizeof(ndir)) return false;
        for (size_t i = 0; i < l; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c < 0x20 || c == 0x7f || c == '\\') return false;
        }
        memcpy(ndir, p, l);
        ndir[l] = '\0';
        if (strstr(ndir, "..") != NULL) return false;
    }

    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return true; /* empty index = empty library */

    char prefix[520] = "";
    size_t plen = 0;
    if (ndir[0]) {
        int n = snprintf(prefix, sizeof(prefix), "%s/", ndir);
        if (n < 0 || (size_t)n >= sizeof(prefix)) { free_index(&li); return false; }
        plen = (size_t)n;
    }

    korra_book_folder_t *folders = NULL;
    size_t fcnt = 0, fcap = 0;
    korra_book_t *books = NULL;
    size_t bcnt = 0, bcap = 0;

    for (uint32_t i = 0; i < li.hdr.count; i++) {
        const idx_rec_t *r = &li.recs[i];
        const char *rel = sp_str(&li, r->rel_off);
        const char *rem = rel;
        if (plen > 0) {
            if (strncmp(rel, prefix, plen) != 0) continue;
            rem = rel + plen;
        }
        if (!rem[0]) continue;
        const char *slash = strchr(rem, '/');
        if (slash) {
            size_t clen = (size_t)(slash - rem);
            if (clen == 0 || clen >= sizeof(folders[0].name)) continue;
            char cname[256];
            memcpy(cname, rem, clen);
            cname[clen] = '\0';

            korra_book_folder_t *f = NULL;
            for (size_t j = 0; j < fcnt; j++) {
                if (strcmp(folders[j].name, cname) == 0) { f = &folders[j]; break; }
            }
            if (!f) {
                if (fcnt >= fcap) {
                    size_t nc = fcap ? fcap * 2 : 32;
                    korra_book_folder_t *nf = realloc(folders, nc * sizeof(*nf));
                    if (!nf) break;
                    folders = nf;
                    fcap = nc;
                }
                f = &folders[fcnt++];
                memset(f, 0, sizeof(*f));
                snprintf(f->name, sizeof(f->name), "%s", cname);
                if (ndir[0]) snprintf(f->path, sizeof(f->path), "%.250s/%.255s", ndir, cname);
                else         snprintf(f->path, sizeof(f->path), "%.255s", cname);
            }
            f->book_count++;
            f->total_bytes += r->size;
            if (r->mtime > f->latest_mtime) f->latest_mtime = r->mtime;
            if (strchr(slash + 1, '/') != NULL) f->has_subdirs = true;
            if (!f->cover_book_id[0] && r->cover_ext[0]) {
                memcpy(f->cover_book_id, r->id, 16);
                f->cover_book_id[16] = '\0';
            }
            if (prog_fn) {
                char bid[17];
                memcpy(bid, r->id, 16);
                bid[16] = '\0';
                bool fin = false;
                double pct = prog_fn(bid, &fin, prog_ud);
                if (pct < 0.0) pct = 0.0;
                if (pct > 1.0) pct = 1.0;
                if (fin) {
                    f->finished_count++;
                    f->progress_sum += 1.0;
                } else {
                    f->progress_sum += pct;
                }
            }
        } else {
            if (bcnt >= bcap) {
                size_t nc = bcap ? bcap * 2 : 32;
                korra_book_t *nb = realloc(books, nc * sizeof(*nb));
                if (!nb) break;
                books = nb;
                bcap = nc;
            }
            rec_to_book(&li, r, &books[bcnt++]);
        }
    }

    if (fcnt > 1) qsort(folders, fcnt, sizeof(*folders), sort_recent ? cmp_folder_recent : cmp_folder_name);
    if (bcnt > 1) qsort(books, bcnt, sizeof(*books), sort_recent ? cmp_book_recent : cmp_book_natural);

    free_index(&li);
    *folders_out = folders;
    *folders_cnt = fcnt;
    *books_out = books;
    *books_cnt = bcnt;
    return true;
}

size_t korra_books_in_folder(const char *cache_dir, const char *dir, korra_book_t **out) {
    *out = NULL;
    if (!dir || !dir[0]) return 0;

    const char *p = dir;
    while (*p == '/') p++;
    size_t l = strlen(p);
    while (l > 0 && p[l - 1] == '/') l--;
    if (l == 0 || l >= 510) return 0;

    char prefix[516];
    for (size_t i = 0; i < l; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7f || c == '\\') return 0;
        prefix[i] = (char)c;
    }
    prefix[l] = '/';
    prefix[l + 1] = '\0';
    if (strstr(prefix, "..") != NULL) return 0;
    size_t plen = l + 1;

    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return 0;

    korra_book_t *arr = NULL;
    size_t cnt = 0, cap = 0;
    for (uint32_t i = 0; i < li.hdr.count; i++) {
        const idx_rec_t *r = &li.recs[i];
        const char *rp = sp_str(&li, r->rel_off);
        if (strncmp(rp, prefix, plen) != 0) continue;
        if (cnt >= cap) {
            size_t nc = cap ? cap * 2 : 32;
            korra_book_t *na = realloc(arr, nc * sizeof(*na));
            if (!na) break;
            arr = na;
            cap = nc;
        }
        rec_to_book(&li, r, &arr[cnt++]);
    }
    free_index(&li);
    *out = arr;
    return cnt;
}

/* ---- Built-in Multi-Format Book Reader Extractors ---- */

typedef struct {
    char id[128];
    char path[384];
    char mtype[64];
    char props[96];
} epub_man_t;

typedef struct {
    char title[256];
    char path[384];
    char frag[128];
    int  chapter_idx;
} epub_toc_t;

static void epub_extract_frag(const char *href, char *frag, size_t fsz) {
    frag[0] = '\0';
    const char *hash = strchr(href, '#');
    if (hash && hash[1]) snprintf(frag, fsz, "%s", hash + 1);
}

static void epub_parse_ncx(const char *xml, const char *ncx_dir,
                           epub_toc_t **toc, size_t *tcnt, size_t *tcap) {
    const char *p = xml;
    while ((p = strcasestr(p, "<navPoint")) != NULL && *tcnt < 1024) {
        const char *gt = strchr(p, '>');
        if (!gt) break;
        const char *next_np = strcasestr(gt + 1, "<navPoint");
        const char *end_np = strcasestr(gt + 1, "</navPoint>");
        const char *lim = end_np;
        if (next_np && (!lim || next_np < lim)) lim = next_np;
        if (!lim) break;

        size_t slen = (size_t)(lim - (gt + 1));
        if (slen > 0 && slen < 16384) {
            char *sub = malloc(slen + 1);
            if (sub) {
                memcpy(sub, gt + 1, slen);
                sub[slen] = '\0';
                char title[256] = "";
                xml_tag_text(sub, "text", title, sizeof(title));
                const char *ct = strcasestr(sub, "<content");
                char src[384] = "";
                if (ct) {
                    const char *cgt = strchr(ct, '>');
                    if (cgt) xml_attr_val(ct, cgt, "src", src, sizeof(src));
                }
                char norm[384] = "";
                if (title[0] && src[0] && norm_rel_zip_path(ncx_dir, src, norm, sizeof(norm))) {
                    if (*tcnt >= *tcap) {
                        size_t nc = *tcap ? *tcap * 2 : 32;
                        epub_toc_t *nt = realloc(*toc, nc * sizeof(*nt));
                        if (nt) { *toc = nt; *tcap = nc; }
                    }
                    if (*tcnt < *tcap) {
                        epub_toc_t *e = &(*toc)[(*tcnt)++];
                        memset(e, 0, sizeof(*e));
                        snprintf(e->title, sizeof(e->title), "%s", title);
                        snprintf(e->path, sizeof(e->path), "%s", norm);
                        epub_extract_frag(src, e->frag, sizeof(e->frag));
                        e->chapter_idx = -1;
                    }
                }
                free(sub);
            }
        }
        p = gt + 1;
    }
}

static void epub_parse_nav(const char *xml, const char *nav_dir,
                           epub_toc_t **toc, size_t *tcnt, size_t *tcap) {
    const char *scope = xml;
    const char *scope_end = xml + strlen(xml);
    const char *nav = xml;
    while ((nav = strcasestr(nav, "<nav")) != NULL) {
        const char *gt = strchr(nav, '>');
        if (!gt) break;
        char tp[64] = "";
        if (!xml_attr_val(nav, gt, "epub:type", tp, sizeof(tp)))
            xml_attr_val(nav, gt, "type", tp, sizeof(tp));
        if (strcasestr(tp, "toc") != NULL) {
            const char *ne = strcasestr(gt + 1, "</nav>");
            scope = gt + 1;
            if (ne) scope_end = ne;
            break;
        }
        nav = gt + 1;
    }
    const char *p = scope;
    while (p < scope_end && *tcnt < 1024) {
        const char *a = strcasestr(p, "<a");
        if (!a || a >= scope_end) break;
        if (!isspace((unsigned char)a[2])) { p = a + 2; continue; }
        const char *gt = strchr(a, '>');
        if (!gt || gt >= scope_end) break;
        const char *ae = strcasestr(gt + 1, "</a>");
        if (!ae || ae > scope_end) break;
        char href[384] = "", norm[384] = "", title[256] = "";
        xml_attr_val(a, gt, "href", href, sizeof(href));
        /* Strip inner tags for link label */
        size_t n = (size_t)(ae - (gt + 1));
        char raw[384];
        size_t rw = 0;
        bool in_t = false;
        for (size_t i = 0; i < n && rw + 1 < sizeof(raw); i++) {
            char c = gt[1 + i];
            if (c == '<') in_t = true;
            else if (c == '>') in_t = false;
            else if (!in_t) raw[rw++] = c;
        }
        raw[rw] = '\0';
        xml_unescape(raw, title, sizeof(title));
        if (title[0] && href[0] && norm_rel_zip_path(nav_dir, href, norm, sizeof(norm))) {
            if (*tcnt >= *tcap) {
                size_t nc = *tcap ? *tcap * 2 : 32;
                epub_toc_t *nt = realloc(*toc, nc * sizeof(*nt));
                if (nt) { *toc = nt; *tcap = nc; }
            }
            if (*tcnt < *tcap) {
                epub_toc_t *e = &(*toc)[(*tcnt)++];
                memset(e, 0, sizeof(*e));
                snprintf(e->title, sizeof(e->title), "%s", title);
                snprintf(e->path, sizeof(e->path), "%s", norm);
                epub_extract_frag(href, e->frag, sizeof(e->frag));
                e->chapter_idx = -1;
            }
        }
        p = ae + 4;
    }
}

bool korra_books_epub_meta(const char *full_path, char **json_out, size_t *len_out) {
    *json_out = NULL;
    *len_out = 0;
    zip_ctx_t z;
    if (!zip_open_file(full_path, &z)) return false;

    char opf_path[256] = "";
    const zip_ent_t *ce = zip_find(&z, "META-INF/container.xml");
    if (ce) {
        size_t clen = 0;
        uint8_t *cdata = zip_extract(&z, ce, 65536, &clen);
        if (cdata) {
            const char *rf = strcasestr((const char *)cdata, "rootfile");
            if (rf) {
                const char *gt = strchr(rf, '>');
                if (gt) xml_attr_val(rf, gt, "full-path", opf_path, sizeof(opf_path));
            }
            free(cdata);
        }
    }
    if (!opf_path[0]) {
        for (size_t i = 0; i < z.cnt; i++) {
            size_t nl = strlen(z.ents[i].name);
            if (nl > 4 && strcasecmp(z.ents[i].name + nl - 4, ".opf") == 0) {
                snprintf(opf_path, sizeof(opf_path), "%.255s", z.ents[i].name);
                break;
            }
        }
    }
    if (!opf_path[0]) { zip_close(&z); return false; }

    char opf_dir[256] = "";
    char *sl = strrchr(opf_path, '/');
    if (sl) {
        size_t dl = (size_t)(sl - opf_path) + 1;
        if (dl < sizeof(opf_dir)) { memcpy(opf_dir, opf_path, dl); opf_dir[dl] = '\0'; }
    }

    const zip_ent_t *oe = zip_find(&z, opf_path);
    if (!oe) { zip_close(&z); return false; }
    size_t olen = 0;
    uint8_t *odata = zip_extract(&z, oe, KBOOK_MAX_XML, &olen);
    if (!odata) { zip_close(&z); return false; }
    const char *xml = (const char *)odata;

    /* 1. Parse <manifest> items */
    epub_man_t *man = NULL;
    size_t mcnt = 0, mcap = 0;
    char nav_path[384] = "", ncx_path[384] = "", spine_toc_id[128] = "";

    const char *sp_tag = strcasestr(xml, "<spine");
    if (sp_tag) {
        const char *sgt = strchr(sp_tag, '>');
        if (sgt) xml_attr_val(sp_tag, sgt, "toc", spine_toc_id, sizeof(spine_toc_id));
    }

    const char *ip = xml;
    while ((ip = strcasestr(ip, "<item")) != NULL && mcnt < KBOOK_MAX_ZENT) {
        if (!isspace((unsigned char)ip[5])) { ip += 5; continue; }
        const char *gt = strchr(ip, '>');
        if (!gt) break;
        char iid[128] = "", ihref[384] = "", imtype[64] = "", iprops[96] = "", norm[384] = "";
        xml_attr_val(ip, gt, "id", iid, sizeof(iid));
        xml_attr_val(ip, gt, "href", ihref, sizeof(ihref));
        xml_attr_val(ip, gt, "media-type", imtype, sizeof(imtype));
        xml_attr_val(ip, gt, "properties", iprops, sizeof(iprops));
        if (iid[0] && ihref[0] && norm_rel_zip_path(opf_dir, ihref, norm, sizeof(norm))) {
            if (mcnt >= mcap) {
                size_t nc = mcap ? mcap * 2 : 64;
                epub_man_t *nm = realloc(man, nc * sizeof(*nm));
                if (!nm) break;
                man = nm;
                mcap = nc;
            }
            epub_man_t *m = &man[mcnt++];
            snprintf(m->id, sizeof(m->id), "%s", iid);
            snprintf(m->path, sizeof(m->path), "%s", norm);
            snprintf(m->mtype, sizeof(m->mtype), "%s", imtype);
            snprintf(m->props, sizeof(m->props), "%s", iprops);
            if (!nav_path[0] && strcasestr(iprops, "nav") != NULL)
                snprintf(nav_path, sizeof(nav_path), "%s", norm);
            if (!ncx_path[0] && (strcasecmp(imtype, "application/x-dtbncx+xml") == 0 ||
                (spine_toc_id[0] && strcmp(iid, spine_toc_id) == 0)))
                snprintf(ncx_path, sizeof(ncx_path), "%s", norm);
        }
        ip = gt + 1;
    }

    /* 2. Parse <spine> <itemref idref="..."/> */
    char **ch_paths = NULL;
    size_t ccnt = 0, ccap = 0;
    const char *rp = sp_tag ? sp_tag : xml;
    const char *rp_end = sp_tag ? strcasestr(sp_tag, "</spine>") : NULL;
    while ((rp = strcasestr(rp, "<itemref")) != NULL && ccnt < 2048) {
        if (rp_end && rp >= rp_end) break;
        const char *gt = strchr(rp, '>');
        if (!gt) break;
        char idref[128] = "";
        xml_attr_val(rp, gt, "idref", idref, sizeof(idref));
        if (idref[0]) {
            for (size_t i = 0; i < mcnt; i++) {
                if (strcmp(man[i].id, idref) == 0) {
                    if (ccnt >= ccap) {
                        size_t nc = ccap ? ccap * 2 : 32;
                        char **na = realloc(ch_paths, nc * sizeof(char *));
                        if (!na) break;
                        ch_paths = na;
                        ccap = nc;
                    }
                    ch_paths[ccnt] = strdup(man[i].path);
                    if (ch_paths[ccnt]) ccnt++;
                    break;
                }
            }
        }
        rp = gt + 1;
    }

    /* Fallback if spine empty: use XHTML/HTML manifest entries */
    if (ccnt == 0) {
        for (size_t i = 0; i < mcnt && ccnt < 2048; i++) {
            if (strcasestr(man[i].mtype, "html") != NULL) {
                if (ccnt >= ccap) {
                    size_t nc = ccap ? ccap * 2 : 32;
                    char **na = realloc(ch_paths, nc * sizeof(char *));
                    if (!na) break;
                    ch_paths = na;
                    ccap = nc;
                }
                ch_paths[ccnt] = strdup(man[i].path);
                if (ch_paths[ccnt]) ccnt++;
            }
        }
    }

    /* 3. Parse TOC (EPUB3 NAV preferred, else EPUB2 NCX) */
    epub_toc_t *toc = NULL;
    size_t tcnt = 0, tcap = 0;
    if (nav_path[0]) {
        const zip_ent_t *ne = zip_find(&z, nav_path);
        if (ne) {
            size_t nlen = 0;
            uint8_t *ndata = zip_extract(&z, ne, KBOOK_MAX_XML, &nlen);
            if (ndata) {
                char ndir[384] = "";
                char *nsl = strrchr(nav_path, '/');
                if (nsl) {
                    size_t d = (size_t)(nsl - nav_path) + 1;
                    if (d < sizeof(ndir)) { memcpy(ndir, nav_path, d); ndir[d] = '\0'; }
                }
                epub_parse_nav((const char *)ndata, ndir, &toc, &tcnt, &tcap);
                free(ndata);
            }
        }
    }
    if (tcnt == 0 && ncx_path[0]) {
        const zip_ent_t *ne = zip_find(&z, ncx_path);
        if (ne) {
            size_t nlen = 0;
            uint8_t *ndata = zip_extract(&z, ne, KBOOK_MAX_XML, &nlen);
            if (ndata) {
                char ndir[384] = "";
                char *nsl = strrchr(ncx_path, '/');
                if (nsl) {
                    size_t d = (size_t)(nsl - ncx_path) + 1;
                    if (d < sizeof(ndir)) { memcpy(ndir, ncx_path, d); ndir[d] = '\0'; }
                }
                epub_parse_ncx((const char *)ndata, ndir, &toc, &tcnt, &tcap);
                free(ndata);
            }
        }
    }

    /* Map TOC items to chapter indices */
    for (size_t i = 0; i < tcnt; i++) {
        for (size_t j = 0; j < ccnt; j++) {
            if (strcasecmp(toc[i].path, ch_paths[j]) == 0) {
                toc[i].chapter_idx = (int)j;
                break;
            }
        }
    }

    /* 4. Serialize JSON response */
    char *out = NULL;
    size_t jlen = 0, jcap = 0;
    const size_t max_j = 512 * 1024;
    char eopf[520];
    kb_json_escape(opf_dir, eopf, sizeof(eopf));
    char hdr[640];
    snprintf(hdr, sizeof(hdr), "{\"ok\":true,\"opf_dir\":\"%s\",\"chapters\":[", eopf);
    kb_sb_puts(&out, &jlen, &jcap, hdr, max_j);

    for (size_t i = 0; i < ccnt; i++) {
        const char *ctitle = "";
        for (size_t t = 0; t < tcnt; t++) {
            if (toc[t].chapter_idx == (int)i && !toc[t].frag[0]) { ctitle = toc[t].title; break; }
        }
        if (!ctitle[0]) {
            for (size_t t = 0; t < tcnt; t++) {
                if (toc[t].chapter_idx == (int)i) { ctitle = toc[t].title; break; }
            }
        }
        char ep[768], et[520], row[1400];
        kb_json_escape(ch_paths[i], ep, sizeof(ep));
        kb_json_escape(ctitle, et, sizeof(et));
        snprintf(row, sizeof(row), "%s{\"idx\":%zu,\"path\":\"%s\",\"title\":\"%s\"}",
                 i ? "," : "", i, ep, et);
        kb_sb_puts(&out, &jlen, &jcap, row, max_j);
    }
    kb_sb_puts(&out, &jlen, &jcap, "],\"toc\":[", max_j);
    for (size_t i = 0; i < tcnt; i++) {
        char et[520], ep[768], ef[260], row[1680];
        kb_json_escape(toc[i].title, et, sizeof(et));
        kb_json_escape(toc[i].path, ep, sizeof(ep));
        kb_json_escape(toc[i].frag, ef, sizeof(ef));
        snprintf(row, sizeof(row), "%s{\"title\":\"%s\",\"path\":\"%s\",\"frag\":\"%s\",\"chapter\":%d}",
                 i ? "," : "", et, ep, ef, toc[i].chapter_idx);
        kb_sb_puts(&out, &jlen, &jcap, row, max_j);
    }
    kb_sb_puts(&out, &jlen, &jcap, "]}", max_j);

    free_str_list(ch_paths, ccnt);
    free(toc);
    free(man);
    free(odata);
    zip_close(&z);

    if (!out || ccnt == 0) {
        free(out);
        return false;
    }
    *json_out = out;
    *len_out = jlen;
    return true;
}

static const char *epub_asset_mime(const char *path, const uint8_t *buf, size_t len) {
    const char *iext = detect_img_ext_any(buf, len);
    if (iext) return img_mime_from_ext(iext);
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (strcasecmp(dot, ".xhtml") == 0 || strcasecmp(dot, ".xht") == 0) return "application/xhtml+xml; charset=utf-8";
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0)  return "text/html; charset=utf-8";
    if (strcasecmp(dot, ".xml") == 0 || strcasecmp(dot, ".ncx") == 0)   return "application/xml; charset=utf-8";
    if (strcasecmp(dot, ".css") == 0)   return "text/css; charset=utf-8";
    if (strcasecmp(dot, ".svg") == 0)   return "image/svg+xml";
    if (strcasecmp(dot, ".woff2") == 0) return "font/woff2";
    if (strcasecmp(dot, ".woff") == 0)  return "font/woff";
    if (strcasecmp(dot, ".ttf") == 0)   return "font/ttf";
    if (strcasecmp(dot, ".otf") == 0)   return "font/otf";
    return "application/octet-stream";
}

bool korra_books_epub_asset(const char *full_path, const char *rel_asset,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz) {
    *data_out = NULL;
    *len_out = 0;
    if (mime_out && msz) mime_out[0] = '\0';

    char norm[512];
    if (!norm_rel_zip_path("", rel_asset, norm, sizeof(norm))) return false;

    zip_ctx_t z;
    if (!zip_open_file(full_path, &z)) return false;
    const zip_ent_t *e = zip_find(&z, norm);
    if (!e) { zip_close(&z); return false; }
    size_t len = 0;
    uint8_t *data = zip_extract(&z, e, 8 * 1024 * 1024, &len);
    zip_close(&z);
    if (!data) return false;

    if (mime_out && msz) snprintf(mime_out, msz, "%s", epub_asset_mime(norm, data, len));
    *data_out = data;
    *len_out = len;
    return true;
}

bool korra_books_fb2_content(const char *full_path, char **xml_out, size_t *len_out) {
    *xml_out = NULL;
    *len_out = 0;

    uint8_t *raw = NULL;
    size_t rlen = 0;

    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    uint8_t magic[4] = {0};
    ssize_t mn = pread(fd, magic, 4, 0);
    struct stat st;
    if (mn < 4 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return false;
    }

    if (magic[0] == 'P' && magic[1] == 'K' && magic[2] == 0x03 && magic[3] == 0x04) {
        close(fd);
        zip_ctx_t z;
        if (!zip_open_file(full_path, &z)) return false;
        const zip_ent_t *target = NULL;
        for (size_t i = 0; i < z.cnt; i++) {
            size_t nl = strlen(z.ents[i].name);
            if (nl > 4 && strcasecmp(z.ents[i].name + nl - 4, ".fb2") == 0) {
                target = &z.ents[i];
                break;
            }
        }
        if (!target && z.cnt == 1) target = &z.ents[0];
        if (target) raw = zip_extract(&z, target, KBOOK_MAX_DOC, &rlen);
        zip_close(&z);
    } else {
        if (st.st_size <= 0 || st.st_size > KBOOK_MAX_DOC) { close(fd); return false; }
        size_t sz = (size_t)st.st_size;
        raw = malloc(sz + 1);
        if (raw) {
            size_t got = 0;
            while (got < sz) {
                ssize_t n = read(fd, raw + got, sz - got);
                if (n <= 0) break;
                got += (size_t)n;
            }
            if (got == sz) { raw[sz] = '\0'; rlen = sz; }
            else { free(raw); raw = NULL; }
        }
        close(fd);
    }
    if (!raw || rlen == 0) { free(raw); return false; }

    if (xml_decl_is_cp1251((const char *)raw, rlen)) {
        size_t ulen = 0;
        char *utf = transcode_cp1251_utf8(raw, rlen, &ulen);
        free(raw);
        if (!utf) return false;
        xml_decl_fix_utf8(utf, &ulen);
        *xml_out = utf;
        *len_out = ulen;
        return true;
    }
    *xml_out = (char *)raw;
    *len_out = rlen;
    return true;
}

bool korra_books_comic_list(const char *full_path, bool is_cbr,
                            char ***names_out, size_t *cnt_out) {
    if (!is_cbr || !file_is_rar_magic(full_path)) {
        return comic_list_zip(full_path, names_out, cnt_out);
    }
    return comic_list_rar(full_path, names_out, cnt_out);
}

static void page_size(const uint8_t *p, size_t n, korra_page_size_t *s) {
    const char *ext = detect_img_ext_any(p, n);
    if (!ext) return;
    if (!strcmp(ext,"png") && n >= 24) {
        s->w = rd32be(p+16); s->h = rd32be(p+20);
    } else if (!strcmp(ext,"gif") && n >= 10) {
        s->w = rd16(p+6); s->h = rd16(p+8);
    } else if (!strcmp(ext,"webp") && n >= 30) {
        if (!memcmp(p+12,"VP8X",4)) {
            s->w = 1 + (rd32(p+24) & 0xffffff); s->h = 1 + (rd32(p+26) >> 8);
        } else if (!memcmp(p+12,"VP8L",4)) {
            s->w = 1 + (rd32(p+21) & 0x3fff); s->h = 1 + ((rd32(p+21) >> 14) & 0x3fff);
        } else if (!memcmp(p+12,"VP8 ",4)) {
            s->w = rd16(p+26) & 0x3fff; s->h = rd16(p+28) & 0x3fff;
        }
    } else if (!strcmp(ext,"jpg")) {
        for (size_t i = 2; i+4 <= n && p[i] == 0xff;) {
            if (p[i+1] == 0xff) { i++; continue; }
            unsigned tag = p[i+1], len = rd16be(p+i+2);
            if (len < 2 || tag == 0xda || tag == 0xd9) break;
            if (tag >= 0xc0 && tag <= 0xcf && tag != 0xc4 && tag != 0xc8 && tag != 0xcc && len >= 7 && i+9 <= n) {
                s->h = rd16be(p+i+5); s->w = rd16be(p+i+7); break;
            }
            i += len+2;
        }
    }
}

/* CDisplayEx requires actual page dimensions. Only inflate the ZIP header prefix. */
void korra_books_page_sizes(const char *path, char **names, size_t count, korra_page_size_t *sizes) {
    zip_ctx_t z;
    bool rar = file_is_rar_magic(path);
    if (!rar && !zip_open_file(path, &z)) return;
    int64_t deadline = kb_mono_ms() + 15000;
    for (size_t i = 0; i < count; i++) {
        int64_t left = deadline - kb_mono_ms();
        if (left <= 0) break;
        size_t n = 0;
        uint8_t *data;
        if (rar) {
            char *args[] = { "unrar", "p", "-inul", "-p-", "--", (char *)path, names[i], NULL };
            data = run_unrar_capture_ex(args, 32768, (int)left, true, &n);
        } else {
            const zip_ent_t *e = zip_find(&z, names[i]);
            if (!e || e->uncomp_size > KBOOK_MAX_ASSET) continue;
            data = zip_extract_prefix(&z, e, 32768, &n);
        }
        if (data) { page_size(data, n, &sizes[i]); free(data); }
    }
    if (!rar) zip_close(&z);
}

bool korra_books_comic_page(const char *full_path, bool is_cbr, size_t page_idx,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz) {
    *data_out = NULL;
    *len_out = 0;
    if (mime_out && msz) mime_out[0] = '\0';

    char **names = NULL;
    size_t cnt = 0;
    bool use_rar = is_cbr && file_is_rar_magic(full_path);
    bool ok = use_rar ? comic_list_rar(full_path, &names, &cnt)
                      : comic_list_zip(full_path, &names, &cnt);
    if (!ok || page_idx >= cnt) {
        free_str_list(names, cnt);
        return false;
    }

    uint8_t *data = NULL;
    size_t dlen = 0;
    if (use_rar) {
        char *argv[] = { "unrar", "p", "-inul", "-p-", "--", (char *)full_path, names[page_idx], NULL };
        data = run_unrar_capture(argv, KBOOK_MAX_ASSET, 15000, &dlen);
    } else {
        zip_ctx_t z;
        if (zip_open_file(full_path, &z)) {
            const zip_ent_t *e = zip_find(&z, names[page_idx]);
            if (e) data = zip_extract(&z, e, KBOOK_MAX_ASSET, &dlen);
            zip_close(&z);
        }
    }
    free_str_list(names, cnt);
    if (!data || dlen == 0) { free(data); return false; }

    const char *ext = detect_img_ext_any(data, dlen);
    if (!ext) { free(data); return false; }
    if (mime_out && msz) snprintf(mime_out, msz, "%s", img_mime_from_ext(ext));
    *data_out = data;
    *len_out = dlen;
    return true;
}

int korra_books_mobi_content(const char *full_path, char **html_out, size_t *len_out) {
    *html_out = NULL;
    *len_out = 0;
    mobi_ctx_t m;
    if (!mobi_open_file(full_path, &m)) return -1;
    if (m.encryption != 0) { mobi_close(&m); return -2; }
    if (m.compression != 1 && m.compression != 2) { mobi_close(&m); return -3; }

    uint32_t max_text_recs = m.text_rec_cnt;
    if (max_text_recs == 0 || max_text_recs >= m.num_recs) max_text_recs = m.num_recs - 1;
    if (max_text_recs > 4096) max_text_recs = 4096;

    uint8_t *raw = NULL;
    size_t rlen = 0, rcap = 0;
    bool ok = true;
    for (uint32_t i = 1; i <= max_text_recs && ok; i++) {
        size_t clen = 0;
        uint8_t *rec = mobi_read_rec(&m, i, 65536, &clen);
        if (!rec) { ok = false; break; }
        size_t eff = mobi_strip_trailing(rec, clen, m.extra_flags);
        if (m.compression == 1) {
            if (eff > KBOOK_MAX_DOC || rlen > KBOOK_MAX_DOC - eff) { ok = false; }
            else {
                if (rlen + eff > rcap) {
                    size_t nc = rcap ? rcap * 2 : 32768;
                    while (nc < rlen + eff) nc *= 2;
                    if (nc > KBOOK_MAX_DOC) nc = KBOOK_MAX_DOC;
                    uint8_t *nb = realloc(raw, nc + 1);
                    if (!nb) { ok = false; }
                    else { raw = nb; rcap = nc; }
                }
                if (ok && eff > 0) {
                    memcpy(raw + rlen, rec, eff);
                    rlen += eff;
                }
            }
        } else {
            ok = palmdoc_decompress_rec(rec, eff, &raw, &rlen, &rcap, KBOOK_MAX_DOC);
        }
        free(rec);
    }
    uint32_t encoding = m.encoding;
    uint32_t exp_len = m.text_length;
    mobi_close(&m);

    if (!ok || !raw || rlen == 0) { free(raw); return -1; }
    if (exp_len > 0 && exp_len < rlen) rlen = exp_len;
    raw[rlen] = '\0';

    if (encoding == 1252) {
        size_t ulen = 0;
        char *utf = transcode_cp1252_utf8(raw, rlen, &ulen);
        free(raw);
        if (!utf) return -1;
        *html_out = utf;
        *len_out = ulen;
        return 0;
    }
    *html_out = (char *)raw;
    *len_out = rlen;
    return 0;
}

bool korra_books_mobi_image(const char *full_path, uint32_t rec_index_1based,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz) {
    *data_out = NULL;
    *len_out = 0;
    if (mime_out && msz) mime_out[0] = '\0';
    if (rec_index_1based == 0) return false;

    mobi_ctx_t m;
    if (!mobi_open_file(full_path, &m)) return false;
    if (m.first_img_idx == 0xFFFFFFFFU || m.first_img_idx >= m.num_recs) {
        mobi_close(&m);
        return false;
    }
    uint32_t offset = rec_index_1based - 1;
    if (offset >= m.num_recs - m.first_img_idx) {
        mobi_close(&m);
        return false;
    }
    uint32_t ridx = m.first_img_idx + offset;
    size_t dlen = 0;
    uint8_t *data = mobi_read_rec(&m, ridx, KBOOK_MAX_ASSET, &dlen);
    mobi_close(&m);
    if (!data || dlen == 0) { free(data); return false; }

    const char *ext = detect_img_ext_any(data, dlen);
    if (!ext) { free(data); return false; }
    if (mime_out && msz) snprintf(mime_out, msz, "%s", img_mime_from_ext(ext));
    *data_out = data;
    *len_out = dlen;
    return true;
}
