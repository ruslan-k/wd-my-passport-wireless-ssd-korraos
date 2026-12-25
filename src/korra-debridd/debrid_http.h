#ifndef DEBRID_HTTP_H
#define DEBRID_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int    status;
    char  *body;
    size_t body_len;
    char   location[1024];
    char   content_disp[256];
    char   error[128];
} dhttp_resp_t;

typedef bool (*dhttp_prog_cb)(uint64_t done, uint64_t total, uint32_t speed_bps, void *ctx);

/* Initialize / cleanup global GnuTLS trust store */
bool dhttp_global_init(void);
void dhttp_global_cleanup(void);
void dhttp_set_strict_ssrf(bool enable);

void dhttp_resp_free(dhttp_resp_t *r);

/* Execute HTTP/HTTPS request (follows up to 6 redirects; strips Authorization on cross-host redirect) */
bool dhttp_request(const char *method, const char *url,
                   const char *extra_headers,
                   const char *content_type,
                   const void *body, size_t body_len,
                   size_t max_resp_bytes,
                   dhttp_resp_t *out);

/* Build multipart/form-data payload with optional text field(s) and optional binary file */
typedef struct {
    const char *name;
    const char *value;
} dhttp_form_field_t;

uint8_t *dhttp_build_multipart(const char *boundary,
                               const dhttp_form_field_t *fields, size_t nfields,
                               const char *file_field, const char *filename,
                               const uint8_t *file_data, size_t file_len,
                               size_t *out_len);

/* Stream URL directly to part_path with Range resume (64 KiB buffer, follows redirects).
   Returns true on full completion; sets out_filename if Content-Disposition present. */
bool dhttp_download_file(const char *url, const char *extra_headers,
                         const char *part_path,
                         dhttp_prog_cb prog_cb, void *prog_ctx,
                         char *out_filename, size_t fn_sz,
                         char *err_out, size_t err_sz);

/* URL-encode helper */
void dhttp_url_encode(const char *in, char *out, size_t osz);

#endif
