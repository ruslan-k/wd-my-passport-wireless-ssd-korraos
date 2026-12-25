/*
 * Native OpenZIM v5 / v6 reader for KorraOS (WD My Passport Wireless SSD).
 *
 * Designed for 32-bit ARMv7 (Cortex-A7, 512 MiB RAM) reading 100+ GiB ZIM archives
 * (Wikipedia RU/EN, MDWiki, iFixit, Post-Disaster, ArchWiki) via 64-bit pread():
 *   - Zero mmap pressure (no 32-bit VA exhaustion on >2 GiB files).
 *   - Uncompressed clusters (images, videos, X/listing/titleOrdered/v1) read via
 *     direct O(1) pread() of only the requested blob/slice.
 *   - Compressed clusters (LZMA2/XZ via liblzma, Zstd via libzstd) decoded with
 *     strict memory caps and cached in a bounded 4-slot LRU cache (<= 8 MiB total).
 *   - O(log N) URL binary search on urlPtrPos and O(log N) prefix title search on
 *     X/listing/titleOrdered/v1 (v6.1) or titlePtrPos (v5/v6.0) with ASCII + UTF-8
 *     Cyrillic case folding.
 */

#define _GNU_SOURCE
#include "korra_zim.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef KORRA_ZSTD
#include <zstd.h>
#endif

#ifdef KORRA_LZMA
#include <lzma.h>
#endif

#define ZIM_MAGIC                0x044D495AU
#define ZIM_HEADER_SIZE          80U
#define ZIM_MAX_MIMES            4096U
#define ZIM_MAX_MIME_BYTES       (256U * 1024U)
#define ZIM_MAX_CLUSTER_UNCOMP   (16U * 1024U * 1024U)
#define ZIM_MAX_CLUSTER_COMP     (16U * 1024U * 1024U)
#define ZIM_MAX_BLOB_UNCOMP      (32U * 1024U * 1024U)
#define ZIM_CLUSTER_CACHE_SLOTS  3
#define ZIM_CLUSTER_CACHE_BUDGET (3U * 1024U * 1024U)
#define ZIM_MAX_REDIRECTS        8

typedef struct {
    bool     valid;
    uint32_t cluster_num;
    bool     extended;
    uint8_t *data;
    size_t   len;
    uint64_t lru_tick;
} zim_cluster_slot_t;

struct korra_zim {
    int       fd;
    uint64_t  file_size;
    uint16_t  major_ver;
    uint16_t  minor_ver;
    uint32_t  article_count;
    uint32_t  cluster_count;
    uint64_t  url_ptr_pos;
    uint64_t  title_ptr_pos;
    uint64_t  cluster_ptr_pos;
    uint64_t  mime_list_pos;
    uint32_t  main_page;
    uint32_t  layout_page;
    uint64_t  checksum_pos;

    char    **mimes;
    uint32_t  mime_count;

    /* Title index (either direct file offset into uncompressed X/listing/titleOrdered/v1,
       in-memory copy if compressed & <= 4 MiB, or legacy titlePtrPos) */
    uint32_t  title_count;
    uint64_t  title_file_off;   /* non-zero => read uint32_t[i] via pread */
    uint32_t *title_mem;        /* non-NULL => read title_mem[i] directly */

    zim_cluster_slot_t cache[ZIM_CLUSTER_CACHE_SLOTS];
    uint64_t  lru_clock;
#ifdef KORRA_ZSTD
    ZSTD_DStream *zstd_ds;
#endif
};

typedef struct {
    uint16_t mime_type;
    uint8_t  param_len;
    char     ns;
    uint32_t revision;
    uint32_t cluster_num;
    uint32_t blob_num;
    uint32_t redirect_idx;
    char     url[512];
    char     title[512];
} zim_dirent_t;

static inline uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t rd_le64(const uint8_t *p) {
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

static bool pread_exact(int fd, void *buf, size_t len, uint64_t off, uint64_t file_size) {
    if (off > file_size || len > file_size - off) return false;
    uint8_t *dst = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = pread(fd, dst + got, len - got, (off_t)(off + (uint64_t)got));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += (size_t)n;
    }
    return true;
}

static ssize_t pread_some(int fd, void *buf, size_t maxlen, uint64_t off, uint64_t file_size) {
    if (off >= file_size || maxlen == 0) return 0;
    uint64_t avail = file_size - off;
    size_t want = ((uint64_t)maxlen > avail) ? (size_t)avail : maxlen;
    for (;;) {
        ssize_t n = pread(fd, buf, want, (off_t)off);
        if (n < 0 && errno == EINTR) continue;
        return n;
    }
}

bool korra_zim_parse_header_buf(const uint8_t *buf, size_t len,
                                uint16_t *major_out, uint16_t *minor_out,
                                uint32_t *articles_out, uint32_t *clusters_out) {
    if (!buf || len < ZIM_HEADER_SIZE) return false;
    if (rd_le32(buf) != ZIM_MAGIC) return false;
    uint16_t maj = rd_le16(buf + 4);
    uint16_t min = rd_le16(buf + 6);
    if (maj < 5 || maj > 6) return false;
    uint32_t ac = rd_le32(buf + 24);
    uint32_t cc = rd_le32(buf + 28);
    if (major_out) *major_out = maj;
    if (minor_out) *minor_out = min;
    if (articles_out) *articles_out = ac;
    if (clusters_out) *clusters_out = cc;
    return true;
}

static bool zim_read_u64_table(const korra_zim_t *z, uint64_t table_off,
                               uint32_t count, uint32_t idx, uint64_t *val_out) {
    if (idx >= count) return false;
    uint64_t off = (uint64_t)idx * 8ULL;
    if (table_off > z->file_size || off > z->file_size - table_off) return false;
    uint8_t b[8];
    if (!pread_exact(z->fd, b, 8, table_off + off, z->file_size)) return false;
    *val_out = rd_le64(b);
    return true;
}

static bool zim_read_dirent(const korra_zim_t *z, uint32_t url_idx, zim_dirent_t *de) {
    memset(de, 0, sizeof(*de));
    uint64_t pos = 0;
    if (!zim_read_u64_table(z, z->url_ptr_pos, z->article_count, url_idx, &pos))
        return false;
    if (pos >= z->file_size) return false;

    uint8_t raw[1536];
    ssize_t n = pread_some(z->fd, raw, sizeof(raw), pos, z->file_size);
    if (n < 10) return false;
    size_t rlen = (size_t)n;

    de->mime_type = rd_le16(raw + 0);
    de->param_len = raw[2];
    de->ns        = (char)raw[3];
    de->revision  = rd_le32(raw + 4);

    size_t str_off = 0;
    if (de->mime_type == 0xFFFFU) {
        if (rlen < 13) return false;
        de->redirect_idx = rd_le32(raw + 8);
        str_off = 12;
    } else if (de->mime_type == 0xFFFEU || de->mime_type == 0xFFFDU) {
        str_off = 8;
    } else {
        if (rlen < 17) return false;
        de->cluster_num = rd_le32(raw + 8);
        de->blob_num    = rd_le32(raw + 12);
        str_off = 16;
    }

    const uint8_t *nul1 = memchr(raw + str_off, '\0', rlen - str_off);
    if (!nul1) return false;
    size_t ulen = (size_t)(nul1 - (raw + str_off));
    if (ulen >= sizeof(de->url)) ulen = sizeof(de->url) - 1;
    memcpy(de->url, raw + str_off, ulen);
    de->url[ulen] = '\0';

    size_t t_off = (size_t)(nul1 - raw) + 1;
    if (t_off < rlen) {
        const uint8_t *nul2 = memchr(raw + t_off, '\0', rlen - t_off);
        size_t tlen = nul2 ? (size_t)(nul2 - (raw + t_off)) : (rlen - t_off);
        if (tlen >= sizeof(de->title)) tlen = sizeof(de->title) - 1;
        memcpy(de->title, raw + t_off, tlen);
        de->title[tlen] = '\0';
    }
    if (de->title[0] == '\0') {
        snprintf(de->title, sizeof(de->title), "%s", de->url);
    }
    return true;
}

static bool zim_find_by_ns_url(const korra_zim_t *z, char ns, const char *url,
                               uint32_t *idx_out, zim_dirent_t *de_out) {
    if (!z || !url || z->article_count == 0) return false;
    uint32_t lo = 0, hi = z->article_count;
    unsigned char target_ns = (unsigned char)ns;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        zim_dirent_t cur;
        if (!zim_read_dirent(z, mid, &cur)) return false;
        unsigned char cur_ns = (unsigned char)cur.ns;
        int cmp;
        if (cur_ns < target_ns) cmp = -1;
        else if (cur_ns > target_ns) cmp = 1;
        else cmp = strcmp(cur.url, url);

        if (cmp == 0) {
            if (idx_out) *idx_out = mid;
            if (de_out) *de_out = cur;
            return true;
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

static bool zim_format_canonical_url(const korra_zim_t *z, const zim_dirent_t *de,
                                     char *out, size_t osz) {
    if (!de || !out || osz < 2) return false;
    if (z->major_ver >= 6 && de->ns == 'C') {
        snprintf(out, osz, "%.511s", de->url);
    } else {
        snprintf(out, osz, "%c/%.509s", de->ns, de->url);
    }
    return true;
}

static bool zim_decompress_zstd(korra_zim_t *z, uint64_t comp_off,
                                uint8_t **out_buf, size_t *out_len) {
#ifdef KORRA_ZSTD
    if (!z->zstd_ds) {
        z->zstd_ds = ZSTD_createDStream();
        if (!z->zstd_ds) return false;
    }
    ZSTD_DStream *ds = z->zstd_ds;
    if (ZSTD_isError(ZSTD_initDStream(ds))) {
        return false;
    }
    uint8_t in_chunk[32768];
    size_t cap = 65536;
    size_t len = 0;
    uint8_t *out = malloc(cap);
    if (!out) return false;

    uint64_t pos = comp_off;
    size_t total_in = 0;
    bool ok = false;
    for (;;) {
        ssize_t n = pread_some(z->fd, in_chunk, sizeof(in_chunk), pos, z->file_size);
        if (n <= 0) break;
        pos += (uint64_t)n;
        total_in += (size_t)n;
        if (total_in > ZIM_MAX_CLUSTER_COMP) break;

        ZSTD_inBuffer zin = { in_chunk, (size_t)n, 0 };
        while (zin.pos < zin.size) {
            if (cap - len < 32768) {
                if (cap >= ZIM_MAX_CLUSTER_UNCOMP) goto done;
                size_t ncap = cap * 2;
                if (ncap > ZIM_MAX_CLUSTER_UNCOMP) ncap = ZIM_MAX_CLUSTER_UNCOMP;
                uint8_t *nb = realloc(out, ncap);
                if (!nb) goto done;
                out = nb;
                cap = ncap;
            }
            ZSTD_outBuffer zout = { out + len, cap - len, 0 };
            size_t rc = ZSTD_decompressStream(ds, &zout, &zin);
            if (ZSTD_isError(rc)) goto done;
            len += zout.pos;
            if (rc == 0) {
                ok = true;
                goto done;
            }
        }
    }
done:
    if (!ok) { free(out); return false; }
    *out_buf = out;
    *out_len = len;
    return true;
#else
    (void)z; (void)comp_off; (void)out_buf; (void)out_len;
    return false;
#endif
}

static bool zim_decompress_lzma(const korra_zim_t *z, uint64_t comp_off,
                                uint8_t **out_buf, size_t *out_len) {
#ifdef KORRA_LZMA
    lzma_stream strm = LZMA_STREAM_INIT;
    if (lzma_stream_decoder(&strm, 16U * 1024U * 1024U, 0) != LZMA_OK)
        return false;

    uint8_t in_chunk[32768];
    size_t cap = 65536;
    size_t len = 0;
    uint8_t *out = malloc(cap);
    if (!out) { lzma_end(&strm); return false; }

    uint64_t pos = comp_off;
    size_t total_in = 0;
    bool ok = false;
    for (;;) {
        ssize_t n = pread_some(z->fd, in_chunk, sizeof(in_chunk), pos, z->file_size);
        if (n <= 0) break;
        pos += (uint64_t)n;
        total_in += (size_t)n;
        if (total_in > ZIM_MAX_CLUSTER_COMP) break;

        strm.next_in = in_chunk;
        strm.avail_in = (size_t)n;
        while (strm.avail_in > 0) {
            if (cap - len < 32768) {
                if (cap >= ZIM_MAX_CLUSTER_UNCOMP) goto done;
                size_t ncap = cap * 2;
                if (ncap > ZIM_MAX_CLUSTER_UNCOMP) ncap = ZIM_MAX_CLUSTER_UNCOMP;
                uint8_t *nb = realloc(out, ncap);
                if (!nb) goto done;
                out = nb;
                cap = ncap;
            }
            strm.next_out = out + len;
            strm.avail_out = cap - len;
            lzma_ret rc = lzma_code(&strm, LZMA_RUN);
            len = cap - strm.avail_out;
            if (rc == LZMA_STREAM_END) {
                ok = true;
                goto done;
            }
            if (rc != LZMA_OK) goto done;
        }
    }
done:
    lzma_end(&strm);
    if (!ok) { free(out); return false; }
    *out_buf = out;
    *out_len = len;
    return true;
#else
    (void)z; (void)comp_off; (void)out_buf; (void)out_len;
    return false;
#endif
}

static size_t zim_cache_total_bytes(const korra_zim_t *z) {
    size_t sum = 0;
    for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
        if (z->cache[i].valid) sum += z->cache[i].len;
    }
    return sum;
}

static void zim_cache_evict_one(korra_zim_t *z) {
    int victim = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
        if (z->cache[i].valid && z->cache[i].lru_tick < oldest) {
            oldest = z->cache[i].lru_tick;
            victim = i;
        }
    }
    if (victim >= 0) {
        free(z->cache[victim].data);
        memset(&z->cache[victim], 0, sizeof(z->cache[victim]));
    }
}

static bool zim_extract_blob_from_buf(const uint8_t *buf, size_t len, bool extended,
                                      uint32_t blob_num, uint8_t **out_data, size_t *out_len) {
    size_t osz = extended ? 8U : 4U;
    if (len < osz * 2U) return false;
    uint64_t first_off = extended ? rd_le64(buf) : (uint64_t)rd_le32(buf);
    if (first_off < osz * 2U || first_off > len || (first_off % osz) != 0)
        return false;
    uint64_t num_blobs = (first_off / osz) - 1ULL;
    if ((uint64_t)blob_num >= num_blobs) return false;

    size_t idx_off = (size_t)blob_num * osz;
    uint64_t b_start = extended ? rd_le64(buf + idx_off) : (uint64_t)rd_le32(buf + idx_off);
    uint64_t b_end   = extended ? rd_le64(buf + idx_off + osz) : (uint64_t)rd_le32(buf + idx_off + osz);
    if (b_start < first_off || b_end < b_start || b_end > len) return false;

    size_t blen = (size_t)(b_end - b_start);
    uint8_t *copy = malloc(blen + 1);
    if (!copy) return false;
    if (blen > 0) memcpy(copy, buf + b_start, blen);
    copy[blen] = '\0';
    *out_data = copy;
    *out_len = blen;
    return true;
}

/* Returns exact file offset + byte size if blob lives in an uncompressed cluster;
   otherwise returns false (compressed cluster). */
static bool zim_locate_uncompressed_blob(const korra_zim_t *z, uint32_t cluster_num,
                                         uint32_t blob_num,
                                         uint64_t *file_off_out, uint64_t *blob_len_out) {
    uint64_t cpos = 0;
    if (!zim_read_u64_table(z, z->cluster_ptr_pos, z->cluster_count, cluster_num, &cpos))
        return false;
    uint8_t info = 0;
    if (!pread_exact(z->fd, &info, 1, cpos, z->file_size)) return false;
    uint8_t comp = info & 0x0FU;
    if (comp != 0 && comp != 1) return false;
    bool extended = (info & 0x10U) != 0;
    uint64_t osz = extended ? 8ULL : 4ULL;
    uint64_t data_base = cpos + 1ULL;
    if (data_base >= z->file_size) return false;

    uint8_t first_raw[8];
    if (!pread_exact(z->fd, first_raw, (size_t)osz, data_base, z->file_size))
        return false;
    uint64_t first_off = extended ? rd_le64(first_raw) : (uint64_t)rd_le32(first_raw);
    if (first_off < osz * 2ULL || (first_off % osz) != 0) return false;
    if (first_off > z->file_size - data_base) return false;
    uint64_t num_blobs = (first_off / osz) - 1ULL;
    if ((uint64_t)blob_num >= num_blobs) return false;

    uint8_t pair[16];
    uint64_t pair_off = data_base + (uint64_t)blob_num * osz;
    if (!pread_exact(z->fd, pair, (size_t)(osz * 2ULL), pair_off, z->file_size))
        return false;
    uint64_t b_start = extended ? rd_le64(pair) : (uint64_t)rd_le32(pair);
    uint64_t b_end   = extended ? rd_le64(pair + osz) : (uint64_t)rd_le32(pair + osz);
    if (b_start < first_off || b_end < b_start) return false;
    if (b_end > z->file_size - data_base) return false;

    *file_off_out = data_base + b_start;
    *blob_len_out = b_end - b_start;
    return true;
}

static bool zim_read_blob(korra_zim_t *z, uint32_t cluster_num, uint32_t blob_num,
                          uint8_t **data_out, size_t *len_out) {
    uint64_t cpos = 0;
    if (!zim_read_u64_table(z, z->cluster_ptr_pos, z->cluster_count, cluster_num, &cpos))
        return false;
    uint8_t info = 0;
    if (!pread_exact(z->fd, &info, 1, cpos, z->file_size)) return false;

    uint8_t comp = info & 0x0FU;
    bool extended = (info & 0x10U) != 0;

    if (comp == 0 || comp == 1) {
        uint64_t foff = 0, blen64 = 0;
        if (!zim_locate_uncompressed_blob(z, cluster_num, blob_num, &foff, &blen64))
            return false;
        if (blen64 > ZIM_MAX_BLOB_UNCOMP) return false;
        size_t blen = (size_t)blen64;
        uint8_t *buf = malloc(blen + 1);
        if (!buf) return false;
        if (blen > 0 && !pread_exact(z->fd, buf, blen, foff, z->file_size)) {
            free(buf);
            return false;
        }
        buf[blen] = '\0';
        *data_out = buf;
        *len_out = blen;
        return true;
    }

    /* Check LRU cache for compressed cluster */
    for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
        if (z->cache[i].valid && z->cache[i].cluster_num == cluster_num) {
            z->cache[i].lru_tick = ++z->lru_clock;
            return zim_extract_blob_from_buf(z->cache[i].data, z->cache[i].len,
                                             z->cache[i].extended, blob_num,
                                             data_out, len_out);
        }
    }

    uint8_t *cbuf = NULL;
    size_t clen = 0;
    bool ok = false;
    if (comp == 5) {
        ok = zim_decompress_zstd(z, cpos + 1ULL, &cbuf, &clen);
    } else if (comp == 4) {
        ok = zim_decompress_lzma(z, cpos + 1ULL, &cbuf, &clen);
    }
    if (!ok || !cbuf) return false;

    bool extracted = zim_extract_blob_from_buf(cbuf, clen, extended, blob_num, data_out, len_out);

    /* Store in bounded LRU cache if cluster fits within budget */
    if (extracted && clen <= ZIM_CLUSTER_CACHE_BUDGET) {
        while (zim_cache_total_bytes(z) + clen > ZIM_CLUSTER_CACHE_BUDGET) {
            zim_cache_evict_one(z);
        }
        int slot = -1;
        for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
            if (!z->cache[i].valid) { slot = i; break; }
        }
        if (slot < 0) {
            zim_cache_evict_one(z);
            for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
                if (!z->cache[i].valid) { slot = i; break; }
            }
        }
        if (slot >= 0) {
            z->cache[slot].valid = true;
            z->cache[slot].cluster_num = cluster_num;
            z->cache[slot].extended = extended;
            z->cache[slot].data = cbuf;
            z->cache[slot].len = clen;
            z->cache[slot].lru_tick = ++z->lru_clock;
            return true;
        }
    }

    free(cbuf);
    return extracted;
}

static bool zim_load_mimes(korra_zim_t *z) {
    if (z->mime_list_pos >= z->file_size) return false;
    uint64_t avail = z->file_size - z->mime_list_pos;
    size_t want = (avail > ZIM_MAX_MIME_BYTES) ? ZIM_MAX_MIME_BYTES : (size_t)avail;
    uint8_t *buf = malloc(want + 1);
    if (!buf) return false;
    ssize_t n = pread_some(z->fd, buf, want, z->mime_list_pos, z->file_size);
    if (n <= 0) { free(buf); return false; }
    buf[n] = '\0';

    uint32_t cap = 32;
    z->mimes = calloc(cap, sizeof(char *));
    if (!z->mimes) { free(buf); return false; }

    size_t pos = 0;
    while (pos < (size_t)n && z->mime_count < ZIM_MAX_MIMES) {
        if (buf[pos] == '\0') break;
        const char *s = (const char *)(buf + pos);
        size_t slen = strnlen(s, (size_t)n - pos);
        if (pos + slen >= (size_t)n) break;
        if (z->mime_count >= cap) {
            uint32_t ncap = cap * 2;
            char **nm = realloc(z->mimes, ncap * sizeof(char *));
            if (!nm) break;
            z->mimes = nm;
            cap = ncap;
        }
        z->mimes[z->mime_count] = strndup(s, slen);
        if (!z->mimes[z->mime_count]) break;
        z->mime_count++;
        pos += slen + 1;
    }
    free(buf);
    return true;
}

static void zim_init_title_index(korra_zim_t *z) {
    /* Prefer ZIM v6.1 X/listing/titleOrdered/v1 (content entries sorted by title) */
    zim_dirent_t de;
    if (zim_find_by_ns_url(z, 'X', "listing/titleOrdered/v1", NULL, &de) &&
        de.mime_type < z->mime_count) {
        uint64_t foff = 0, blen64 = 0;
        if (zim_locate_uncompressed_blob(z, de.cluster_num, de.blob_num, &foff, &blen64)) {
            if (blen64 >= 4 && (blen64 % 4ULL) == 0 && (blen64 / 4ULL) <= UINT32_MAX) {
                z->title_file_off = foff;
                z->title_count = (uint32_t)(blen64 / 4ULL);
                return;
            }
        } else {
            /* Compressed listing (small ZIMs): load into memory if <= 4 MiB */
            uint8_t *raw = NULL;
            size_t rlen = 0;
            if (zim_read_blob(z, de.cluster_num, de.blob_num, &raw, &rlen)) {
                if (rlen >= 4 && rlen <= 4U * 1024U * 1024U && (rlen % 4U) == 0) {
                    uint32_t cnt = (uint32_t)(rlen / 4U);
                    uint32_t *arr = malloc((size_t)cnt * sizeof(uint32_t));
                    if (arr) {
                        for (uint32_t i = 0; i < cnt; i++) {
                            arr[i] = rd_le32(raw + (size_t)i * 4U);
                        }
                        z->title_mem = arr;
                        z->title_count = cnt;
                    }
                }
                free(raw);
                if (z->title_count > 0) return;
            }
        }
    }

    /* Fallback to legacy titlePtrPos (ZIM v5 / v6.0) */
    if (z->title_ptr_pos > 0 && z->article_count > 0) {
        uint64_t need = (uint64_t)z->article_count * 4ULL;
        if (z->title_ptr_pos <= z->file_size && need <= z->file_size - z->title_ptr_pos) {
            z->title_file_off = z->title_ptr_pos;
            z->title_count = z->article_count;
        }
    }
}

korra_zim_t *korra_zim_open(const char *path) {
    if (!path || !path[0]) return NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)ZIM_HEADER_SIZE) {
        close(fd);
        return NULL;
    }

    uint8_t hdr[ZIM_HEADER_SIZE];
    if (!pread_exact(fd, hdr, sizeof(hdr), 0, (uint64_t)st.st_size)) {
        close(fd);
        return NULL;
    }
    uint16_t maj = 0, min = 0;
    uint32_t ac = 0, cc = 0;
    if (!korra_zim_parse_header_buf(hdr, sizeof(hdr), &maj, &min, &ac, &cc)) {
        close(fd);
        return NULL;
    }

    korra_zim_t *z = calloc(1, sizeof(*z));
    if (!z) { close(fd); return NULL; }
    z->fd = fd;
    z->file_size = (uint64_t)st.st_size;
    z->major_ver = maj;
    z->minor_ver = min;
    z->article_count = ac;
    z->cluster_count = cc;
    z->url_ptr_pos     = rd_le64(hdr + 32);
    z->title_ptr_pos   = rd_le64(hdr + 40);
    z->cluster_ptr_pos = rd_le64(hdr + 48);
    z->mime_list_pos   = rd_le64(hdr + 56);
    z->main_page       = rd_le32(hdr + 64);
    z->layout_page     = rd_le32(hdr + 68);
    z->checksum_pos    = rd_le64(hdr + 72);

    /* Validate pointer tables fit within file */
    uint64_t url_tbl_sz = (uint64_t)z->article_count * 8ULL;
    uint64_t cls_tbl_sz = (uint64_t)z->cluster_count * 8ULL;
    if (z->url_ptr_pos > z->file_size || url_tbl_sz > z->file_size - z->url_ptr_pos ||
        z->cluster_ptr_pos > z->file_size || cls_tbl_sz > z->file_size - z->cluster_ptr_pos) {
        korra_zim_close(z);
        return NULL;
    }

    if (!zim_load_mimes(z)) {
        korra_zim_close(z);
        return NULL;
    }
    zim_init_title_index(z);
    return z;
}

void korra_zim_close(korra_zim_t *z) {
    if (!z) return;
    for (int i = 0; i < ZIM_CLUSTER_CACHE_SLOTS; i++) {
        free(z->cache[i].data);
    }
    if (z->mimes) {
        for (uint32_t i = 0; i < z->mime_count; i++) free(z->mimes[i]);
        free(z->mimes);
    }
    free(z->title_mem);
#ifdef KORRA_ZSTD
    if (z->zstd_ds) ZSTD_freeDStream(z->zstd_ds);
#endif
    if (z->fd >= 0) close(z->fd);
    free(z);
}

static bool zim_read_meta_str(korra_zim_t *z, const char *name, char *out, size_t osz) {
    out[0] = '\0';
    zim_dirent_t de;
    if (!zim_find_by_ns_url(z, 'M', name, NULL, &de)) return false;
    int hops = 0;
    while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
        if (!zim_read_dirent(z, de.redirect_idx, &de)) return false;
        hops++;
    }
    if (de.mime_type >= z->mime_count) return false;
    uint8_t *buf = NULL;
    size_t blen = 0;
    if (!zim_read_blob(z, de.cluster_num, de.blob_num, &buf, &blen)) return false;
    size_t copy = blen < osz - 1 ? blen : osz - 1;
    memcpy(out, buf, copy);
    out[copy] = '\0';
    free(buf);
    /* Trim trailing whitespace */
    while (copy > 0 && (out[copy - 1] == '\r' || out[copy - 1] == '\n' || out[copy - 1] == ' '))
        out[--copy] = '\0';
    return out[0] != '\0';
}

static void zim_clean_mime(const char *raw, char *out, size_t osz) {
    if (!raw || !raw[0]) {
        snprintf(out, osz, "application/octet-stream");
        return;
    }
    const char *semi = strchr(raw, ';');
    size_t base_len = semi ? (size_t)(semi - raw) : strlen(raw);
    while (base_len > 0 && raw[base_len - 1] == ' ') base_len--;
    if (base_len == 9 && strncasecmp(raw, "text/html", 9) == 0) {
        snprintf(out, osz, "text/html; charset=utf-8");
    } else if (base_len == 8 && strncasecmp(raw, "text/css", 8) == 0) {
        snprintf(out, osz, "text/css; charset=utf-8");
    } else if (base_len == 10 && strncasecmp(raw, "text/plain", 10) == 0) {
        snprintf(out, osz, "text/plain; charset=utf-8");
    } else if (base_len > 0) {
        if (base_len >= osz) base_len = osz - 1;
        memcpy(out, raw, base_len);
        out[base_len] = '\0';
    } else {
        snprintf(out, osz, "application/octet-stream");
    }
}

bool korra_zim_get_icon(korra_zim_t *z, uint8_t **data_out, size_t *len_out,
                        char *mime_out, size_t msz) {
    static const struct { char ns; const char *url; } candidates[] = {
        { 'M', "Illustration_48x48@1" },
        { 'M', "Illustration_96x96@1" },
        { '-', "favicon" },
        { 'I', "favicon.png" },
        { 'C', "favicon.png" },
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        zim_dirent_t de;
        if (!zim_find_by_ns_url(z, candidates[i].ns, candidates[i].url, NULL, &de))
            continue;
        int hops = 0;
        while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
            if (!zim_read_dirent(z, de.redirect_idx, &de)) break;
            hops++;
        }
        if (de.mime_type >= z->mime_count) continue;
        if (zim_read_blob(z, de.cluster_num, de.blob_num, data_out, len_out)) {
            if (mime_out && msz > 0) zim_clean_mime(z->mimes[de.mime_type], mime_out, msz);
            return true;
        }
    }
    return false;
}

bool korra_zim_inspect(korra_zim_t *z, korra_zim_info_t *info) {
    if (!z || !info) return false;
    memset(info, 0, sizeof(*info));
    info->major_ver = z->major_ver;
    info->minor_ver = z->minor_ver;
    info->article_count = z->article_count;
    info->cluster_count = z->cluster_count;
    info->file_size = z->file_size;
    info->has_title_index = (z->title_count > 0);

    (void)zim_read_meta_str(z, "Title", info->title, sizeof(info->title));
    (void)zim_read_meta_str(z, "Description", info->description, sizeof(info->description));
    (void)zim_read_meta_str(z, "Language", info->language, sizeof(info->language));
    (void)zim_read_meta_str(z, "Date", info->date, sizeof(info->date));
    (void)zim_read_meta_str(z, "Creator", info->creator, sizeof(info->creator));
    (void)zim_read_meta_str(z, "Publisher", info->publisher, sizeof(info->publisher));

    /* Resolve main page canonical URL */
    if (z->main_page != 0xFFFFFFFFU && z->main_page < z->article_count) {
        zim_dirent_t de;
        if (zim_read_dirent(z, z->main_page, &de)) {
            int hops = 0;
            while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
                if (!zim_read_dirent(z, de.redirect_idx, &de)) break;
                hops++;
            }
            if (de.mime_type < z->mime_count) {
                zim_format_canonical_url(z, &de, info->main_url, sizeof(info->main_url));
            }
        }
    }
    if (info->main_url[0] == '\0') {
        zim_dirent_t de;
        if (zim_find_by_ns_url(z, 'W', "mainPage", NULL, &de)) {
            int hops = 0;
            while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
                if (!zim_read_dirent(z, de.redirect_idx, &de)) break;
                hops++;
            }
            if (de.mime_type < z->mime_count) {
                zim_format_canonical_url(z, &de, info->main_url, sizeof(info->main_url));
            }
        }
    }

    zim_dirent_t tmp;
    info->has_icon =
        zim_find_by_ns_url(z, 'M', "Illustration_48x48@1", NULL, &tmp) ||
        zim_find_by_ns_url(z, 'M', "Illustration_96x96@1", NULL, &tmp) ||
        zim_find_by_ns_url(z, '-', "favicon", NULL, &tmp);
    return true;
}

int korra_zim_open_pdf(const korra_zim_t *z, const char *path, uint64_t *offset, uint64_t *size) {
    zim_dirent_t de;
    if (!zim_find_by_ns_url(z, 'C', path, NULL, &de) || de.mime_type >= z->mime_count ||
        strcasecmp(z->mimes[de.mime_type], "application/pdf") != 0 ||
        !zim_locate_uncompressed_blob(z, de.cluster_num, de.blob_num, offset, size))
        return -1;
    return fcntl(z->fd, F_DUPFD_CLOEXEC, 0);
}

int korra_zim_get_content(korra_zim_t *z, const char *req_path,
                          bool follow_redirects,
                          uint8_t **data_out, size_t *len_out,
                          char *mime_out, size_t msz,
                          char *redirect_out, size_t rsz) {
    if (!z || !req_path) return 0;
    while (*req_path == '/') req_path++;

    zim_dirent_t de;
    bool found = false;

    if (req_path[0] == '\0') {
        if (z->main_page != 0xFFFFFFFFU && z->main_page < z->article_count) {
            found = zim_read_dirent(z, z->main_page, &de);
        }
        if (!found) {
            found = zim_find_by_ns_url(z, 'W', "mainPage", NULL, &de);
        }
        if (found && !follow_redirects) {
            /* Always resolve empty root request to canonical URL so relative links work */
            int hops = 0;
            while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
                if (!zim_read_dirent(z, de.redirect_idx, &de)) return 0;
                hops++;
            }
            if (de.mime_type >= z->mime_count) return 0;
            if (redirect_out && rsz > 0) {
                zim_format_canonical_url(z, &de, redirect_out, rsz);
            }
            return 2;
        }
    } else {
        /* 1. For ZIM v6, try 'C' namespace directly first */
        if (z->major_ver >= 6) {
            found = zim_find_by_ns_url(z, 'C', req_path, NULL, &de);
        }
        /* 2. Try explicit <ns>/<url> form (e.g. A/Foo, I/img.png, -/style.css, C/Foo, M/Title) */
        if (!found && req_path[0] != '\0' && req_path[1] == '/') {
            found = zim_find_by_ns_url(z, req_path[0], req_path + 2, NULL, &de);
        }
        /* 3. For ZIM v5, try 'A' namespace directly */
        if (!found && z->major_ver < 6) {
            found = zim_find_by_ns_url(z, 'A', req_path, NULL, &de);
        }
    }

    if (!found) return 0;

    if (de.mime_type == 0xFFFFU) {
        int hops = 0;
        while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
            if (!zim_read_dirent(z, de.redirect_idx, &de)) return 0;
            hops++;
        }
        if (de.mime_type >= z->mime_count) return 0;
        if (!follow_redirects) {
            if (redirect_out && rsz > 0) {
                zim_format_canonical_url(z, &de, redirect_out, rsz);
            }
            return 2;
        }
    }

    if (de.mime_type >= z->mime_count) return 0;
    if (!zim_read_blob(z, de.cluster_num, de.blob_num, data_out, len_out))
        return -1;
    if (mime_out && msz > 0) {
        zim_clean_mime(z->mimes[de.mime_type], mime_out, msz);
    }
    return 1;
}

/* ---- UTF-8 ASCII + Cyrillic Case Folding Helpers for Title Search ---- */

static size_t utf8_decode_one(const char *s, uint32_t *cp) {
    unsigned char c0 = (unsigned char)s[0];
    if (c0 == 0) { *cp = 0; return 0; }
    if (c0 < 0x80) { *cp = c0; return 1; }
    if ((c0 & 0xE0) == 0xC0 && s[1]) {
        *cp = ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)((unsigned char)s[1] & 0x3F);
        return 2;
    }
    if ((c0 & 0xF0) == 0xE0 && s[1] && s[2]) {
        *cp = ((uint32_t)(c0 & 0x0F) << 12) |
              ((uint32_t)((unsigned char)s[1] & 0x3F) << 6) |
              (uint32_t)((unsigned char)s[2] & 0x3F);
        return 3;
    }
    if ((c0 & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *cp = ((uint32_t)(c0 & 0x07) << 18) |
              ((uint32_t)((unsigned char)s[1] & 0x3F) << 12) |
              ((uint32_t)((unsigned char)s[2] & 0x3F) << 6) |
              (uint32_t)((unsigned char)s[3] & 0x3F);
        return 4;
    }
    *cp = c0;
    return 1;
}

static uint32_t cp_tolower(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x20; /* Cyrillic А-Я -> а-я */
    if (cp == 0x0401) return 0x0451;                    /* Ё -> ё */
    return cp;
}

static uint32_t cp_toupper(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0x0430 && cp <= 0x044F) return cp - 0x20; /* Cyrillic а-я -> А-Я */
    if (cp == 0x0451) return 0x0401;                    /* ё -> Ё */
    return cp;
}

static size_t utf8_encode_one(uint32_t cp, char *dst) {
    if (cp < 0x80) {
        dst[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (char)(0xF0 | (cp >> 18));
    dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool utf8_starts_with_ci(const char *haystack, const char *prefix) {
    const char *h = haystack, *p = prefix;
    while (*p) {
        if (!*h) return false;
        uint32_t ch = 0, cp = 0;
        size_t nh = utf8_decode_one(h, &ch);
        size_t np = utf8_decode_one(p, &cp);
        if (nh == 0 || np == 0) return false;
        if (cp_tolower(ch) != cp_tolower(cp)) return false;
        h += nh;
        p += np;
    }
    return true;
}

static bool utf8_contains_ci(const char *haystack, const char *needle) {
    if (!needle || !needle[0]) return true;
    const char *h = haystack;
    while (*h) {
        if (utf8_starts_with_ci(h, needle)) return true;
        uint32_t ch = 0;
        size_t nh = utf8_decode_one(h, &ch);
        if (nh == 0) break;
        h += nh;
    }
    return false;
}

static void utf8_capitalize_first(const char *src, char *dst, size_t dsz, bool upper) {
    if (!src || !src[0] || dsz < 2) { if (dst && dsz) dst[0] = '\0'; return; }
    uint32_t cp = 0;
    size_t n = utf8_decode_one(src, &cp);
    uint32_t mapped = upper ? cp_toupper(cp) : cp_tolower(cp);
    char enc[4];
    size_t elen = utf8_encode_one(mapped, enc);
    size_t rest = strlen(src + n);
    if (elen + rest >= dsz) rest = (dsz > elen + 1) ? (dsz - elen - 1) : 0;
    memcpy(dst, enc, elen);
    if (rest > 0) memcpy(dst + elen, src + n, rest);
    dst[elen + rest] = '\0';
}

static bool zim_read_title_url_idx(const korra_zim_t *z, uint32_t tidx, uint32_t *url_idx_out) {
    if (tidx >= z->title_count) return false;
    if (z->title_mem) {
        *url_idx_out = z->title_mem[tidx];
        return true;
    }
    if (z->title_file_off == 0) return false;
    uint8_t b[4];
    uint64_t off = z->title_file_off + (uint64_t)tidx * 4ULL;
    if (!pread_exact(z->fd, b, 4, off, z->file_size)) return false;
    *url_idx_out = rd_le32(b);
    return true;
}

static bool zim_is_content_entry(const korra_zim_t *z, const zim_dirent_t *de) {
    if (z->major_ver >= 6) {
        if (de->ns != 'C') return false;
    } else {
        if (de->ns != 'A') return false;
    }
    if (de->mime_type == 0xFFFEU || de->mime_type == 0xFFFDU) return false;
    if (de->mime_type != 0xFFFFU && de->mime_type < z->mime_count) {
        const char *m = z->mimes[de->mime_type];
        if (strncmp(m, "text/html", 9) != 0 && strncmp(m, "text/plain", 10) != 0)
            return false;
    }
    return true;
}

static int utf8_casecmp(const char *a, const char *b) {
    while (*a && *b) {
        uint32_t ca = 0, cb = 0;
        size_t na = utf8_decode_one(a, &ca);
        size_t nb = utf8_decode_one(b, &cb);
        if (na == 0 || nb == 0) break;
        uint32_t la = cp_tolower(ca), lb = cp_tolower(cb);
        if (la < lb) return -1;
        if (la > lb) return 1;
        a += na;
        b += nb;
    }
    if (*a == '\0' && *b == '\0') return 0;
    return (*a == '\0') ? -1 : 1;
}

static uint32_t zim_title_lower_bound(const korra_zim_t *z, char target_ns, const char *key,
                                      bool use_ns_order, bool case_insensitive) {
    uint32_t lo = 0, hi = z->title_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t uidx = 0;
        zim_dirent_t de;
        if (!zim_read_title_url_idx(z, mid, &uidx) || !zim_read_dirent(z, uidx, &de))
            return lo;
        int cmp;
        if (use_ns_order && (unsigned char)de.ns != (unsigned char)target_ns) {
            cmp = ((unsigned char)de.ns < (unsigned char)target_ns) ? -1 : 1;
        } else {
            cmp = case_insensitive ? utf8_casecmp(de.title, key) : strcmp(de.title, key);
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void zim_collect_prefix_variant(const korra_zim_t *z, const char *variant,
                                       const char *orig_query, bool case_insensitive,
                                       korra_zim_hit_t *out, size_t *cnt, size_t max_hits,
                                       uint32_t *seen_idx, size_t *seen_cnt) {
    if (!variant[0] || *cnt >= max_hits) return;
    bool legacy_ns_order = (z->title_file_off == z->title_ptr_pos && z->title_mem == NULL);
    char target_ns = (z->major_ver >= 6) ? 'C' : 'A';
    uint32_t start = zim_title_lower_bound(z, target_ns, variant, legacy_ns_order, case_insensitive);

    uint32_t scan_limit = start + 128;
    if (scan_limit > z->title_count) scan_limit = z->title_count;

    for (uint32_t i = start; i < scan_limit && *cnt < max_hits; i++) {
        uint32_t uidx = 0;
        zim_dirent_t de;
        if (!zim_read_title_url_idx(z, i, &uidx) || !zim_read_dirent(z, uidx, &de))
            break;
        if (legacy_ns_order && de.ns != target_ns) break;
        if (!utf8_starts_with_ci(de.title, orig_query)) {
            if (i > start + 8) break;
            continue;
        }
        if (!zim_is_content_entry(z, &de)) continue;

        bool dup = false;
        for (size_t s = 0; s < *seen_cnt; s++) {
            if (seen_idx[s] == uidx) { dup = true; break; }
        }
        if (dup) continue;
        if (*seen_cnt < 128) seen_idx[(*seen_cnt)++] = uidx;

        korra_zim_hit_t *h = &out[(*cnt)++];
        memset(h, 0, sizeof(*h));
        zim_format_canonical_url(z, &de, h->url, sizeof(h->url));
        snprintf(h->title, sizeof(h->title), "%.255s", de.title);
        h->ns = de.ns;
    }
}

size_t korra_zim_search(korra_zim_t *z, const char *query,
                        korra_zim_hit_t *out, size_t max_hits) {
    if (!z || !query || !out || max_hits == 0) return 0;
    while (*query == ' ' || *query == '\t') query++;
    if (!query[0]) return 0;
    if (max_hits > 64) max_hits = 64;

    size_t cnt = 0;
    uint32_t seen_idx[128];
    size_t seen_cnt = 0;

    if (z->title_count > 0) {
        char v_up[256], v_lo[256], v_all[256];
        utf8_capitalize_first(query, v_up, sizeof(v_up), true);
        utf8_capitalize_first(query, v_lo, sizeof(v_lo), false);
        size_t qn = strlen(query);
        if (qn >= sizeof(v_all)) qn = sizeof(v_all) - 1;
        for (size_t k = 0; k < qn; k++) {
            unsigned char ch = (unsigned char)query[k];
            v_all[k] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : (char)ch;
        }
        v_all[qn] = '\0';

        /* Monotonic UTF-8 strcmp lower-bounds (exact, UpperFirst, lowerFirst, ALLCAPS),
         * falling back to legacy case-insensitive probe only when 0 hits were found. */
        zim_collect_prefix_variant(z, query, query, false, out, &cnt, max_hits, seen_idx, &seen_cnt);
        if (cnt < max_hits && strcmp(v_up, query) != 0) {
            zim_collect_prefix_variant(z, v_up, query, false, out, &cnt, max_hits, seen_idx, &seen_cnt);
        }
        if (cnt < max_hits && strcmp(v_lo, query) != 0 && strcmp(v_lo, v_up) != 0) {
            zim_collect_prefix_variant(z, v_lo, query, false, out, &cnt, max_hits, seen_idx, &seen_cnt);
        }
        if (cnt < max_hits && qn <= 12 && strcmp(v_all, query) != 0 && strcmp(v_all, v_up) != 0) {
            zim_collect_prefix_variant(z, v_all, query, false, out, &cnt, max_hits, seen_idx, &seen_cnt);
        }
        if (cnt == 0) {
            zim_collect_prefix_variant(z, query, query, true, out, &cnt, max_hits, seen_idx, &seen_cnt);
        }
    }

    /* For smaller ZIMs (<= 10,000 entries), also do a quick substring fallback scan */
    if (cnt < max_hits && z->article_count <= 10000) {
        for (uint32_t i = 0; i < z->article_count && cnt < max_hits; i++) {
            zim_dirent_t de;
            if (!zim_read_dirent(z, i, &de)) continue;
            if (!zim_is_content_entry(z, &de)) continue;
            if (!utf8_contains_ci(de.title, query)) continue;

            bool dup = false;
            for (size_t s = 0; s < seen_cnt; s++) {
                if (seen_idx[s] == i) { dup = true; break; }
            }
            if (dup) continue;
            if (seen_cnt < 128) seen_idx[seen_cnt++] = i;

            korra_zim_hit_t *h = &out[cnt++];
            memset(h, 0, sizeof(*h));
            zim_format_canonical_url(z, &de, h->url, sizeof(h->url));
            snprintf(h->title, sizeof(h->title), "%.255s", de.title);
            h->ns = de.ns;
        }
    }

    return cnt;
}

bool korra_zim_random(korra_zim_t *z, korra_zim_hit_t *out) {
    if (!z || !out) return false;
    uint32_t pool = (z->title_count > 0) ? z->title_count : z->article_count;
    if (pool == 0) return false;

    static uint64_t rng = 0;
    if (rng == 0) rng = ((uint64_t)time(NULL) << 32) ^ (uint64_t)getpid() ^ 0x9E3779B97F4A7C15ULL;

    for (int attempt = 0; attempt < 64; attempt++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint32_t pick = (uint32_t)(rng % (uint64_t)pool);
        uint32_t uidx = pick;
        if (z->title_count > 0) {
            if (!zim_read_title_url_idx(z, pick, &uidx)) continue;
        }
        zim_dirent_t de;
        if (!zim_read_dirent(z, uidx, &de)) continue;
        int hops = 0;
        while (de.mime_type == 0xFFFFU && hops < ZIM_MAX_REDIRECTS) {
            if (!zim_read_dirent(z, de.redirect_idx, &de)) break;
            hops++;
        }
        if (de.mime_type >= z->mime_count) continue;
        if (!zim_is_content_entry(z, &de)) continue;

        /* Skip mwoffliner HTML meta-refresh redirect stubs (e.g. <meta http-equiv="refresh" ...>)
           on the first 48 attempts so Random lands on real articles */
        if (attempt < 48) {
            uint8_t *sample = NULL;
            size_t slen = 0;
            if (zim_read_blob(z, de.cluster_num, de.blob_num, &sample, &slen)) {
                bool is_stub = (slen < 1024 && sample &&
                                (strcasestr((const char *)sample, "http-equiv=\"refresh\"") != NULL ||
                                 strcasestr((const char *)sample, "http-equiv='refresh'") != NULL));
                free(sample);
                if (is_stub) continue;
            }
        }

        memset(out, 0, sizeof(*out));
        zim_format_canonical_url(z, &de, out->url, sizeof(out->url));
        snprintf(out->title, sizeof(out->title), "%.255s", de.title);
        out->ns = de.ns;
        return true;
    }
    return false;
}
