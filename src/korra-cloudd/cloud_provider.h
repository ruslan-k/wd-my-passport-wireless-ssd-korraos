#ifndef KORRA_CLOUD_PROVIDER_H
#define KORRA_CLOUD_PROVIDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    char     id[48];
    char     name[64];
    char     provider[24];
    char     client_id[256];
    char     client_secret[256];
    char     access_token[1024];
    char     refresh_token[1024];
    int64_t  token_expiry;
    char     email[160];
    int64_t  quota_total;
    int64_t  quota_used;
    int64_t  quota_trash;
    char     device_code[512];
    char     user_code[64];
    char     verification_url[256];
    int64_t  device_expires;
    int      device_interval;
    char     pkce_verifier[160];
    char     pkce_redirect[256];
    bool     use_default_client;
} cloud_account_t;

typedef struct {
    int64_t total;
    int64_t used;
    int64_t trash;
    char    email[160];
} cloud_quota_t;

typedef struct {
    char     id[160];
    char     name[512];
    bool     is_dir;
    uint64_t size;
    int64_t  mtime;
} cloud_remote_item_t;

/* Callback supplying next upload chunk bytes (returns bytes read, 0 EOF, <0 error). */
typedef ssize_t (*cloud_read_fn)(void *ctx, uint64_t offset, uint8_t *buf, size_t len);
/* Callback receiving downloaded bytes (returns true to continue). */
typedef bool (*cloud_write_fn)(void *ctx, const uint8_t *buf, size_t len);
/* Checkpoint callback after each committed upload chunk (returns false to pause/stop). */
typedef bool (*cloud_progress_fn)(void *ctx, const char *session_uri, uint64_t uploaded, uint64_t total);

typedef struct cloud_provider_ops {
    const char *id;
    const char *display_name;
    bool (*refresh_auth)(cloud_account_t *acc, char *err, size_t err_sz);
    bool (*get_quota)(cloud_account_t *acc, cloud_quota_t *q, char *err, size_t err_sz);
    bool (*ensure_folder)(cloud_account_t *acc, const char *parent_id, const char *name,
                          char *id_out, size_t id_sz, char *err, size_t err_sz);
    bool (*move_item)(cloud_account_t *acc, const char *file_id,
                      const char *old_parent, const char *new_parent,
                      const char *new_name, char *err, size_t err_sz);
    bool (*delete_item)(cloud_account_t *acc, const char *file_id, char *err, size_t err_sz);
    bool (*upload_stream)(cloud_account_t *acc, const char *parent_id, const char *name,
                          const char *existing_file_id, uint64_t total_size,
                          char *session_uri_io, size_t uri_sz, uint64_t *uploaded_io,
                          cloud_read_fn reader, void *reader_ctx,
                          cloud_progress_fn progress, void *progress_ctx,
                          char *file_id_out, size_t id_sz,
                          bool *paused_out, char *err, size_t err_sz);
    bool (*download_stream)(cloud_account_t *acc, const char *file_id,
                            cloud_write_fn writer, void *writer_ctx,
                            char *err, size_t err_sz);
    bool (*list_folder)(cloud_account_t *acc, const char *folder_id,
                        cloud_remote_item_t **items_out, size_t *count_out,
                        char *err, size_t err_sz);
} cloud_provider_ops_t;

const cloud_provider_ops_t *cloud_find_provider(const char *id);
bool cloud_provider_save_hook_needed(const cloud_account_t *acc);
void gdrive_thread_cleanup(void);

/* Google Drive OAuth 2.0 helpers (RFC 8628 Device Flow + PKCE loopback copy-paste) */
bool gdrive_oauth_device_start(cloud_account_t *acc, char *err, size_t err_sz);
bool gdrive_oauth_device_poll(cloud_account_t *acc, bool *pending_out, char *err, size_t err_sz);
bool gdrive_oauth_pkce_url(cloud_account_t *acc, const char *redirect_uri, const char *state,
                           char *url_out, size_t url_sz, char *err, size_t err_sz);
bool gdrive_oauth_pkce_exchange(cloud_account_t *acc, const char *code_or_url, char *err, size_t err_sz);

/* JSON helpers shared by provider_gdrive.c and korra-cloudd.c */
size_t cloud_json_escape(const char *src, char *dst, size_t dst_sz);
bool cloud_json_get_str(const char *obj, const char *end, const char *key, char *out, size_t out_sz);
bool cloud_json_get_i64(const char *obj, const char *end, const char *key, int64_t *out);
bool cloud_json_get_bool(const char *obj, const char *end, const char *key, bool *out);
bool cloud_json_get_sub(const char *obj, const char *end, const char *key, const char **ss, const char **se);

#endif
