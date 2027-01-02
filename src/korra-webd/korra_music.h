#ifndef KORRA_MUSIC_H
#define KORRA_MUSIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

bool korra_music_detect_fmt(const char *name, char out[8]);
void korra_music_release_stale(void);
void korra_music_decode_8bit(const uint8_t *src, size_t len, char *out, size_t osz);
void korra_music_decode_id3_text(const uint8_t *buf, size_t len, char *out, size_t osz);

typedef struct {
    char     id[17];          /* 16-hex FNV-1a of "<root_idx>:<rel_path>" */
    uint8_t  root_idx;        /* 0 = Music, 1 = Downloads/Soulseek */
    char     rel_path[512];   /* path relative to root dir */
    char     folder[384];     /* parent dir relative to root dir ("" for root) */
    char     folder_id[17];   /* 16-hex FNV-1a of "<root_idx>:<folder>" */
    char     title[192];
    char     artist[128];
    char     album_artist[128];
    char     album[160];
    char     genre[64];
    char     mood[64];        /* ID3 TMOO/TIT1/TXXX:MOOD, Vorbis MOOD/STYLE, MP4 ©grp */
    char     year[8];
    uint16_t track_no;
    uint16_t disc_no;
    uint16_t bpm;             /* ID3 TBPM, Vorbis BPM/TEMPO, MP4 tmpo */
    uint32_t duration_s;
    uint16_t bitrate_kbps;
    uint32_t sample_rate;
    char     fmt[8];          /* mp3, flac, m4a, ogg, opus, wav */
    char     cover_id[17];    /* cached cover filename stem (folder_id or track id) */
    char     cover_ext[8];    /* "", "jpg", "png" */
    uint64_t size;
    int64_t  mtime;
} korra_track_t;

typedef struct {
    uint32_t total_tracks;
    uint32_t total_folders;
    uint64_t total_bytes;
    uint64_t total_duration_s;
    int64_t  built_at;
    uint32_t fmt_mp3;
    uint32_t fmt_flac;
    uint32_t fmt_other;
} korra_music_stats_t;

typedef struct {
    char     folder_id[17];
    uint8_t  root_idx;
    char     folder[384];
    char     title[160];      /* display album or folder leaf */
    char     artist[128];
    char     year[8];
    char     cover_id[17];
    char     cover_ext[8];
    uint32_t track_count;
    uint32_t duration_s;
} korra_music_folder_t;

typedef struct {
    char     title[192];
    char     artist[128];
    char     album_artist[128];
    char     album[160];
    char     genre[64];
    char     year[8];
    int      track_no;        /* -1 = keep unchanged */
    int      disc_no;         /* -1 = keep unchanged */
    bool     set_title;
    bool     set_artist;
    bool     set_album_artist;
    bool     set_album;
    bool     set_genre;
    bool     set_year;
} korra_tag_edit_t;

typedef struct {
    char source[16];          /* musicbrainz, discogs, itunes, deezer, bandcamp, freedb */
    char ref_id[96];          /* provider album/release ID for tracklist preview */
    int  track_count;         /* 0 if unknown until preview */
    char title[192];
    char artist[128];
    char album_artist[128];
    char album[160];
    char genre[64];
    char year[8];
    int  track_no;
    char cover_url[512];
} korra_meta_match_t;

typedef struct {
    int  track_no;
    int  disc_no;
    int  duration_s;
    char title[192];
    char artist[128];
} korra_meta_track_t;

/* Scan root0 (Music) and root1 (Downloads/Soulseek), skip all hidden files/folders,
   and atomically write cache_dir/music.idx + extracted album covers. */
bool korra_music_scan_build(const char *root0, const char *root1, const char *cache_dir);

/* Read summary stats from cache_dir/music.idx */
bool korra_music_get_stats(const char *cache_dir, korra_music_stats_t *st);

/* Query tracks: root_filter (-1=all, 0=Music, 1=Soulseek), optional folder_id exact match,
   optional case-insensitive substring q. */
size_t korra_music_query(const char *cache_dir, int root_filter, const char *folder_id,
                         const char *q, size_t offset, size_t limit,
                         korra_track_t *out, size_t *total_matched);

/* List distinct folders/albums with optional root_filter and substring q. */
size_t korra_music_list_folders(const char *cache_dir, int root_filter, const char *q,
                                size_t offset, size_t limit,
                                korra_music_folder_t *out, size_t *total_matched);

/* Remove a folder (and any subfolders) from cache_dir/music.idx atomically, unlink cached covers,
   and recompute header stats. Returns number of removed track entries. */
size_t korra_music_remove_folder(const char *cache_dir, uint8_t root_idx,
                                 const char *folder, const char *folder_id);

/* Lookup single track by 16-hex id */
bool korra_music_get_by_id(const char *cache_dir, const char *id, korra_track_t *out);

/* Zero-copy read-only view of all indexed tracks (backed by cached mmap of music.idx). */
const korra_track_t *korra_music_mmap_tracks(const char *cache_dir, size_t *count_out);

/* FNV-1a 64-bit helper for deterministic artist/album/playlist IDs */
uint64_t korra_music_fnv1a(const void *data, size_t len);

/* Build Fisher-Yates shuffled playlist (mode_folders=false -> shuffle tracks;
   mode_folders=true -> shuffle folders keeping each folder's tracks in track order). */
size_t korra_music_shuffle(const char *cache_dir, bool mode_folders, int root_filter,
                           const char *folder_id, size_t limit, korra_track_t *out);

/* Edit tags in an audio file (MP3 ID3v2.4 UTF-8 or FLAC Vorbis Comments) atomically,
   optionally embedding cover_data (JPEG/PNG). Updates cache_dir/music.idx in-place. */
bool korra_music_write_tags(const char *root0, const char *root1, const char *cache_dir,
                            const char *track_id, const korra_tag_edit_t *edit,
                            const uint8_t *cover_data, size_t cover_len, const char *cover_mime,
                            char *err_out, size_t esz);

/* Format relative destination path from tags + templates (dir_fmt, file_fmt). */
void korra_music_format_relpath(const korra_track_t *t, const char *dir_fmt, const char *file_fmt,
                                char *out_rel, size_t osz);

/* Rename a track file & parent folders according to templates (preview_only=true skips disk move).
   Returns true on success, writing old_rel and new_rel. */
bool korra_music_rename_track(const char *root0, const char *root1, const char *cache_dir,
                              const char *track_id, const char *dir_fmt, const char *file_fmt,
                              bool preview_only,
                              char *old_rel_out, size_t osz, char *new_rel_out, size_t nsz,
                              char *err_out, size_t esz);

/* HTTPS/HTTP metadata lookup against Bandcamp, Deezer, iTunes, MusicBrainz, FreeDB (GnuDB), or Discogs.
   mode is "album", "track", or NULL (auto).
   expected_tracks (>0) boosts exact-track-count editions in album_mode without hiding others.
   api_base_override is optional (NULL for real production APIs, mock URL in host tests). */
size_t korra_music_lookup(const char *source, const char *mode, const char *query,
                          const char *artist, const char *album, const char *title,
                          const char *discogs_token, const char *api_base_override,
                          int expected_tracks,
                          korra_meta_match_t *out, size_t max_out,
                          char *err_out, size_t esz);

/* Fetch full album/release tracklist from provider by validated ref_id. */
size_t korra_music_lookup_tracks(const char *source, const char *ref_id,
                                 const char *discogs_token, const char *api_base_override,
                                 korra_meta_track_t *out, size_t max_out,
                                 char *err_out, size_t esz);

/* Configure optional loopback test origin (ONLY for host unit tests via --music-api-base) */
void korra_music_set_test_api_base(const char *base);

/* Download cover art bytes over HTTP/HTTPS (capped at 2 MiB) for embedding */
uint8_t *korra_music_fetch_url(const char *url, size_t max_bytes, size_t *out_len, char *mime_out, size_t msz);
uint8_t *korra_music_fetch_url_checked(const char *url, bool (*url_validator)(const char *url),
                                       size_t max_bytes, size_t *out_len, char *mime_out, size_t msz);

/* Generic HTTP/HTTPS request helper (supports custom headers, POST body, URL allowlist & redirects) */
uint8_t *korra_http_req(const char *method, const char *url, const char *extra_hdr,
                        const uint8_t *req_body, size_t req_body_len,
                        size_t max_bytes, size_t *out_len, int *http_code_out,
                        char *ctype_out, size_t csz, bool allow_err_body,
                        bool (*url_validator)(const char *url),
                        char *err, size_t esz);
uint8_t *korra_http_req_ex(const char *method, const char *url, const char *extra_hdr,
                           const uint8_t *req_body, size_t req_body_len,
                           size_t max_bytes, size_t *out_len, int *http_code_out,
                           char *ctype_out, size_t csz, bool allow_err_body,
                           bool (*url_validator)(const char *url),
                           int timeout_sec, bool allow_lan,
                           char *err, size_t esz);

/* Album-first disambiguated Radio metadata enricher (Deezer Album + MusicBrainz MBID +
   ListenBrainz Similar Artists & MBID tags + Bandcamp + TheAudioDB + optional Discogs styles).
   Writes cache_dir/radio-meta.tsv incrementally without modifying audio files.
   force_before_ts == 0: incremental (skip cached & <7d errors);
   force_before_ts > 0:  re-enrich albums with updated_at < force_before_ts (resumable Re-enrich All).
   api_base_override is optional (NULL for live APIs; mock HTTP base URL for tests). */
bool korra_music_radio_enrich(const char *cache_dir, const char *discogs_token,
                              int64_t force_before_ts, const char *api_base_override);

/* Decode standard ID3v1 / Winamp extended genre index (0..191), or "" if unknown */
const char *korra_music_id3v1_genre(int idx);

/* Return MIME type for audio format */
const char *korra_music_mime(const char *fmt);

/* ListenBrainz API v1 native GnuTLS/HTTP client
   (uses https://api.listenbrainz.org, or <api_base_override>/lb-api in tests). */
bool korra_lb_validate_token(const char *api_base_override, const char *token,
                             char *user_out, size_t usz, char *err_out, size_t esz);

/* POST JSON payload to /1/submit-listens.
   Returns HTTP status code (200 on success, 400/401/429/5xx on server response),
   or -1 on network/DNS/TLS error. */
int korra_lb_submit_json(const char *api_base_override, const char *token,
                         const char *json_body, size_t body_len,
                         char *err_out, size_t esz);

/* Last.fm API 2.0 native GnuTLS/HTTP scrobbling client
   (uses https://ws.audioscrobbler.com/2.0/, or <api_base_override>/lfm-api/2.0/ in tests). */
typedef struct {
    int64_t  listened_at;
    uint32_t dur_s;
    uint16_t track_no;
    char     artist[128];
    char     title[192];
    char     album[160];
} korra_lfm_item_t;

bool korra_lfm_get_token(const char *api_base_override,
                         const char *api_key, const char *api_secret,
                         char *token_out, size_t tsz,
                         char *err_out, size_t esz);

/* Returns 1 on authorized session, 0 if still awaiting user approval (error 14),
   or -1 on error (sets err_out). */
int korra_lfm_get_session(const char *api_base_override,
                          const char *api_key, const char *api_secret,
                          const char *token,
                          char *sk_out, size_t sksz,
                          char *user_out, size_t usz,
                          char *err_out, size_t esz);

/* Returns 200 on success, 400/401/429/503 on Last.fm API error, or -1 on network error. */
int korra_lfm_update_now_playing(const char *api_base_override,
                                 const char *api_key, const char *api_secret, const char *sk,
                                 const korra_lfm_item_t *item,
                                 char *err_out, size_t esz);

int korra_lfm_scrobble_batch(const char *api_base_override,
                             const char *api_key, const char *api_secret, const char *sk,
                             const korra_lfm_item_t *items, size_t count,
                             char *err_out, size_t esz);

#endif
