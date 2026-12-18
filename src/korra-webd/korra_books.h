#ifndef KORRA_BOOKS_H
#define KORRA_BOOKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define KBOOK_MAX_COVER (8 * 1024 * 1024)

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
