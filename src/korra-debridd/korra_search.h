#ifndef KORRA_SEARCH_H
#define KORRA_SEARCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    char id[48], name[96], protocol[16], type[16], url[512], key[256];
} search_indexer_t;
typedef struct {
    char idx_id[48], idx_name[96], protocol[16], title[512], dl[1024], ih[48], pubdate[64], category[128];
    int64_t size, seeds, peers;
    int idx;
} sr_result_t;
typedef struct g_br_ctx g_br_ctx_t;
typedef g_br_ctx_t search_ctx_t;
#define SI_MAX 96

g_br_ctx_t *search_create(const char *cfg_path);
int search_start(g_br_ctx_t *s);
void search_stop(g_br_ctx_t *s);
void search_destroy(g_br_ctx_t *s);
void search_reload(g_br_ctx_t *s);
bool search_authorize(g_br_ctx_t *s, const char *key, uint32_t ip);

#endif
