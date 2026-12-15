/* korra_audiometa.c — precise audiobook duration, codec, tag & chapter probe.
 * Reads only container headers / tails (no decoding), bounded memory, no external deps. */
#define _GNU_SOURCE
#include "korra_audiometa.h"
#include "korra_music.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static uint32_t am_be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t am_be24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static uint32_t am_be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint64_t am_be64(const uint8_t *p) { return ((uint64_t)am_be32(p) << 32) | am_be32(p + 4); }
static uint32_t am_le16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t am_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t am_le64(const uint8_t *p) { return (uint64_t)am_le32(p) | ((uint64_t)am_le32(p + 4) << 32); }
static uint32_t am_synch(const uint8_t *p) {
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) | ((uint32_t)(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}

static bool am_pread_full(int fd, void *buf, size_t len, off_t off) {
    size_t got = 0;
    while (got < len) {
        ssize_t r = pread(fd, (uint8_t *)buf + got, len - got, off + (off_t)got);
        if (r < 0) { if (errno == EINTR) continue; return false; }
        if (r == 0) return false;
        got += (size_t)r;
    }
    return true;
}

static void am_trim(char *s) {
    size_t n = strlen(s);
    while (n > 0 && ((unsigned char)s[n - 1] <= ' ')) s[--n] = '\0';
    size_t st = 0;
    while (s[st] && (unsigned char)s[st] <= ' ') st++;
    if (st) memmove(s, s + st, n - st + 1);
    for (char *p = s; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';
}

/* UTF-8 safe bounded copy (never splits a multibyte sequence) */
static void am_cpy(char *dst, size_t dsz, const char *src) {
    if (!dst || dsz == 0) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= dsz) {
        n = dsz - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static void am_set_utf8(char *dst, size_t dsz, const uint8_t *src, size_t len) {
    korra_music_decode_8bit(src, len, dst, dsz);
    am_trim(dst);
}

static void am_year(const char *s, char out[8]) {
    for (const char *p = s; *p; p++) {
        if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3])) {
            memcpy(out, p, 4);
            out[4] = '\0';
            return;
        }
    }
}

static bool am_add_chapter(korra_am_info_t *in, double start, double end, const char *title) {
    if (in->nchapters >= KORRA_AM_MAX_CHAPTERS || start < 0 || start != start) return false;
    if (in->nchapters % 32 == 0) {
        korra_am_chapter_t *nc = realloc(in->chapters, (in->nchapters + 32) * sizeof(*nc));
        if (!nc) return false;
        in->chapters = nc;
    }
    korra_am_chapter_t *c = &in->chapters[in->nchapters++];
    c->start = start;
    c->end = end;
    am_cpy(c->title, sizeof(c->title), title ? title : "");
    am_trim(c->title);
    return true;
}

static int am_cmp_chap(const void *a, const void *b) {
    double x = ((const korra_am_chapter_t *)a)->start, y = ((const korra_am_chapter_t *)b)->start;
    return (x < y) ? -1 : (x > y ? 1 : 0);
}

/* Sort chapters, fill missing/invalid end times, clamp to duration, drop degenerate entries */
static void am_finalize_chapters(korra_am_info_t *in) {
    if (!in->chapters || in->nchapters == 0) return;
    qsort(in->chapters, in->nchapters, sizeof(*in->chapters), am_cmp_chap);
    size_t w = 0;
    for (size_t i = 0; i < in->nchapters; i++) {
        korra_am_chapter_t c = in->chapters[i];
        double next = (i + 1 < in->nchapters) ? in->chapters[i + 1].start : in->duration;
        if (c.end <= c.start || (next > c.start && c.end > next + 0.5) || c.end != c.end) c.end = next;
        if (in->duration > 0 && c.end > in->duration) c.end = in->duration;
        if (in->duration > 0 && c.start >= in->duration) continue;
        if (c.end <= c.start) continue;
        if (!c.title[0]) snprintf(c.title, sizeof(c.title), "Chapter %zu", w + 1);
        in->chapters[w++] = c;
    }
    in->nchapters = w;
    if (w == 0) { free(in->chapters); in->chapters = NULL; }
}

/* ---- ID3v2 (frame-by-frame pread; skips large APIC/GEOB frames without reading them) ---- */

static void am_id3_text_frame(const char *fid, const uint8_t *fp, size_t fsz, korra_am_info_t *in) {
    char tmp[800];
    if (fsz == 0) return;
    if (!strcmp(fid, "TIT2") || !strcmp(fid, "TT2")) korra_music_decode_id3_text(fp, fsz, in->title, sizeof(in->title));
    else if (!strcmp(fid, "TPE1") || !strcmp(fid, "TP1")) korra_music_decode_id3_text(fp, fsz, in->artist, sizeof(in->artist));
    else if (!strcmp(fid, "TPE2") || !strcmp(fid, "TP2")) korra_music_decode_id3_text(fp, fsz, in->album_artist, sizeof(in->album_artist));
    else if (!strcmp(fid, "TALB") || !strcmp(fid, "TAL")) korra_music_decode_id3_text(fp, fsz, in->album, sizeof(in->album));
    else if (!strcmp(fid, "TCOM") || !strcmp(fid, "TCM")) korra_music_decode_id3_text(fp, fsz, in->composer, sizeof(in->composer));
    else if (!strcmp(fid, "TCON") || !strcmp(fid, "TCO")) korra_music_decode_id3_text(fp, fsz, in->genre, sizeof(in->genre));
    else if (!strcmp(fid, "TYER") || !strcmp(fid, "TDRC") || !strcmp(fid, "TYE") || !strcmp(fid, "TDRL")) {
        korra_music_decode_id3_text(fp, fsz, tmp, sizeof(tmp));
        if (!in->year[0]) am_year(tmp, in->year);
    } else if (!strcmp(fid, "TRCK") || !strcmp(fid, "TRK")) {
        korra_music_decode_id3_text(fp, fsz, tmp, sizeof(tmp));
        int v = atoi(tmp); if (v > 0 && v < 65535) in->track_no = (uint16_t)v;
    } else if (!strcmp(fid, "TPOS") || !strcmp(fid, "TPA")) {
        korra_music_decode_id3_text(fp, fsz, tmp, sizeof(tmp));
        int v = atoi(tmp); if (v > 0 && v < 65535) in->disc_no = (uint16_t)v;
    } else if ((!strcmp(fid, "COMM") || !strcmp(fid, "COM")) && fsz > 5 && !in->description[0]) {
        /* enc(1) lang(3) short-desc(NUL-terminated in enc) text */
        uint8_t enc = fp[0];
        size_t k = 4;
        if (enc == 1 || enc == 2) {
            while (k + 1 < fsz && !(fp[k] == 0 && fp[k + 1] == 0)) k += 2;
            k += 2;
        } else {
            while (k < fsz && fp[k] != 0) k++;
            k++;
        }
        if (k < fsz) {
            uint8_t *tb = malloc(fsz - k + 1);
            if (tb) {
                tb[0] = enc;
                memcpy(tb + 1, fp + k, fsz - k);
                korra_music_decode_id3_text(tb, fsz - k + 1, in->description, sizeof(in->description));
                free(tb);
            }
        }
    }
}

/* CHAP: element_id\0 start_ms(4) end_ms(4) start_off(4) end_off(4) [subframes] */
static void am_id3_chap(const uint8_t *fp, size_t fsz, int ver, korra_am_info_t *in) {
    size_t k = 0;
    while (k < fsz && fp[k] != 0) k++;
    k++;
    if (k + 16 > fsz) return;
    double st = am_be32(fp + k) / 1000.0, en = am_be32(fp + k + 4) / 1000.0;
    k += 16;
    char title[160] = "";
    size_t fh = 10;
    while (k + fh <= fsz) {
        char sid[5] = {0};
        memcpy(sid, fp + k, 4);
        uint32_t ssz = (ver == 4) ? am_synch(fp + k + 4) : am_be32(fp + k + 4);
        k += fh;
        if (ssz == 0 || ssz > fsz - k) break;
        if (!strcmp(sid, "TIT2")) korra_music_decode_id3_text(fp + k, ssz, title, sizeof(title));
        k += ssz;
    }
    am_add_chapter(in, st, en, title);
}

/* Returns offset of first byte after the tag (0 if no ID3v2) */
static off_t am_parse_id3v2(int fd, off_t fsize, korra_am_info_t *in) {
    uint8_t h[10];
    if (fsize < 10 || !am_pread_full(fd, h, 10, 0) || memcmp(h, "ID3", 3) != 0) return 0;
    int ver = h[3];
    uint32_t tsz = am_synch(h + 6);
    off_t end = 10 + (off_t)tsz + ((h[5] & 0x10) ? 10 : 0);
    if (ver < 2 || ver > 4 || end > fsize) return (end > fsize) ? 0 : end;
    if (h[5] & 0x80 && ver < 4) {
        /* Whole-tag unsynchronisation (v2.2/2.3): rare in audiobooks; skip frame parsing */
        return end;
    }
    off_t pos = 10;
    off_t lim = 10 + (off_t)tsz;
    if ((h[5] & 0x40) && ver >= 3) {
        uint8_t eh[4];
        if (!am_pread_full(fd, eh, 4, pos)) return end;
        uint32_t esz = (ver == 4) ? am_synch(eh) : am_be32(eh) + 4;
        pos += esz;
    }
    size_t fh = (ver == 2) ? 6 : 10;
    int frames = 0;
    while (pos + (off_t)fh <= lim && frames++ < 4096) {
        uint8_t fhb[10];
        if (!am_pread_full(fd, fhb, fh, pos)) break;
        if (fhb[0] == 0) break;
        char fid[5] = {0};
        uint32_t fsz;
        if (ver == 2) { memcpy(fid, fhb, 3); fsz = am_be24(fhb + 3); }
        else { memcpy(fid, fhb, 4); fsz = (ver == 4) ? am_synch(fhb + 4) : am_be32(fhb + 4); }
        for (int i = 0; fid[i]; i++) if (!isalnum((unsigned char)fid[i])) { fsz = 0; break; }
        pos += (off_t)fh;
        if (fsz == 0 || (off_t)fsz > lim - pos) break;
        bool want = (fid[0] == 'T' && fsz <= 65536) || ((!strcmp(fid, "COMM") || !strcmp(fid, "COM")) && fsz <= 65536) ||
                    (!strcmp(fid, "CHAP") && fsz <= 65536);
        uint16_t flags = (ver >= 3) ? (uint16_t)am_be16(fhb + 8) : 0;
        /* skip compressed/encrypted frames */
        if (ver == 3 && (flags & 0x00C0)) want = false;
        if (ver == 4 && (flags & 0x000C)) want = false;
        if (want) {
            uint8_t *fb = malloc(fsz + 1);
            if (fb && am_pread_full(fd, fb, fsz, pos)) {
                size_t off = 0;
                if (ver == 4 && (flags & 0x0001) && fsz >= 4) off = 4; /* data length indicator */
                if (!strcmp(fid, "CHAP")) am_id3_chap(fb + off, fsz - off, ver, in);
                else am_id3_text_frame(fid, fb + off, fsz - off, in);
            }
            free(fb);
        }
        pos += (off_t)fsz;
    }
    return end;
}

/* ---- MP3 frame analysis ---- */

static const uint16_t am_br_v1_l3[16] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
static const uint16_t am_br_v1_l2[16] = {0,32,48,56,64,80,96,112,128,160,192,224,256,320,384,0};
static const uint16_t am_br_v1_l1[16] = {0,32,64,96,128,160,192,224,256,288,320,352,384,416,448,0};
static const uint16_t am_br_v2_l1[16] = {0,32,48,56,64,80,96,112,128,144,160,176,192,224,256,0};
static const uint16_t am_br_v2_l23[16] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
static const uint32_t am_sr_tab[3][3] = {{44100,48000,32000},{22050,24000,16000},{11025,12000,8000}};

typedef struct { int ver; int layer; uint32_t br; uint32_t sr; uint32_t spf; uint32_t flen; int ch_mode; } am_mpeg_hdr_t;

static bool am_mpeg_parse(const uint8_t *p, am_mpeg_hdr_t *h) {
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
    int ver_id = (p[1] >> 3) & 3, layer_id = (p[1] >> 1) & 3;
    int br_idx = (p[2] >> 4) & 0xF, sr_idx = (p[2] >> 2) & 3, pad = (p[2] >> 1) & 1;
    if (ver_id == 1 || layer_id == 0 || br_idx == 0 || br_idx == 15 || sr_idx == 3) return false;
    int vi = (ver_id == 3) ? 0 : (ver_id == 2 ? 1 : 2);   /* 0=MPEG1 1=MPEG2 2=MPEG2.5 */
    int layer = 4 - layer_id;                              /* 1..3 */
    uint32_t br;
    if (vi == 0) br = (layer == 1) ? am_br_v1_l1[br_idx] : (layer == 2 ? am_br_v1_l2[br_idx] : am_br_v1_l3[br_idx]);
    else br = (layer == 1) ? am_br_v2_l1[br_idx] : am_br_v2_l23[br_idx];
    uint32_t sr = am_sr_tab[vi][sr_idx];
    if (!br || !sr) return false;
    h->ver = vi; h->layer = layer; h->br = br * 1000; h->sr = sr;
    h->ch_mode = (p[3] >> 6) & 3;
    if (layer == 1) { h->spf = 384; h->flen = (12 * h->br / sr + (uint32_t)pad) * 4; }
    else if (layer == 2 || vi == 0) { h->spf = 1152; h->flen = 144 * h->br / sr + (uint32_t)pad; }
    else { h->spf = 576; h->flen = 72 * h->br / sr + (uint32_t)pad; }
    return h->flen >= 21;
}

static void am_probe_mp3(int fd, off_t fsize, korra_am_info_t *in) {
    off_t aoff = am_parse_id3v2(fd, fsize, in);
    off_t aend = fsize;
    uint8_t t1[128];
    if (fsize > 128 && am_pread_full(fd, t1, 128, fsize - 128) && memcmp(t1, "TAG", 3) == 0) {
        aend -= 128;
        if (!in->title[0]) am_set_utf8(in->title, sizeof(in->title), t1 + 3, 30);
        if (!in->artist[0]) am_set_utf8(in->artist, sizeof(in->artist), t1 + 33, 30);
        if (!in->album[0]) am_set_utf8(in->album, sizeof(in->album), t1 + 63, 30);
        if (!in->year[0]) { char y[8] = {0}; memcpy(y, t1 + 93, 4); am_year(y, in->year); }
    }
    if (fsize > aoff + 32 && aend - 32 > aoff) {
        uint8_t apet[32];
        if (am_pread_full(fd, apet, 32, aend - 32) && memcmp(apet, "APETAGEX", 8) == 0) {
            uint32_t asz = am_le32(apet + 12);
            if ((off_t)asz < aend - aoff) aend -= (off_t)asz + ((am_le32(apet + 20) & 0x80000000U) ? 32 : 0);
        }
    }
    /* Find first valid frame (confirm with following frame header) within 128 KiB */
    uint8_t buf[16384];
    off_t scan = aoff, scan_end = aoff + 131072;
    am_mpeg_hdr_t h = {0};
    off_t foff = -1;
    while (scan < scan_end && scan < aend && foff < 0) {
        size_t want = sizeof(buf);
        if ((off_t)want > aend - scan) want = (size_t)(aend - scan);
        ssize_t got = pread(fd, buf, want, scan);
        if (got < 4) break;
        for (ssize_t i = 0; i + 4 <= got; i++) {
            if (buf[i] != 0xFF) continue;
            am_mpeg_hdr_t c;
            if (!am_mpeg_parse(buf + i, &c)) continue;
            uint8_t nx[4];
            off_t cand = scan + i;
            if (cand + (off_t)c.flen + 4 <= aend) {
                if (!am_pread_full(fd, nx, 4, cand + (off_t)c.flen)) continue;
                am_mpeg_hdr_t c2;
                if (!am_mpeg_parse(nx, &c2) || c2.sr != c.sr || c2.layer != c.layer) continue;
            }
            h = c;
            foff = cand;
            break;
        }
        if (got <= 3) break;
        scan += got - 3;
    }
    snprintf(in->codec, sizeof(in->codec), "%s", h.layer == 2 ? "mp2" : "mp3");
    if (foff < 0) return;
    in->sample_rate = h.sr;
    in->channels = (h.ch_mode == 3) ? 1 : 2;
    uint8_t fr[256];
    size_t fl = sizeof(fr);
    if ((off_t)fl > aend - foff) fl = (size_t)(aend - foff);
    if (fl >= 64 && am_pread_full(fd, fr, fl, foff)) {
        size_t xo = 4 + ((h.ver == 0) ? (h.ch_mode == 3 ? 17 : 32) : (h.ch_mode == 3 ? 9 : 17));
        if (xo + 16 <= fl && (!memcmp(fr + xo, "Xing", 4) || !memcmp(fr + xo, "Info", 4))) {
            uint32_t flg = am_be32(fr + xo + 4);
            if (flg & 1) {
                uint32_t frames = am_be32(fr + xo + 8);
                if (frames > 0) in->duration = (double)frames * h.spf / h.sr;
                if ((flg & 2) && xo + 16 <= fl) {
                    uint32_t bytes = am_be32(fr + xo + 12);
                    if (in->duration > 0 && bytes > 0) in->bit_rate = (uint32_t)(bytes * 8.0 / in->duration);
                }
            }
        } else if (36 + 18 <= fl && !memcmp(fr + 36, "VBRI", 4)) {
            uint32_t bytes = am_be32(fr + 36 + 10), frames = am_be32(fr + 36 + 14);
            if (frames > 0) in->duration = (double)frames * h.spf / h.sr;
            if (in->duration > 0 && bytes > 0) in->bit_rate = (uint32_t)(bytes * 8.0 / in->duration);
        }
    }
    if (in->duration <= 0 && aend > foff) {
        in->duration = (double)(aend - foff) * 8.0 / (double)h.br;
        in->bit_rate = h.br;
    }
    if (!in->bit_rate && in->duration > 0) in->bit_rate = (uint32_t)((double)(aend - foff) * 8.0 / in->duration);
}

/* ---- MP4 / M4B ---- */

static void am_mp4_ilst(const uint8_t *b, size_t len, korra_am_info_t *in) {
    size_t pos = 0;
    while (len - pos >= 8) {
        uint32_t asz = am_be32(b + pos);
        if (asz < 8 || asz > len - pos) break;
        const uint8_t *nm = b + pos + 4;
        size_t dp = pos + 8, ea = pos + asz;
        while (ea - dp >= 16) {
            uint32_t dsz = am_be32(b + dp);
            if (dsz < 16 || dsz > ea - dp) break;
            if (!memcmp(b + dp + 4, "data", 4)) {
                const uint8_t *v = b + dp + 16;
                size_t vl = dsz - 16;
                char tmp[64];
                if (!memcmp(nm, "\xA9" "nam", 4)) am_set_utf8(in->title, sizeof(in->title), v, vl);
                else if (!memcmp(nm, "\xA9" "ART", 4)) am_set_utf8(in->artist, sizeof(in->artist), v, vl);
                else if (!memcmp(nm, "aART", 4)) am_set_utf8(in->album_artist, sizeof(in->album_artist), v, vl);
                else if (!memcmp(nm, "\xA9" "alb", 4)) am_set_utf8(in->album, sizeof(in->album), v, vl);
                else if (!memcmp(nm, "\xA9" "wrt", 4) || !memcmp(nm, "\xA9" "nrt", 4)) am_set_utf8(in->composer, sizeof(in->composer), v, vl);
                else if (!memcmp(nm, "\xA9" "gen", 4)) am_set_utf8(in->genre, sizeof(in->genre), v, vl);
                else if (!memcmp(nm, "\xA9" "day", 4)) { am_set_utf8(tmp, sizeof(tmp), v, vl); am_year(tmp, in->year); }
                else if (!memcmp(nm, "ldes", 4) || ((!memcmp(nm, "desc", 4) || !memcmp(nm, "\xA9" "cmt", 4)) && !in->description[0]))
                    am_set_utf8(in->description, sizeof(in->description), v, vl);
                else if (!memcmp(nm, "trkn", 4) && vl >= 4) in->track_no = (uint16_t)am_be16(v + 2);
                else if (!memcmp(nm, "disk", 4) && vl >= 4) in->disc_no = (uint16_t)am_be16(v + 2);
                break;
            }
            dp += dsz;
        }
        pos += asz;
    }
}

/* Nero chpl: ver(1) flags(3) [reserved(4) if ver] count(1) {start_100ns(8) len(1) title} */
static void am_mp4_chpl(const uint8_t *b, size_t len, korra_am_info_t *in) {
    if (len < 5) return;
    size_t p = 4;
    if (b[0] != 0) p += 4;
    if (p >= len) return;
    unsigned cnt = b[p++];
    for (unsigned i = 0; i < cnt && p + 9 <= len; i++) {
        uint64_t st = am_be64(b + p);
        unsigned tl = b[p + 8];
        p += 9;
        if (tl > len - p) break;
        char t[160];
        size_t cl = tl < sizeof(t) - 1 ? tl : sizeof(t) - 1;
        am_set_utf8(t, sizeof(t), b + p, cl);
        p += tl;
        am_add_chapter(in, (double)st / 10000000.0, 0, t);
    }
}

static void am_mp4_walk(const uint8_t *b, size_t len, korra_am_info_t *in, int depth, bool *chpl_found) {
    if (depth > 8) return;
    size_t pos = 0;
    while (len - pos >= 8) {
        uint64_t asz = am_be32(b + pos);
        size_t hdr = 8;
        if (asz == 1 && len - pos >= 16) { asz = am_be64(b + pos + 8); hdr = 16; }
        else if (asz == 0) asz = len - pos;
        if (asz < hdr || asz > len - pos) break;
        const uint8_t *tp = b + pos + 4;
        const uint8_t *body = b + pos + hdr;
        size_t blen = (size_t)asz - hdr;
        if (!memcmp(tp, "mvhd", 4) && blen >= 20) {
            if (body[0] == 1 && blen >= 32) {
                uint32_t ts = am_be32(body + 20);
                uint64_t du = am_be64(body + 24);
                if (ts) in->duration = (double)du / ts;
            } else {
                uint32_t ts = am_be32(body + 12), du = am_be32(body + 16);
                if (ts && du != 0xFFFFFFFFU) in->duration = (double)du / ts;
            }
        } else if (!memcmp(tp, "moov", 4) || !memcmp(tp, "udta", 4) || !memcmp(tp, "trak", 4) ||
                   !memcmp(tp, "mdia", 4) || !memcmp(tp, "minf", 4) || !memcmp(tp, "stbl", 4)) {
            am_mp4_walk(body, blen, in, depth + 1, chpl_found);
        } else if (!memcmp(tp, "meta", 4) && blen > 4) {
            /* full box (ver/flags) in ISO; QuickTime variant has no ver/flags — detect by child header */
            size_t skip = (blen >= 12 && !memcmp(body + 8, "hdlr", 4)) ? 4 : ((blen >= 8 && !memcmp(body + 4, "hdlr", 4)) ? 0 : 4);
            am_mp4_walk(body + skip, blen - skip, in, depth + 1, chpl_found);
        } else if (!memcmp(tp, "ilst", 4)) {
            am_mp4_ilst(body, blen, in);
        } else if (!memcmp(tp, "chpl", 4) && !*chpl_found) {
            *chpl_found = true;
            am_mp4_chpl(body, blen, in);
        } else if (!memcmp(tp, "stsd", 4) && blen >= 16 && !in->codec[0]) {
            const uint8_t *fmt = body + 12;
            if (!memcmp(fmt, "mp4a", 4)) snprintf(in->codec, sizeof(in->codec), "aac");
            else if (!memcmp(fmt, "alac", 4)) snprintf(in->codec, sizeof(in->codec), "alac");
            else if (!memcmp(fmt, "ac-3", 4)) snprintf(in->codec, sizeof(in->codec), "ac3");
            else if (!memcmp(fmt, "ec-3", 4)) snprintf(in->codec, sizeof(in->codec), "eac3");
            else if (!memcmp(fmt, "Opus", 4)) snprintf(in->codec, sizeof(in->codec), "opus");
            else if (!memcmp(fmt, "fLaC", 4)) snprintf(in->codec, sizeof(in->codec), "flac");
            else if (!memcmp(fmt, ".mp3", 4)) snprintf(in->codec, sizeof(in->codec), "mp3");
            if (in->codec[0] && blen >= 16 + 28) {
                /* AudioSampleEntry: reserved(6) dref(2) ver(2) rev(2) vendor(4) ch(2) bits(2) comp(2) pkt(2) rate(4, 16.16) */
                const uint8_t *se = body + 16;
                in->channels = (uint8_t)am_be16(se + 16);
                uint32_t sr = am_be32(se + 24) >> 16;
                if (sr) in->sample_rate = sr;
            }
        }
        pos += (size_t)asz;
    }
}

static void am_probe_mp4(int fd, off_t fsize, korra_am_info_t *in) {
    off_t off = 0;
    for (int i = 0; i < 64 && off + 8 <= fsize; i++) {
        uint8_t ah[16];
        if (!am_pread_full(fd, ah, 8, off)) break;
        uint64_t asz = am_be32(ah);
        off_t hdr = 8;
        if (asz == 1) {
            if (!am_pread_full(fd, ah + 8, 8, off + 8)) break;
            asz = am_be64(ah + 8);
            hdr = 16;
        } else if (asz == 0) {
            asz = (uint64_t)(fsize - off);
        }
        if (asz < (uint64_t)hdr || asz > (uint64_t)(fsize - off)) break;
        if (!memcmp(ah + 4, "moov", 4)) {
            if (asz <= 24ULL * 1024 * 1024) {
                uint8_t *mb = malloc((size_t)asz);
                if (mb) {
                    if (am_pread_full(fd, mb, (size_t)asz, off)) {
                        bool chpl = false;
                        am_mp4_walk(mb, (size_t)asz, in, 0, &chpl);
                    }
                    free(mb);
                }
            }
            break;
        }
        off += (off_t)asz;
    }
    if (!in->codec[0]) snprintf(in->codec, sizeof(in->codec), "aac");
    if (in->duration > 0) in->bit_rate = (uint32_t)((double)fsize * 8.0 / in->duration);
}

/* ---- Vorbis comments (FLAC / Ogg) incl. CHAPTERxxx / CHAPTERxxxNAME ---- */

static double am_parse_hms(const char *s) {
    /* HH:MM:SS(.mmm) or seconds */
    int h = 0, m = 0;
    double sec = 0;
    if (sscanf(s, "%d:%d:%lf", &h, &m, &sec) == 3) return h * 3600.0 + m * 60.0 + sec;
    if (sscanf(s, "%d:%lf", &m, &sec) == 2) return m * 60.0 + sec;
    return strtod(s, NULL);
}

typedef struct { double t[KORRA_AM_MAX_CHAPTERS / 4]; char name[KORRA_AM_MAX_CHAPTERS / 4][96]; bool has_t[KORRA_AM_MAX_CHAPTERS / 4]; } am_vchap_t;

static void am_vorbis_kv(const char *k, const char *v, korra_am_info_t *in, am_vchap_t *vc) {
    if (!strcasecmp(k, "TITLE")) am_cpy(in->title, sizeof(in->title), v);
    else if (!strcasecmp(k, "ARTIST")) { if (!in->artist[0]) am_cpy(in->artist, sizeof(in->artist), v); }
    else if (!strcasecmp(k, "ALBUMARTIST") || !strcasecmp(k, "ALBUM_ARTIST") || !strcasecmp(k, "ALBUM ARTIST"))
        am_cpy(in->album_artist, sizeof(in->album_artist), v);
    else if (!strcasecmp(k, "ALBUM")) am_cpy(in->album, sizeof(in->album), v);
    else if (!strcasecmp(k, "COMPOSER") || !strcasecmp(k, "PERFORMER") || !strcasecmp(k, "NARRATOR") || !strcasecmp(k, "READER")) {
        if (!in->composer[0] || !strcasecmp(k, "NARRATOR")) am_cpy(in->composer, sizeof(in->composer), v);
    } else if (!strcasecmp(k, "GENRE")) am_cpy(in->genre, sizeof(in->genre), v);
    else if (!strcasecmp(k, "DATE") || !strcasecmp(k, "YEAR")) { if (!in->year[0]) am_year(v, in->year); }
    else if (!strcasecmp(k, "TRACKNUMBER")) { int t = atoi(v); if (t > 0 && t < 65535) in->track_no = (uint16_t)t; }
    else if (!strcasecmp(k, "DISCNUMBER")) { int t = atoi(v); if (t > 0 && t < 65535) in->disc_no = (uint16_t)t; }
    else if (!strcasecmp(k, "DESCRIPTION") || !strcasecmp(k, "COMMENT")) {
        if (!in->description[0] || !strcasecmp(k, "DESCRIPTION")) am_cpy(in->description, sizeof(in->description), v);
    } else if (vc && !strncasecmp(k, "CHAPTER", 7) && isdigit((unsigned char)k[7])) {
        int n = atoi(k + 7);
        const char *suf = k + 7;
        while (isdigit((unsigned char)*suf)) suf++;
        if (n < 0 || n >= (int)(KORRA_AM_MAX_CHAPTERS / 4)) return;
        if (!*suf) { vc->t[n] = am_parse_hms(v); vc->has_t[n] = true; }
        else if (!strcasecmp(suf, "NAME")) am_cpy(vc->name[n], sizeof(vc->name[n]), v);
    }
}

static void am_vorbis_comments(const uint8_t *b, size_t len, korra_am_info_t *in) {
    if (len < 8) return;
    am_vchap_t *vc = calloc(1, sizeof(*vc));
    size_t p = 0;
    uint32_t vl = am_le32(b); p += 4;
    if (vl > len - p || len - p - vl < 4) { free(vc); return; }
    p += vl;
    uint32_t cnt = am_le32(b + p); p += 4;
    for (uint32_t i = 0; i < cnt && i < 4096 && len - p >= 4; i++) {
        uint32_t cl = am_le32(b + p); p += 4;
        if (cl > len - p) break;
        if (cl > 0 && cl < 8192) {
            char *kv = malloc(cl + 1);
            if (kv) {
                memcpy(kv, b + p, cl);
                kv[cl] = '\0';
                char *eq = strchr(kv, '=');
                if (eq) {
                    *eq = '\0';
                    char val[800];
                    snprintf(val, sizeof(val), "%s", eq + 1);
                    am_trim(val);
                    am_vorbis_kv(kv, val, in, vc);
                }
                free(kv);
            }
        }
        p += cl;
    }
    if (vc) {
        for (int n = 0; n < (int)(KORRA_AM_MAX_CHAPTERS / 4); n++)
            if (vc->has_t[n]) am_add_chapter(in, vc->t[n], 0, vc->name[n]);
        free(vc);
    }
}

static void am_probe_flac(int fd, off_t fsize, korra_am_info_t *in) {
    snprintf(in->codec, sizeof(in->codec), "flac");
    off_t pos = am_parse_id3v2(fd, fsize, in);
    uint8_t mg[4];
    if (!am_pread_full(fd, mg, 4, pos) || memcmp(mg, "fLaC", 4)) return;
    pos += 4;
    for (int blk = 0; blk < 128 && pos + 4 <= fsize; blk++) {
        uint8_t bh[4];
        if (!am_pread_full(fd, bh, 4, pos)) break;
        bool last = bh[0] & 0x80;
        int type = bh[0] & 0x7F;
        uint32_t bl = am_be24(bh + 1);
        pos += 4;
        if (type == 0 && bl >= 34) {
            uint8_t si[34];
            if (am_pread_full(fd, si, 34, pos)) {
                uint32_t sr = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | (si[12] >> 4);
                in->channels = (uint8_t)(((si[12] >> 1) & 7) + 1);
                uint64_t ns = ((uint64_t)(si[13] & 0x0F) << 32) | am_be32(si + 14);
                in->sample_rate = sr;
                if (sr && ns) in->duration = (double)ns / sr;
            }
        } else if (type == 4 && bl > 0 && bl <= 1024 * 1024) {
            uint8_t *vb = malloc(bl);
            if (vb && am_pread_full(fd, vb, bl, pos)) am_vorbis_comments(vb, bl, in);
            free(vb);
        }
        pos += (off_t)bl;
        if (last) break;
    }
    if (in->duration > 0) in->bit_rate = (uint32_t)((double)fsize * 8.0 / in->duration);
}

/* ---- Ogg (Vorbis / Opus): reassemble first two packets; duration from last granule ---- */

static void am_probe_ogg(int fd, off_t fsize, korra_am_info_t *in) {
    const size_t PKT_MAX = 512 * 1024;
    uint8_t *pkt = malloc(PKT_MAX);
    if (!pkt) return;
    size_t plen = 0;
    int pidx = 0;
    bool is_opus = false, is_vorbis = false;
    uint32_t serial = 0, rate = 0, preskip = 0;
    off_t pos = 0;
    bool trunc = false;
    for (int pg = 0; pg < 512 && pos + 27 <= fsize && pidx < 2; pg++) {
        uint8_t h[27 + 255];
        if (!am_pread_full(fd, h, 27, pos) || memcmp(h, "OggS", 4)) break;
        uint32_t ser = am_le32(h + 14);
        int nseg = h[26];
        if (!am_pread_full(fd, h + 27, (size_t)nseg, pos + 27)) break;
        off_t data = pos + 27 + nseg;
        if (pg == 0) serial = ser;
        if (ser != serial) {
            uint32_t tot = 0;
            for (int s = 0; s < nseg; s++) tot += h[27 + s];
            pos = data + tot;
            continue;
        }
        off_t dp = data;
        for (int s = 0; s < nseg && pidx < 2; s++) {
            uint32_t sl = h[27 + s];
            if (sl && plen + sl <= PKT_MAX) {
                if (!am_pread_full(fd, pkt + plen, sl, dp)) { pidx = 99; break; }
                plen += sl;
            } else if (sl) {
                trunc = true;
            }
            dp += sl;
            if (sl < 255) {
                /* packet complete */
                if (pidx == 0) {
                    if (plen >= 19 && !memcmp(pkt, "OpusHead", 8)) {
                        is_opus = true;
                        in->channels = pkt[9];
                        preskip = am_le16(pkt + 10);
                        in->sample_rate = am_le32(pkt + 12) ? am_le32(pkt + 12) : 48000;
                        rate = 48000;
                    } else if (plen >= 30 && pkt[0] == 1 && !memcmp(pkt + 1, "vorbis", 6)) {
                        is_vorbis = true;
                        in->channels = pkt[11];
                        rate = am_le32(pkt + 12);
                        in->sample_rate = rate;
                    } else {
                        pidx = 99;
                        break;
                    }
                } else if (pidx == 1) {
                    if (is_opus && plen >= 8 && !memcmp(pkt, "OpusTags", 8)) am_vorbis_comments(pkt + 8, plen - 8, in);
                    else if (is_vorbis && plen >= 7 && pkt[0] == 3 && !memcmp(pkt + 1, "vorbis", 6)) am_vorbis_comments(pkt + 7, plen - 7, in);
                }
                pidx++;
                plen = 0;
            }
        }
        pos = dp;
    }
    (void)trunc;
    free(pkt);
    snprintf(in->codec, sizeof(in->codec), "%s", is_opus ? "opus" : (is_vorbis ? "vorbis" : "ogg"));
    if (!rate) return;
    /* Last page granule: scan tail backwards in growing windows */
    size_t win = 65536;
    uint8_t *tb = malloc(256 * 1024);
    if (!tb) return;
    int64_t gran = -1;
    while (gran < 0 && win <= 256 * 1024) {
        off_t st = fsize > (off_t)win ? fsize - (off_t)win : 0;
        size_t rl = (size_t)(fsize - st);
        if (!am_pread_full(fd, tb, rl, st)) break;
        for (ssize_t i = (ssize_t)rl - 27; i >= 0; i--) {
            if (tb[i] == 'O' && !memcmp(tb + i, "OggS", 4) && tb[i + 4] == 0 && am_le32(tb + i + 14) == serial) {
                uint64_t g = am_le64(tb + i + 6);
                if (g != UINT64_MAX) { gran = (int64_t)g; break; }
            }
        }
        if (st == 0) break;
        win *= 4;
    }
    free(tb);
    if (gran > 0) {
        double d = is_opus ? (double)(gran - (int64_t)preskip) / 48000.0 : (double)gran / rate;
        if (d > 0) in->duration = d;
    }
    if (in->duration > 0) in->bit_rate = (uint32_t)((double)fsize * 8.0 / in->duration);
}

/* ---- WAV ---- */

static void am_probe_wav(int fd, off_t fsize, korra_am_info_t *in) {
    snprintf(in->codec, sizeof(in->codec), "pcm_s16le");
    uint8_t h[12];
    if (!am_pread_full(fd, h, 12, 0) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return;
    off_t pos = 12;
    uint32_t byterate = 0;
    for (int i = 0; i < 64 && pos + 8 <= fsize; i++) {
        uint8_t ch[8];
        if (!am_pread_full(fd, ch, 8, pos)) break;
        uint32_t cs = am_le32(ch + 4);
        if (!memcmp(ch, "fmt ", 4) && cs >= 16) {
            uint8_t f[16];
            if (am_pread_full(fd, f, 16, pos + 8)) {
                in->channels = (uint8_t)am_le16(f + 2);
                in->sample_rate = am_le32(f + 4);
                byterate = am_le32(f + 8);
                uint32_t bits = am_le16(f + 14);
                snprintf(in->codec, sizeof(in->codec), "pcm_s%ule", (bits && bits <= 64) ? (unsigned)bits : 16U);
            }
        } else if (!memcmp(ch, "data", 4)) {
            uint64_t ds = cs;
            if (cs == 0xFFFFFFFFU || (off_t)cs > fsize - pos - 8) ds = (uint64_t)(fsize - pos - 8);
            if (byterate) in->duration = (double)ds / byterate;
            break;
        }
        pos += 8 + (off_t)cs + (cs & 1);
    }
    if (byterate) in->bit_rate = byterate * 8;
}

/* ---- Raw AAC (ADTS): average frame size over the first frames ---- */

static void am_probe_adts(int fd, off_t fsize, korra_am_info_t *in) {
    static const uint32_t sr_tab[16] = {96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350,0,0,0};
    snprintf(in->codec, sizeof(in->codec), "aac");
    off_t pos = am_parse_id3v2(fd, fsize, in);
    uint64_t bytes = 0;
    int frames = 0;
    uint32_t sr = 0;
    while (frames < 512 && pos + 7 <= fsize) {
        uint8_t h[7];
        if (!am_pread_full(fd, h, 7, pos)) break;
        if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0) break;
        sr = sr_tab[(h[2] >> 2) & 0xF];
        in->channels = (uint8_t)(((h[2] & 1) << 2) | (h[3] >> 6));
        uint32_t fl = ((uint32_t)(h[3] & 3) << 11) | ((uint32_t)h[4] << 3) | (h[5] >> 5);
        if (fl < 7 || !sr) break;
        bytes += fl;
        frames++;
        pos += fl;
    }
    if (frames > 0 && sr) {
        in->sample_rate = sr;
        double avg = (double)bytes / frames;
        double total_frames = (double)fsize / avg;
        in->duration = total_frames * 1024.0 / sr;
        in->bit_rate = (uint32_t)((double)fsize * 8.0 / in->duration);
    }
}

/* EBML IDs retain the marker bit; element sizes do not. */
static bool am_vint(const uint8_t **pos, const uint8_t *end, bool id, uint64_t *v) {
    if (*pos >= end || !**pos) return false;
    uint8_t first = *(*pos)++;
    unsigned mask = 128;
    while (!(first & mask)) mask >>= 1;
    *v = id ? first : first & (mask - 1);
    for (; mask < 128; mask <<= 1) {
        if (*pos >= end) return false;
        *v = (*v << 8) | *(*pos)++;
    }
    return true;
}

/* shortcut: only read front-loaded Segment Info; no full-file scan for live WebM. */
static void am_probe_webm(int fd, off_t size, korra_am_info_t *in) {
    uint8_t buf[65536];
    size_t n = size < (off_t)sizeof(buf) ? (size_t)size : sizeof(buf);
    if (!am_pread_full(fd, buf, n, 0)) return;
    const uint8_t *p = buf, *end = buf + n;
    uint64_t id, len, scale = 1000000;
    double ticks = 0;
    bool info = false;
    while (am_vint(&p, end, true, &id) && am_vint(&p, end, false, &len)) {
        if (!info && id == 0x18538067) continue; /* Segment may have unknown size */
        if (len > (uint64_t)(end - p)) break;
        if (!info && id == 0x1549a966) { end = p + len; info = true; continue; }
        if (info && id == 0x2ad7b1 && len && len <= 8) {
            scale = 0;
            for (size_t i = 0; i < len; i++) scale = (scale << 8) | p[i];
        } else if (info && id == 0x4489 && len == 4) {
            uint32_t bits = am_be32(p);
            float f;
            memcpy(&f, &bits, sizeof(f));
            ticks = f;
        } else if (info && id == 0x4489 && len == 8) {
            uint64_t bits = am_be64(p);
            memcpy(&ticks, &bits, sizeof(ticks));
        }
        p += len;
    }
    in->duration = ticks * scale / 1e9;
    if (memmem(buf, n, "A_OPUS", 6)) {
        am_cpy(in->codec, sizeof(in->codec), "opus");
        in->sample_rate = 48000;
    } else if (memmem(buf, n, "A_VORBIS", 8)) am_cpy(in->codec, sizeof(in->codec), "vorbis");
}

bool korra_am_probe(const char *path, const char *fmt, korra_am_info_t *out) {
    memset(out, 0, sizeof(*out));
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return false; }
    off_t fsize = st.st_size;
    uint8_t mg[12] = {0};
    (void)am_pread_full(fd, mg, sizeof(mg), 0);
    const char *f = fmt ? fmt : "";
    if (am_be32(mg) == 0x1a45dfa3) am_probe_webm(fd, fsize, out);
    else if (!memcmp(mg, "OggS", 4)) am_probe_ogg(fd, fsize, out);
    else if (!memcmp(mg, "fLaC", 4)) am_probe_flac(fd, fsize, out);
    else if (!memcmp(mg + 4, "ftyp", 4)) am_probe_mp4(fd, fsize, out);
    else if (!memcmp(mg, "RIFF", 4) && !memcmp(mg + 8, "WAVE", 4)) am_probe_wav(fd, fsize, out);
    else if (!strcmp(f, "aac")) am_probe_adts(fd, fsize, out);
    else if (!strcmp(f, "flac")) am_probe_flac(fd, fsize, out);
    else if (!strcmp(f, "m4a") || !strcmp(f, "m4b")) am_probe_mp4(fd, fsize, out);
    else if (!strcmp(f, "mp3") || !memcmp(mg, "ID3", 3) || (mg[0] == 0xFF && (mg[1] & 0xE0) == 0xE0)) am_probe_mp3(fd, fsize, out);
    close(fd);
    if (out->duration < 0 || out->duration != out->duration || out->duration > 360000.0 * 10) out->duration = 0;
    am_finalize_chapters(out);
    am_trim(out->title); am_trim(out->artist); am_trim(out->album_artist);
    am_trim(out->album); am_trim(out->composer); am_trim(out->genre); am_trim(out->description);
    return true;
}

void korra_am_free(korra_am_info_t *info) {
    if (!info) return;
    free(info->chapters);
    info->chapters = NULL;
    info->nchapters = 0;
}

/* ---- Embedded cover extraction ---- */

#define AM_COVER_MAX (10U * 1024U * 1024U)

static bool am_img_mime(const uint8_t *d, size_t n, char mime[24]) {
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) { snprintf(mime, 24, "image/jpeg"); return true; }
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) { snprintf(mime, 24, "image/png"); return true; }
    if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) { snprintf(mime, 24, "image/webp"); return true; }
    return false;
}

static bool am_take_image(const uint8_t *d, size_t n, uint8_t **out, size_t *olen, char mime[24]) {
    if (n < 16 || n > AM_COVER_MAX || !am_img_mime(d, n, mime)) return false;
    uint8_t *b = malloc(n);
    if (!b) return false;
    memcpy(b, d, n);
    *out = b;
    *olen = n;
    return true;
}

static bool am_cover_id3(int fd, off_t fsize, uint8_t **out, size_t *olen, char mime[24]) {
    uint8_t h[10];
    if (fsize < 10 || !am_pread_full(fd, h, 10, 0) || memcmp(h, "ID3", 3) != 0) return false;
    int ver = h[3];
    if (ver < 2 || ver > 4 || ((h[5] & 0x80) && ver < 4)) return false;
    off_t lim = 10 + (off_t)am_synch(h + 6);
    if (lim > fsize) lim = fsize;
    off_t pos = 10;
    if ((h[5] & 0x40) && ver >= 3) {
        uint8_t eh[4];
        if (!am_pread_full(fd, eh, 4, pos)) return false;
        pos += (ver == 4) ? am_synch(eh) : am_be32(eh) + 4;
    }
    size_t fh = (ver == 2) ? 6 : 10;
    off_t best_pos = -1;
    uint32_t best_sz = 0;
    for (int i = 0; i < 4096 && pos + (off_t)fh <= lim; i++) {
        uint8_t fhb[10];
        if (!am_pread_full(fd, fhb, fh, pos) || fhb[0] == 0) break;
        uint32_t fsz = (ver == 2) ? am_be24(fhb + 3) : ((ver == 4) ? am_synch(fhb + 4) : am_be32(fhb + 4));
        pos += (off_t)fh;
        if (fsz == 0 || (off_t)fsz > lim - pos) break;
        bool is_pic = (ver == 2) ? !memcmp(fhb, "PIC", 3) : !memcmp(fhb, "APIC", 4);
        if (is_pic && fsz > 16 && fsz <= AM_COVER_MAX) {
            /* peek picture type: read header part */
            uint8_t pk[96];
            size_t pl = fsz < sizeof(pk) ? fsz : sizeof(pk);
            if (am_pread_full(fd, pk, pl, pos)) {
                size_t k = 1;
                if (ver == 2) k += 3;
                else { while (k < pl && pk[k]) k++; k++; }
                int ptype = (k < pl) ? pk[k] : 0;
                if (best_pos < 0 || ptype == 3) { best_pos = pos; best_sz = fsz; }
                if (ptype == 3) break;
            }
        }
        pos += (off_t)fsz;
    }
    if (best_pos < 0) return false;
    uint8_t *fb = malloc(best_sz);
    if (!fb) return false;
    bool ok = false;
    if (am_pread_full(fd, fb, best_sz, best_pos)) {
        uint8_t enc = fb[0];
        size_t k = 1;
        if (ver == 2) k += 3;
        else { while (k < best_sz && fb[k]) k++; k++; }
        k++; /* picture type */
        if (enc == 1 || enc == 2) {
            while (k + 1 < best_sz && !(fb[k] == 0 && fb[k + 1] == 0)) k += 2;
            k += 2;
        } else {
            while (k < best_sz && fb[k]) k++;
            k++;
        }
        if (k < best_sz) ok = am_take_image(fb + k, best_sz - k, out, olen, mime);
        /* Some taggers write a misaligned description: search for an image signature nearby */
        if (!ok) {
            for (size_t s = 1; s + 16 < best_sz && s < 512 && !ok; s++)
                if (am_img_mime(fb + s, best_sz - s, mime)) ok = am_take_image(fb + s, best_sz - s, out, olen, mime);
        }
    }
    free(fb);
    return ok;
}

static bool am_mp4_find_covr(const uint8_t *b, size_t len, int depth, uint8_t **out, size_t *olen, char mime[24]) {
    if (depth > 8) return false;
    size_t pos = 0;
    while (len - pos >= 8) {
        uint64_t asz = am_be32(b + pos);
        size_t hdr = 8;
        if (asz == 1 && len - pos >= 16) { asz = am_be64(b + pos + 8); hdr = 16; }
        if (asz < hdr || asz > len - pos) break;
        const uint8_t *tp = b + pos + 4, *body = b + pos + hdr;
        size_t blen = (size_t)asz - hdr;
        if (!memcmp(tp, "moov", 4) || !memcmp(tp, "udta", 4) || !memcmp(tp, "ilst", 4)) {
            if (am_mp4_find_covr(body, blen, depth + 1, out, olen, mime)) return true;
        } else if (!memcmp(tp, "meta", 4) && blen > 4) {
            size_t skip = (blen >= 12 && !memcmp(body + 8, "hdlr", 4)) ? 4 : ((blen >= 8 && !memcmp(body + 4, "hdlr", 4)) ? 0 : 4);
            if (am_mp4_find_covr(body + skip, blen - skip, depth + 1, out, olen, mime)) return true;
        } else if (!memcmp(tp, "covr", 4)) {
            size_t dp = 0;
            while (blen - dp >= 16) {
                uint32_t dsz = am_be32(body + dp);
                if (dsz < 16 || dsz > blen - dp) break;
                if (!memcmp(body + dp + 4, "data", 4) && am_take_image(body + dp + 16, dsz - 16, out, olen, mime)) return true;
                dp += dsz;
            }
        }
        pos += (size_t)asz;
    }
    return false;
}

static bool am_cover_mp4(int fd, off_t fsize, uint8_t **out, size_t *olen, char mime[24]) {
    off_t off = 0;
    for (int i = 0; i < 64 && off + 8 <= fsize; i++) {
        uint8_t ah[16];
        if (!am_pread_full(fd, ah, 8, off)) break;
        uint64_t asz = am_be32(ah);
        if (asz == 1) { if (!am_pread_full(fd, ah + 8, 8, off + 8)) break; asz = am_be64(ah + 8); }
        else if (asz == 0) asz = (uint64_t)(fsize - off);
        if (asz < 8 || asz > (uint64_t)(fsize - off)) break;
        if (!memcmp(ah + 4, "moov", 4)) {
            bool ok = false;
            if (asz <= 24ULL * 1024 * 1024) {
                uint8_t *mb = malloc((size_t)asz);
                if (mb && am_pread_full(fd, mb, (size_t)asz, off)) ok = am_mp4_find_covr(mb, (size_t)asz, 0, out, olen, mime);
                free(mb);
            }
            return ok;
        }
        off += (off_t)asz;
    }
    return false;
}

static bool am_cover_flac(int fd, off_t fsize, uint8_t **out, size_t *olen, char mime[24]) {
    off_t pos = 4;
    for (int blk = 0; blk < 128 && pos + 4 <= fsize; blk++) {
        uint8_t bh[4];
        if (!am_pread_full(fd, bh, 4, pos)) break;
        bool last = bh[0] & 0x80;
        uint32_t bl = am_be24(bh + 1);
        pos += 4;
        if ((bh[0] & 0x7F) == 6 && bl > 32 && bl <= AM_COVER_MAX + 65536) {
            uint8_t *pb = malloc(bl);
            bool ok = false;
            if (pb && am_pread_full(fd, pb, bl, pos)) {
                size_t p = 4;
                uint32_t ml = am_be32(pb + p); p += 4;
                if (ml <= bl - p - 4) {
                    p += ml;
                    uint32_t dl = am_be32(pb + p); p += 4;
                    if (bl - p >= 20 && dl <= bl - p - 20) {
                        p += dl + 16;
                        uint32_t il = am_be32(pb + p); p += 4;
                        if (il <= bl - p) ok = am_take_image(pb + p, il, out, olen, mime);
                    }
                }
            }
            free(pb);
            if (ok) return true;
        }
        pos += (off_t)bl;
        if (last) break;
    }
    return false;
}

bool korra_am_extract_cover(const char *path, uint8_t **out, size_t *olen, char mime[24]) {
    *out = NULL;
    *olen = 0;
    mime[0] = '\0';
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = false;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        uint8_t mg[12] = {0};
        (void)am_pread_full(fd, mg, sizeof(mg), 0);
        if (!memcmp(mg, "ID3", 3)) ok = am_cover_id3(fd, st.st_size, out, olen, mime);
        else if (!memcmp(mg + 4, "ftyp", 4)) ok = am_cover_mp4(fd, st.st_size, out, olen, mime);
        else if (!memcmp(mg, "fLaC", 4)) ok = am_cover_flac(fd, st.st_size, out, olen, mime);
    }
    close(fd);
    return ok;
}
