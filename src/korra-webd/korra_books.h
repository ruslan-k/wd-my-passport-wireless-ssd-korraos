#ifndef KORRA_BOOKS_H
#define KORRA_BOOKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define KBOOK_MAX_COVER (8 * 1024 * 1024)

static inline void korra_md5_hex_digest(const void *data, size_t len, char out_hex[33]) {
    static const uint32_t K[64] = {
        0xd76aa478U,0xe8c7b756U,0x242070dbU,0xc1bdceeeU,0xf57c0fafU,0x4787c62aU,0xa8304613U,0xfd469501U,
        0x698098d8U,0x8b44f7afU,0xffff5bb1U,0x895cd7beU,0x6b901122U,0xfd987193U,0xa679438eU,0x49b40821U,
        0xf61e2562U,0xc040b340U,0x265e5a51U,0xe9b6c7aaU,0xd62f105dU,0x02441453U,0xd8a1e681U,0xe7d3fbc8U,
        0x21e1cde6U,0xc33707d6U,0xf4d50d87U,0x455a14edU,0xa9e3e905U,0xfcefa3f8U,0x676f02d9U,0x8d2a4c8aU,
        0xfffa3942U,0x8771f681U,0x6d9d6122U,0xfde5380cU,0xa4beea44U,0x4bdecfa9U,0xf6bb4b60U,0xbebfbc70U,
        0x289b7ec6U,0xeaa127faU,0xd4ef3085U,0x04881d05U,0xd9d4d039U,0xe6db99e5U,0x1fa27cf8U,0xc4ac5665U,
        0xf4292244U,0x432aff97U,0xab9423a7U,0xfc93a039U,0x655b59c3U,0x8f0ccc92U,0xffeff47dU,0x85845dd1U,
        0x6fa87e4fU,0xfe2ce6e0U,0xa3014314U,0x4e0811a1U,0xf7537e82U,0xbd3af235U,0x2ad7d2bbU,0xeb86d391U
    };
    static const uint8_t S[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };
    uint32_t st[4] = { 0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U };
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    for (int pass = 0; pass < 2; pass++) {
        uint8_t tail[128] = {0};
        const uint8_t *src = p;
        size_t limit = len;
        if (pass == 1) {
            size_t rem = len - off;
            if (rem > 0) memcpy(tail, p + off, rem);
            tail[rem] = 0x80;
            limit = (rem < 56) ? 64 : 128;
            uint64_t bits = (uint64_t)len * 8ULL;
            for (int i = 0; i < 8; i++) tail[limit - 8 + i] = (uint8_t)((bits >> (8 * i)) & 0xFF);
            src = tail;
            off = 0;
        }
        while (off + 64 <= limit) {
            uint32_t M[16];
            for (int i = 0; i < 16; i++)
                M[i] = (uint32_t)src[off + i*4] | ((uint32_t)src[off + i*4+1] << 8) |
                       ((uint32_t)src[off + i*4+2] << 16) | ((uint32_t)src[off + i*4+3] << 24);
            uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
            for (int i = 0; i < 64; i++) {
                uint32_t f, g;
                if (i < 16)      { f = (b & c) | ((~b) & d); g = (uint32_t)i; }
                else if (i < 32) { f = (d & b) | ((~d) & c); g = (uint32_t)((5*i + 1) & 15); }
                else if (i < 48) { f = b ^ c ^ d;            g = (uint32_t)((3*i + 5) & 15); }
                else             { f = c ^ (b | (~d));       g = (uint32_t)((7*i) & 15); }
                uint32_t x = a + f + K[i] + M[g];
                uint32_t r = (x << S[i]) | (x >> (32 - S[i]));
                a = d; d = c; c = b; b = b + r;
            }
            st[0] += a; st[1] += b; st[2] += c; st[3] += d;
            off += 64;
        }
    }
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            uint8_t byte = (uint8_t)((st[i] >> (8 * j)) & 0xFF);
            out_hex[(i*4 + j)*2]     = hx[byte >> 4];
            out_hex[(i*4 + j)*2 + 1] = hx[byte & 0x0F];
        }
    }
    out_hex[32] = '\0';
}

typedef struct {
    char     id[17];        /* 16-char lowercase hex FNV-1a of rel_path */
    char     rel_path[512];
    char     title[256];
    char     author[160];
    char     series[160];
    char     lang[16];
    char     fmt[12];       /* epub, fb2, pdf, cbz, cbr, mobi, azw3, djvu */
    char     cover_ext[8];  /* "", "jpg", "png", "webp" */
    uint64_t size;
    int64_t  mtime;
    uint32_t pages;
    char koreader_hash[33];
} korra_book_t;

bool korra_books_by_digest(const char *cache_dir, const char *digest, korra_book_t *out);

typedef struct {
    uint32_t total_books;
    uint32_t total_authors;
    uint64_t total_bytes;
    int64_t  built_at;
    uint32_t fmt_epub;
    uint32_t fmt_fb2;
    uint32_t fmt_pdf;
    uint32_t fmt_cbz;
    uint32_t fmt_cbr;
    uint32_t fmt_mobi;
    uint32_t fmt_other;
} korra_books_stats_t;

typedef struct {
    char     name[256];
    char     path[512];
    uint32_t book_count;     /* recursive book count across all subdirectories */
    uint32_t finished_count; /* recursive finished book count */
    double   progress_sum;   /* sum of 0..1 progress across recursive books */
    uint64_t total_bytes;
    int64_t  latest_mtime;
    char     cover_book_id[17];
    bool     has_subdirs;
} korra_book_folder_t;

typedef double (*korra_book_progress_fn)(const char *book_id, bool *finished_out, void *ud);

/* Scan books_dir and write atomic index + extracted covers into cache_dir.
   Designed to be run inside a forked child process. */
bool korra_books_scan_build(const char *books_dir, const char *cache_dir);

/* Read summary stats from cache_dir/books.idx */
bool korra_books_get_stats(const char *cache_dir, korra_books_stats_t *st);

/* Query books with optional case-insensitive substring q, fmt filter, author exact filter,
   sort_recent=true (mtime desc) else title asc. Returns number of entries written to out (<= limit),
   and sets *total_matched. */
size_t korra_books_query(const char *cache_dir, const char *q, const char *fmt,
                         const char *author, bool sort_recent,
                         const char *read_status, korra_book_progress_fn progress,
                         size_t offset, size_t limit,
                         korra_book_t *out, size_t *total_matched);

/* Hierarchical folder browse at relative dir ("" = root).
   Every immediate child directory becomes a folder card (even if it contains 1 book),
   counting all books recursively in subdirectories and aggregating reading progress.
   Caller must free(*folders_out) and free(*books_out). */
bool korra_books_browse(const char *cache_dir, const char *dir, bool sort_recent,
                        korra_book_progress_fn prog_fn, void *prog_ud,
                        korra_book_folder_t **folders_out, size_t *folders_cnt,
                        korra_book_t **books_out, size_t *books_cnt);

/* Collect all indexed books inside relative folder `dir` and all its subdirectories.
   Caller must free(*out). */
size_t korra_books_in_folder(const char *cache_dir, const char *dir, korra_book_t **out);

/* Lookup single book by 16-hex id */
bool korra_books_get_by_id(const char *cache_dir, const char *id, korra_book_t *out);

/* List distinct authors (up to max_out); caller frees each string or uses fixed buffer */
typedef struct {
    char     name[160];
    uint32_t count;
} korra_book_author_t;

size_t korra_books_list_authors(const char *cache_dir, korra_book_author_t *out, size_t max_out);

/* Return MIME type for book format */
const char *korra_books_mime(const char *fmt);

/* Safe XML escaping helper */
void korra_xml_escape(const char *in, char *out, size_t osz);

/* ---- Built-in Multi-Format Book Reader Helpers ---- */

/* EPUB: Parse container.xml -> OPF spine/manifest + NCX/NAV TOC into heap JSON (caller frees). */
bool korra_books_epub_meta(const char *full_path, char **json_out, size_t *len_out);

/* EPUB: Extract internal relative asset (traversal-safe) into heap buffer (caller frees). */
bool korra_books_epub_asset(const char *full_path, const char *rel_asset,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz);

/* FB2 / FB2.zip: Read UTF-8 XML content (transcodes windows-1251/cp1251 -> UTF-8). Caller frees. */
bool korra_books_fb2_content(const char *full_path, char **xml_out, size_t *len_out);

/* CBZ / CBR: Naturally-sorted list of comic image entry names. Caller frees names[i] and names. */
bool korra_books_comic_list(const char *full_path, bool is_cbr,
                            char ***names_out, size_t *cnt_out);

typedef struct { unsigned w, h; } korra_page_size_t;
void korra_books_page_sizes(const char *path, char **names, size_t count, korra_page_size_t *sizes);

/* CBZ / CBR: Extract image page at 0-based page_idx. Caller frees *data_out. */
bool korra_books_comic_page(const char *full_path, bool is_cbr, size_t page_idx,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz);

/* MOBI: Extract decompressed UTF-8 HTML content.
   Returns 0 on success, -1 error, -2 DRM/encrypted, -3 unsupported compression (Huff/CDIC). */
int korra_books_mobi_content(const char *full_path, char **html_out, size_t *len_out);

/* MOBI: Extract 1-based embedded image record (matching <img recindex="N">). Caller frees *data_out. */
bool korra_books_mobi_image(const char *full_path, uint32_t rec_index_1based,
                            uint8_t **data_out, size_t *len_out,
                            char *mime_out, size_t msz);

#endif
