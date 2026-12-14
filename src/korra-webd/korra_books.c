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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define KBOOK_MAGIC      "KBOOK01"
#define KBOOK_MAX_BOOKS  65536
#define KBOOK_MAX_XML    (256 * 1024)
#define KBOOK_MAX_COVER  (2 * 1024 * 1024)
#define KBOOK_MAX_ZENT   4096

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
    uint8_t  pad[3];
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

    size_t cap = e->uncomp_size > 0 ? (size_t)e->uncomp_size : (e->comp_size * 4);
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
    zs.next_out = obuf;
    zs.avail_out = (uInt)cap;

    int rc = inflate(&zs, Z_FINISH);
    size_t got = (size_t)zs.total_out;
    inflateEnd(&zs);
    free(cbuf);

    if ((rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR) || got == 0) {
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
    const char *ti = strcasestr(xml, "<title-info");
    if (ti) {
        const char *tie = strcasestr(ti, "</title-info>");
        size_t tilen = tie ? (size_t)(tie - ti + 13) : (xlen > 65536 ? 65536 : xlen);
        char *sub = malloc(tilen + 1);
        if (sub) {
            memcpy(sub, ti, tilen);
            sub[tilen] = '\0';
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
        if (strcasestr(nm, ".jpg") || strcasestr(nm, ".jpeg") || strcasestr(nm, ".png") || strcasestr(nm, ".webp")) {
            if (!best || strcmp(nm, best->name) < 0) best = &z.ents[i];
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
            else if (strcmp(fmt, "pdf") == 0)     parse_pdf(full, b);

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
    b->size = r->size;
    b->mtime = r->mtime;
    snprintf(b->rel_path, sizeof(b->rel_path), "%.511s", sp_str(li, r->rel_off));
    snprintf(b->title, sizeof(b->title), "%.255s", sp_str(li, r->title_off));
    snprintf(b->author, sizeof(b->author), "%.159s", sp_str(li, r->author_off));
    snprintf(b->series, sizeof(b->series), "%.159s", sp_str(li, r->series_off));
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
                         size_t offset, size_t limit,
                         korra_book_t *out, size_t *total_matched) {
    if (total_matched) *total_matched = 0;
    loaded_idx_t li;
    if (!load_index(cache_dir, &li)) return 0;

    korra_book_t *matched = NULL;
    size_t mcnt = 0, mcap = 0;

    for (uint32_t i = 0; i < li.hdr.count; i++) {
        const idx_rec_t *r = &li.recs[i];
        if (fmt && fmt[0] && strcasecmp(r->fmt, fmt) != 0) continue;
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
    if (strcasecmp(fmt, "mobi") == 0) return "application/x-mobipocket-ebook";
    if (strcasecmp(fmt, "azw3") == 0) return "application/vnd.amazon.ebook";
    if (strcasecmp(fmt, "djvu") == 0) return "image/vnd.djvu";
    return "application/octet-stream";
}
