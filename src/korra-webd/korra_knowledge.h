#ifndef KORRA_KNOWLEDGE_H
#define KORRA_KNOWLEDGE_H

#include "korra_zim.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    char     id[17];        /* 16-hex FNV-1a of path */
    char     filename[256];
    char     full_path[640];
    char     source[16];    /* "zim" or "lastbook" */
    korra_zim_info_t info;
} korra_zim_entry_t;

typedef struct {
    char     id[17];
    char     filename[256];
    char     full_path[640];
    uint64_t file_size;
    int64_t  mtime;
    uint8_t  version;
    uint8_t  tile_type;     /* 1=mvt, 2=png, 3=jpeg, 4=webp, 5=avif */
    uint8_t  min_zoom;
    uint8_t  max_zoom;
    uint8_t  center_zoom;
    double   min_lon;
    double   min_lat;
    double   max_lon;
    double   max_lat;
    double   center_lon;
    double   center_lat;
    char     name[160];
    char     description[256];
    char     attribution[256];
    char     schema[24];    /* "protomaps", "openmaptiles", "raster", "unknown" */
} korra_pmtiles_info_t;

typedef struct {
    char     doc_id[128];
    char     title[256];
    char     collection[96];
    char     category[96];
    char     path[512];
    int      page;
    char     snippet[512];
} korra_lb_hit_t;

typedef struct {
    bool     installed;
    char     root_dir[512];
    char     data_dir[512];
    char     topics_dir[512];
    char     search_db[600];
    bool     has_search_db;
    bool     has_topics;
    bool     has_catalog;
    uint32_t topic_count;
} korra_lb_status_t;

/* Scan ZIM archives under <knowledge_dir>/ZIM and <lastbook_dir>/library-data/collections.
   Caller frees *out. */
size_t korra_knowledge_list_zims(const char *knowledge_dir, const char *lastbook_dir,
                                 korra_zim_entry_t **out);

/* Resolve a 16-hex ZIM id back to its file path. */
bool korra_knowledge_find_zim(const char *knowledge_dir, const char *lastbook_dir,
                              const char *id, char *path_out, size_t psz);

/* Get cached open korra_zim_t* handle for path (do NOT close; managed by internal LRU cache). */
korra_zim_t *korra_knowledge_zim_acquire(const char *path);

/* Close all cached ZIM handles (call before deleting a ZIM or on shutdown). */
void korra_knowledge_zim_cache_clear(void);

/* Close open ZIM handles idle for >= idle_sec seconds (keeps lightweight metadata). */
int korra_knowledge_zim_reap_idle(int idle_sec);

/* Inspect a PMTiles v3 file header + JSON metadata. */
bool korra_pmtiles_inspect(const char *path, korra_pmtiles_info_t *out);

/* Parse PMTiles v3 header from an in-memory buffer (for 32-bit/fuzz tests). */
bool korra_pmtiles_parse_header_buf(const uint8_t *buf, size_t len,
                                    korra_pmtiles_info_t *out);

/* Scan .pmtiles files under <knowledge_dir>/Maps and <lastbook_dir>/library-data/maps.
   Caller frees *out. */
size_t korra_knowledge_list_maps(const char *knowledge_dir, const char *lastbook_dir,
                                 korra_pmtiles_info_t **out);

/* Resolve a 16-hex map id back to its .pmtiles file path. */
bool korra_knowledge_find_map(const char *knowledge_dir, const char *lastbook_dir,
                              const char *id, char *path_out, size_t psz);

/* Inspect LastbookData installation status. */
void korra_lastbook_get_status(const char *lastbook_dir, korra_lb_status_t *st);

/* Read all curated survival topic JSON files from LastbookData as a JSON array string.
   Caller frees *json_out. */
bool korra_lastbook_read_topics_json(const char *lastbook_dir, char **json_out, size_t *len_out);

/* Build/query cached SQLite index of LastbookData library-data/catalog.json for category browsing.
   Caller frees *json_out. */
bool korra_lastbook_catalog_topics_json(const char *lastbook_dir, const char *cache_db,
                                        char **json_out, size_t *len_out,
                                        uint32_t *cat_cnt_out, uint32_t *item_cnt_out);

/* Paginated document listing inside a Lastbook catalog category (optional kind & substring query).
   Caller frees *json_out. */
bool korra_lastbook_catalog_items_json(const char *lastbook_dir, const char *cache_db,
                                       const char *category, const char *kind, const char *query,
                                       size_t offset, size_t limit,
                                       char **json_out, size_t *len_out);

/* Full-text SQLite FTS5 search on LastbookData search.sqlite.
   Uses native libsqlite3 when KORRA_SQLITE is defined, else safe sqlite3 CLI fallback. */
size_t korra_lastbook_search(const char *lastbook_dir, const char *query,
                             korra_lb_hit_t *out, size_t max_hits);

/* Validate safe pack download filename (no path traversal, strict extension match). */
bool korra_knowledge_valid_filename(const char *target, const char *filename);

/* Validate HTTPS pack download URL (strict https://, no whitespace/control chars). */
bool korra_knowledge_valid_url(const char *url);

/* Extract a ZIP or ZIP64 (> 4 GiB) archive (STORE & DEFLATE) into dest_dir with
   CRC-32 verification, path-traversal/symlink protection, and page-cache shedding. */
bool korra_knowledge_extract_zip(const char *zip_path, const char *dest_dir,
                                 char *err_out, size_t err_sz);

#endif /* KORRA_KNOWLEDGE_H */
