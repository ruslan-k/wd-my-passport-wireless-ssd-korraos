#ifndef KORRA_PHOTOS_H
#define KORRA_PHOTOS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char     fmt[12];       /* jpg, png, webp, gif, bmp, heic, avif, arw, nef, cr2, cr3, raf, dng, orf, pef, rw2... */
    bool     is_raw;
    uint32_t width;
    uint32_t height;
    uint8_t  orient;        /* EXIF Orientation 1..8 (default 1) */
    int64_t  taken_at;      /* Unix epoch from EXIF DateTimeOriginal/CreateDate/ModifyDate, or 0 */
    uint64_t thumb_off;     /* Embedded JPEG thumbnail byte offset (0 if none) */
    uint64_t thumb_len;     /* Embedded JPEG thumbnail byte length */
    uint64_t prev_off;      /* Embedded full/large JPEG preview offset (for RAWs) */
    uint64_t prev_len;      /* Embedded full/large JPEG preview length */
    char     camera[96];
    char     lens[96];
    uint32_t iso;
    uint32_t f_num_x10;     /* Aperture * 10 (e.g. 28 = f/2.8) */
    uint32_t expo_us;       /* Exposure time in microseconds (e.g. 1000 = 1/1000s) */
    uint32_t focal_x10;     /* Focal length in 0.1 mm (e.g. 500 = 50.0mm) */
    bool     has_gps;
    int32_t  lat_e6;        /* Latitude * 1e6 */
    int32_t  lon_e6;        /* Longitude * 1e6 */
} korra_photo_meta_t;

typedef struct {
    int64_t  id;
    char     rel_path[512]; /* Relative to data_root, e.g. "Photos/2026/IMG_0001.CR3" */
    char     folder[384];   /* Parent folder relative to data_root, e.g. "Photos/2026" */
    char     filename[256];
    int64_t  mtime;
    uint64_t size;
    int      rating;        /* -1=reject, 0=unrated, 1..5=stars */
    korra_photo_meta_t m;
} korra_photo_row_t;

typedef struct {
    int64_t  total;
    int64_t  raw_count;
    int64_t  gps_count;
    int64_t  starred_count;
    int64_t  rejected_count;
    uint64_t total_bytes;
} korra_photos_stats_t;

/* Check whether filename has a supported photo or camera RAW extension.
   If non-NULL, writes normalized lowercase extension to fmt_out and sets *is_raw_out. */
bool korra_photos_classify_ext(const char *filename, char *fmt_out, size_t fsz, bool *is_raw_out);

/* Probe photo or camera RAW file header/EXIF/embedded JPEG offsets without full decode.
   32-bit/64-bit overflow safe, bounded IFD traversal, skips Lossless JPEG (SOF3). */
bool korra_photos_probe_file(const char *full_path, const char *filename, korra_photo_meta_t *out);

/* Run incremental scan of comma/newline-separated root dirs (e.g. "/mnt/data/Photos,/mnt/data/Imports")
   into SQLite DB at db_path, pruning vanished files and skipping unchanged (mtime, size) rows. */
bool korra_photos_scan_db(const char *db_path, const char *data_root, const char *roots_csv,
                          korra_photos_stats_t *stats_out);

/* Query aggregate library statistics from photos.sqlite. */
bool korra_photos_get_stats(const char *db_path, korra_photos_stats_t *out);

/* Lookup single photo row by integer id. */
bool korra_photos_get_by_id(const char *db_path, int64_t id, korra_photo_row_t *out);

/* Cursor-paginated list query returning malloc'd JSON string (caller frees). */
char *korra_photos_list_json(const char *db_path, int64_t cursor_ts, int64_t cursor_id,
                             int limit, const char *folder, int raw_only,
                             int rating_filter, const char *camera, const char *query);

/* Timeline month buckets, folders, and cameras JSON (caller frees). */
char *korra_photos_buckets_json(const char *db_path);

/* Lightweight geotagged pins JSON array for MapLibre offline map (caller frees). */
char *korra_photos_geo_json(const char *db_path, int limit);

/* Update photo rating (-1..5) in SQLite and optionally write/update Adobe XMP sidecar. */
bool korra_photos_set_rating(const char *db_path, const char *data_root, int64_t id,
                             int rating, bool write_xmp);

/* Delete photo record from SQLite (caller unlinks file safely). */
bool korra_photos_delete_row(const char *db_path, int64_t id);

/* Delete all photo records in a folder (and nested subfolders when recursive=true). */
int korra_photos_delete_folder_rows(const char *db_path, const char *folder, bool recursive);

/* Close any cached read-only SQLite handle / prepared statement (safe before fork/unlink/write). */
void korra_photos_close_cache(void);

/* Reap cached read-only SQLite handle after max_idle_sec of inactivity. */
bool korra_photos_reap_idle(int max_idle_sec);

#endif /* KORRA_PHOTOS_H */
