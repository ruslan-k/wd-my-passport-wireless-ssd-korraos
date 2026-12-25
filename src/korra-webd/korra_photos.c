/*
 * KorraOS Native Photos & Zero-Copy Camera RAW Engine
 *   - Supports JPEG, PNG, WebP, GIF, BMP, AVIF, HEIC/HEIF, SVG
 *   - Zero-Copy RAW preview & thumbnail offset extraction (no LibRaw / no CPU demosaic):
 *     Sony .ARW, Nikon .NEF/.NRW, Canon .CR2/.CR3, Fujifilm .RAF,
 *     Adobe/Leica/Phone .DNG, Olympus .ORF, Pentax .PEF, Panasonic .RW2, Samsung .SRW/.SR2
 *   - Full EXIF (camera, lens, ISO, aperture, shutter, focal, date, orientation, GPS)
 *   - SQLite WAL metadata index with O(log N) cursor pagination & Adobe .xmp sidecars
 */

#define _GNU_SOURCE
#include "korra_photos.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef KORRA_SQLITE
#include <sqlite3.h>
#endif

static inline uint16_t rd16(const uint8_t *p, bool le) {
    return le ? (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t rd32(const uint8_t *p, bool le) {
    return le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
              : (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

static inline uint64_t rd64_be(const uint8_t *p) {
    return ((uint64_t)rd32(p, false) << 32) | (uint64_t)rd32(p + 4, false);
}

static bool pread_exact_u64(int fd, void *buf, size_t len, uint64_t off) {
    if (off > (uint64_t)INT64_MAX || (uint64_t)len > (uint64_t)INT64_MAX - off) return false;
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + (uint64_t)done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        done += (size_t)n;
    }
    return true;
}

static size_t pread_some_u64(int fd, void *buf, size_t max_len, uint64_t off) {
    if (off > (uint64_t)INT64_MAX) return 0;
    if ((uint64_t)max_len > (uint64_t)INT64_MAX - off) max_len = (size_t)((uint64_t)INT64_MAX - off);
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < max_len) {
        ssize_t n = pread(fd, p + done, max_len - done, (off_t)(off + (uint64_t)done));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        done += (size_t)n;
    }
    return done;
}

bool korra_photos_classify_ext(const char *filename, char *fmt_out, size_t fsz, bool *is_raw_out) {
    if (!filename) return false;
    const char *dot = strrchr(filename, '.');
    if (!dot || !dot[1]) return false;
    char ext[16];
    size_t el = 0;
    for (const char *p = dot + 1; *p && el + 1 < sizeof(ext); p++) {
        ext[el++] = (char)tolower((unsigned char)*p);
    }
    ext[el] = '\0';

    static const char *const web_exts[] = {
        "jpg", "jpeg", "png", "webp", "gif", "bmp", "avif", "heic", "heif", "svg", NULL
    };
    static const char *const raw_exts[] = {
        "arw", "nef", "nrw", "cr2", "cr3", "raf", "dng", "orf", "pef", "rw2", "srw", "sr2", NULL
    };

    for (int i = 0; web_exts[i]; i++) {
        if (strcmp(ext, web_exts[i]) == 0) {
            if (fmt_out && fsz > 0) snprintf(fmt_out, fsz, "%s", strcmp(ext, "jpeg") == 0 ? "jpg" : ext);
            if (is_raw_out) *is_raw_out = false;
            return true;
        }
    }
    for (int i = 0; raw_exts[i]; i++) {
        if (strcmp(ext, raw_exts[i]) == 0) {
            if (fmt_out && fsz > 0) snprintf(fmt_out, fsz, "%s", ext);
            if (is_raw_out) *is_raw_out = true;
            return true;
        }
    }
    return false;
}

/* ---- EXIF String & Date Helpers ---- */

static void trim_ascii_clean(const char *src, size_t n, char *dst, size_t dsz) {
    if (!dst || dsz == 0) return;
    size_t s = 0;
    while (s < n && (src[s] == ' ' || src[s] == '\t' || src[s] == '\r' || src[s] == '\n' || src[s] == '\0')) s++;
    size_t e = n;
    while (e > s && (src[e - 1] == ' ' || src[e - 1] == '\t' || src[e - 1] == '\r' || src[e - 1] == '\n' || src[e - 1] == '\0')) e--;
    size_t j = 0;
    for (size_t i = s; i < e && j + 1 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\0') break;
        dst[j++] = (c >= 32 && c != 127) ? (char)c : ' ';
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

/* Parse EXIF "YYYY:MM:DD HH:MM:SS" into Unix epoch (UTC approximation) */
static int64_t parse_exif_datetime(const char *s) {
    if (!s || strlen(s) < 19) return 0;
    int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0;
    if (sscanf(s, "%4d:%2d:%2d %2d:%2d:%2d", &Y, &M, &D, &h, &m, &sec) != 6 &&
        sscanf(s, "%4d-%2d-%2d %2d:%2d:%2d", &Y, &M, &D, &h, &m, &sec) != 6) {
        return 0;
    }
    if (Y < 1970 || Y > 2100 || M < 1 || M > 12 || D < 1 || D > 31 ||
        h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 60) {
        return 0;
    }
    struct tm tm_v;
    memset(&tm_v, 0, sizeof(tm_v));
    tm_v.tm_year = Y - 1900;
    tm_v.tm_mon  = M - 1;
    tm_v.tm_mday = D;
    tm_v.tm_hour = h;
    tm_v.tm_min  = m;
    tm_v.tm_sec  = sec;
    time_t ep = timegm(&tm_v);
    return (ep > 0) ? (int64_t)ep : 0;
}

static void merge_make_model(const char *make, const char *model, char *out, size_t osz) {
    if (!out || osz == 0) return;
    if (!make[0]) { snprintf(out, osz, "%s", model); return; }
    if (!model[0]) { snprintf(out, osz, "%s", make); return; }
    /* Avoid "Canon Canon EOS R5" or "SONY SONY ILCE-7M4" */
    size_t ml = strlen(make);
    if (strncasecmp(model, make, ml) == 0) {
        snprintf(out, osz, "%s", model);
        return;
    }
    /* First token of make (e.g. "NIKON" in "NIKON CORPORATION") already inside model */
    const char *sp = strchr(make, ' ');
    size_t tok = sp ? (size_t)(sp - make) : ml;
    if (tok >= 3 && strncasecmp(model, make, tok) == 0) {
        snprintf(out, osz, "%s", model);
        return;
    }
    snprintf(out, osz, "%.32s %.60s", make, model);
}

/* ---- JPEG Baseline/Progressive Validator (Rejects SOF3 Lossless RAW!) ---- */

static bool inspect_jpeg_sof_buf(const uint8_t *buf, size_t len, uint32_t *w_out, uint32_t *h_out, bool *is_displayable) {
    if (is_displayable) *is_displayable = false;
    if (len < 4 || buf[0] != 0xFF || buf[1] != 0xD8) return false;
    size_t pos = 2;
    while (pos < len && len - pos >= 2) {
        if (buf[pos] != 0xFF) return false;
        while (pos < len && buf[pos] == 0xFF) pos++;
        if (pos >= len) break;
        uint8_t m = buf[pos++];
        if (m == 0xD9 || m == 0xDA) break; /* EOI / SOS */
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
        if (len - pos < 2) break;
        uint16_t seglen = rd16(buf + pos, false);
        if (seglen < 2) return false;
        /* SOF0 (Baseline), SOF1 (Extended Sequential), SOF2 (Progressive) -> displayable! */
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (len - pos >= 7) {
                uint32_t h = rd16(buf + pos + 3, false);
                uint32_t w = rd16(buf + pos + 5, false);
                if (w > 0 && h > 0) {
                    if (w_out) *w_out = w;
                    if (h_out) *h_out = h;
                    if (is_displayable) *is_displayable = true;
                    return true;
                }
            }
            return false;
        }
        /* SOF3 / SOF7 / SOF11 / SOF15 = Lossless JPEG (RAW sensor data in CR2/DNG — NOT displayable!) */
        if (m == 0xC3 || m == 0xC7 || m == 0xCB || m == 0xCF) {
            if (is_displayable) *is_displayable = false;
            return true;
        }
        if ((size_t)seglen > len - pos) break;
        pos += seglen;
    }
    return false;
}

static void register_jpeg_candidate(int fd, uint64_t fsize, uint64_t off, uint64_t len, korra_photo_meta_t *out) {
    if (len < 512 || off > fsize || len > fsize - off) return;
    /* Sanity cap: single embedded preview <= 64 MiB */
    if (len > 64ULL * 1024ULL * 1024ULL) return;

    uint8_t probe[32768];
    size_t want = (len < sizeof(probe)) ? (size_t)len : sizeof(probe);
    size_t got = pread_some_u64(fd, probe, want, off);
    if (got < 16 || probe[0] != 0xFF || probe[1] != 0xD8) return;

    uint32_t pw = 0, ph = 0;
    bool disp = false;
    bool found_sof = inspect_jpeg_sof_buf(probe, got, &pw, &ph, &disp);
    /* Reject Lossless JPEG (SOF3) explicitly! */
    if (found_sof && !disp) return;
    /* If SOF wasn't within first 32 KiB (e.g. huge APP2 ICC profile), only accept if it starts cleanly with JPEG marker */
    if (!found_sof) {
        if (probe[2] != 0xFF) return;
    }

    /* Update best thumbnail (compact JPEG 1 KiB .. 256 KiB, preferring smallest >= 2 KiB) */
    if (len >= 1024 && len <= 262144) {
        if (out->thumb_len == 0 || (len < out->thumb_len && len >= 2048) || (out->thumb_len < 2048 && len > out->thumb_len)) {
            out->thumb_off = off;
            out->thumb_len = len;
        }
    }

    /* Update best large preview (largest displayable JPEG) */
    if (len > out->prev_len) {
        out->prev_off = off;
        out->prev_len = len;
        if (out->is_raw && pw > 0 && ph > 0 && (out->width == 0 || pw > out->width)) {
            out->width = pw;
            out->height = ph;
        }
    }
}

/* ---- Bounded TIFF / EXIF / RAW IFD Parser ---- */

typedef struct {
    int      fd;
    uint64_t fsize;
    uint64_t tiff_base; /* File offset where TIFF header ("II"/"MM") starts */
    uint64_t tiff_max;  /* Max byte span available from tiff_base */
    bool     le;
    bool     allow_raw_candidates;
    char     make[48];
    char     model[64];
    int64_t  dt_orig;
    int64_t  dt_create;
    int64_t  dt_modify;
    char     gps_lat_ref;
    char     gps_lon_ref;
    bool     has_lat;
    bool     has_lon;
    double   gps_lat;
    double   gps_lon;
    uint64_t visited[32];
    int      visited_cnt;
    korra_photo_meta_t *out;
} tiff_ctx_t;

static bool tiff_read_val_bytes(tiff_ctx_t *ctx, const uint8_t *ent, uint32_t total_bytes, uint8_t *dst) {
    if (total_bytes <= 4) {
        memcpy(dst, ent + 8, total_bytes);
        return true;
    }
    uint32_t rel = rd32(ent + 8, ctx->le);
    if ((uint64_t)rel > ctx->tiff_max || (uint64_t)total_bytes > ctx->tiff_max - (uint64_t)rel) return false;
    uint64_t abs_off = ctx->tiff_base + (uint64_t)rel;
    if (abs_off > ctx->fsize || (uint64_t)total_bytes > ctx->fsize - abs_off) return false;
    return pread_exact_u64(ctx->fd, dst, total_bytes, abs_off);
}

static bool tiff_read_rational(tiff_ctx_t *ctx, const uint8_t *ent, uint32_t *num, uint32_t *den) {
    uint8_t b[8];
    if (!tiff_read_val_bytes(ctx, ent, 8, b)) return false;
    *num = rd32(b, ctx->le);
    *den = rd32(b + 4, ctx->le);
    return *den != 0;
}

static uint32_t tiff_inline_u32(const uint8_t *ent, uint16_t typ, bool le) {
    if (typ == 3) return rd16(ent + 8, le);
    if (typ == 1 || typ == 6) return ent[8];
    return rd32(ent + 8, le);
}

static bool tiff_mark_visited(tiff_ctx_t *ctx, uint64_t rel_off) {
    if (ctx->visited_cnt >= 32) return false;
    for (int i = 0; i < ctx->visited_cnt; i++) {
        if (ctx->visited[i] == rel_off) return false;
    }
    ctx->visited[ctx->visited_cnt++] = rel_off;
    return true;
}

static void tiff_parse_gps_ifd(tiff_ctx_t *ctx, uint64_t rel_off) {
    if (!tiff_mark_visited(ctx, rel_off)) return;
    if (rel_off > ctx->tiff_max || ctx->tiff_max - rel_off < 2) return;
    uint64_t abs_off = ctx->tiff_base + rel_off;
    uint8_t cnt_b[2];
    if (!pread_exact_u64(ctx->fd, cnt_b, 2, abs_off)) return;
    uint16_t n = rd16(cnt_b, ctx->le);
    if (n == 0 || n > 64) return;
    size_t elen = (size_t)n * 12U;
    if (elen > ctx->tiff_max - rel_off - 2) return;
    uint8_t *ebuf = malloc(elen);
    if (!ebuf) return;
    if (!pread_exact_u64(ctx->fd, ebuf, elen, abs_off + 2)) { free(ebuf); return; }

    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *ent = ebuf + (size_t)i * 12U;
        uint16_t tag = rd16(ent, ctx->le);
        uint16_t typ = rd16(ent + 2, ctx->le);
        uint32_t cnt = rd32(ent + 4, ctx->le);
        if (tag == 0x0001 && typ == 2 && cnt >= 1) {
            ctx->gps_lat_ref = (char)toupper(ent[8]);
        } else if (tag == 0x0003 && typ == 2 && cnt >= 1) {
            ctx->gps_lon_ref = (char)toupper(ent[8]);
        } else if ((tag == 0x0002 || tag == 0x0004) && (typ == 5 || typ == 10) && cnt == 3) {
            uint8_t dms[24];
            if (tiff_read_val_bytes(ctx, ent, 24, dms)) {
                uint32_t d_n = rd32(dms, ctx->le),      d_d = rd32(dms + 4, ctx->le);
                uint32_t m_n = rd32(dms + 8, ctx->le),  m_d = rd32(dms + 12, ctx->le);
                uint32_t s_n = rd32(dms + 16, ctx->le), s_d = rd32(dms + 20, ctx->le);
                if (d_d && m_d && s_d) {
                    double deg = (double)d_n / (double)d_d
                               + ((double)m_n / (double)m_d) / 60.0
                               + ((double)s_n / (double)s_d) / 3600.0;
                    if (tag == 0x0002 && deg >= 0.0 && deg <= 90.0) {
                        ctx->gps_lat = deg;
                        ctx->has_lat = true;
                    } else if (tag == 0x0004 && deg >= 0.0 && deg <= 180.0) {
                        ctx->gps_lon = deg;
                        ctx->has_lon = true;
                    }
                }
            }
        }
    }
    free(ebuf);
}

static void tiff_parse_ifd(tiff_ctx_t *ctx, uint64_t rel_off, int depth, bool is_exif_ifd) {
    if (depth > 4 || !tiff_mark_visited(ctx, rel_off)) return;
    if (rel_off > ctx->tiff_max || ctx->tiff_max - rel_off < 2) return;
    uint64_t abs_off = ctx->tiff_base + rel_off;
    uint8_t cnt_b[2];
    if (!pread_exact_u64(ctx->fd, cnt_b, 2, abs_off)) return;
    uint16_t n = rd16(cnt_b, ctx->le);
    if (n == 0 || n > 256) return;
    size_t elen = (size_t)n * 12U;
    if (ctx->tiff_max - rel_off - 2 < elen) return;
    uint8_t *ebuf = malloc(elen);
    if (!ebuf) return;
    if (!pread_exact_u64(ctx->fd, ebuf, elen, abs_off + 2)) { free(ebuf); return; }

    uint64_t jpg_off = 0, jpg_len = 0;
    uint64_t strip_off = 0, strip_len = 0;
    uint32_t compression = 0;
    uint32_t exif_ifd = 0, gps_ifd = 0;
    uint32_t subifds[16];
    int subifd_cnt = 0;
    uint32_t ifd_w = 0, ifd_h = 0;

    for (uint16_t i = 0; i < n; i++) {
        const uint8_t *ent = ebuf + (size_t)i * 12U;
        uint16_t tag = rd16(ent, ctx->le);
        uint16_t typ = rd16(ent + 2, ctx->le);
        uint32_t cnt = rd32(ent + 4, ctx->le);

        if (tag == 0x010F && typ == 2 && cnt > 0 && cnt < 128 && !ctx->make[0]) {
            char tmp[128];
            if (tiff_read_val_bytes(ctx, ent, cnt, (uint8_t *)tmp))
                trim_ascii_clean(tmp, cnt, ctx->make, sizeof(ctx->make));
        } else if (tag == 0x0110 && typ == 2 && cnt > 0 && cnt < 128 && !ctx->model[0]) {
            char tmp[128];
            if (tiff_read_val_bytes(ctx, ent, cnt, (uint8_t *)tmp))
                trim_ascii_clean(tmp, cnt, ctx->model, sizeof(ctx->model));
        } else if (tag == 0xA434 && typ == 2 && cnt > 0 && cnt < 128 && !ctx->out->lens[0]) {
            char tmp[128];
            if (tiff_read_val_bytes(ctx, ent, cnt, (uint8_t *)tmp))
                trim_ascii_clean(tmp, cnt, ctx->out->lens, sizeof(ctx->out->lens));
        } else if (tag == 0x0112 && (typ == 3 || typ == 4) && cnt == 1 && ctx->out->orient == 1) {
            uint32_t ori = tiff_inline_u32(ent, typ, ctx->le);
            if (ori >= 1 && ori <= 8) ctx->out->orient = (uint8_t)ori;
        } else if ((tag == 0x9003 || tag == 0x9004 || tag == 0x0132) && typ == 2 && cnt >= 19 && cnt < 48) {
            char dt[48];
            if (tiff_read_val_bytes(ctx, ent, cnt, (uint8_t *)dt)) {
                dt[cnt < sizeof(dt) ? cnt : sizeof(dt) - 1] = '\0';
                int64_t ep = parse_exif_datetime(dt);
                if (ep > 0) {
                    if (tag == 0x9003) ctx->dt_orig = ep;
                    else if (tag == 0x9004) ctx->dt_create = ep;
                    else ctx->dt_modify = ep;
                }
            }
        } else if (tag == 0x8827 && (typ == 3 || typ == 4) && cnt >= 1 && ctx->out->iso == 0) {
            ctx->out->iso = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x829D && typ == 5 && cnt == 1 && ctx->out->f_num_x10 == 0) {
            uint32_t num, den;
            if (tiff_read_rational(ctx, ent, &num, &den))
                ctx->out->f_num_x10 = (uint32_t)(((uint64_t)num * 10ULL + den / 2ULL) / den);
        } else if (tag == 0x829A && typ == 5 && cnt == 1 && ctx->out->expo_us == 0) {
            uint32_t num, den;
            if (tiff_read_rational(ctx, ent, &num, &den)) {
                uint64_t us = ((uint64_t)num * 1000000ULL + den / 2ULL) / den;
                if (us == 0 && num > 0) us = 1;
                if (us > 3600000000ULL) us = 3600000000ULL;
                ctx->out->expo_us = (uint32_t)us;
            }
        } else if (tag == 0x920A && typ == 5 && cnt == 1 && ctx->out->focal_x10 == 0) {
            uint32_t num, den;
            if (tiff_read_rational(ctx, ent, &num, &den))
                ctx->out->focal_x10 = (uint32_t)(((uint64_t)num * 10ULL + den / 2ULL) / den);
        } else if ((tag == 0xA002 || tag == 0x0100) && (typ == 3 || typ == 4) && cnt == 1) {
            ifd_w = tiff_inline_u32(ent, typ, ctx->le);
        } else if ((tag == 0xA003 || tag == 0x0101) && (typ == 3 || typ == 4) && cnt == 1) {
            ifd_h = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x0103 && (typ == 3 || typ == 4) && cnt == 1) {
            compression = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x0201 && (typ == 3 || typ == 4) && cnt == 1) {
            jpg_off = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x0202 && (typ == 3 || typ == 4) && cnt == 1) {
            jpg_len = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x0111 && (typ == 3 || typ == 4) && cnt == 1) {
            strip_off = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x0117 && (typ == 3 || typ == 4) && cnt == 1) {
            strip_len = tiff_inline_u32(ent, typ, ctx->le);
        } else if (tag == 0x002E && typ == 7 && cnt >= 1024 && ctx->allow_raw_candidates) {
            /* Panasonic RW2 JpgFromRaw embedded directly in IFD0 tag 0x002E */
            uint32_t rw_off = rd32(ent + 8, ctx->le);
            if ((uint64_t)rw_off <= ctx->tiff_max && (uint64_t)cnt <= ctx->tiff_max - (uint64_t)rw_off) {
                register_jpeg_candidate(ctx->fd, ctx->fsize, ctx->tiff_base + (uint64_t)rw_off, (uint64_t)cnt, ctx->out);
            }
        } else if (tag == 0x8769 && (typ == 4 || typ == 13) && cnt == 1) {
            exif_ifd = rd32(ent + 8, ctx->le);
        } else if (tag == 0x8825 && (typ == 4 || typ == 13) && cnt == 1) {
            gps_ifd = rd32(ent + 8, ctx->le);
        } else if (tag == 0x014A && (typ == 4 || typ == 13) && cnt >= 1 && ctx->allow_raw_candidates) {
            uint32_t sc = (cnt > 16) ? 16 : cnt;
            uint8_t sb[64];
            if (tiff_read_val_bytes(ctx, ent, sc * 4U, sb)) {
                for (uint32_t k = 0; k < sc && subifd_cnt < 16; k++) {
                    subifds[subifd_cnt++] = rd32(sb + k * 4U, ctx->le);
                }
            }
        } else if (tag == 0x927C && cnt >= 32 && cnt <= 2 * 1024 * 1024 && ctx->allow_raw_candidates &&
                   strcmp(ctx->out->fmt, "orf") == 0) {
            /* Olympus ORF MakerNote -> CameraSettings (0x2020) -> PreviewImageStart/Length (0x0101/0x0102) */
            uint32_t mn_off = rd32(ent + 8, ctx->le);
            if ((uint64_t)mn_off < ctx->tiff_max && ctx->tiff_max - (uint64_t)mn_off >= 24) {
                uint8_t mhdr[16];
                if (pread_exact_u64(ctx->fd, mhdr, sizeof(mhdr), ctx->tiff_base + (uint64_t)mn_off) &&
                    memcmp(mhdr, "OLYMPUS\0II", 10) == 0) {
                    /* Olympus II MakerNote IFD starts at mn_off + 12, offsets relative to mn_off */
                    uint64_t mn_base = ctx->tiff_base + (uint64_t)mn_off;
                    uint8_t mcnt_b[2];
                    if (pread_exact_u64(ctx->fd, mcnt_b, 2, mn_base + 12)) {
                        uint16_t mn = rd16(mcnt_b, true);
                        if (mn > 0 && mn <= 128 && (uint64_t)mn * 12ULL + 14ULL <= cnt) {
                            uint8_t *mb = malloc((size_t)mn * 12U);
                            if (mb) {
                                if (pread_exact_u64(ctx->fd, mb, (size_t)mn * 12U, mn_base + 14)) {
                                    for (uint16_t k = 0; k < mn; k++) {
                                        const uint8_t *me = mb + (size_t)k * 12U;
                                        if (rd16(me, true) == 0x2020) {
                                            uint32_t cs_rel = rd32(me + 8, true);
                                            uint64_t cs_abs = mn_base + (uint64_t)cs_rel;
                                            uint8_t csc_b[2];
                                            if (cs_abs + 2 < ctx->fsize && pread_exact_u64(ctx->fd, csc_b, 2, cs_abs)) {
                                                uint16_t csn = rd16(csc_b, true);
                                                if (csn > 0 && csn <= 128 && cs_abs + 2 + (uint64_t)csn * 12ULL <= ctx->fsize) {
                                                    uint8_t *csb = malloc((size_t)csn * 12U);
                                                    if (csb && pread_exact_u64(ctx->fd, csb, (size_t)csn * 12U, cs_abs + 2)) {
                                                        uint64_t po = 0, pl = 0;
                                                        for (uint16_t j = 0; j < csn; j++) {
                                                            const uint8_t *ce = csb + (size_t)j * 12U;
                                                            uint16_t ct = rd16(ce, true);
                                                            if (ct == 0x0101) po = rd32(ce + 8, true);
                                                            else if (ct == 0x0102) pl = rd32(ce + 8, true);
                                                        }
                                                        if (po > 0 && pl >= 1024) {
                                                            register_jpeg_candidate(ctx->fd, ctx->fsize,
                                                                ctx->tiff_base + po, pl, ctx->out);
                                                        }
                                                    }
                                                    free(csb);
                                                }
                                            }
                                            break;
                                        }
                                    }
                                }
                                free(mb);
                            }
                        }
                    }
                }
            }
        }
    }

    if (ifd_w > 0 && ifd_h > 0 && (is_exif_ifd || ctx->out->width == 0)) {
        if (ifd_w > ctx->out->width) { ctx->out->width = ifd_w; ctx->out->height = ifd_h; }
    }

    /* Evaluate JPEG candidates in this IFD */
    if (jpg_len >= 512 && jpg_off <= ctx->tiff_max && jpg_len <= ctx->tiff_max - jpg_off) {
        register_jpeg_candidate(ctx->fd, ctx->fsize, ctx->tiff_base + jpg_off, jpg_len, ctx->out);
    }
    if (ctx->allow_raw_candidates && (compression == 6 || compression == 7) &&
        strip_len >= 1024 && strip_off <= ctx->tiff_max && strip_len <= ctx->tiff_max - strip_off) {
        register_jpeg_candidate(ctx->fd, ctx->fsize, ctx->tiff_base + strip_off, strip_len, ctx->out);
    }

    /* Read NextIFD pointer */
    uint32_t next_ifd = 0;
    if (!is_exif_ifd && ctx->tiff_max - rel_off - 2 - elen >= 4) {
        uint8_t nb[4];
        if (pread_exact_u64(ctx->fd, nb, 4, abs_off + 2 + elen)) {
            next_ifd = rd32(nb, ctx->le);
        }
    }
    free(ebuf);

    if (exif_ifd > 0) tiff_parse_ifd(ctx, exif_ifd, depth + 1, true);
    if (gps_ifd > 0)  tiff_parse_gps_ifd(ctx, gps_ifd);
    for (int i = 0; i < subifd_cnt; i++) {
        if (subifds[i] > 0) tiff_parse_ifd(ctx, subifds[i], depth + 1, false);
    }
    if (next_ifd > 0 && depth == 0) {
        tiff_parse_ifd(ctx, next_ifd, 0, false);
    }
}

static void tiff_finalize_ctx(tiff_ctx_t *ctx) {
    if (!ctx->out->camera[0] && (ctx->make[0] || ctx->model[0])) {
        merge_make_model(ctx->make, ctx->model, ctx->out->camera, sizeof(ctx->out->camera));
    }
    if (ctx->out->taken_at == 0) {
        if (ctx->dt_orig > 0) ctx->out->taken_at = ctx->dt_orig;
        else if (ctx->dt_create > 0) ctx->out->taken_at = ctx->dt_create;
        else if (ctx->dt_modify > 0) ctx->out->taken_at = ctx->dt_modify;
    }
    if (ctx->has_lat && ctx->has_lon && !ctx->out->has_gps) {
        double lat = ctx->gps_lat * (ctx->gps_lat_ref == 'S' ? -1.0 : 1.0);
        double lon = ctx->gps_lon * (ctx->gps_lon_ref == 'W' ? -1.0 : 1.0);
        if (lat != 0.0 || lon != 0.0) {
            ctx->out->has_gps = true;
            ctx->out->lat_e6 = (int32_t)(lat * 1e6);
            ctx->out->lon_e6 = (int32_t)(lon * 1e6);
        }
    }
}

static bool parse_tiff_at(int fd, uint64_t fsize, uint64_t tiff_base, uint64_t tiff_span,
                          bool allow_raw_candidates, korra_photo_meta_t *out) {
    if (tiff_base > fsize || fsize - tiff_base < 8) return false;
    if (tiff_span > fsize - tiff_base) tiff_span = fsize - tiff_base;
    if (tiff_span < 8) return false;

    uint8_t hdr[8];
    if (!pread_exact_u64(fd, hdr, 8, tiff_base)) return false;
    bool le = (hdr[0] == 'I' && hdr[1] == 'I');
    if (!le && !(hdr[0] == 'M' && hdr[1] == 'M')) return false;
    uint16_t magic = rd16(hdr + 2, le);
    /* Standard TIFF (42), Olympus ORF (0x4F52 / 0x5352), Panasonic RW2 (0x0055) */
    if (magic != 42 && magic != 0x4F52 && magic != 0x5352 && magic != 0x0055) return false;

    uint32_t ifd0 = rd32(hdr + 4, le);
    if (ifd0 < 8 || (uint64_t)ifd0 >= tiff_span) return false;

    tiff_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.fd = fd;
    ctx.fsize = fsize;
    ctx.tiff_base = tiff_base;
    ctx.tiff_max = tiff_span;
    ctx.le = le;
    ctx.allow_raw_candidates = allow_raw_candidates;
    ctx.out = out;

    tiff_parse_ifd(&ctx, ifd0, 0, false);
    tiff_finalize_ctx(&ctx);
    return true;
}

/* ---- JPEG Parser (EXIF + IFD1 Thumb + SOF Dimensions) ---- */

static bool parse_jpeg_at(int fd, uint64_t fsize, uint64_t base_off, uint64_t span,
                          bool extract_thumb, korra_photo_meta_t *out) {
    if (base_off > fsize || span < 4 || span > fsize - base_off) return false;
    size_t read_sz = (span < 131072ULL) ? (size_t)span : 131072U;
    uint8_t *buf = malloc(read_sz);
    if (!buf) return false;
    size_t got = pread_some_u64(fd, buf, read_sz, base_off);
    if (got < 4 || buf[0] != 0xFF || buf[1] != 0xD8) { free(buf); return false; }

    size_t pos = 2;
    while (pos < got && got - pos >= 2) {
        if (buf[pos] != 0xFF) break;
        while (pos < got && buf[pos] == 0xFF) pos++;
        if (pos >= got) break;
        uint8_t m = buf[pos++];
        if (m == 0xD9 || m == 0xDA) break;
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
        if (got - pos < 2) break;
        uint16_t seglen = rd16(buf + pos, false);
        if (seglen < 2 || (size_t)seglen > got - pos) break;

        if (m == 0xE1 && seglen > 16 && memcmp(buf + pos + 2, "Exif\0\0", 6) == 0) {
            uint64_t tiff_off = base_off + (uint64_t)pos + 8ULL;
            uint64_t tiff_len = (uint64_t)seglen - 8ULL;
            /* Allow IFD1 thumbnail extraction when requested */
            korra_photo_meta_t tmp = *out;
            if (!extract_thumb) { tmp.thumb_off = 0; tmp.thumb_len = 0; }
            parse_tiff_at(fd, fsize, tiff_off, tiff_len, false, &tmp);
            /* Copy EXIF fields back; keep original prev_off/prev_len if this was a nested RAW JPEG */
            uint64_t keep_po = out->prev_off, keep_pl = out->prev_len;
            uint64_t keep_to = out->thumb_off, keep_tl = out->thumb_len;
            *out = tmp;
            if (!extract_thumb) {
                out->prev_off = keep_po; out->prev_len = keep_pl;
                out->thumb_off = keep_to; out->thumb_len = keep_tl;
            } else {
                /* For plain JPEG files, thumb_off is IFD1, prev_off stays 0 (serve file directly) */
                out->prev_off = 0; out->prev_len = 0;
            }
        } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (got - pos >= 7) {
                uint32_t h = rd16(buf + pos + 3, false);
                uint32_t w = rd16(buf + pos + 5, false);
                if (w > 0 && h > 0) { out->width = w; out->height = h; }
            }
        }
        pos += seglen;
    }
    free(buf);
    return true;
}

/* ---- Fujifilm .RAF Parser ---- */

static bool parse_raf(int fd, uint64_t fsize, korra_photo_meta_t *out) {
    if (fsize < 0x60) return false;
    uint8_t hdr[0x60];
    if (!pread_exact_u64(fd, hdr, sizeof(hdr), 0)) return false;
    if (memcmp(hdr, "FUJIFILMCCD-RAW ", 16) != 0) return false;
    uint32_t jpg_off = rd32(hdr + 0x54, false);
    uint32_t jpg_len = rd32(hdr + 0x58, false);
    if (jpg_len >= 1024 && (uint64_t)jpg_off <= fsize && (uint64_t)jpg_len <= fsize - (uint64_t)jpg_off) {
        register_jpeg_candidate(fd, fsize, jpg_off, jpg_len, out);
        /* Extract camera, lens, ISO, shutter, GPS & IFD1 thumb from the embedded JPEG's EXIF! */
        uint64_t keep_po = out->prev_off, keep_pl = out->prev_len;
        parse_jpeg_at(fd, fsize, jpg_off, jpg_len, true, out);
        out->prev_off = keep_po;
        out->prev_len = keep_pl;
        return true;
    }
    return false;
}

/* ---- ISO-BMFF Parser for Canon .CR3, HEIC/HEIF, AVIF ---- */

static const uint8_t CR3_UUID_META[16] = {
    0x85, 0xc0, 0xb6, 0x87, 0x82, 0x0f, 0x11, 0xe0, 0x81, 0x11, 0xf4, 0xce, 0x46, 0x2b, 0x6a, 0x48
};
static const uint8_t CR3_UUID_PRVW[16] = {
    0xea, 0xf4, 0x2b, 0x5e, 0x1c, 0x98, 0x4b, 0x88, 0xb9, 0xfb, 0xb7, 0xdc, 0x40, 0x6e, 0x4d, 0x16
};

static bool find_soi_in_box(int fd, uint64_t fsize, uint64_t box_data, uint64_t box_len,
                            uint64_t *jpg_off_out, uint64_t *jpg_len_out) {
    uint8_t probe[64];
    size_t want = (box_len < sizeof(probe)) ? (size_t)box_len : sizeof(probe);
    if (want < 4 || !pread_exact_u64(fd, probe, want, box_data)) return false;
    for (size_t i = 0; i + 2 < want; i++) {
        if (probe[i] == 0xFF && probe[i + 1] == 0xD8 && probe[i + 2] == 0xFF) {
            uint64_t jo = box_data + (uint64_t)i;
            uint64_t jl = box_len - (uint64_t)i;
            if (jo <= fsize && jl <= fsize - jo && jl >= 512) {
                *jpg_off_out = jo;
                *jpg_len_out = jl;
                return true;
            }
        }
    }
    return false;
}

static void walk_isobmff(int fd, uint64_t fsize, uint64_t start, uint64_t end,
                         int depth, bool is_cr3, korra_photo_meta_t *out) {
    if (depth > 6 || start >= end || end > fsize) return;
    uint64_t pos = start;
    int boxes = 0;
    while (pos < end && end - pos >= 8 && boxes++ < 256) {
        uint8_t bh[16];
        if (!pread_exact_u64(fd, bh, 8, pos)) break;
        uint64_t bsz = rd32(bh, false);
        uint64_t hlen = 8;
        if (bsz == 1) {
            if (end - pos < 16 || !pread_exact_u64(fd, bh + 8, 8, pos + 8)) break;
            bsz = rd64_be(bh + 8);
            hlen = 16;
        } else if (bsz == 0) {
            bsz = end - pos;
        }
        if (bsz < hlen || bsz > end - pos) break;

        uint64_t data_off = pos + hlen;
        uint64_t data_len = bsz - hlen;
        uint64_t box_end  = pos + bsz;

        if (memcmp(bh + 4, "moov", 4) == 0 || memcmp(bh + 4, "iprp", 4) == 0 || memcmp(bh + 4, "ipco", 4) == 0) {
            walk_isobmff(fd, fsize, data_off, box_end, depth + 1, is_cr3, out);
        } else if (memcmp(bh + 4, "meta", 4) == 0 && data_len >= 4) {
            /* FullBox: 4-byte version+flags */
            walk_isobmff(fd, fsize, data_off + 4, box_end, depth + 1, is_cr3, out);
        } else if (memcmp(bh + 4, "ispe", 4) == 0 && data_len >= 12) {
            uint8_t ib[12];
            if (pread_exact_u64(fd, ib, 12, data_off)) {
                uint32_t w = rd32(ib + 4, false);
                uint32_t h = rd32(ib + 8, false);
                if (w > out->width && h > 0) { out->width = w; out->height = h; }
            }
        } else if (memcmp(bh + 4, "irot", 4) == 0 && data_len >= 1 && out->orient == 1) {
            uint8_t rot = 0;
            if (pread_exact_u64(fd, &rot, 1, data_off)) {
                rot &= 3;
                if (rot == 1) out->orient = 8;      /* 90 CCW */
                else if (rot == 2) out->orient = 3; /* 180 */
                else if (rot == 3) out->orient = 6; /* 270 CCW = 90 CW */
            }
        } else if (is_cr3 && memcmp(bh + 4, "uuid", 4) == 0 && data_len >= 24) {
            uint8_t u[16];
            if (pread_exact_u64(fd, u, 16, data_off)) {
                if (memcmp(u, CR3_UUID_META, 16) == 0) {
                    walk_isobmff(fd, fsize, data_off + 16, box_end, depth + 1, true, out);
                } else if (memcmp(u, CR3_UUID_PRVW, 16) == 0) {
                    /* CR3 top-level preview UUID has an 8-byte header before child PRVW box, or direct PRVW */
                    walk_isobmff(fd, fsize, data_off + 16, box_end, depth + 1, true, out);
                    if (out->prev_len == 0 && data_len > 24) {
                        walk_isobmff(fd, fsize, data_off + 24, box_end, depth + 1, true, out);
                    }
                }
            }
        } else if (is_cr3 && (memcmp(bh + 4, "CMT1", 4) == 0 || memcmp(bh + 4, "CMT2", 4) == 0 ||
                              memcmp(bh + 4, "CMT4", 4) == 0)) {
            parse_tiff_at(fd, fsize, data_off, data_len, false, out);
        } else if (is_cr3 && (memcmp(bh + 4, "PRVW", 4) == 0 || memcmp(bh + 4, "THMB", 4) == 0)) {
            uint64_t jo = 0, jl = 0;
            if (find_soi_in_box(fd, fsize, data_off, data_len, &jo, &jl)) {
                register_jpeg_candidate(fd, fsize, jo, jl, out);
            }
        }
        pos = box_end;
    }
}

static bool parse_isobmff(int fd, uint64_t fsize, bool is_cr3, korra_photo_meta_t *out) {
    if (fsize < 16) return false;
    uint8_t ftyp[16];
    if (!pread_exact_u64(fd, ftyp, 12, 0)) return false;
    if (memcmp(ftyp + 4, "ftyp", 4) != 0) return false;
    walk_isobmff(fd, fsize, 0, fsize, 0, is_cr3, out);
    return true;
}

/* ---- PNG / WebP / GIF / BMP Header Dimension Parsers ---- */

static void parse_png_hdr(int fd, korra_photo_meta_t *out) {
    uint8_t b[24];
    if (pread_exact_u64(fd, b, 24, 0) &&
        memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(b + 12, "IHDR", 4) == 0) {
        out->width  = rd32(b + 16, false);
        out->height = rd32(b + 20, false);
    }
}

static void parse_webp_hdr(int fd, korra_photo_meta_t *out) {
    uint8_t b[32];
    if (!pread_exact_u64(fd, b, 30, 0)) return;
    if (memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WEBP", 4) != 0) return;
    if (memcmp(b + 12, "VP8X", 4) == 0) {
        out->width  = 1U + ((uint32_t)b[24] | ((uint32_t)b[25] << 8) | ((uint32_t)b[26] << 16));
        out->height = 1U + ((uint32_t)b[27] | ((uint32_t)b[28] << 8) | ((uint32_t)b[29] << 16));
    } else if (memcmp(b + 12, "VP8 ", 4) == 0 && b[23] == 0x9D && b[24] == 0x01 && b[25] == 0x2A) {
        out->width  = rd16(b + 26, true) & 0x3FFFU;
        out->height = rd16(b + 28, true) & 0x3FFFU;
    } else if (memcmp(b + 12, "VP8L", 4) == 0 && b[20] == 0x2F) {
        uint32_t bits = rd32(b + 21, true);
        out->width  = (bits & 0x3FFFU) + 1U;
        out->height = ((bits >> 14) & 0x3FFFU) + 1U;
    }
}

static void parse_gif_hdr(int fd, korra_photo_meta_t *out) {
    uint8_t b[10];
    if (pread_exact_u64(fd, b, 10, 0) &&
        (memcmp(b, "GIF87a", 6) == 0 || memcmp(b, "GIF89a", 6) == 0)) {
        out->width  = rd16(b + 6, true);
        out->height = rd16(b + 8, true);
    }
}

static void parse_bmp_hdr(int fd, korra_photo_meta_t *out) {
    uint8_t b[26];
    if (pread_exact_u64(fd, b, 26, 0) && b[0] == 'B' && b[1] == 'M') {
        int32_t w = (int32_t)rd32(b + 18, true);
        int32_t h = (int32_t)rd32(b + 22, true);
        if (w > 0 && w < 65536) out->width = (uint32_t)w;
        if (h != 0 && h > -65536 && h < 65536) out->height = (uint32_t)(h < 0 ? -h : h);
    }
}

bool korra_photos_probe_file(const char *full_path, const char *filename, korra_photo_meta_t *out) {
    if (!full_path || !filename || !out) return false;
    memset(out, 0, sizeof(*out));
    out->orient = 1;
    if (!korra_photos_classify_ext(filename, out->fmt, sizeof(out->fmt), &out->is_raw)) return false;

    int fd = open(full_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        close(fd);
        return false;
    }
    uint64_t fsize = (uint64_t)st.st_size;

    if (strcmp(out->fmt, "jpg") == 0) {
        parse_jpeg_at(fd, fsize, 0, fsize, true, out);
    } else if (strcmp(out->fmt, "png") == 0) {
        parse_png_hdr(fd, out);
    } else if (strcmp(out->fmt, "webp") == 0) {
        parse_webp_hdr(fd, out);
    } else if (strcmp(out->fmt, "gif") == 0) {
        parse_gif_hdr(fd, out);
    } else if (strcmp(out->fmt, "bmp") == 0) {
        parse_bmp_hdr(fd, out);
    } else if (strcmp(out->fmt, "raf") == 0) {
        parse_raf(fd, fsize, out);
    } else if (strcmp(out->fmt, "cr3") == 0) {
        parse_isobmff(fd, fsize, true, out);
    } else if (strcmp(out->fmt, "heic") == 0 || strcmp(out->fmt, "heif") == 0 || strcmp(out->fmt, "avif") == 0) {
        parse_isobmff(fd, fsize, false, out);
    } else if (out->is_raw) {
        /* TIFF-based RAWs: ARW, NEF, NRW, CR2, DNG, ORF, PEF, RW2, SRW, SR2 */
        parse_tiff_at(fd, fsize, 0, fsize, true, out);
    }

    close(fd);
    if (out->taken_at == 0) out->taken_at = (int64_t)st.st_mtime;
    return true;
}

/* ---- Adobe .xmp Sidecar Reader & Writer + SQLite Index ---- */

#ifdef KORRA_SQLITE

static bool make_xmp_path(const char *photo_path, char *out, size_t osz) {
    const char *dot = strrchr(photo_path, '.');
    const char *sl  = strrchr(photo_path, '/');
    size_t stem_len = (dot && (!sl || dot > sl)) ? (size_t)(dot - photo_path) : strlen(photo_path);
    if (stem_len == 0 || stem_len + 5 >= osz) return false;
    memcpy(out, photo_path, stem_len);
    memcpy(out + stem_len, ".xmp", 5);
    return true;
}

static int read_xmp_rating(const char *photo_path) {
    char xp[1024];
    if (!make_xmp_path(photo_path, xp, sizeof(xp))) return 0;
    int fd = open(xp, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    const char *p = strstr(buf, "xmp:Rating=\"");
    if (!p) p = strstr(buf, "xmp:Rating='");
    if (p) {
        int r = atoi(p + 12);
        if (r >= -1 && r <= 5) return r;
    }
    return 0;
}

static bool write_xmp_rating(const char *photo_path, int rating) {
    if (rating < -1 || rating > 5) return false;
    char xp[1024], tmp[1056];
    if (!make_xmp_path(photo_path, xp, sizeof(xp))) return false;
    snprintf(tmp, sizeof(tmp), "%s.korra.tmp.%ld", xp, (long)getpid());

    struct stat lst;
    if (lstat(xp, &lst) == 0 && !S_ISREG(lst.st_mode)) return false;

    const char *label = (rating < 0) ? " xmp:Label=\"Rejected\"" : "";
    char xml[768];
    int n = snprintf(xml, sizeof(xml),
        "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
        " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
        "  <rdf:Description rdf:about=\"\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmp:Rating=\"%d\"%s/>\n"
        " </rdf:RDF>\n"
        "</x:xmpmeta>\n"
        "<?xpacket end=\"w\"?>\n",
        rating, label);
    if (n <= 0 || (size_t)n >= sizeof(xml)) return false;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0664);
    if (fd < 0) return false;
    ssize_t w = write(fd, xml, (size_t)n);
    bool ok = (w == (ssize_t)n && fsync(fd) == 0);
    if (close(fd) != 0 || !ok || rename(tmp, xp) != 0) {
        unlink(tmp);
        return false;
    }
    chmod(xp, 0664);
    return true;
}

/* ---- JSON String Escaping & Growing Buffer ---- */

static void photo_json_escape(const char *src, char *dst, size_t dsz) {
    if (!dst || dsz == 0) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 2 >= dsz) break;
            dst[j++] = '\\'; dst[j++] = (char)c;
        } else if (c < 0x20) {
            dst[j++] = ' ';
        } else {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

static bool pbuf_fmt(char **buf, size_t *len, size_t *cap, const char *fmt, ...) {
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
        if (ncap > 8U * 1024U * 1024U) return false;
        char *nb = realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
}

/* ---- SQLite Metadata Index ---- */

static bool ensure_parent_dir(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    char *sl = strrchr(tmp, '/');
    if (!sl || sl == tmp) return true;
    *sl = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return (mkdir(tmp, 0755) == 0 || errno == EEXIST);
}

static sqlite3 *photos_open_db(const char *db_path, bool readonly) {
    if (!db_path || !db_path[0]) return NULL;
    if (!readonly) ensure_parent_dir(db_path);
    sqlite3 *db = NULL;
    int flags = readonly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (sqlite3_open_v2(db_path, &db, flags, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 3000);
    if (!readonly) {
        static const char *schema =
            "PRAGMA journal_mode=WAL;"
            "PRAGMA synchronous=NORMAL;"
            "PRAGMA temp_store=MEMORY;"
            "CREATE TABLE IF NOT EXISTS photos ("
            "  id         INTEGER PRIMARY KEY,"
            "  rel_path   TEXT NOT NULL UNIQUE,"
            "  folder     TEXT NOT NULL,"
            "  filename   TEXT NOT NULL,"
            "  mtime      INTEGER NOT NULL,"
            "  size       INTEGER NOT NULL,"
            "  fmt        TEXT NOT NULL,"
            "  is_raw     INTEGER NOT NULL DEFAULT 0,"
            "  width      INTEGER NOT NULL DEFAULT 0,"
            "  height     INTEGER NOT NULL DEFAULT 0,"
            "  orient     INTEGER NOT NULL DEFAULT 1,"
            "  taken_at   INTEGER NOT NULL,"
            "  rating     INTEGER NOT NULL DEFAULT 0,"
            "  thumb_off  INTEGER NOT NULL DEFAULT 0,"
            "  thumb_len  INTEGER NOT NULL DEFAULT 0,"
            "  prev_off   INTEGER NOT NULL DEFAULT 0,"
            "  prev_len   INTEGER NOT NULL DEFAULT 0,"
            "  camera     TEXT NOT NULL DEFAULT '',"
            "  lens       TEXT NOT NULL DEFAULT '',"
            "  iso        INTEGER NOT NULL DEFAULT 0,"
            "  f_num_x10  INTEGER NOT NULL DEFAULT 0,"
            "  expo_us    INTEGER NOT NULL DEFAULT 0,"
            "  focal_x10  INTEGER NOT NULL DEFAULT 0,"
            "  has_gps    INTEGER NOT NULL DEFAULT 0,"
            "  lat_e6     INTEGER NOT NULL DEFAULT 0,"
            "  lon_e6     INTEGER NOT NULL DEFAULT 0,"
            "  scan_gen   INTEGER NOT NULL DEFAULT 0"
            ");"
            "CREATE INDEX IF NOT EXISTS idx_photos_timeline ON photos(taken_at DESC, id DESC);"
            "CREATE INDEX IF NOT EXISTS idx_photos_folder   ON photos(folder, taken_at DESC, id DESC);"
            "CREATE INDEX IF NOT EXISTS idx_photos_rating   ON photos(rating, taken_at DESC, id DESC);"
            "CREATE INDEX IF NOT EXISTS idx_photos_geo      ON photos(has_gps, lat_e6, lon_e6) WHERE has_gps = 1;";
        if (sqlite3_exec(db, schema, NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_close(db);
            return NULL;
        }
    }
    return db;
}

typedef struct {
    int64_t  id;
    int64_t  mtime;
    int64_t  size;
    uint64_t hash;
    size_t   path_off;
    int16_t  rating;
    uint8_t  seen;
} photo_old_rec_t;

typedef struct {
    sqlite3         *db;
    sqlite3_stmt    *st_upsert;
    const char      *data_root;
    size_t           root_len;
    int64_t          gen;
    int              files_seen;
    bool             in_tx;
    bool             tx_err;
    photo_old_rec_t *old_recs;
    size_t           old_len;
    char            *old_paths;
    int32_t         *old_htab;
    size_t           old_hcap;
} scan_ctx_t;

static uint64_t photo_fnv1a(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 1099511628211ULL; }
    return h;
}

static photo_old_rec_t *photo_old_lookup(scan_ctx_t *sc, const char *rel) {
    if (!sc->old_htab || sc->old_len == 0) return NULL;
    uint64_t h = photo_fnv1a(rel);
    size_t mask = sc->old_hcap - 1;
    size_t slot = (size_t)(h & mask);
    while (sc->old_htab[slot] >= 0) {
        photo_old_rec_t *r = &sc->old_recs[sc->old_htab[slot]];
        if (r->hash == h && strcmp(sc->old_paths + r->path_off, rel) == 0) return r;
        slot = (slot + 1) & mask;
    }
    return NULL;
}

static bool photo_ensure_tx(scan_ctx_t *sc) {
    if (sc->tx_err) return false;
    if (sc->in_tx) return true;
    if (sqlite3_exec(sc->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        sc->tx_err = true;
        return false;
    }
    sc->in_tx = true;
    return true;
}

static bool skip_dir_name(const char *name) {
    if (!name || name[0] == '.') return true;
    if (strcasecmp(name, "$RECYCLE.BIN") == 0 ||
        strcasecmp(name, "System Volume Information") == 0 ||
        strcasecmp(name, "@eaDir") == 0) {
        return true;
    }
    return false;
}

static void scan_dir_rec(scan_ctx_t *sc, const char *dir_path, int depth) {
    if (depth > 16 || sc->files_seen >= 250000 || sc->tx_err) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char full[1024];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!skip_dir_name(e->d_name)) scan_dir_rec(sc, full, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_size <= 0) continue;
        if (!korra_photos_classify_ext(e->d_name, NULL, 0, NULL)) continue;
        if (strncmp(full, sc->data_root, sc->root_len) != 0 || full[sc->root_len] != '/') continue;

        const char *rel = full + sc->root_len + 1;
        if (strlen(rel) >= 510) continue;
        sc->files_seen++;

        /* O(1) RAM lookup: 0 SQLite queries and 0 dirty B-tree writes when unchanged! */
        int existing_rating = 0;
        photo_old_rec_t *old = photo_old_lookup(sc, rel);
        if (old) {
            old->seen = 1;
            existing_rating = old->rating;
            if (old->mtime == (int64_t)st.st_mtime && old->size == (int64_t)st.st_size) {
                continue;
            }
        }

        korra_photo_meta_t m;
        if (!korra_photos_probe_file(full, e->d_name, &m)) continue;
        if (!photo_ensure_tx(sc)) break;

        char folder[384] = "";
        const char *sl = strrchr(rel, '/');
        if (sl && sl > rel) {
            size_t fl = (size_t)(sl - rel);
            if (fl >= sizeof(folder)) fl = sizeof(folder) - 1;
            memcpy(folder, rel, fl);
            folder[fl] = '\0';
        }
        int rating = existing_rating;
        if (rating == 0) rating = read_xmp_rating(full);

        sqlite3_reset(sc->st_upsert);
        sqlite3_bind_text(sc->st_upsert, 1, rel, -1, SQLITE_STATIC);
        sqlite3_bind_text(sc->st_upsert, 2, folder, -1, SQLITE_STATIC);
        sqlite3_bind_text(sc->st_upsert, 3, e->d_name, -1, SQLITE_STATIC);
        sqlite3_bind_int64(sc->st_upsert, 4, (int64_t)st.st_mtime);
        sqlite3_bind_int64(sc->st_upsert, 5, (int64_t)st.st_size);
        sqlite3_bind_text(sc->st_upsert, 6, m.fmt, -1, SQLITE_STATIC);
        sqlite3_bind_int(sc->st_upsert, 7, m.is_raw ? 1 : 0);
        sqlite3_bind_int(sc->st_upsert, 8, (int)m.width);
        sqlite3_bind_int(sc->st_upsert, 9, (int)m.height);
        sqlite3_bind_int(sc->st_upsert, 10, (int)m.orient);
        sqlite3_bind_int64(sc->st_upsert, 11, m.taken_at);
        sqlite3_bind_int(sc->st_upsert, 12, rating);
        sqlite3_bind_int64(sc->st_upsert, 13, (int64_t)m.thumb_off);
        sqlite3_bind_int64(sc->st_upsert, 14, (int64_t)m.thumb_len);
        sqlite3_bind_int64(sc->st_upsert, 15, (int64_t)m.prev_off);
        sqlite3_bind_int64(sc->st_upsert, 16, (int64_t)m.prev_len);
        sqlite3_bind_text(sc->st_upsert, 17, m.camera, -1, SQLITE_STATIC);
        sqlite3_bind_text(sc->st_upsert, 18, m.lens, -1, SQLITE_STATIC);
        sqlite3_bind_int(sc->st_upsert, 19, (int)m.iso);
        sqlite3_bind_int(sc->st_upsert, 20, (int)m.f_num_x10);
        sqlite3_bind_int(sc->st_upsert, 21, (int)m.expo_us);
        sqlite3_bind_int(sc->st_upsert, 22, (int)m.focal_x10);
        sqlite3_bind_int(sc->st_upsert, 23, m.has_gps ? 1 : 0);
        sqlite3_bind_int(sc->st_upsert, 24, m.lat_e6);
        sqlite3_bind_int(sc->st_upsert, 25, m.lon_e6);
        sqlite3_bind_int64(sc->st_upsert, 26, sc->gen);
        (void)sqlite3_step(sc->st_upsert);
    }
    closedir(d);
}

bool korra_photos_scan_db(const char *db_path, const char *data_root, const char *roots_csv,
                          korra_photos_stats_t *stats_out) {
    if (!db_path || !data_root || !roots_csv) return false;
    korra_photos_close_cache();
    sqlite3 *db = photos_open_db(db_path, false);
    if (!db) return false;

    char clean_root[512];
    snprintf(clean_root, sizeof(clean_root), "%s", data_root);
    size_t rlen = strlen(clean_root);
    while (rlen > 1 && clean_root[rlen - 1] == '/') clean_root[--rlen] = '\0';

    scan_ctx_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.db = db;
    sc.data_root = clean_root;
    sc.root_len = rlen;
    sc.gen = (int64_t)time(NULL);
    if (sc.gen <= 0) sc.gen = 1;

    /* Preload existing index into RAM once so unchanged rescans write 0 WAL pages to SSD */
    {
        sqlite3_stmt *st_load = NULL;
        size_t rcap = 0, pcap = 0, plen = 0;
        if (sqlite3_prepare_v2(db, "SELECT id, rel_path, mtime, size, rating FROM photos;", -1, &st_load, NULL) == SQLITE_OK) {
            while (sqlite3_step(st_load) == SQLITE_ROW) {
                const char *rp = (const char *)sqlite3_column_text(st_load, 1);
                if (!rp || !rp[0]) continue;
                size_t rl = strlen(rp) + 1;
                if (sc.old_len >= rcap) {
                    size_t nc = rcap ? rcap * 2 : 256;
                    photo_old_rec_t *nr = realloc(sc.old_recs, nc * sizeof(*nr));
                    if (!nr) break;
                    sc.old_recs = nr; rcap = nc;
                }
                if (plen + rl > pcap) {
                    size_t nc = pcap ? pcap * 2 : 16384;
                    while (nc < plen + rl) nc *= 2;
                    char *np = realloc(sc.old_paths, nc);
                    if (!np) break;
                    sc.old_paths = np; pcap = nc;
                }
                memcpy(sc.old_paths + plen, rp, rl);
                photo_old_rec_t *r = &sc.old_recs[sc.old_len++];
                r->id       = sqlite3_column_int64(st_load, 0);
                r->mtime    = sqlite3_column_int64(st_load, 2);
                r->size     = sqlite3_column_int64(st_load, 3);
                r->rating   = (int16_t)sqlite3_column_int(st_load, 4);
                r->hash     = photo_fnv1a(rp);
                r->path_off = plen;
                r->seen     = 0;
                plen += rl;
            }
            sqlite3_finalize(st_load);
        }
        if (sc.old_len > 0) {
            size_t hc = 256;
            while (hc < sc.old_len * 2 + 16) hc *= 2;
            sc.old_htab = malloc(hc * sizeof(int32_t));
            if (sc.old_htab) {
                sc.old_hcap = hc;
                memset(sc.old_htab, 0xFF, hc * sizeof(int32_t));
                for (size_t i = 0; i < sc.old_len; i++) {
                    size_t slot = (size_t)(sc.old_recs[i].hash & (hc - 1));
                    while (sc.old_htab[slot] >= 0) slot = (slot + 1) & (hc - 1);
                    sc.old_htab[slot] = (int32_t)i;
                }
            }
        }
    }

    static const char *sql_upsert =
        "INSERT INTO photos(rel_path,folder,filename,mtime,size,fmt,is_raw,width,height,orient,"
        "taken_at,rating,thumb_off,thumb_len,prev_off,prev_len,camera,lens,iso,f_num_x10,"
        "expo_us,focal_x10,has_gps,lat_e6,lon_e6,scan_gen) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21,?22,?23,?24,?25,?26) "
        "ON CONFLICT(rel_path) DO UPDATE SET "
        "folder=excluded.folder,filename=excluded.filename,mtime=excluded.mtime,size=excluded.size,"
        "fmt=excluded.fmt,is_raw=excluded.is_raw,width=excluded.width,height=excluded.height,"
        "orient=excluded.orient,taken_at=excluded.taken_at,thumb_off=excluded.thumb_off,"
        "thumb_len=excluded.thumb_len,prev_off=excluded.prev_off,prev_len=excluded.prev_len,"
        "camera=excluded.camera,lens=excluded.lens,iso=excluded.iso,f_num_x10=excluded.f_num_x10,"
        "expo_us=excluded.expo_us,focal_x10=excluded.focal_x10,has_gps=excluded.has_gps,"
        "lat_e6=excluded.lat_e6,lon_e6=excluded.lon_e6,scan_gen=excluded.scan_gen;";

    bool ok = (sqlite3_prepare_v2(db, sql_upsert, -1, &sc.st_upsert, NULL) == SQLITE_OK);

    if (ok) {
        char copy[1024];
        snprintf(copy, sizeof(copy), "%s", roots_csv);
        char *save = NULL;
        for (char *tok = strtok_r(copy, ",;\n", &save); tok; tok = strtok_r(NULL, ",;\n", &save)) {
            while (*tok == ' ' || *tok == '\t') tok++;
            size_t tl = strlen(tok);
            while (tl > 0 && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t' || tok[tl - 1] == '/')) tok[--tl] = '\0';
            if (tl == 0 || strstr(tok, "..") != NULL) continue;
            char abs_dir[768];
            if (tok[0] == '/') {
                if (strncmp(tok, clean_root, rlen) != 0 || (tok[rlen] != '/' && tok[rlen] != '\0')) continue;
                snprintf(abs_dir, sizeof(abs_dir), "%s", tok);
            } else {
                snprintf(abs_dir, sizeof(abs_dir), "%s/%s", clean_root, tok);
            }
            struct stat dst;
            if (lstat(abs_dir, &dst) == 0 && S_ISDIR(dst.st_mode)) {
                scan_dir_rec(&sc, abs_dir, 0);
            }
        }

        sqlite3_stmt *st_del = NULL;
        for (size_t i = 0; i < sc.old_len && !sc.tx_err; i++) {
            if (sc.old_recs[i].seen) continue;
            if (!photo_ensure_tx(&sc)) break;
            if (!st_del && sqlite3_prepare_v2(db, "DELETE FROM photos WHERE id=?1;", -1, &st_del, NULL) != SQLITE_OK) {
                sc.tx_err = true;
                break;
            }
            sqlite3_reset(st_del);
            sqlite3_bind_int64(st_del, 1, sc.old_recs[i].id);
            (void)sqlite3_step(st_del);
        }
        if (st_del) sqlite3_finalize(st_del);

        if (sc.tx_err) {
            if (sc.in_tx) (void)sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
            ok = false;
        } else if (sc.in_tx) {
            if (sqlite3_exec(db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
                (void)sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
                ok = false;
            }
        }
    }

    if (sc.st_upsert) sqlite3_finalize(sc.st_upsert);
    free(sc.old_recs);
    free(sc.old_paths);
    free(sc.old_htab);
    sqlite3_close(db);

    if (ok && stats_out) korra_photos_get_stats(db_path, stats_out);
    return ok;
}

bool korra_photos_get_stats(const char *db_path, korra_photos_stats_t *out) {
    memset(out, 0, sizeof(*out));
    sqlite3 *db = photos_open_db(db_path, true);
    if (!db) return false;
    static const char *sql =
        "SELECT COUNT(*), "
        "COALESCE(SUM(is_raw),0), "
        "COALESCE(SUM(has_gps),0), "
        "COALESCE(SUM(CASE WHEN rating > 0 THEN 1 ELSE 0 END),0), "
        "COALESCE(SUM(CASE WHEN rating < 0 THEN 1 ELSE 0 END),0), "
        "COALESCE(SUM(size),0) FROM photos;";
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) {
        out->total          = sqlite3_column_int64(st, 0);
        out->raw_count      = sqlite3_column_int64(st, 1);
        out->gps_count      = sqlite3_column_int64(st, 2);
        out->starred_count  = sqlite3_column_int64(st, 3);
        out->rejected_count = sqlite3_column_int64(st, 4);
        out->total_bytes    = (uint64_t)sqlite3_column_int64(st, 5);
        ok = true;
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return ok;
}

static sqlite3      *s_ro_db = NULL;
static sqlite3_stmt *s_ro_by_id = NULL;
static char          s_ro_path[640] = "";
static ino_t         s_ro_ino = 0;
static time_t        s_ro_last_mono = 0;
static time_t        s_ro_last_stat = 0;

static time_t photos_mono_sec(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) return ts.tv_sec;
    return time(NULL);
}

void korra_photos_close_cache(void) {
    if (s_ro_by_id) { sqlite3_finalize(s_ro_by_id); s_ro_by_id = NULL; }
    if (s_ro_db)    { sqlite3_close(s_ro_db); s_ro_db = NULL; }
    s_ro_path[0] = '\0';
    s_ro_ino = 0;
    s_ro_last_mono = 0;
    s_ro_last_stat = 0;
}

bool korra_photos_reap_idle(int max_idle_sec) {
    if (!s_ro_db) return false;
    if (max_idle_sec <= 0 || photos_mono_sec() - s_ro_last_mono >= (time_t)max_idle_sec) {
        korra_photos_close_cache();
        return true;
    }
    return false;
}

bool korra_photos_get_by_id(const char *db_path, int64_t id, korra_photo_row_t *out) {
    memset(out, 0, sizeof(*out));
    if (id <= 0 || !db_path || !db_path[0]) return false;

    time_t now_s = photos_mono_sec();
    if (s_ro_db && strcmp(s_ro_path, db_path) != 0) {
        korra_photos_close_cache();
    } else if (s_ro_db && now_s - s_ro_last_stat >= 2) {
        struct stat st_chk;
        if (stat(db_path, &st_chk) != 0 || st_chk.st_ino != s_ro_ino) {
            korra_photos_close_cache();
        } else {
            s_ro_last_stat = now_s;
        }
    }

    if (!s_ro_db) {
        struct stat st_init;
        if (stat(db_path, &st_init) != 0) return false;
        s_ro_db = photos_open_db(db_path, true);
        if (!s_ro_db) return false;
        (void)sqlite3_exec(s_ro_db, "PRAGMA cache_size=-512; PRAGMA temp_store=MEMORY;", NULL, NULL, NULL);
        static const char *sql =
            "SELECT id,rel_path,folder,filename,mtime,size,fmt,is_raw,width,height,orient,"
            "taken_at,rating,thumb_off,thumb_len,prev_off,prev_len,camera,lens,iso,f_num_x10,"
            "expo_us,focal_x10,has_gps,lat_e6,lon_e6 FROM photos WHERE id=?1;";
        if (sqlite3_prepare_v2(s_ro_db, sql, -1, &s_ro_by_id, NULL) != SQLITE_OK) {
            korra_photos_close_cache();
            return false;
        }
        snprintf(s_ro_path, sizeof(s_ro_path), "%s", db_path);
        s_ro_ino = st_init.st_ino;
        s_ro_last_stat = now_s;
    }

    s_ro_last_mono = now_s;
    sqlite3_stmt *st = s_ro_by_id;
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    sqlite3_bind_int64(st, 1, id);
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        out->id = sqlite3_column_int64(st, 0);
        const char *s1 = (const char *)sqlite3_column_text(st, 1);
        const char *s2 = (const char *)sqlite3_column_text(st, 2);
        const char *s3 = (const char *)sqlite3_column_text(st, 3);
        const char *s6 = (const char *)sqlite3_column_text(st, 6);
        const char *s17 = (const char *)sqlite3_column_text(st, 17);
        const char *s18 = (const char *)sqlite3_column_text(st, 18);
        snprintf(out->rel_path, sizeof(out->rel_path), "%.511s", s1 ? s1 : "");
        snprintf(out->folder, sizeof(out->folder), "%.383s", s2 ? s2 : "");
        snprintf(out->filename, sizeof(out->filename), "%.255s", s3 ? s3 : "");
        out->mtime = sqlite3_column_int64(st, 4);
        out->size  = (uint64_t)sqlite3_column_int64(st, 5);
        snprintf(out->m.fmt, sizeof(out->m.fmt), "%.11s", s6 ? s6 : "");
        out->m.is_raw    = sqlite3_column_int(st, 7) != 0;
        out->m.width     = (uint32_t)sqlite3_column_int(st, 8);
        out->m.height    = (uint32_t)sqlite3_column_int(st, 9);
        out->m.orient    = (uint8_t)sqlite3_column_int(st, 10);
        out->m.taken_at  = sqlite3_column_int64(st, 11);
        out->rating      = sqlite3_column_int(st, 12);
        out->m.thumb_off = (uint64_t)sqlite3_column_int64(st, 13);
        out->m.thumb_len = (uint64_t)sqlite3_column_int64(st, 14);
        out->m.prev_off  = (uint64_t)sqlite3_column_int64(st, 15);
        out->m.prev_len  = (uint64_t)sqlite3_column_int64(st, 16);
        snprintf(out->m.camera, sizeof(out->m.camera), "%.95s", s17 ? s17 : "");
        snprintf(out->m.lens, sizeof(out->m.lens), "%.95s", s18 ? s18 : "");
        out->m.iso       = (uint32_t)sqlite3_column_int(st, 19);
        out->m.f_num_x10 = (uint32_t)sqlite3_column_int(st, 20);
        out->m.expo_us   = (uint32_t)sqlite3_column_int(st, 21);
        out->m.focal_x10 = (uint32_t)sqlite3_column_int(st, 22);
        out->m.has_gps   = sqlite3_column_int(st, 23) != 0;
        out->m.lat_e6    = sqlite3_column_int(st, 24);
        out->m.lon_e6    = sqlite3_column_int(st, 25);
        ok = true;
    }
    sqlite3_reset(st);
    return ok;
}

char *korra_photos_list_json(const char *db_path, int64_t cursor_ts, int64_t cursor_id,
                             int limit, const char *folder, int raw_only,
                             int rating_filter, const char *camera, const char *query) {
    if (limit <= 0) limit = 120;
    if (limit > 500) limit = 500;

    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    pbuf_fmt(&buf, &len, &cap, "{\"ok\":true,\"items\":[");

    sqlite3 *db = photos_open_db(db_path, true);
    if (!db) {
        pbuf_fmt(&buf, &len, &cap, "],\"has_more\":false,\"next_cursor_ts\":0,\"next_cursor_id\":0}");
        return buf;
    }

    char sql[1024];
    size_t sp = 0;
    sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp,
        "SELECT id,rel_path,folder,filename,mtime,size,fmt,is_raw,width,height,orient,"
        "taken_at,rating,thumb_len,prev_len,camera,lens,iso,f_num_x10,expo_us,focal_x10,"
        "has_gps,lat_e6,lon_e6 FROM photos WHERE 1=1");

    bool use_cursor = (cursor_ts > 0 && cursor_id > 0);
    bool use_folder = (folder && folder[0]);
    bool use_cam    = (camera && camera[0]);
    bool use_q      = (query && query[0]);

    if (use_cursor) sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND (taken_at < ?1 OR (taken_at = ?1 AND id < ?2))");
    if (use_folder) sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND (folder = ?3 OR folder LIKE ?4)");
    if (raw_only)   sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND is_raw = 1");
    if (rating_filter == -1)      sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND rating < 0");
    else if (rating_filter == 99) sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND rating > 0");
    else if (rating_filter >= 1 && rating_filter <= 5) sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND rating >= %d", rating_filter);
    if (use_cam)    sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND camera = ?5");
    if (use_q)      sp += (size_t)snprintf(sql + sp, sizeof(sql) - sp, " AND (filename LIKE ?6 OR folder LIKE ?6 OR camera LIKE ?6 OR lens LIKE ?6)");
    snprintf(sql + sp, sizeof(sql) - sp, " ORDER BY taken_at DESC, id DESC LIMIT %d;", limit + 1);

    sqlite3_stmt *st = NULL;
    int64_t last_ts = 0, last_id = 0;
    bool has_more = false;
    int count = 0;

    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        char folder_like[400] = "", q_like[260] = "";
        if (use_cursor) {
            sqlite3_bind_int64(st, 1, cursor_ts);
            sqlite3_bind_int64(st, 2, cursor_id);
        }
        if (use_folder) {
            snprintf(folder_like, sizeof(folder_like), "%.380s/%%", folder);
            sqlite3_bind_text(st, 3, folder, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 4, folder_like, -1, SQLITE_STATIC);
        }
        if (use_cam) sqlite3_bind_text(st, 5, camera, -1, SQLITE_STATIC);
        if (use_q) {
            snprintf(q_like, sizeof(q_like), "%%%.240s%%", query);
            sqlite3_bind_text(st, 6, q_like, -1, SQLITE_STATIC);
        }

        while (sqlite3_step(st) == SQLITE_ROW) {
            if (count >= limit) { has_more = true; break; }
            int64_t id = sqlite3_column_int64(st, 0);
            int64_t taken = sqlite3_column_int64(st, 11);
            last_id = id;
            last_ts = taken;

            char erel[1040], efol[780], efn[520], ecam[200], elens[200];
            photo_json_escape((const char *)sqlite3_column_text(st, 1), erel, sizeof(erel));
            photo_json_escape((const char *)sqlite3_column_text(st, 2), efol, sizeof(efol));
            photo_json_escape((const char *)sqlite3_column_text(st, 3), efn, sizeof(efn));
            photo_json_escape((const char *)sqlite3_column_text(st, 15), ecam, sizeof(ecam));
            photo_json_escape((const char *)sqlite3_column_text(st, 16), elens, sizeof(elens));
            const char *fmt = (const char *)sqlite3_column_text(st, 6);
            bool has_gps = sqlite3_column_int(st, 21) != 0;

            pbuf_fmt(&buf, &len, &cap,
                "%s{\"id\":%" PRId64 ",\"path\":\"%s\",\"folder\":\"%s\",\"name\":\"%s\","
                "\"mtime\":%" PRId64 ",\"size\":%" PRId64 ",\"fmt\":\"%s\",\"is_raw\":%s,"
                "\"w\":%d,\"h\":%d,\"orient\":%d,\"taken_at\":%" PRId64 ",\"rating\":%d,"
                "\"has_thumb\":%s,\"has_preview\":%s,\"camera\":\"%s\",\"lens\":\"%s\","
                "\"iso\":%d,\"f_num_x10\":%d,\"expo_us\":%d,\"focal_x10\":%d",
                count ? "," : "", id, erel, efol, efn,
                sqlite3_column_int64(st, 4), sqlite3_column_int64(st, 5),
                fmt ? fmt : "", sqlite3_column_int(st, 7) ? "true" : "false",
                sqlite3_column_int(st, 8), sqlite3_column_int(st, 9),
                sqlite3_column_int(st, 10), taken, sqlite3_column_int(st, 12),
                sqlite3_column_int64(st, 13) > 0 ? "true" : "false",
                sqlite3_column_int64(st, 14) > 0 ? "true" : "false",
                ecam, elens,
                sqlite3_column_int(st, 17), sqlite3_column_int(st, 18),
                sqlite3_column_int(st, 19), sqlite3_column_int(st, 20));
            if (has_gps) {
                pbuf_fmt(&buf, &len, &cap, ",\"lat\":%.6f,\"lon\":%.6f}",
                         (double)sqlite3_column_int(st, 22) / 1e6,
                         (double)sqlite3_column_int(st, 23) / 1e6);
            } else {
                pbuf_fmt(&buf, &len, &cap, "}");
            }
            count++;
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);

    pbuf_fmt(&buf, &len, &cap, "],\"has_more\":%s,\"next_cursor_ts\":%" PRId64 ",\"next_cursor_id\":%" PRId64 "}",
             has_more ? "true" : "false", has_more ? last_ts : 0, has_more ? last_id : 0);
    return buf;
}

char *korra_photos_buckets_json(const char *db_path) {
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    pbuf_fmt(&buf, &len, &cap, "{\"ok\":true,\"months\":[");

    sqlite3 *db = photos_open_db(db_path, true);
    if (!db) {
        pbuf_fmt(&buf, &len, &cap, "],\"folders\":[],\"cameras\":[]}");
        return buf;
    }

    sqlite3_stmt *st = NULL;
    int idx = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT strftime('%Y-%m', taken_at, 'unixepoch') AS ym, COUNT(*), MAX(taken_at), MAX(id) "
            "FROM photos GROUP BY ym ORDER BY ym DESC;", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *ym = (const char *)sqlite3_column_text(st, 0);
            if (!ym) continue;
            pbuf_fmt(&buf, &len, &cap, "%s{\"ym\":\"%s\",\"count\":%" PRId64 ",\"max_ts\":%" PRId64 "}",
                     idx++ ? "," : "", ym, sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2));
        }
        sqlite3_finalize(st);
    }

    pbuf_fmt(&buf, &len, &cap, "],\"folders\":[");
    idx = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT folder, COUNT(*), SUM(is_raw), MAX(id), MAX(taken_at) "
            "FROM photos GROUP BY folder ORDER BY MAX(taken_at) DESC;", -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            char ef[780];
            photo_json_escape((const char *)sqlite3_column_text(st, 0), ef, sizeof(ef));
            pbuf_fmt(&buf, &len, &cap,
                     "%s{\"folder\":\"%s\",\"count\":%" PRId64 ",\"raw_count\":%" PRId64 ",\"cover_id\":%" PRId64 ",\"latest\":%" PRId64 "}",
                     idx++ ? "," : "", ef, sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2),
                     sqlite3_column_int64(st, 3), sqlite3_column_int64(st, 4));
        }
        sqlite3_finalize(st);
    }

    pbuf_fmt(&buf, &len, &cap, "],\"cameras\":[");
    idx = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT camera, COUNT(*) FROM photos WHERE camera != '' GROUP BY camera ORDER BY COUNT(*) DESC LIMIT 64;",
            -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            char ec[200];
            photo_json_escape((const char *)sqlite3_column_text(st, 0), ec, sizeof(ec));
            pbuf_fmt(&buf, &len, &cap, "%s{\"camera\":\"%s\",\"count\":%" PRId64 "}",
                     idx++ ? "," : "", ec, sqlite3_column_int64(st, 1));
        }
        sqlite3_finalize(st);
    }

    sqlite3_close(db);
    pbuf_fmt(&buf, &len, &cap, "]}");
    return buf;
}

char *korra_photos_geo_json(const char *db_path, int limit) {
    if (limit <= 0 || limit > 10000) limit = 5000;
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    pbuf_fmt(&buf, &len, &cap, "{\"ok\":true,\"points\":[");

    sqlite3 *db = photos_open_db(db_path, true);
    if (!db) {
        pbuf_fmt(&buf, &len, &cap, "]}");
        return buf;
    }

    sqlite3_stmt *st = NULL;
    int idx = 0;
    char sql[256];
    snprintf(sql, sizeof(sql),
             "SELECT id, lat_e6, lon_e6, taken_at, is_raw, filename FROM photos "
             "WHERE has_gps = 1 ORDER BY taken_at DESC LIMIT %d;", limit);
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            char efn[520];
            photo_json_escape((const char *)sqlite3_column_text(st, 5), efn, sizeof(efn));
            pbuf_fmt(&buf, &len, &cap, "%s[%" PRId64 ",%.6f,%.6f,%" PRId64 ",%d,\"%s\"]",
                     idx++ ? "," : "",
                     sqlite3_column_int64(st, 0),
                     (double)sqlite3_column_int(st, 1) / 1e6,
                     (double)sqlite3_column_int(st, 2) / 1e6,
                     sqlite3_column_int64(st, 3),
                     sqlite3_column_int(st, 4),
                     efn);
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    pbuf_fmt(&buf, &len, &cap, "]}");
    return buf;
}

bool korra_photos_set_rating(const char *db_path, const char *data_root, int64_t id,
                             int rating, bool write_xmp) {
    if (id <= 0 || rating < -1 || rating > 5) return false;
    korra_photo_row_t row;
    if (!korra_photos_get_by_id(db_path, id, &row)) return false;
    korra_photos_close_cache();

    sqlite3 *db = photos_open_db(db_path, false);
    if (!db) return false;
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db, "UPDATE photos SET rating=?1 WHERE id=?2;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, rating);
        sqlite3_bind_int64(st, 2, id);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);

    if (ok && write_xmp && data_root && row.rel_path[0] && strstr(row.rel_path, "..") == NULL) {
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", data_root, row.rel_path);
        (void)write_xmp_rating(full, rating);
    }
    return ok;
}

bool korra_photos_delete_row(const char *db_path, int64_t id) {
    if (id <= 0) return false;
    korra_photos_close_cache();
    sqlite3 *db = photos_open_db(db_path, false);
    if (!db) return false;
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db, "DELETE FROM photos WHERE id=?1;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, id);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return ok;
}

int korra_photos_delete_folder_rows(const char *db_path, const char *folder, bool recursive) {
    if (!folder || !folder[0]) return -1;
    korra_photos_close_cache();
    sqlite3 *db = photos_open_db(db_path, false);
    if (!db) return -1;
    sqlite3_stmt *st = NULL;
    int removed = -1;
    const char *sql = recursive
        ? "DELETE FROM photos WHERE folder=?1 OR (substr(folder, 1, length(?1) + 1) = ?1 || '/');"
        : "DELETE FROM photos WHERE folder=?1;";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, folder, -1, SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_DONE) {
            removed = sqlite3_changes(db);
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return removed;
}

#else /* !KORRA_SQLITE */

bool korra_photos_scan_db(const char *db_path, const char *data_root, const char *roots_csv,
                          korra_photos_stats_t *stats_out) {
    (void)db_path; (void)data_root; (void)roots_csv;
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    return false;
}
bool korra_photos_get_stats(const char *db_path, korra_photos_stats_t *out) {
    (void)db_path; if (out) memset(out, 0, sizeof(*out)); return false;
}
bool korra_photos_get_by_id(const char *db_path, int64_t id, korra_photo_row_t *out) {
    (void)db_path; (void)id; if (out) memset(out, 0, sizeof(*out)); return false;
}
char *korra_photos_list_json(const char *db_path, int64_t cursor_ts, int64_t cursor_id,
                             int limit, const char *folder, int raw_only,
                             int rating_filter, const char *camera, const char *query) {
    (void)db_path; (void)cursor_ts; (void)cursor_id; (void)limit; (void)folder;
    (void)raw_only; (void)rating_filter; (void)camera; (void)query;
    return strdup("{\"ok\":true,\"items\":[],\"has_more\":false,\"next_cursor_ts\":0,\"next_cursor_id\":0}");
}
char *korra_photos_buckets_json(const char *db_path) {
    (void)db_path; return strdup("{\"ok\":true,\"months\":[],\"folders\":[],\"cameras\":[]}");
}
char *korra_photos_geo_json(const char *db_path, int limit) {
    (void)db_path; (void)limit; return strdup("{\"ok\":true,\"points\":[]}");
}
bool korra_photos_set_rating(const char *db_path, const char *data_root, int64_t id,
                             int rating, bool write_xmp) {
    (void)db_path; (void)data_root; (void)id; (void)rating; (void)write_xmp;
    return false;
}
bool korra_photos_delete_row(const char *db_path, int64_t id) {
    (void)db_path; (void)id; return false;
}
int korra_photos_delete_folder_rows(const char *db_path, const char *folder, bool recursive) {
    (void)db_path; (void)folder; (void)recursive; return -1;
}
void korra_photos_close_cache(void) {}
bool korra_photos_reap_idle(int max_idle_sec) { (void)max_idle_sec; return false; }

#endif /* KORRA_SQLITE */
