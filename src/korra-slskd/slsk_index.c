#define _GNU_SOURCE
#include "slsk_index.h"
#include "slsk_proto.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define SLSK_IDX_MAGIC   "KSLSKID1"
#define SLSK_VROOT       "@@korra"
#define SLSK_MAX_FILES   500000U

typedef struct __attribute__((packed)) {
    char     magic[8];
    uint32_t version;
    uint32_t dir_count;
    uint32_t file_count;
    uint32_t token_count;
    uint32_t posting_count;
    uint32_t reserved;
    uint64_t total_bytes;
    uint64_t files_off;
    uint64_t tokens_off;
    uint64_t postings_off;
    uint64_t vpath_map_off;
    uint64_t strpool_off;
    uint64_t strpool_size;
} idx_hdr_t;

typedef struct __attribute__((packed)) {
    uint32_t rel_off;
    uint32_t vpath_off;
    uint64_t size;
    uint32_t bitrate;
    uint32_t duration;
    uint32_t sample_rate;
    uint16_t bit_depth;
    uint8_t  vbr;
    uint8_t  pad;
} idx_file_rec_t;

typedef struct __attribute__((packed)) {
    uint64_t hash;
    uint32_t post_off;
    uint32_t post_cnt;
} idx_tok_rec_t;

typedef struct __attribute__((packed)) {
    uint64_t hash;
    uint32_t file_id;
    uint32_t pad;
} idx_vmap_rec_t;

static uint64_t fnv1a_64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static bool write_all_fd(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        off += (size_t)n;
    }
    return true;
}

static bool pread_all(int fd, void *buf, size_t len, uint64_t off) {
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        done += (size_t)n;
    }
    return true;
}

/* ---- Lightweight zero-dependency audio header parser (FLAC / MP3 / WAV) ---- */

typedef struct {
    uint32_t bitrate;
    uint32_t duration;
    uint32_t sample_rate;
    uint16_t bit_depth;
    uint8_t  vbr;
} audio_meta_t;

static void parse_audio_meta(const char *path, uint64_t fsize, audio_meta_t *m) {
    memset(m, 0, sizeof(*m));
    const char *ext = strrchr(path, '.');
    if (!ext) return;

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    uint8_t hdr[4096];
    ssize_t n = read(fd, hdr, sizeof(hdr));
    if (n < 16) { close(fd); return; }

    /* FLAC: "fLaC" + STREAMINFO (34 bytes at offset 8) */
    if (n >= 42 && memcmp(hdr, "fLaC", 4) == 0 && (hdr[4] & 0x7F) == 0) {
        const uint8_t *si = hdr + 8;
        uint32_t sr = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | ((uint32_t)si[12] >> 4);
        uint16_t bps = (uint16_t)((((si[12] & 0x01) << 4) | (si[13] >> 4)) + 1);
        uint64_t samples = (((uint64_t)(si[13] & 0x0F)) << 32) |
                           ((uint64_t)si[14] << 24) | ((uint64_t)si[15] << 16) |
                           ((uint64_t)si[16] << 8)  | (uint64_t)si[17];
        m->sample_rate = sr;
        m->bit_depth = bps;
        if (sr > 0 && samples > 0) {
            m->duration = (uint32_t)(samples / sr);
            if (m->duration > 0)
                m->bitrate = (uint32_t)((fsize * 8ULL) / (m->duration * 1000ULL));
        }
        close(fd);
        return;
    }

    /* WAV: "RIFF"...."WAVE" + "fmt " */
    if (n >= 44 && memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0 &&
        memcmp(hdr + 12, "fmt ", 4) == 0) {
        uint32_t sr = (uint32_t)hdr[24] | ((uint32_t)hdr[25] << 8) | ((uint32_t)hdr[26] << 16) | ((uint32_t)hdr[27] << 24);
        uint32_t br = (uint32_t)hdr[28] | ((uint32_t)hdr[29] << 8) | ((uint32_t)hdr[30] << 16) | ((uint32_t)hdr[31] << 24);
        uint16_t bps = (uint16_t)(hdr[34] | (hdr[35] << 8));
        m->sample_rate = sr;
        m->bit_depth = bps;
        m->bitrate = (br * 8U) / 1000U;
        if (br > 0) m->duration = (uint32_t)(fsize / br);
        close(fd);
        return;
    }

    /* MP3: skip ID3v2 header if present, find first MPEG-1 Layer III frame */
    if (strcasecmp(ext, ".mp3") == 0) {
        off_t pos = 0;
        if (n >= 10 && memcmp(hdr, "ID3", 3) == 0) {
            uint32_t sz = ((uint32_t)(hdr[6] & 0x7F) << 21) |
                          ((uint32_t)(hdr[7] & 0x7F) << 14) |
                          ((uint32_t)(hdr[8] & 0x7F) << 7) |
                          (uint32_t)(hdr[9] & 0x7F);
            pos = (off_t)(10 + sz);
        }
        uint8_t buf[2048];
        ssize_t r = 0;
        if (pos == 0) {
            r = n < (ssize_t)sizeof(buf) ? n : (ssize_t)sizeof(buf);
            memcpy(buf, hdr, (size_t)r);
        } else if (lseek(fd, pos, SEEK_SET) == pos) {
            r = read(fd, buf, sizeof(buf));
        }
        static const uint16_t br_tbl[16] = { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0 };
        static const uint16_t sr_tbl[4]  = { 44100, 48000, 32000, 0 };
        for (ssize_t i = 0; i + 4 < r; i++) {
            if (buf[i] == 0xFF && (buf[i + 1] & 0xE0) == 0xE0) {
                uint8_t ver = (buf[i + 1] >> 3) & 0x03;
                uint8_t lay = (buf[i + 1] >> 1) & 0x03;
                uint8_t bi  = (buf[i + 2] >> 4) & 0x0F;
                uint8_t si  = (buf[i + 2] >> 2) & 0x03;
                if (ver == 3 && lay == 1 && bi > 0 && bi < 15 && si < 3) {
                    m->bitrate = br_tbl[bi];
                    m->sample_rate = sr_tbl[si];
                    /* Check Xing / Info header for VBR frame count */
                    uint8_t ch_mode = (buf[i + 3] >> 6) & 0x03;
                    ssize_t xoff = i + 4 + (ch_mode == 3 ? 17 : 32);
                    if (xoff + 12 <= r && (memcmp(buf + xoff, "Xing", 4) == 0 || memcmp(buf + xoff, "Info", 4) == 0)) {
                        if (memcmp(buf + xoff, "Xing", 4) == 0) m->vbr = 1;
                        uint32_t flags = ((uint32_t)buf[xoff + 4] << 24) | ((uint32_t)buf[xoff + 5] << 16) |
                                         ((uint32_t)buf[xoff + 6] << 8) | buf[xoff + 7];
                        if (flags & 1) {
                            uint32_t frames = ((uint32_t)buf[xoff + 8] << 24) | ((uint32_t)buf[xoff + 9] << 16) |
                                              ((uint32_t)buf[xoff + 10] << 8) | buf[xoff + 11];
                            m->duration = (uint32_t)(((uint64_t)frames * 1152ULL) / m->sample_rate);
                            if (m->duration > 0 && fsize > (uint64_t)pos)
                                m->bitrate = (uint32_t)(((fsize - (uint64_t)pos) * 8ULL) / (m->duration * 1000ULL));
                        }
                    }
                    if (m->duration == 0 && m->bitrate > 0 && fsize > (uint64_t)pos) {
                        m->duration = (uint32_t)(((fsize - (uint64_t)pos) * 8ULL) / ((uint64_t)m->bitrate * 1000ULL));
                    }
                    break;
                }
            }
        }
    }
    close(fd);
}

/* ---- Builder state ---- */

typedef struct {
    uint64_t hash;
    uint32_t file_id;
} tok_pair_t;

typedef struct {
    char       *strpool;
    size_t      str_len;
    size_t      str_cap;

    idx_file_rec_t *files;
    uint32_t    file_cnt;
    uint32_t    file_cap;

    uint32_t   *dir_voff;      /* virtual dir name offset in strpool */
    uint32_t   *dir_first;     /* first file_id in dir */
    uint32_t   *dir_count_arr; /* number of files in dir */
    uint32_t    dir_cnt;
    uint32_t    dir_cap;

    tok_pair_t *pairs;
    size_t      pair_cnt;
    size_t      pair_cap;

    uint64_t    total_bytes;
} builder_t;

static uint32_t b_add_str(builder_t *b, const char *s) {
    size_t n = strlen(s) + 1;
    if (b->str_len + n > b->str_cap) {
        size_t ncap = b->str_cap ? b->str_cap * 2 : 65536;
        while (ncap < b->str_len + n) ncap *= 2;
        char *np = realloc(b->strpool, ncap);
        if (!np) return UINT32_MAX;
        b->strpool = np;
        b->str_cap = ncap;
    }
    uint32_t off = (uint32_t)b->str_len;
    memcpy(b->strpool + off, s, n);
    b->str_len += n;
    return off;
}

static bool b_add_tok(builder_t *b, const char *tok, size_t len, uint32_t file_id) {
    if (len < 2) return true;
    uint64_t h = fnv1a_64(tok, len);
    if (b->pair_cnt >= b->pair_cap) {
        size_t ncap = b->pair_cap ? b->pair_cap * 2 : 4096;
        tok_pair_t *np = realloc(b->pairs, ncap * sizeof(tok_pair_t));
        if (!np) return false;
        b->pairs = np;
        b->pair_cap = ncap;
    }
    b->pairs[b->pair_cnt].hash = h;
    b->pairs[b->pair_cnt].file_id = file_id;
    b->pair_cnt++;
    return true;
}

static void b_tokenize_path(builder_t *b, const char *s, uint32_t file_id) {
    char tok[64];
    size_t tlen = 0;
    for (size_t i = 0; ; i++) {
        unsigned char c = (unsigned char)s[i];
        bool is_word = (isalnum(c) || c >= 0x80);
        if (is_word && tlen < sizeof(tok) - 1) {
            tok[tlen++] = (char)(c < 0x80 ? tolower(c) : c);
        } else {
            if (tlen >= 2) (void)b_add_tok(b, tok, tlen, file_id);
            tlen = 0;
            if (c == '\0') break;
        }
    }
}

static int cmp_strptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void scan_dir_rec(builder_t *b, const char *root, const char *rel_dir) {
    if (b->file_cnt >= SLSK_MAX_FILES) return;
    char full_dir[1024];
    if (rel_dir[0]) snprintf(full_dir, sizeof(full_dir), "%s/%s", root, rel_dir);
    else            snprintf(full_dir, sizeof(full_dir), "%s", root);

    DIR *d = opendir(full_dir);
    if (!d) return;

    char **subdirs = NULL;
    size_t sub_cnt = 0, sub_cap = 0;
    char **fnames = NULL;
    size_t fn_cnt = 0, fn_cap = 0;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        /* Exclude all hidden files/folders (dotfiles) and OS/NAS metadata dirs/files */
        if (de->d_name[0] == '.') continue;
        if (strcmp(de->d_name, "lost+found") == 0 ||
            strcmp(de->d_name, "@eaDir") == 0 ||
            strcmp(de->d_name, "$RECYCLE.BIN") == 0 ||
            strcmp(de->d_name, "System Volume Information") == 0 ||
            strcasecmp(de->d_name, "Thumbs.db") == 0 ||
            strcasecmp(de->d_name, "desktop.ini") == 0) continue;
        char full[1400];
        snprintf(full, sizeof(full), "%s/%s", full_dir, de->d_name);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue; /* Never follow symlinks */
        if (S_ISDIR(st.st_mode)) {
            if (sub_cnt >= sub_cap) {
                size_t nc = sub_cap ? sub_cap * 2 : 16;
                char **np = realloc(subdirs, nc * sizeof(char *));
                if (!np) continue;
                subdirs = np; sub_cap = nc;
            }
            subdirs[sub_cnt++] = strdup(de->d_name);
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            if (fn_cnt >= fn_cap) {
                size_t nc = fn_cap ? fn_cap * 2 : 32;
                char **np = realloc(fnames, nc * sizeof(char *));
                if (!np) continue;
                fnames = np; fn_cap = nc;
            }
            fnames[fn_cnt++] = strdup(de->d_name);
        }
    }
    closedir(d);

    if (fn_cnt > 0) {
        qsort(fnames, fn_cnt, sizeof(char *), cmp_strptr);
        /* Build Soulseek virtual directory path using backslash separator */
        char vdir[1024];
        if (rel_dir[0]) {
            snprintf(vdir, sizeof(vdir), "%s\\%s", SLSK_VROOT, rel_dir);
            for (char *p = vdir; *p; p++) if (*p == '/') *p = '\\';
        } else {
            snprintf(vdir, sizeof(vdir), "%s", SLSK_VROOT);
        }
        uint32_t first_fid = b->file_cnt;
        uint32_t added_in_dir = 0;

        for (size_t i = 0; i < fn_cnt && b->file_cnt < SLSK_MAX_FILES; i++) {
            char full[1200], rel[1024], vpath[1200];
            snprintf(full, sizeof(full), "%s/%s", full_dir, fnames[i]);
            if (rel_dir[0]) snprintf(rel, sizeof(rel), "%s/%s", rel_dir, fnames[i]);
            else            snprintf(rel, sizeof(rel), "%s", fnames[i]);
            snprintf(vpath, sizeof(vpath), "%s\\%s", vdir, fnames[i]);

            struct stat st;
            if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;

            if (b->file_cnt >= b->file_cap) {
                size_t nc = b->file_cap ? b->file_cap * 2 : 512;
                idx_file_rec_t *np = realloc(b->files, nc * sizeof(idx_file_rec_t));
                if (!np) break;
                b->files = np; b->file_cap = (uint32_t)nc;
            }

            audio_meta_t am;
            parse_audio_meta(full, (uint64_t)st.st_size, &am);

            uint32_t roff = b_add_str(b, rel);
            uint32_t voff = b_add_str(b, vpath);
            if (roff == UINT32_MAX || voff == UINT32_MAX) break;

            uint32_t fid = b->file_cnt++;
            idx_file_rec_t *rec = &b->files[fid];
            memset(rec, 0, sizeof(*rec));
            rec->rel_off = roff;
            rec->vpath_off = voff;
            rec->size = (uint64_t)st.st_size;
            rec->bitrate = am.bitrate;
            rec->duration = am.duration;
            rec->sample_rate = am.sample_rate;
            rec->bit_depth = am.bit_depth;
            rec->vbr = am.vbr;

            b->total_bytes += rec->size;
            b_tokenize_path(b, rel, fid);
            added_in_dir++;
        }

        if (added_in_dir > 0) {
            if (b->dir_cnt >= b->dir_cap) {
                size_t nc = b->dir_cap ? b->dir_cap * 2 : 128;
                uint32_t *a1 = realloc(b->dir_voff, nc * sizeof(uint32_t));
                uint32_t *a2 = realloc(b->dir_first, nc * sizeof(uint32_t));
                uint32_t *a3 = realloc(b->dir_count_arr, nc * sizeof(uint32_t));
                if (a1 && a2 && a3) {
                    b->dir_voff = a1; b->dir_first = a2; b->dir_count_arr = a3;
                    b->dir_cap = (uint32_t)nc;
                }
            }
            if (b->dir_cnt < b->dir_cap) {
                uint32_t dvoff = b_add_str(b, vdir);
                if (dvoff != UINT32_MAX) {
                    b->dir_voff[b->dir_cnt] = dvoff;
                    b->dir_first[b->dir_cnt] = first_fid;
                    b->dir_count_arr[b->dir_cnt] = added_in_dir;
                    b->dir_cnt++;
                }
            }
        }
    }

    for (size_t i = 0; i < fn_cnt; i++) free(fnames[i]);
    free(fnames);

    if (sub_cnt > 0) {
        qsort(subdirs, sub_cnt, sizeof(char *), cmp_strptr);
        for (size_t i = 0; i < sub_cnt; i++) {
            char next_rel[1024];
            if (rel_dir[0]) snprintf(next_rel, sizeof(next_rel), "%s/%s", rel_dir, subdirs[i]);
            else            snprintf(next_rel, sizeof(next_rel), "%s", subdirs[i]);
            scan_dir_rec(b, root, next_rel);
            free(subdirs[i]);
        }
    }
    free(subdirs);
}

static int cmp_tok_pair(const void *a, const void *b) {
    const tok_pair_t *x = (const tok_pair_t *)a;
    const tok_pair_t *y = (const tok_pair_t *)b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    if (x->file_id != y->file_id) return x->file_id < y->file_id ? -1 : 1;
    return 0;
}

static int cmp_vmap(const void *a, const void *b) {
    const idx_vmap_rec_t *x = (const idx_vmap_rec_t *)a;
    const idx_vmap_rec_t *y = (const idx_vmap_rec_t *)b;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    if (x->file_id != y->file_id) return x->file_id < y->file_id ? -1 : 1;
    return 0;
}

/* Streaming zlib writer for Peer Code 5 (SharedFileListResponse) */
typedef struct {
    z_stream zs;
    int      fd;
    uint8_t  outbuf[32768];
    bool     err;
} zstream_writer_t;

static bool zw_feed(zstream_writer_t *zw, const void *data, size_t len, int flush) {
    if (zw->err) return false;
    zw->zs.next_in = (Bytef *)data;
    zw->zs.avail_in = (uInt)len;
    do {
        zw->zs.next_out = zw->outbuf;
        zw->zs.avail_out = sizeof(zw->outbuf);
        int rc = deflate(&zw->zs, flush);
        if (rc == Z_STREAM_ERROR) { zw->err = true; return false; }
        size_t have = sizeof(zw->outbuf) - zw->zs.avail_out;
        if (have > 0 && !write_all_fd(zw->fd, zw->outbuf, have)) { zw->err = true; return false; }
    } while (zw->zs.avail_out == 0);
    return true;
}

static bool write_shares_zlib(const builder_t *b, const char *tmp_path, const char *final_path) {
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;

    zstream_writer_t zw;
    memset(&zw, 0, sizeof(zw));
    zw.fd = fd;
    if (deflateInit(&zw.zs, 6) != Z_OK) { close(fd); unlink(tmp_path); return false; }

    slsk_wbuf_t wb;
    slsk_wbuf_init(&wb, 4096);

    /* uint32 dir_count */
    slsk_wbuf_put_u32(&wb, b->dir_cnt);
    zw_feed(&zw, wb.data, wb.len, Z_NO_FLUSH);

    for (uint32_t d = 0; d < b->dir_cnt && !zw.err; d++) {
        wb.len = 0;
        const char *vdir = b->strpool + b->dir_voff[d];
        uint32_t f0 = b->dir_first[d];
        uint32_t fc = b->dir_count_arr[d];
        slsk_wbuf_put_str(&wb, vdir);
        slsk_wbuf_put_u32(&wb, fc);
        for (uint32_t i = 0; i < fc; i++) {
            const idx_file_rec_t *rec = &b->files[f0 + i];
            const char *vpath = b->strpool + rec->vpath_off;
            const char *base = strrchr(vpath, '\\');
            base = base ? base + 1 : vpath;
            slsk_wbuf_put_u8(&wb, 1); /* code = 1 */
            slsk_wbuf_put_str(&wb, base);
            slsk_wbuf_put_u64(&wb, rec->size);
            slsk_wbuf_put_str(&wb, ""); /* deprecated ext */
            uint32_t nattr = 0;
            if (rec->bitrate)     nattr++;
            if (rec->duration)    nattr++;
            if (rec->vbr)         nattr++;
            if (rec->sample_rate) nattr++;
            if (rec->bit_depth)   nattr++;
            slsk_wbuf_put_u32(&wb, nattr);
            if (rec->bitrate)     { slsk_wbuf_put_u32(&wb, SLSK_ATTR_BITRATE);     slsk_wbuf_put_u32(&wb, rec->bitrate); }
            if (rec->duration)    { slsk_wbuf_put_u32(&wb, SLSK_ATTR_DURATION);    slsk_wbuf_put_u32(&wb, rec->duration); }
            if (rec->vbr)         { slsk_wbuf_put_u32(&wb, SLSK_ATTR_VBR);         slsk_wbuf_put_u32(&wb, 1); }
            if (rec->sample_rate) { slsk_wbuf_put_u32(&wb, SLSK_ATTR_SAMPLE_RATE); slsk_wbuf_put_u32(&wb, rec->sample_rate); }
            if (rec->bit_depth)   { slsk_wbuf_put_u32(&wb, SLSK_ATTR_BIT_DEPTH);   slsk_wbuf_put_u32(&wb, rec->bit_depth); }

            if (wb.len >= 16384) {
                zw_feed(&zw, wb.data, wb.len, Z_NO_FLUSH);
                wb.len = 0;
            }
        }
        if (wb.len > 0) zw_feed(&zw, wb.data, wb.len, Z_NO_FLUSH);
    }

    /* Footer: uint32 unknown=0, uint32 private_folders=0 */
    wb.len = 0;
    slsk_wbuf_put_u32(&wb, 0);
    slsk_wbuf_put_u32(&wb, 0);
    zw_feed(&zw, wb.data, wb.len, Z_FINISH);

    slsk_wbuf_free(&wb);
    deflateEnd(&zw.zs);
    (void)fsync(fd);
    close(fd);

    if (zw.err || rename(tmp_path, final_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    chmod(final_path, 0600);
    return true;
}

bool slsk_index_build(const char *share_dir, const char *data_dir,
                      uint32_t *out_dirs, uint32_t *out_files, uint64_t *out_bytes) {
    if (!share_dir || !share_dir[0] || !data_dir || !data_dir[0]) return false;
    mkdir(data_dir, 0700);
    chmod(data_dir, 0700);

    builder_t b;
    memset(&b, 0, sizeof(b));
    struct stat st;
    if (stat(share_dir, &st) == 0 && S_ISDIR(st.st_mode)) {
        scan_dir_rec(&b, share_dir, "");
    }

    /* Sort & deduplicate (hash, file_id) pairs into compact inverted index */
    idx_tok_rec_t *tokens = NULL;
    uint32_t tok_cnt = 0;
    uint32_t *postings = NULL;
    uint32_t post_cnt = 0;

    if (b.pair_cnt > 0) {
        qsort(b.pairs, b.pair_cnt, sizeof(tok_pair_t), cmp_tok_pair);
        tokens = malloc(b.pair_cnt * sizeof(idx_tok_rec_t));
        postings = malloc(b.pair_cnt * sizeof(uint32_t));
        if (!tokens || !postings) goto fail;

        size_t i = 0;
        while (i < b.pair_cnt) {
            uint64_t h = b.pairs[i].hash;
            uint32_t pstart = post_cnt;
            uint32_t prev_fid = UINT32_MAX;
            while (i < b.pair_cnt && b.pairs[i].hash == h) {
                if (b.pairs[i].file_id != prev_fid) {
                    postings[post_cnt++] = b.pairs[i].file_id;
                    prev_fid = b.pairs[i].file_id;
                }
                i++;
            }
            tokens[tok_cnt].hash = h;
            tokens[tok_cnt].post_off = pstart;
            tokens[tok_cnt].post_cnt = post_cnt - pstart;
            tok_cnt++;
        }
    }
    free(b.pairs);
    b.pairs = NULL;

    /* Build sorted vpath hash lookup table */
    idx_vmap_rec_t *vmap = NULL;
    if (b.file_cnt > 0) {
        vmap = malloc(b.file_cnt * sizeof(idx_vmap_rec_t));
        if (!vmap) goto fail;
        for (uint32_t i = 0; i < b.file_cnt; i++) {
            const char *vp = b.strpool + b.files[i].vpath_off;
            vmap[i].hash = fnv1a_64(vp, strlen(vp));
            vmap[i].file_id = i;
            vmap[i].pad = 0;
        }
        qsort(vmap, b.file_cnt, sizeof(idx_vmap_rec_t), cmp_vmap);
    }

    char idx_tmp[600], idx_fin[600], z_tmp[600], z_fin[600];
    snprintf(idx_tmp, sizeof(idx_tmp), "%s/.shares.idx.tmp", data_dir);
    snprintf(idx_fin, sizeof(idx_fin), "%s/shares.idx", data_dir);
    snprintf(z_tmp,   sizeof(z_tmp),   "%s/.shares.zlib.tmp", data_dir);
    snprintf(z_fin,   sizeof(z_fin),   "%s/shares.zlib", data_dir);

    /* 1. Write pre-compressed SharesResponse payload */
    if (!write_shares_zlib(&b, z_tmp, z_fin)) {
        free(vmap);
        goto fail;
    }

    /* 2. Write binary on-disk index */
    idx_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, SLSK_IDX_MAGIC, 8);
    hdr.version = 1;
    hdr.dir_count = b.dir_cnt;
    hdr.file_count = b.file_cnt;
    hdr.token_count = tok_cnt;
    hdr.posting_count = post_cnt;
    hdr.total_bytes = b.total_bytes;

    uint64_t cur = sizeof(idx_hdr_t);
    hdr.files_off = cur;
    cur += (uint64_t)b.file_cnt * sizeof(idx_file_rec_t);
    hdr.tokens_off = cur;
    cur += (uint64_t)tok_cnt * sizeof(idx_tok_rec_t);
    hdr.postings_off = cur;
    cur += (uint64_t)post_cnt * sizeof(uint32_t);
    hdr.vpath_map_off = cur;
    cur += (uint64_t)b.file_cnt * sizeof(idx_vmap_rec_t);
    hdr.strpool_off = cur;
    hdr.strpool_size = (uint64_t)b.str_len;

    int fd = open(idx_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    bool wok = (fd >= 0);
    if (wok) wok = write_all_fd(fd, &hdr, sizeof(hdr));
    if (wok && b.file_cnt > 0) wok = write_all_fd(fd, b.files, (size_t)b.file_cnt * sizeof(idx_file_rec_t));
    if (wok && tok_cnt > 0)    wok = write_all_fd(fd, tokens, (size_t)tok_cnt * sizeof(idx_tok_rec_t));
    if (wok && post_cnt > 0)   wok = write_all_fd(fd, postings, (size_t)post_cnt * sizeof(uint32_t));
    if (wok && b.file_cnt > 0) wok = write_all_fd(fd, vmap, (size_t)b.file_cnt * sizeof(idx_vmap_rec_t));
    if (wok && b.str_len > 0)  wok = write_all_fd(fd, b.strpool, b.str_len);
    if (fd >= 0) { (void)fsync(fd); close(fd); }

    free(vmap);
    free(tokens);
    free(postings);
    free(b.files);
    free(b.dir_voff);
    free(b.dir_first);
    free(b.dir_count_arr);
    free(b.strpool);

    if (!wok || rename(idx_tmp, idx_fin) != 0) {
        unlink(idx_tmp);
        return false;
    }
    chmod(idx_fin, 0600);
    if (out_dirs)  *out_dirs  = hdr.dir_count;
    if (out_files) *out_files = hdr.file_count;
    if (out_bytes) *out_bytes = hdr.total_bytes;
    return true;

fail:
    free(tokens);
    free(postings);
    free(b.pairs);
    free(b.files);
    free(b.dir_voff);
    free(b.dir_first);
    free(b.dir_count_arr);
    free(b.strpool);
    return false;
}

/* ---- Runtime reader (<1 KiB RAM) ---- */

bool slsk_index_open(slsk_index_t *idx, const char *share_dir, const char *data_dir) {
    slsk_index_close(idx);
    snprintf(idx->share_dir, sizeof(idx->share_dir), "%s", share_dir ? share_dir : "");
    snprintf(idx->idx_path,  sizeof(idx->idx_path),  "%s/shares.idx", data_dir);
    snprintf(idx->zlib_path, sizeof(idx->zlib_path), "%s/shares.zlib", data_dir);

    int fd = open(idx->idx_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    idx_hdr_t hdr;
    if (!pread_all(fd, &hdr, sizeof(hdr), 0) || memcmp(hdr.magic, SLSK_IDX_MAGIC, 8) != 0 || hdr.version != 1) {
        close(fd);
        return false;
    }
    idx->fd = fd;
    struct stat ist;
    if (fstat(fd, &ist) == 0 && ist.st_size > 0 && ist.st_size <= 256 * 1024 * 1024) {
        void *m = mmap(NULL, (size_t)ist.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m != MAP_FAILED) {
            idx->map = (uint8_t *)m;
            idx->map_size = (size_t)ist.st_size;
        }
    }
    idx->dir_count = hdr.dir_count;
    idx->file_count = hdr.file_count;
    idx->total_bytes = hdr.total_bytes;
    idx->token_count = hdr.token_count;
    idx->posting_count = hdr.posting_count;
    idx->files_off = hdr.files_off;
    idx->tokens_off = hdr.tokens_off;
    idx->postings_off = hdr.postings_off;
    idx->vpath_map_off = hdr.vpath_map_off;
    idx->strpool_off = hdr.strpool_off;
    idx->strpool_size = hdr.strpool_size;

    struct stat zs;
    idx->zlib_size = (stat(idx->zlib_path, &zs) == 0 && S_ISREG(zs.st_mode)) ? (uint64_t)zs.st_size : 0;
    return true;
}

void slsk_index_close(slsk_index_t *idx) {
    if (idx->map && idx->map != MAP_FAILED && idx->map_size > 0) {
        munmap(idx->map, idx->map_size);
    }
    if (idx->fd > 0) close(idx->fd);
    memset(idx, 0, sizeof(*idx));
    idx->fd = -1;
}

static bool idx_read_at(const slsk_index_t *idx, void *buf, size_t len, uint64_t off) {
    if (idx->map && off <= idx->map_size && len <= idx->map_size - (size_t)off) {
        memcpy(buf, idx->map + off, len);
        return true;
    }
    return pread_all(idx->fd, buf, len, off);
}

static bool read_strpool(const slsk_index_t *idx, uint32_t off, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return false;
    out[0] = '\0';
    if ((uint64_t)off >= idx->strpool_size) return false;
    size_t want = out_sz - 1;
    uint64_t avail = idx->strpool_size - (uint64_t)off;
    if ((uint64_t)want > avail) want = (size_t)avail;
    if (!idx_read_at(idx, out, want, idx->strpool_off + off)) return false;
    out[want] = '\0';
    return true;
}

static bool lookup_token(const slsk_index_t *idx, uint64_t hash, idx_tok_rec_t *out) {
    if (idx->token_count == 0) return false;
    uint32_t lo = 0, hi = idx->token_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        idx_tok_rec_t rec;
        if (!idx_read_at(idx, &rec, sizeof(rec), idx->tokens_off + (uint64_t)mid * sizeof(rec)))
            return false;
        if (rec.hash == hash) { *out = rec; return true; }
        if (rec.hash < hash) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

static bool strcasestr_ascii(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

size_t slsk_index_search(const slsk_index_t *idx, const char *query,
                         slsk_hit_t *hits, size_t max_hits) {
    if (idx->fd < 0 || idx->file_count == 0 || !query || !hits || max_hits == 0) return 0;

    char pos_toks[12][64];
    size_t npos = 0;
    char neg_toks[8][64];
    size_t nneg = 0;

    /* Parse query into positive tokens and -excluded tokens */
    const char *p = query;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        bool neg = (*p == '-');
        if (neg) p++;
        char tok[64];
        size_t tlen = 0;
        while (*p && !isspace((unsigned char)*p)) {
            unsigned char c = (unsigned char)*p++;
            if (isalnum(c) || c >= 0x80) {
                if (tlen < sizeof(tok) - 1)
                    tok[tlen++] = (char)(c < 0x80 ? tolower(c) : c);
            } else if (tlen >= 2 && !neg && npos < 12) {
                tok[tlen] = '\0';
                memcpy(pos_toks[npos++], tok, tlen + 1);
                tlen = 0;
            } else {
                tlen = 0;
            }
        }
        if (tlen >= 2) {
            tok[tlen] = '\0';
            if (neg) { if (nneg < 8) memcpy(neg_toks[nneg++], tok, tlen + 1); }
            else     { if (npos < 12) memcpy(pos_toks[npos++], tok, tlen + 1); }
        }
    }
    if (npos == 0) return 0;

    idx_tok_rec_t recs[12];
    for (size_t i = 0; i < npos; i++) {
        uint64_t h = fnv1a_64(pos_toks[i], strlen(pos_toks[i]));
        if (!lookup_token(idx, h, &recs[i])) return 0; /* AND query: missing token -> 0 hits */
    }

    /* Sort matched tokens by posting count ascending (smallest first = fastest intersection) */
    for (size_t i = 0; i + 1 < npos; i++) {
        for (size_t j = i + 1; j < npos; j++) {
            if (recs[j].post_cnt < recs[i].post_cnt) {
                idx_tok_rec_t t = recs[i]; recs[i] = recs[j]; recs[j] = t;
            }
        }
    }

    /* Cap postings read per token to bound RAM (<256 KiB per query) */
    uint32_t c0 = recs[0].post_cnt > 65536U ? 65536U : recs[0].post_cnt;
    uint32_t *cur = malloc(c0 * sizeof(uint32_t));
    if (!cur) return 0;
    if (!idx_read_at(idx, cur, (size_t)c0 * sizeof(uint32_t),
                     idx->postings_off + (uint64_t)recs[0].post_off * sizeof(uint32_t))) {
        free(cur);
        return 0;
    }
    uint32_t cur_cnt = c0;

    for (size_t t = 1; t < npos && cur_cnt > 0; t++) {
        uint32_t ct = recs[t].post_cnt > 65536U ? 65536U : recs[t].post_cnt;
        uint32_t *other = malloc(ct * sizeof(uint32_t));
        if (!other) break;
        if (!idx_read_at(idx, other, (size_t)ct * sizeof(uint32_t),
                         idx->postings_off + (uint64_t)recs[t].post_off * sizeof(uint32_t))) {
            free(other);
            cur_cnt = 0;
            break;
        }
        /* Two-pointer sorted intersection in-place */
        uint32_t i = 0, j = 0, out_n = 0;
        while (i < cur_cnt && j < ct) {
            if (cur[i] == other[j]) { cur[out_n++] = cur[i]; i++; j++; }
            else if (cur[i] < other[j]) i++;
            else j++;
        }
        cur_cnt = out_n;
        free(other);
    }

    size_t found = 0;
    for (uint32_t i = 0; i < cur_cnt && found < max_hits; i++) {
        idx_file_rec_t frec;
        if (!idx_read_at(idx, &frec, sizeof(frec), idx->files_off + (uint64_t)cur[i] * sizeof(frec)))
            continue;
        slsk_hit_t *h = &hits[found];
        if (!read_strpool(idx, frec.vpath_off, h->vpath, sizeof(h->vpath))) continue;
        if (!read_strpool(idx, frec.rel_off, h->rel_path, sizeof(h->rel_path))) continue;
        bool excluded = false;
        for (size_t k = 0; k < nneg; k++) {
            if (strcasestr_ascii(h->vpath, neg_toks[k])) { excluded = true; break; }
        }
        if (excluded) continue;
        h->size = frec.size;
        h->bitrate = frec.bitrate;
        h->duration = frec.duration;
        h->sample_rate = frec.sample_rate;
        h->bit_depth = frec.bit_depth;
        h->vbr = frec.vbr;
        found++;
    }
    free(cur);
    return found;
}

bool slsk_index_lookup_vpath(const slsk_index_t *idx, const char *vpath,
                             char *out_real_path, size_t out_sz, uint64_t *out_size) {
    if (idx->fd < 0 || idx->file_count == 0 || !vpath || !vpath[0]) return false;
    uint64_t target = fnv1a_64(vpath, strlen(vpath));

    /* Lower-bound binary search on vpath_map */
    uint32_t lo = 0, hi = idx->file_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        idx_vmap_rec_t vm;
        if (!idx_read_at(idx, &vm, sizeof(vm), idx->vpath_map_off + (uint64_t)mid * sizeof(vm)))
            return false;
        if (vm.hash < target) lo = mid + 1;
        else hi = mid;
    }

    /* Check matching hash entries (handles collisions) */
    for (uint32_t i = lo; i < idx->file_count; i++) {
        idx_vmap_rec_t vm;
        if (!idx_read_at(idx, &vm, sizeof(vm), idx->vpath_map_off + (uint64_t)i * sizeof(vm)))
            return false;
        if (vm.hash != target) break;
        idx_file_rec_t frec;
        if (!idx_read_at(idx, &frec, sizeof(frec), idx->files_off + (uint64_t)vm.file_id * sizeof(frec)))
            continue;
        char cand[512];
        if (!read_strpool(idx, frec.vpath_off, cand, sizeof(cand))) continue;
        if (strcmp(cand, vpath) == 0) {
            char rel[512];
            if (!read_strpool(idx, frec.rel_off, rel, sizeof(rel))) return false;
            snprintf(out_real_path, out_sz, "%s/%s", idx->share_dir, rel);
            if (out_size) *out_size = frec.size;
            return true;
        }
    }
    return false;
}
