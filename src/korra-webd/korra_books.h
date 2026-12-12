#ifndef KORRA_BOOKS_H
#define KORRA_BOOKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef struct {
    char     id[17];        /* 16-char lowercase hex FNV-1a of rel_path */
    char     rel_path[512];
    char     title[256];
    char     author[160];
    char     series[160];
    char     lang[16];
    char     fmt[12];       /* epub, fb2, pdf, cbz, mobi, azw3, djvu */
    char     cover_ext[8];  /* "", "jpg", "png", "webp" */
    uint64_t size;
    int64_t  mtime;
} korra_book_t;

typedef struct {
    uint32_t total_books;
    uint32_t total_authors;
    uint64_t total_bytes;
    int64_t  built_at;
    uint32_t fmt_epub;
    uint32_t fmt_fb2;
    uint32_t fmt_pdf;
    uint32_t fmt_cbz;
    uint32_t fmt_other;
} korra_books_stats_t;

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
                         size_t offset, size_t limit,
                         korra_book_t *out, size_t *total_matched);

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

#endif
