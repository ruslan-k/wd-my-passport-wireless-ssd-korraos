#ifndef KORRA_SYNCTHING_H
#define KORRA_SYNCTHING_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int   status; /* HTTP status code (200, 400, 502, ...) */
    char *json;   /* heap-allocated JSON body (caller frees) */
} korra_sync_resp_t;

korra_sync_resp_t korra_sync_get_status(const char *cfg_dir, const char *data_root, bool poll);
void korra_sync_invalidate(void);
korra_sync_resp_t korra_sync_post_config(const char *cfg_dir, const char *data_root, const char *body);
korra_sync_resp_t korra_sync_post_device(const char *cfg_dir, const char *body);
korra_sync_resp_t korra_sync_post_folder(const char *cfg_dir, const char *data_root, const char *body);
korra_sync_resp_t korra_sync_get_ignores(const char *cfg_dir, const char *folder_id);
korra_sync_resp_t korra_sync_post_ignores(const char *cfg_dir, const char *body);
korra_sync_resp_t korra_sync_get_logs(void);

#endif
