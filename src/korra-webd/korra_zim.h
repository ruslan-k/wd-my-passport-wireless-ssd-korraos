#ifndef KORRA_ZIM_H
#define KORRA_ZIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct korra_zim korra_zim_t;

typedef struct {
    uint16_t major_ver;
    uint16_t minor_ver;
    uint32_t article_count;
    uint32_t cluster_count;
    uint64_t file_size;
    char     title[256];
    char     description[512];
    char     language[32];
    char     date[32];
    char     creator[128];
    char     publisher[128];
    char     main_url[512];   /* canonical served path (without leading '/') */
    bool     has_icon;
    bool     has_title_index;
} korra_zim_info_t;

typedef struct {
    char     url[512];        /* canonical served path (without leading '/') */
    char     title[256];
    char     ns;
} korra_zim_hit_t;

/* Open a ZIM v5/v6 archive (64-bit pread, safe for >100 GiB files on 32-bit ARM). */
korra_zim_t *korra_zim_open(const char *path);

/* Close ZIM archive and release cluster cache. */
void korra_zim_close(korra_zim_t *z);

/* Inspect metadata (M/Title, M/Description, M/Language, M/Date, main page, icon). */
bool korra_zim_inspect(korra_zim_t *z, korra_zim_info_t *info);

/* Extract ZIM illustration icon (M/Illustration_48x48@1 or legacy -/favicon). Caller frees *data_out. */
bool korra_zim_get_icon(korra_zim_t *z, uint8_t **data_out, size_t *len_out,
                        char *mime_out, size_t msz);

/* Uncompressed PDF slice; caller closes the returned fd and uses positional reads. */
int korra_zim_open_pdf(const korra_zim_t *z, const char *path, uint64_t *offset, uint64_t *size);

/* Fetch entry by canonical URL path (e.g. "A/Main_Page", "Main_Page", "I/img.png").
   - Returns  1: content found; *data_out (caller frees), *len_out, mime_out populated.
   - Returns  2: redirect found (when follow_redirects==false); redirect_out holds target canonical path.
   - Returns  0: not found.
   - Returns -1: decompression / I/O / limit error. */
int korra_zim_get_content(korra_zim_t *z, const char *req_path,
                          bool follow_redirects,
                          uint8_t **data_out, size_t *len_out,
                          char *mime_out, size_t msz,
                          char *redirect_out, size_t rsz);

/* Fast O(log N) prefix search over title index (X/listing/titleOrdered/v1 or titlePtrPos).
   Supports ASCII + UTF-8 Cyrillic case-insensitive initial folding.
   Returns number of hits written to out (<= max_hits). */
size_t korra_zim_search(korra_zim_t *z, const char *query,
                        korra_zim_hit_t *out, size_t max_hits);

/* Pick a random content article and return its canonical path and title. */
bool korra_zim_random(korra_zim_t *z, korra_zim_hit_t *out);

/* Utility: parse OpenZIM header from an arbitrary in-memory buffer (for fuzz / 32-bit unit tests). */
bool korra_zim_parse_header_buf(const uint8_t *buf, size_t len,
                                uint16_t *major_out, uint16_t *minor_out,
                                uint32_t *articles_out, uint32_t *clusters_out);

#endif /* KORRA_ZIM_H */
