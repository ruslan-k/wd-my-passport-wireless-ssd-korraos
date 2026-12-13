#ifndef SLSK_INDEX_H
#define SLSK_INDEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char     vpath[512];
    char     rel_path[512];
    uint64_t size;
    uint32_t bitrate;
    uint32_t duration;
    uint32_t sample_rate;
    uint16_t bit_depth;
    uint8_t  vbr;
} slsk_hit_t;

typedef struct {
    int      fd;
    uint8_t *map;
    size_t   map_size;
    char     share_dir[512];
    char     idx_path[512];
    char     zlib_path[512];
    uint32_t dir_count;
    uint32_t file_count;
    uint64_t total_bytes;
    uint64_t zlib_size;
    uint32_t token_count;
    uint32_t posting_count;
    uint64_t files_off;
    uint64_t tokens_off;
    uint64_t postings_off;
    uint64_t vpath_map_off;
    uint64_t strpool_off;
    uint64_t strpool_size;
} slsk_index_t;

/* Build on-disk shares.idx + pre-compressed shares.zlib from share_dir into data_dir.
   Only audio/media & regular non-hidden non-symlink files are indexed. */
bool slsk_index_build(const char *share_dir, const char *data_dir,
                      uint32_t *out_dirs, uint32_t *out_files, uint64_t *out_bytes);

/* Open built on-disk index (keeps <1 KiB RAM) */
bool slsk_index_open(slsk_index_t *idx, const char *share_dir, const char *data_dir);
void slsk_index_close(slsk_index_t *idx);

/* Sub-millisecond on-disk token search (supports AND terms and -exclusions) */
size_t slsk_index_search(const slsk_index_t *idx, const char *query,
                         slsk_hit_t *hits, size_t max_hits);

/* O(log N) exact lookup by Soulseek virtual path (for uploads) */
bool slsk_index_lookup_vpath(const slsk_index_t *idx, const char *vpath,
                             char *out_real_path, size_t out_sz, uint64_t *out_size);

#endif
