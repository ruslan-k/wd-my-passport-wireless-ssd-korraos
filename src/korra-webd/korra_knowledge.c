/*
 * KorraOS Offline Knowledge Backend:
 *   - ZIM archive discovery & bounded LRU handle cache (OpenZIM v5/v6)
 *   - PMTiles v3 header & metadata inspector (World offline vector/raster maps)
 *   - LastbookData detector, curated survival topics reader & SQLite FTS5 search
 *   - Strict filename / HTTPS URL validators for resumable pack downloader
 */

#define _GNU_SOURCE
#include "korra_knowledge.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

#ifdef KORRA_ZSTD
#include <zstd.h>
#endif

#ifdef KORRA_SQLITE
#include <sqlite3.h>
#endif

#define PMTILES_HEADER_SIZE   127U
#define PMTILES_MAX_META_LEN  (256U * 1024U)
#define ZIM_HANDLE_CACHE_MAX  32
#define ZIM_ACTIVE_HANDLE_MAX 2
#define MAP_ID_CACHE_MAX      8

static uint64_t fnv1a_64(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

static void make_path_id(const char *path, char out[17]) {
    snprintf(out, 17, "%016llx", (unsigned long long)fnv1a_64(path));
}

static bool has_ext_ci(const char *name, const char *ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl <= el) return false;
    return strcasecmp(name + nl - el, ext) == 0;
}

static inline uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline int32_t rd_le_i32(const uint8_t *p) {
    return (int32_t)rd_le32(p);
}

static inline uint64_t rd_le64(const uint8_t *p) {
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

/* ---- ZIM Handle & Map ID LRU Caches ---- */

typedef struct {
    bool             valid;
    char             id[17];
    char             path[640];
    ino_t            ino;
    off_t            size;
    time_t           mtime;
    uint64_t         tick;
    uint64_t         handle_tick;
    time_t           last_used;
    korra_zim_t     *handle;
    bool             has_info;
    korra_zim_info_t info;
} zim_handle_slot_t;

typedef struct {
    bool     valid;
    char     id[17];
    char     path[640];
    uint64_t tick;
} map_id_slot_t;

static zim_handle_slot_t g_zim_cache[ZIM_HANDLE_CACHE_MAX];
static map_id_slot_t     g_map_id_cache[MAP_ID_CACHE_MAX];
static uint64_t g_zim_tick = 0;

static void zim_trim_heap(void) {
#ifdef __GLIBC__
    (void)malloc_trim(0);
#endif
}

static void zim_enforce_active_limit(int keep_idx) {
    for (;;) {
        int open_cnt = 0;
        int lru_idx = -1;
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
            if (g_zim_cache[i].valid && g_zim_cache[i].handle) {
                open_cnt++;
                if (i != keep_idx && g_zim_cache[i].handle_tick < oldest) {
                    oldest = g_zim_cache[i].handle_tick;
                    lru_idx = i;
                }
            }
        }
        if (open_cnt <= ZIM_ACTIVE_HANDLE_MAX || lru_idx < 0) break;
        korra_zim_close(g_zim_cache[lru_idx].handle);
        g_zim_cache[lru_idx].handle = NULL;
        g_zim_cache[lru_idx].last_used = 0;
        zim_trim_heap();
    }
}

void korra_knowledge_zim_cache_clear(void) {
    bool freed = false;
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid) {
            if (g_zim_cache[i].handle) {
                korra_zim_close(g_zim_cache[i].handle);
                freed = true;
            }
            memset(&g_zim_cache[i], 0, sizeof(g_zim_cache[i]));
        }
    }
    memset(g_map_id_cache, 0, sizeof(g_map_id_cache));
    if (freed) zim_trim_heap();
}

int korra_knowledge_zim_reap_idle(int idle_sec) {
    if (idle_sec < 0) idle_sec = 0;
    time_t now = time(NULL);
    int closed = 0;
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid && g_zim_cache[i].handle) {
            if (idle_sec == 0 || (now >= g_zim_cache[i].last_used && (now - g_zim_cache[i].last_used) >= idle_sec)) {
                korra_zim_close(g_zim_cache[i].handle);
                g_zim_cache[i].handle = NULL;
                g_zim_cache[i].last_used = 0;
                closed++;
            }
        }
    }
    if (closed > 0) zim_trim_heap();
    return closed;
}

static zim_handle_slot_t *zim_find_or_alloc_slot(const char *path, const struct stat *st) {
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid && strcmp(g_zim_cache[i].path, path) == 0) {
            if (g_zim_cache[i].ino == st->st_ino &&
                g_zim_cache[i].size == st->st_size &&
                g_zim_cache[i].mtime == st->st_mtime) {
                g_zim_cache[i].tick = ++g_zim_tick;
                return &g_zim_cache[i];
            }
            if (g_zim_cache[i].handle) korra_zim_close(g_zim_cache[i].handle);
            memset(&g_zim_cache[i], 0, sizeof(g_zim_cache[i]));
            break;
        }
    }

    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (!g_zim_cache[i].valid) { slot = i; break; }
        /* Prefer evicting metadata-only slots before active open handles */
        if (!g_zim_cache[i].handle && g_zim_cache[i].tick < oldest) {
            oldest = g_zim_cache[i].tick;
            slot = i;
        }
    }
    if (slot < 0) {
        oldest = UINT64_MAX;
        for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
            if (g_zim_cache[i].tick < oldest) {
                oldest = g_zim_cache[i].tick;
                slot = i;
            }
        }
    }
    if (g_zim_cache[slot].valid && g_zim_cache[slot].handle) {
        korra_zim_close(g_zim_cache[slot].handle);
    }
    memset(&g_zim_cache[slot], 0, sizeof(g_zim_cache[slot]));
    g_zim_cache[slot].valid = true;
    make_path_id(path, g_zim_cache[slot].id);
    snprintf(g_zim_cache[slot].path, sizeof(g_zim_cache[slot].path), "%.639s", path);
    g_zim_cache[slot].ino = st->st_ino;
    g_zim_cache[slot].size = st->st_size;
    g_zim_cache[slot].mtime = st->st_mtime;
    g_zim_cache[slot].tick = ++g_zim_tick;
    return &g_zim_cache[slot];
}

/* Inspect ZIM metadata without leaving the file descriptor or 2 MiB cluster buffers pinned in RAM. */
static bool zim_get_cached_info(const char *path, korra_zim_info_t *out) {
    if (!path || !path[0] || !out) return false;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;

    zim_handle_slot_t *slot = zim_find_or_alloc_slot(path, &st);
    if (!slot) return false;
    if (slot->has_info) {
        *out = slot->info;
        return true;
    }
    if (slot->handle) {
        if (!korra_zim_inspect(slot->handle, &slot->info)) return false;
        slot->has_info = true;
        *out = slot->info;
        return true;
    }
    korra_zim_t *z = korra_zim_open(path);
    if (!z) return false;
    bool ok = korra_zim_inspect(z, &slot->info);
    korra_zim_close(z);
    zim_trim_heap();
    if (!ok) return false;
    slot->has_info = true;
    *out = slot->info;
    return true;
}

static zim_handle_slot_t *zim_acquire_slot(const char *path) {
    if (!path || !path[0]) return NULL;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;

    zim_handle_slot_t *slot = zim_find_or_alloc_slot(path, &st);
    if (!slot) return NULL;
    int idx = (int)(slot - g_zim_cache);

    if (!slot->handle) {
        korra_zim_t *z = korra_zim_open(path);
        if (!z) return NULL;
        slot->handle = z;
    }
    slot->handle_tick = ++g_zim_tick;
    slot->last_used = time(NULL);
    zim_enforce_active_limit(idx);
    return slot;
}

korra_zim_t *korra_knowledge_zim_acquire(const char *path) {
    zim_handle_slot_t *s = zim_acquire_slot(path);
    return s ? s->handle : NULL;
}

/* ---- LastbookData Layout Resolution ---- */

static void resolve_lastbook_layout(const char *lastbook_dir, korra_lb_status_t *st) {
    memset(st, 0, sizeof(*st));
    if (!lastbook_dir || !lastbook_dir[0]) return;

    /* Check <lastbook_dir>/library-data OR <lastbook_dir>/LastbookData/library-data OR direct */
    const char *candidates[3];
    char nested[560];
    snprintf(nested, sizeof(nested), "%.500s/LastbookData", lastbook_dir);
    candidates[0] = lastbook_dir;
    candidates[1] = nested;
    candidates[2] = NULL;

    for (int i = 0; candidates[i]; i++) {
        char ddir[560];
        snprintf(ddir, sizeof(ddir), "%.500s/library-data", candidates[i]);
        struct stat sb;
        if (stat(ddir, &sb) == 0 && S_ISDIR(sb.st_mode)) {
            snprintf(st->root_dir, sizeof(st->root_dir), "%.511s", candidates[i]);
            snprintf(st->data_dir, sizeof(st->data_dir), "%.511s", ddir);
            break;
        }
    }
    if (!st->data_dir[0]) {
        /* Also check if user put search.sqlite or topics directly inside lastbook_dir */
        char probe[560];
        snprintf(probe, sizeof(probe), "%.500s/search.sqlite", lastbook_dir);
        struct stat sb;
        if (stat(probe, &sb) == 0 && S_ISREG(sb.st_mode)) {
            snprintf(st->root_dir, sizeof(st->root_dir), "%.511s", lastbook_dir);
            snprintf(st->data_dir, sizeof(st->data_dir), "%.511s", lastbook_dir);
        } else {
            return;
        }
    }

    struct stat sb;
    snprintf(st->search_db, sizeof(st->search_db), "%.511s/search.sqlite", st->data_dir);
    if (stat(st->search_db, &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size > 0) {
        st->has_search_db = true;
    }

    char cat[560];
    snprintf(cat, sizeof(cat), "%.511s/catalog.json", st->data_dir);
    if (stat(cat, &sb) == 0 && S_ISREG(sb.st_mode)) {
        st->has_catalog = true;
    }

    /* Check topic manifests in content/topics, library-data/topics, or topics */
    char tcand[3][560];
    snprintf(tcand[0], sizeof(tcand[0]), "%.511s/content/topics", st->root_dir);
    snprintf(tcand[1], sizeof(tcand[1]), "%.511s/topics", st->data_dir);
    snprintf(tcand[2], sizeof(tcand[2]), "%.511s/topics", st->root_dir);
    for (int i = 0; i < 3; i++) {
        DIR *d = opendir(tcand[i]);
        if (!d) continue;
        uint32_t cnt = 0;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            if (has_ext_ci(e->d_name, ".json")) cnt++;
        }
        closedir(d);
        if (cnt > 0) {
            snprintf(st->topics_dir, sizeof(st->topics_dir), "%.511s", tcand[i]);
            st->has_topics = true;
            st->topic_count = cnt;
            break;
        }
    }

    st->installed = st->has_search_db || st->has_topics || st->has_catalog;
}

void korra_lastbook_get_status(const char *lastbook_dir, korra_lb_status_t *st) {
    resolve_lastbook_layout(lastbook_dir, st);
}

/* ---- ZIM Directory Scanner ---- */

static void scan_zim_dir(const char *dir_path, const char *source, int depth,
                         korra_zim_entry_t **arr, size_t *cnt, size_t *cap) {
    if (!dir_path || !dir_path[0] || depth > 2) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char full[640];
        int n = snprintf(full, sizeof(full), "%.500s/%.128s", dir_path, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 2) scan_zim_dir(full, source, depth + 1, arr, cnt, cap);
            continue;
        }
        if (!S_ISREG(st.st_mode) || !has_ext_ci(e->d_name, ".zim")) continue;

        /* Skip duplicate paths */
        bool dup = false;
        for (size_t i = 0; i < *cnt; i++) {
            if (strcmp((*arr)[i].full_path, full) == 0) { dup = true; break; }
        }
        if (dup) continue;

        korra_zim_info_t info;
        if (!zim_get_cached_info(full, &info)) continue;

        if (*cnt >= *cap) {
            size_t ncap = (*cap) ? (*cap) * 2 : 16;
            korra_zim_entry_t *na = realloc(*arr, ncap * sizeof(*na));
            if (!na) break;
            *arr = na;
            *cap = ncap;
        }
        korra_zim_entry_t *ent = &(*arr)[(*cnt)++];
        memset(ent, 0, sizeof(*ent));
        make_path_id(full, ent->id);
        snprintf(ent->filename, sizeof(ent->filename), "%.255s", e->d_name);
        snprintf(ent->full_path, sizeof(ent->full_path), "%.639s", full);
        snprintf(ent->source, sizeof(ent->source), "%.15s", source);
        ent->info = info;
        if (ent->info.title[0] == '\0') {
            snprintf(ent->info.title, sizeof(ent->info.title), "%.255s", e->d_name);
        }
    }
    closedir(d);
}

static int cmp_zim_entry(const void *a, const void *b) {
    const korra_zim_entry_t *ea = (const korra_zim_entry_t *)a;
    const korra_zim_entry_t *eb = (const korra_zim_entry_t *)b;
    return strcasecmp(ea->info.title, eb->info.title);
}

size_t korra_knowledge_list_zims(const char *knowledge_dir, const char *lastbook_dir,
                                 korra_zim_entry_t **out) {
    *out = NULL;
    korra_zim_entry_t *arr = NULL;
    size_t cnt = 0, cap = 0;

    if (knowledge_dir && knowledge_dir[0]) {
        char zdir[560];
        snprintf(zdir, sizeof(zdir), "%.500s/ZIM", knowledge_dir);
        scan_zim_dir(zdir, "zim", 0, &arr, &cnt, &cap);
        /* Also accept .zim files placed directly at knowledge_dir root */
        scan_zim_dir(knowledge_dir, "zim", 2, &arr, &cnt, &cap);
    }

    if (lastbook_dir && lastbook_dir[0]) {
        korra_lb_status_t lbst;
        resolve_lastbook_layout(lastbook_dir, &lbst);
        if (lbst.data_dir[0]) {
            char cdir[560];
            snprintf(cdir, sizeof(cdir), "%.511s/collections", lbst.data_dir);
            scan_zim_dir(cdir, "lastbook", 0, &arr, &cnt, &cap);
        }
    }

    if (cnt > 1) qsort(arr, cnt, sizeof(*arr), cmp_zim_entry);
    *out = arr;
    return cnt;
}

static bool find_file_id_in_dir(const char *dir_path, const char *ext, int depth,
                                const char *target_id, char *path_out, size_t psz) {
    if (!dir_path || !dir_path[0] || depth > 2) return false;
    DIR *d = opendir(dir_path);
    if (!d) return false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char full[640];
        int n = snprintf(full, sizeof(full), "%.500s/%.128s", dir_path, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 2 && find_file_id_in_dir(full, ext, depth + 1, target_id, path_out, psz)) {
                closedir(d);
                return true;
            }
            continue;
        }
        if (!S_ISREG(st.st_mode) || !has_ext_ci(e->d_name, ext)) continue;
        char id[17];
        make_path_id(full, id);
        if (strcmp(id, target_id) == 0) {
            snprintf(path_out, psz, "%s", full);
            closedir(d);
            return true;
        }
    }
    closedir(d);
    return false;
}

bool korra_knowledge_find_zim(const char *knowledge_dir, const char *lastbook_dir,
                              const char *id, char *path_out, size_t psz) {
    if (!id || strlen(id) != 16 || !path_out || psz < 2) return false;

    /* Fast path: O(1) lookup in open handle cache (0 directory scans, 0 other ZIM opens) */
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid && strcmp(g_zim_cache[i].id, id) == 0) {
            if (access(g_zim_cache[i].path, R_OK) == 0) {
                snprintf(path_out, psz, "%s", g_zim_cache[i].path);
                return true;
            }
            korra_zim_close(g_zim_cache[i].handle);
            memset(&g_zim_cache[i], 0, sizeof(g_zim_cache[i]));
            break;
        }
    }

    if (knowledge_dir && knowledge_dir[0]) {
        char zdir[560];
        snprintf(zdir, sizeof(zdir), "%.500s/ZIM", knowledge_dir);
        if (find_file_id_in_dir(zdir, ".zim", 0, id, path_out, psz)) return true;
        if (find_file_id_in_dir(knowledge_dir, ".zim", 2, id, path_out, psz)) return true;
    }
    if (lastbook_dir && lastbook_dir[0]) {
        korra_lb_status_t lbst;
        resolve_lastbook_layout(lastbook_dir, &lbst);
        if (lbst.data_dir[0]) {
            char cdir[560];
            snprintf(cdir, sizeof(cdir), "%.511s/collections", lbst.data_dir);
            if (find_file_id_in_dir(cdir, ".zim", 0, id, path_out, psz)) return true;
        }
    }
    return false;
}

/* ---- PMTiles v3 Header & Metadata Inspector ---- */

bool korra_pmtiles_parse_header_buf(const uint8_t *buf, size_t len,
                                    korra_pmtiles_info_t *out) {
    if (!buf || len < PMTILES_HEADER_SIZE || !out) return false;
    if (memcmp(buf, "PMTiles", 7) != 0) return false;
    uint8_t ver = buf[7];
    if (ver != 3) return false;

    out->version     = ver;
    out->tile_type   = buf[99];
    out->min_zoom    = buf[100];
    out->max_zoom    = buf[101];
    out->min_lon     = (double)rd_le_i32(buf + 102) / 1e7;
    out->min_lat     = (double)rd_le_i32(buf + 106) / 1e7;
    out->max_lon     = (double)rd_le_i32(buf + 110) / 1e7;
    out->max_lat     = (double)rd_le_i32(buf + 114) / 1e7;
    out->center_zoom = buf[118];
    out->center_lon  = (double)rd_le_i32(buf + 119) / 1e7;
    out->center_lat  = (double)rd_le_i32(buf + 123) / 1e7;
    if (out->max_zoom > 24) out->max_zoom = 24;
    if (out->min_zoom > out->max_zoom) out->min_zoom = 0;
    return true;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool extract_json_string_field(const char *json, const char *key,
                                      char *out, size_t osz) {
    if (!json || !key || !out || osz < 2) return false;
    out[0] = '\0';
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < osz) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n' || *p == 'r' || *p == 't') {
                out[j++] = ' ';
                p++;
            } else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                int h0 = hex_val(p[1]), h1 = hex_val(p[2]), h2 = hex_val(p[3]), h3 = hex_val(p[4]);
                if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                    uint32_t cp = ((uint32_t)h0 << 12) | ((uint32_t)h1 << 8) | ((uint32_t)h2 << 4) | (uint32_t)h3;
                    p += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u' && p[2] && p[3] && p[4] && p[5]) {
                        int l0 = hex_val(p[2]), l1 = hex_val(p[3]), l2 = hex_val(p[4]), l3 = hex_val(p[5]);
                        if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
                            uint32_t lo = ((uint32_t)l0 << 12) | ((uint32_t)l1 << 8) | ((uint32_t)l2 << 4) | (uint32_t)l3;
                            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000U + (((cp - 0xD800U) << 10) | (lo - 0xDC00U));
                                p += 6;
                            }
                        }
                    }
                    if (cp < 0x80) {
                        out[j++] = (cp >= 0x20) ? (char)cp : ' ';
                    } else if (cp < 0x800 && j + 2 < osz) {
                        out[j++] = (char)(0xC0U | (cp >> 6));
                        out[j++] = (char)(0x80U | (cp & 0x3FU));
                    } else if (cp < 0x10000 && j + 3 < osz) {
                        out[j++] = (char)(0xE0U | (cp >> 12));
                        out[j++] = (char)(0x80U | ((cp >> 6) & 0x3FU));
                        out[j++] = (char)(0x80U | (cp & 0x3FU));
                    } else if (cp <= 0x10FFFF && j + 4 < osz) {
                        out[j++] = (char)(0xF0U | (cp >> 18));
                        out[j++] = (char)(0x80U | ((cp >> 12) & 0x3FU));
                        out[j++] = (char)(0x80U | ((cp >> 6) & 0x3FU));
                        out[j++] = (char)(0x80U | (cp & 0x3FU));
                    }
                } else {
                    out[j++] = *p++;
                }
            } else {
                out[j++] = *p++;
            }
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = '\0';
    return out[0] != '\0';
}

static bool gzip_inflate_buf(const uint8_t *in, size_t in_len,
                             uint8_t **out_buf, size_t *out_len) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, 15 + 32) != Z_OK) return false;
    size_t cap = in_len * 4 + 4096;
    if (cap > 512U * 1024U) cap = 512U * 1024U;
    uint8_t *out = malloc(cap + 1);
    if (!out) { inflateEnd(&zs); return false; }

    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)in_len;
    size_t len = 0;
    int rc = Z_OK;
    while (rc == Z_OK) {
        if (len >= cap) {
            if (cap >= 512U * 1024U) { rc = Z_BUF_ERROR; break; }
            size_t ncap = cap * 2;
            if (ncap > 512U * 1024U) ncap = 512U * 1024U;
            uint8_t *nb = realloc(out, ncap + 1);
            if (!nb) { rc = Z_MEM_ERROR; break; }
            out = nb;
            cap = ncap;
        }
        zs.next_out = out + len;
        zs.avail_out = (uInt)(cap - len);
        rc = inflate(&zs, Z_NO_FLUSH);
        len = cap - zs.avail_out;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) { free(out); return false; }
    out[len] = '\0';
    *out_buf = out;
    *out_len = len;
    return true;
}

bool korra_pmtiles_inspect(const char *path, korra_pmtiles_info_t *out) {
    if (!path || !out) return false;
    memset(out, 0, sizeof(*out));
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)PMTILES_HEADER_SIZE) {
        close(fd);
        return false;
    }

    uint8_t hdr[PMTILES_HEADER_SIZE];
    ssize_t n = pread(fd, hdr, sizeof(hdr), 0);
    if (n != (ssize_t)sizeof(hdr) || !korra_pmtiles_parse_header_buf(hdr, sizeof(hdr), out)) {
        close(fd);
        return false;
    }

    out->file_size = (uint64_t)st.st_size;
    out->mtime = (int64_t)st.st_mtime;
    make_path_id(path, out->id);
    const char *base = strrchr(path, '/');
    snprintf(out->filename, sizeof(out->filename), "%.255s", base ? base + 1 : path);
    snprintf(out->full_path, sizeof(out->full_path), "%.639s", path);

    if (out->tile_type != 1) {
        snprintf(out->schema, sizeof(out->schema), "raster");
    } else {
        snprintf(out->schema, sizeof(out->schema), "protomaps");
    }

    /* Read JSON metadata section if present & bounded */
    uint64_t meta_off = rd_le64(hdr + 24);
    uint64_t meta_len = rd_le64(hdr + 32);
    uint8_t internal_comp = hdr[97];
    if (meta_len > 0 && meta_len <= PMTILES_MAX_META_LEN &&
        meta_off <= (uint64_t)st.st_size && meta_len <= (uint64_t)st.st_size - meta_off) {
        uint8_t *raw = malloc((size_t)meta_len + 1);
        if (raw) {
            ssize_t mn = pread(fd, raw, (size_t)meta_len, (off_t)meta_off);
            if (mn == (ssize_t)meta_len) {
                raw[meta_len] = '\0';
                char *meta_json = NULL;
                if (internal_comp == 1) {
                    meta_json = (char *)raw;
                    raw = NULL;
                } else if (internal_comp == 2) {
                    uint8_t *inf = NULL;
                    size_t ilen = 0;
                    if (gzip_inflate_buf(raw, (size_t)meta_len, &inf, &ilen)) {
                        meta_json = (char *)inf;
                    }
                }
                if (meta_json) {
                    (void)extract_json_string_field(meta_json, "name", out->name, sizeof(out->name));
                    (void)extract_json_string_field(meta_json, "description", out->description, sizeof(out->description));
                    (void)extract_json_string_field(meta_json, "attribution", out->attribution, sizeof(out->attribution));
                    if (out->tile_type == 1) {
                        if (strstr(meta_json, "\"earth\"") || strstr(meta_json, "\"roads\"") ||
                            strstr(meta_json, "\"places\"") || strcasestr(meta_json, "protomaps")) {
                            snprintf(out->schema, sizeof(out->schema), "protomaps");
                        } else if (strstr(meta_json, "\"transportation\"") || strstr(meta_json, "\"place\"") ||
                                   strcasestr(meta_json, "openmaptiles")) {
                            snprintf(out->schema, sizeof(out->schema), "openmaptiles");
                        }
                    }
                    free(meta_json);
                }
            }
            free(raw);
        }
    }

    if (out->name[0] == '\0') {
        snprintf(out->name, sizeof(out->name), "%.159s", out->filename);
    }
    close(fd);
    return true;
}

static void scan_maps_dir(const char *dir_path, korra_pmtiles_info_t **arr,
                          size_t *cnt, size_t *cap) {
    if (!dir_path || !dir_path[0]) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (!has_ext_ci(e->d_name, ".pmtiles")) continue;
        char full[640];
        int n = snprintf(full, sizeof(full), "%.500s/%.128s", dir_path, e->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;
        korra_pmtiles_info_t info;
        if (!korra_pmtiles_inspect(full, &info)) continue;

        bool dup = false;
        for (size_t i = 0; i < *cnt; i++) {
            if (strcmp((*arr)[i].full_path, full) == 0) { dup = true; break; }
        }
        if (dup) continue;

        if (*cnt >= *cap) {
            size_t ncap = (*cap) ? (*cap) * 2 : 8;
            korra_pmtiles_info_t *na = realloc(*arr, ncap * sizeof(*na));
            if (!na) break;
            *arr = na;
            *cap = ncap;
        }
        (*arr)[(*cnt)++] = info;
    }
    closedir(d);
}

static int cmp_map_entry(const void *a, const void *b) {
    const korra_pmtiles_info_t *ma = (const korra_pmtiles_info_t *)a;
    const korra_pmtiles_info_t *mb = (const korra_pmtiles_info_t *)b;
    /* Largest (e.g. world planet) first */
    if (mb->file_size > ma->file_size) return 1;
    if (mb->file_size < ma->file_size) return -1;
    return strcasecmp(ma->name, mb->name);
}

size_t korra_knowledge_list_maps(const char *knowledge_dir, const char *lastbook_dir,
                                 korra_pmtiles_info_t **out) {
    *out = NULL;
    korra_pmtiles_info_t *arr = NULL;
    size_t cnt = 0, cap = 0;

    if (knowledge_dir && knowledge_dir[0]) {
        char mdir[560];
        snprintf(mdir, sizeof(mdir), "%.500s/Maps", knowledge_dir);
        scan_maps_dir(mdir, &arr, &cnt, &cap);
        scan_maps_dir(knowledge_dir, &arr, &cnt, &cap);
    }
    if (lastbook_dir && lastbook_dir[0]) {
        korra_lb_status_t lbst;
        resolve_lastbook_layout(lastbook_dir, &lbst);
        if (lbst.data_dir[0]) {
            char mdir[560];
            snprintf(mdir, sizeof(mdir), "%.511s/maps", lbst.data_dir);
            scan_maps_dir(mdir, &arr, &cnt, &cap);
        }
    }

    if (cnt > 1) qsort(arr, cnt, sizeof(*arr), cmp_map_entry);
    *out = arr;
    return cnt;
}

static void map_id_cache_put(const char *id, const char *path) {
    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < MAP_ID_CACHE_MAX; i++) {
        if (!g_map_id_cache[i].valid || strcmp(g_map_id_cache[i].id, id) == 0) { slot = i; break; }
        if (g_map_id_cache[i].tick < oldest) { oldest = g_map_id_cache[i].tick; slot = i; }
    }
    g_map_id_cache[slot].valid = true;
    snprintf(g_map_id_cache[slot].id, sizeof(g_map_id_cache[slot].id), "%.16s", id);
    snprintf(g_map_id_cache[slot].path, sizeof(g_map_id_cache[slot].path), "%.639s", path);
    g_map_id_cache[slot].tick = ++g_zim_tick;
}

bool korra_knowledge_find_map(const char *knowledge_dir, const char *lastbook_dir,
                              const char *id, char *path_out, size_t psz) {
    if (!id || strlen(id) != 16 || !path_out || psz < 2) return false;
    for (int i = 0; i < MAP_ID_CACHE_MAX; i++) {
        if (g_map_id_cache[i].valid && strcmp(g_map_id_cache[i].id, id) == 0) {
            if (access(g_map_id_cache[i].path, R_OK) == 0) {
                g_map_id_cache[i].tick = ++g_zim_tick;
                snprintf(path_out, psz, "%s", g_map_id_cache[i].path);
                return true;
            }
            memset(&g_map_id_cache[i], 0, sizeof(g_map_id_cache[i]));
            break;
        }
    }
    bool found = false;
    if (knowledge_dir && knowledge_dir[0]) {
        char mdir[560];
        snprintf(mdir, sizeof(mdir), "%.500s/Maps", knowledge_dir);
        found = find_file_id_in_dir(mdir, ".pmtiles", 2, id, path_out, psz) ||
                find_file_id_in_dir(knowledge_dir, ".pmtiles", 2, id, path_out, psz);
    }
    if (!found && lastbook_dir && lastbook_dir[0]) {
        korra_lb_status_t lbst;
        resolve_lastbook_layout(lastbook_dir, &lbst);
        if (lbst.data_dir[0]) {
            char mdir[560];
            snprintf(mdir, sizeof(mdir), "%.511s/maps", lbst.data_dir);
            found = find_file_id_in_dir(mdir, ".pmtiles", 2, id, path_out, psz);
        }
    }
    if (found) map_id_cache_put(id, path_out);
    return found;
}

/* ---- LastbookData Topics JSON Reader ---- */

static int cmp_str_ptr(const void *a, const void *b) {
    return strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

bool korra_lastbook_read_topics_json(const char *lastbook_dir, char **json_out, size_t *len_out) {
    *json_out = NULL;
    *len_out = 0;
    korra_lb_status_t st;
    resolve_lastbook_layout(lastbook_dir, &st);
    if (!st.has_topics || !st.topics_dir[0]) {
        char *empty = strdup("[]");
        if (!empty) return false;
        *json_out = empty;
        *len_out = 2;
        return true;
    }

    DIR *d = opendir(st.topics_dir);
    if (!d) return false;
    char *names[128];
    size_t ncnt = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && ncnt < 128) {
        if (e->d_name[0] == '.') continue;
        if (!has_ext_ci(e->d_name, ".json")) continue;
        names[ncnt] = strdup(e->d_name);
        if (names[ncnt]) ncnt++;
    }
    closedir(d);
    if (ncnt > 1) qsort(names, ncnt, sizeof(names[0]), cmp_str_ptr);

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        for (size_t i = 0; i < ncnt; i++) free(names[i]);
        return false;
    }
    buf[len++] = '[';
    bool first = true;

    for (size_t i = 0; i < ncnt; i++) {
        char fp[768];
        snprintf(fp, sizeof(fp), "%.511s/%.240s", st.topics_dir, names[i]);
        free(names[i]);
        int fd = open(fp, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        struct stat sb;
        if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size <= 2 || sb.st_size > 262144) {
            close(fd);
            continue;
        }
        char *raw = malloc((size_t)sb.st_size + 1);
        if (!raw) { close(fd); continue; }
        ssize_t rn = read(fd, raw, (size_t)sb.st_size);
        close(fd);
        if (rn <= 0) { free(raw); continue; }
        raw[rn] = '\0';
        /* Quick sanity check that file starts with '{' */
        const char *p = raw;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != '{') { free(raw); continue; }

        size_t need = (size_t)rn + 4;
        if (len + need >= cap) {
            size_t ncap = cap * 2;
            while (ncap < len + need) ncap *= 2;
            if (ncap > 2U * 1024U * 1024U) { free(raw); break; }
            char *nb = realloc(buf, ncap);
            if (!nb) { free(raw); break; }
            buf = nb;
            cap = ncap;
        }
        if (!first) buf[len++] = ',';
        first = false;
        memcpy(buf + len, raw, (size_t)rn);
        len += (size_t)rn;
        free(raw);
    }

    buf[len++] = ']';
    buf[len] = '\0';
    *json_out = buf;
    *len_out = len;
    return true;
}

/* ---- LastbookData Catalog SQLite Index (from library-data/catalog.json) ---- */

#ifdef KORRA_SQLITE

static bool lb_ensure_parent_dir(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    char *sl = strrchr(tmp, '/');
    if (!sl || sl == tmp) return true;
    *sl = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return (mkdir(tmp, 0755) == 0 || errno == EEXIST);
}

static void lb_json_escape(const char *src, char *dst, size_t dsz) {
    if (!dst || dsz == 0) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 2 >= dsz) break;
            dst[j++] = '\\'; dst[j++] = (char)c;
        } else if (c < 0x20) {
            dst[j++] = ' ';
        } else {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

static bool lb_buf_fmt(char **buf, size_t *len, size_t *cap, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int need = vsnprintf(*buf + *len, *cap - *len, fmt, ap);
        va_end(ap);
        if (need < 0) return false;
        if (*len + (size_t)need < *cap) {
            *len += (size_t)need;
            return true;
        }
        size_t ncap = (*cap) * 2;
        while (ncap <= *len + (size_t)need) ncap *= 2;
        if (ncap > 2U * 1024U * 1024U) return false;
        char *nb = realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
}

static int64_t extract_json_i64_field(const char *json, const char *key) {
    if (!json || !key) return 0;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '-' && !isdigit((unsigned char)*p)) return 0;
    return strtoll(p, NULL, 10);
}

static void lb_format_cat_title(const char *slug, char *out, size_t osz) {
    if (!slug || !slug[0] || !out || osz < 2) {
        if (out && osz > 0) out[0] = '\0';
        return;
    }
    size_t j = 0;
    const char *p = slug;
    if (strncmp(p, "creator-", 8) == 0 && p[8]) {
        const char *pfx = "Creator: ";
        while (*pfx && j + 1 < osz) out[j++] = *pfx++;
        p += 8;
    }
    bool word_start = true;
    while (*p && j + 1 < osz) {
        unsigned char c = (unsigned char)*p++;
        if (c == '-' || c == '_') {
            if (j > 0 && out[j - 1] != ' ') out[j++] = ' ';
            word_start = true;
        } else {
            out[j++] = word_start ? (char)toupper(c) : (char)c;
            word_start = (c == ' ' || c == '/');
        }
    }
    out[j] = '\0';
}

static bool lb_url_slug_title(const char *url, char *out, size_t osz) {
    if (!url || !url[0] || !out || osz < 4) return false;
    out[0] = '\0';
    const char *p = strstr(url, "://");
    if (!p) return false;
    p = strchr(p + 3, '/');
    if (!p) return false;

    const char *end = p;
    while (*end && *end != '?' && *end != '#') end++;
    while (end > p && end[-1] == '/') end--;
    if (end <= p) return false;

    const char *seg = end;
    while (seg > p && seg[-1] != '/') seg--;
    size_t slen = (size_t)(end - seg);
    if (slen < 2 || slen > 160) return false;

    char raw[180];
    if (slen >= sizeof(raw)) slen = sizeof(raw) - 1;
    memcpy(raw, seg, slen);
    raw[slen] = '\0';

    /* Strip trailing .html/.htm/.pdf/.php; skip generic archive/download URLs */
    if (has_ext_ci(raw, ".zip") || has_ext_ci(raw, ".tar") || has_ext_ci(raw, ".gz") ||
        strcasecmp(raw, "download") == 0 || strcasecmp(raw, "index.html") == 0 ||
        strcasecmp(raw, "index.htm") == 0 || strcasecmp(raw, "watch") == 0) {
        return false;
    }
    char *dot = strrchr(raw, '.');
    if (dot && (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0 ||
                strcasecmp(dot, ".pdf") == 0 || strcasecmp(dot, ".php") == 0)) {
        *dot = '\0';
    }
    if (!raw[0]) return false;

    /* URL-decode %XX and Title-Case words */
    size_t j = 0;
    bool word_start = true;
    for (size_t i = 0; raw[i] && j + 1 < osz; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == '%' && raw[i + 1] && raw[i + 2]) {
            int h0 = hex_val(raw[i + 1]), h1 = hex_val(raw[i + 2]);
            if (h0 >= 0 && h1 >= 0) {
                c = (unsigned char)((h0 << 4) | h1);
                i += 2;
            }
        }
        if (c == '-' || c == '_' || c == '+') {
            if (j > 0 && out[j - 1] != ' ') out[j++] = ' ';
            word_start = true;
        } else if (c >= 0x20) {
            out[j++] = (word_start && c < 0x80) ? (char)toupper(c) : (char)c;
            word_start = (c == ' ');
        }
    }
    while (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
    return j >= 2;
}

static bool lb_path_suffix_label(const char *path, int64_t pages, char *out, size_t osz) {
    if (!path || !path[0] || !out || osz < 4) return false;
    const char *bn = strrchr(path, '/');
    bn = bn ? bn + 1 : path;
    /* Strip leading 32-hex MD5 + '_' prefix used in MIT OCW static_resources */
    size_t blen = strlen(bn);
    if (blen > 34 && bn[32] == '_') {
        bool all_hex = true;
        for (size_t i = 0; i < 32; i++) {
            if (hex_val(bn[i]) < 0) { all_hex = false; break; }
        }
        if (all_hex) bn += 33;
    }
    char stem[120];
    snprintf(stem, sizeof(stem), "%.119s", bn);
    char *dot = strrchr(stem, '.');
    if (dot && dot > stem) *dot = '\0';
    if (!stem[0]) return false;
    if (pages > 0) snprintf(out, osz, "%s · %" PRId64 "p", stem, pages);
    else snprintf(out, osz, "%s", stem);
    return true;
}

static bool lb_same_alnum(const char *a, const char *b) {
    if (!a || !b) return false;
    while (1) {
        while (*a && !isalnum((unsigned char)*a)) a++;
        while (*b && !isalnum((unsigned char)*b)) b++;
        if (!*a || !*b) return (!*a && !*b);
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++; b++;
    }
}

static bool lb_catalog_ensure_db(const char *cat_path, const char *cache_db) {
    struct stat sb;
    if (!cat_path || !cat_path[0] || !cache_db || !cache_db[0]) return false;
    if (stat(cat_path, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size <= 2) return false;

    char sig[768];
    snprintf(sig, sizeof(sig), "v3|%s|%lld|%lld", cat_path, (long long)sb.st_mtime, (long long)sb.st_size);

    /* Fast check: if cache_db already exists with matching signature, skip rebuild */
    sqlite3 *db = NULL;
    if (access(cache_db, R_OK) == 0 &&
        sqlite3_open_v2(cache_db, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_busy_timeout(db, 1500);
        sqlite3_stmt *st = NULL;
        bool fresh = false;
        if (sqlite3_prepare_v2(db, "SELECT v FROM meta WHERE k='sig';", -1, &st, NULL) == SQLITE_OK) {
            if (sqlite3_step(st) == SQLITE_ROW) {
                const char *v = (const char *)sqlite3_column_text(st, 0);
                if (v && strcmp(v, sig) == 0) fresh = true;
            }
            sqlite3_finalize(st);
        }
        sqlite3_close(db);
        if (fresh) return true;
    } else if (db) {
        sqlite3_close(db);
    }

    if (!lb_ensure_parent_dir(cache_db)) return false;
    char tmp_db[700];
    snprintf(tmp_db, sizeof(tmp_db), "%s.tmp.%ld", cache_db, (long)getpid());
    unlink(tmp_db);

    db = NULL;
    if (sqlite3_open_v2(tmp_db, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        unlink(tmp_db);
        return false;
    }
    sqlite3_busy_timeout(db, 3000);
    static const char *schema =
        "PRAGMA journal_mode=OFF;"
        "PRAGMA synchronous=OFF;"
        "PRAGMA cache_size=-1000;"
        "PRAGMA temp_store=FILE;"
        "CREATE TABLE meta (k TEXT PRIMARY KEY, v TEXT NOT NULL);"
        "CREATE TABLE items ("
        "  id         TEXT NOT NULL DEFAULT '',"
        "  title      TEXT NOT NULL,"
        "  kind       TEXT NOT NULL,"
        "  publisher  TEXT NOT NULL DEFAULT '',"
        "  collection TEXT NOT NULL DEFAULT '',"
        "  category   TEXT NOT NULL DEFAULT '',"
        "  path       TEXT NOT NULL,"
        "  src_url    TEXT NOT NULL DEFAULT '',"
        "  bytes      INTEGER NOT NULL DEFAULT 0,"
        "  pages      INTEGER NOT NULL DEFAULT 0,"
        "  duration   INTEGER NOT NULL DEFAULT 0"
        ");";
    if (sqlite3_exec(db, schema, NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        unlink(tmp_db);
        return false;
    }

    FILE *f = fopen(cat_path, "rb");
    if (!f) {
        sqlite3_close(db);
        unlink(tmp_db);
        return false;
    }
    char *iobuf = malloc(65536);
    if (iobuf) setvbuf(f, iobuf, _IOFBF, 65536);

    sqlite3_exec(db, "BEGIN;", NULL, NULL, NULL);
    sqlite3_stmt *ins = NULL;
    if (sqlite3_prepare_v2(db,
            "INSERT INTO items(id,title,kind,publisher,collection,category,path,src_url,bytes,pages,duration) "
            "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11);", -1, &ins, NULL) != SQLITE_OK) {
        fclose(f); free(iobuf); sqlite3_close(db); unlink(tmp_db);
        return false;
    }

    size_t ocap = 8192, olen = 0;
    char *obj = malloc(ocap);
    if (!obj) {
        sqlite3_finalize(ins); fclose(f); free(iobuf); sqlite3_close(db); unlink(tmp_db);
        return false;
    }

    int depth = 0;
    bool in_str = false, esc = false, overflow = false;
    int ch;
    while ((ch = fgetc(f)) != EOF) {
        if (depth == 0) {
            if (ch == '{') {
                depth = 1;
                olen = 0;
                in_str = false;
                esc = false;
                overflow = false;
                obj[olen++] = '{';
            }
            continue;
        }
        if (!overflow) {
            if (olen + 2 >= ocap) {
                if (ocap < 65536) {
                    size_t ncap = ocap * 2;
                    char *nb = realloc(obj, ncap);
                    if (nb) { obj = nb; ocap = ncap; }
                    else overflow = true;
                } else {
                    overflow = true;
                }
            }
            if (!overflow) obj[olen++] = (char)ch;
        }
        if (in_str) {
            if (esc) esc = false;
            else if (ch == '\\') esc = true;
            else if (ch == '"') in_str = false;
        } else {
            if (ch == '"') in_str = true;
            else if (ch == '{') depth++;
            else if (ch == '}') {
                depth--;
                if (depth == 0 && !overflow) {
                    obj[olen] = '\0';
                    char id[128] = "", title[256] = "", kind[32] = "";
                    char pub[160] = "", col[160] = "", cat[128] = "", path[512] = "", surl[512] = "";
                    (void)extract_json_string_field(obj, "id", id, sizeof(id));
                    (void)extract_json_string_field(obj, "title", title, sizeof(title));
                    (void)extract_json_string_field(obj, "kind", kind, sizeof(kind));
                    (void)extract_json_string_field(obj, "publisher", pub, sizeof(pub));
                    (void)extract_json_string_field(obj, "collection", col, sizeof(col));
                    (void)extract_json_string_field(obj, "category", cat, sizeof(cat));
                    (void)extract_json_string_field(obj, "path", path, sizeof(path));
                    (void)extract_json_string_field(obj, "source_url", surl, sizeof(surl));
                    if (path[0] && strcasecmp(kind, "metadata") != 0 && strcasecmp(kind, "zim") != 0) {
                        if (!cat[0]) snprintf(cat, sizeof(cat), "%.127s", col[0] ? col : "general");
                        /* Clean leading "| " titles (e.g. "| National Center for Home Food Preservation") */
                        char *tp = title;
                        while (*tp == ' ' || *tp == '|' || *tp == '-') tp++;
                        if (tp != title) memmove(title, tp, strlen(tp) + 1);
                        if (!title[0]) {
                            if (!lb_url_slug_title(surl, title, sizeof(title))) {
                                const char *bn = strrchr(path, '/');
                                snprintf(title, sizeof(title), "%.255s", bn ? bn + 1 : path);
                            }
                        }
                        if (!kind[0]) snprintf(kind, sizeof(kind), "doc");
                        int64_t bytes = extract_json_i64_field(obj, "bytes");
                        int64_t pages = extract_json_i64_field(obj, "pages");
                        int64_t dur   = extract_json_i64_field(obj, "duration");
                        sqlite3_reset(ins);
                        sqlite3_bind_text(ins, 1, id, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 2, title, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 3, kind, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 4, pub, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 5, col, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 6, cat, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 7, path, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 8, surl, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(ins, 9, bytes > 0 ? bytes : 0);
                        sqlite3_bind_int64(ins, 10, pages > 0 ? pages : 0);
                        sqlite3_bind_int64(ins, 11, dur > 0 ? dur : 0);
                        (void)sqlite3_step(ins);
                    }
                }
            }
        }
    }

    free(obj);
    sqlite3_finalize(ins);
    fclose(f);
    free(iobuf);

    /* Disambiguate duplicate titles within the same (category, kind) using source_url slug or filename */
    sqlite3_stmt *dq = NULL, *du = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT i.rowid, i.title, i.path, i.src_url, i.pages FROM items i "
            "JOIN (SELECT category, kind, title FROM items GROUP BY category, kind, title HAVING COUNT(*) > 1) d "
            "ON i.category = d.category AND i.kind = d.kind AND i.title = d.title;",
            -1, &dq, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "UPDATE items SET title=?1 WHERE rowid=?2;", -1, &du, NULL) == SQLITE_OK) {
        while (sqlite3_step(dq) == SQLITE_ROW) {
            int64_t rid = sqlite3_column_int64(dq, 0);
            const char *ot = (const char *)sqlite3_column_text(dq, 1);
            const char *op = (const char *)sqlite3_column_text(dq, 2);
            const char *ou = (const char *)sqlite3_column_text(dq, 3);
            int64_t pgs    = sqlite3_column_int64(dq, 4);
            if (!ot) continue;
            char slug[180] = "", nt[320] = "";
            if (ou && lb_url_slug_title(ou, slug, sizeof(slug)) && !lb_same_alnum(slug, ot)) {
                snprintf(nt, sizeof(nt), "%.120s — %.180s", ot, slug);
            } else if (op && lb_path_suffix_label(op, pgs, slug, sizeof(slug)) && !lb_same_alnum(slug, ot)) {
                snprintf(nt, sizeof(nt), "%.180s (%.120s)", ot, slug);
            }
            if (nt[0]) {
                sqlite3_reset(du);
                sqlite3_bind_text(du, 1, nt, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(du, 2, rid);
                (void)sqlite3_step(du);
            }
        }
    }
    if (dq) sqlite3_finalize(dq);
    if (du) sqlite3_finalize(du);

    sqlite3_stmt *ms = NULL;
    if (sqlite3_prepare_v2(db, "REPLACE INTO meta(k,v) VALUES('sig',?1);", -1, &ms, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ms, 1, sig, -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(ms);
        sqlite3_finalize(ms);
    }
    bool ok = (sqlite3_exec(db,
        "CREATE INDEX idx_lb_cat ON items(category, kind, title COLLATE NOCASE);"
        "COMMIT;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    if (!ok || rename(tmp_db, cache_db) != 0) {
        unlink(tmp_db);
        return false;
    }
    return true;
}

bool korra_lastbook_catalog_topics_json(const char *lastbook_dir, const char *cache_db,
                                        char **json_out, size_t *len_out,
                                        uint32_t *cat_cnt_out, uint32_t *item_cnt_out) {
    if (json_out) *json_out = NULL;
    if (len_out) *len_out = 0;
    if (cat_cnt_out) *cat_cnt_out = 0;
    if (item_cnt_out) *item_cnt_out = 0;

    korra_lb_status_t st;
    resolve_lastbook_layout(lastbook_dir, &st);
    if (!st.has_catalog || !st.data_dir[0]) return false;

    char cat_path[640];
    snprintf(cat_path, sizeof(cat_path), "%.511s/catalog.json", st.data_dir);
    if (!lb_catalog_ensure_db(cat_path, cache_db)) return false;

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(cache_db, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return false;
    }
    sqlite3_busy_timeout(db, 1500);

    size_t cap = 4096, len = 0;
    char *buf = json_out ? malloc(cap) : NULL;
    if (json_out && !buf) { sqlite3_close(db); return false; }
    if (buf) buf[len++] = '[';

    sqlite3_stmt *q = NULL;
    uint32_t cats = 0, total_items = 0;
    if (sqlite3_prepare_v2(db,
            "SELECT category, COUNT(*), "
            "SUM(CASE WHEN kind='pdf' THEN 1 ELSE 0 END), "
            "SUM(CASE WHEN kind='html' THEN 1 ELSE 0 END), "
            "SUM(CASE WHEN kind='video' THEN 1 ELSE 0 END), "
            "SUM(bytes) "
            "FROM items GROUP BY category ORDER BY COUNT(*) DESC, category ASC;",
            -1, &q, NULL) == SQLITE_OK) {
        while (sqlite3_step(q) == SQLITE_ROW) {
            const char *cat = (const char *)sqlite3_column_text(q, 0);
            int64_t cnt = sqlite3_column_int64(q, 1);
            int64_t pdfs = sqlite3_column_int64(q, 2);
            int64_t htmls = sqlite3_column_int64(q, 3);
            int64_t vids = sqlite3_column_int64(q, 4);
            int64_t bytes = sqlite3_column_int64(q, 5);
            if (!cat || !cat[0] || cnt <= 0) continue;
            cats++;
            total_items += (uint32_t)cnt;
            if (buf) {
                char pretty[180], ecat[260], etitle[360], esum[256];
                lb_format_cat_title(cat, pretty, sizeof(pretty));
                lb_json_escape(cat, ecat, sizeof(ecat));
                lb_json_escape(pretty, etitle, sizeof(etitle));
                char sum[220] = "";
                size_t sp = 0;
                if (pdfs > 0) sp += (size_t)snprintf(sum + sp, sizeof(sum) - sp, "%s%" PRId64 " PDF", sp ? " · " : "", pdfs);
                if (htmls > 0) sp += (size_t)snprintf(sum + sp, sizeof(sum) - sp, "%s%" PRId64 " HTML", sp ? " · " : "", htmls);
                if (vids > 0) sp += (size_t)snprintf(sum + sp, sizeof(sum) - sp, "%s%" PRId64 " Video", sp ? " · " : "", vids);
                int64_t other = cnt - pdfs - htmls - vids;
                if (other > 0) sp += (size_t)snprintf(sum + sp, sizeof(sum) - sp, "%s%" PRId64 " Other", sp ? " · " : "", other);
                lb_json_escape(sum, esum, sizeof(esum));
                lb_buf_fmt(&buf, &len, &cap,
                    "%s{\"id\":\"%s\",\"category\":\"%s\",\"title\":\"%s\",\"source\":\"catalog\","
                    "\"count\":%" PRId64 ",\"pdf_count\":%" PRId64 ",\"html_count\":%" PRId64 ","
                    "\"video_count\":%" PRId64 ",\"total_bytes\":%" PRId64 ",\"summary\":\"%s\"}",
                    cats > 1 ? "," : "", ecat, ecat, etitle, cnt, pdfs, htmls, vids, bytes, esum);
            }
        }
        sqlite3_finalize(q);
    }
    sqlite3_close(db);

    if (cat_cnt_out) *cat_cnt_out = cats;
    if (item_cnt_out) *item_cnt_out = total_items;
    if (buf) {
        lb_buf_fmt(&buf, &len, &cap, "]");
        *json_out = buf;
        if (len_out) *len_out = len;
    }
    return true;
}

bool korra_lastbook_catalog_items_json(const char *lastbook_dir, const char *cache_db,
                                       const char *category, const char *kind, const char *query,
                                       size_t offset, size_t limit,
                                       char **json_out, size_t *len_out) {
    *json_out = NULL;
    *len_out = 0;
    if (limit == 0 || limit > 100) limit = 50;

    korra_lb_status_t st;
    resolve_lastbook_layout(lastbook_dir, &st);
    if (!st.has_catalog || !st.data_dir[0]) return false;

    char cat_path[640];
    snprintf(cat_path, sizeof(cat_path), "%.511s/catalog.json", st.data_dir);
    if (!lb_catalog_ensure_db(cat_path, cache_db)) return false;

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(cache_db, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return false;
    }
    sqlite3_busy_timeout(db, 1500);

    bool has_cat  = (category && category[0]);
    bool has_kind = (kind && kind[0]);
    bool has_q    = (query && query[0]);

    char where[256] = "WHERE 1=1";
    if (has_cat)  strncat(where, " AND category=?1", sizeof(where) - strlen(where) - 1);
    if (has_kind) strncat(where, " AND kind=?2", sizeof(where) - strlen(where) - 1);
    if (has_q)    strncat(where, " AND (title LIKE ?3 OR collection LIKE ?3 OR publisher LIKE ?3)", sizeof(where) - strlen(where) - 1);

    char qpat[192] = "";
    if (has_q) snprintf(qpat, sizeof(qpat), "%%%s%%", query);

    int64_t total = 0;
    char sql_cnt[384];
    snprintf(sql_cnt, sizeof(sql_cnt), "SELECT COUNT(*) FROM items %s;", where);
    sqlite3_stmt *cs = NULL;
    if (sqlite3_prepare_v2(db, sql_cnt, -1, &cs, NULL) == SQLITE_OK) {
        if (has_cat)  sqlite3_bind_text(cs, 1, category, -1, SQLITE_STATIC);
        if (has_kind) sqlite3_bind_text(cs, 2, kind, -1, SQLITE_STATIC);
        if (has_q)    sqlite3_bind_text(cs, 3, qpat, -1, SQLITE_STATIC);
        if (sqlite3_step(cs) == SQLITE_ROW) total = sqlite3_column_int64(cs, 0);
        sqlite3_finalize(cs);
    }

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { sqlite3_close(db); return false; }
    lb_buf_fmt(&buf, &len, &cap,
        "{\"ok\":true,\"total\":%" PRId64 ",\"offset\":%zu,\"limit\":%zu,\"items\":[",
        total, offset, limit);

    char sql_rows[512];
    snprintf(sql_rows, sizeof(sql_rows),
        "SELECT id,title,kind,publisher,collection,category,path,bytes,pages,duration "
        "FROM items %s ORDER BY CASE kind WHEN 'pdf' THEN 0 WHEN 'html' THEN 1 WHEN 'video' THEN 2 ELSE 3 END, "
        "title COLLATE NOCASE ASC LIMIT ?4 OFFSET ?5;", where);
    sqlite3_stmt *rs = NULL;
    int idx = 0;
    if (sqlite3_prepare_v2(db, sql_rows, -1, &rs, NULL) == SQLITE_OK) {
        if (has_cat)  sqlite3_bind_text(rs, 1, category, -1, SQLITE_STATIC);
        if (has_kind) sqlite3_bind_text(rs, 2, kind, -1, SQLITE_STATIC);
        if (has_q)    sqlite3_bind_text(rs, 3, qpat, -1, SQLITE_STATIC);
        sqlite3_bind_int(rs, 4, (int)limit);
        sqlite3_bind_int(rs, 5, (int)offset);
        while (sqlite3_step(rs) == SQLITE_ROW) {
            char eid[260], et[520], ek[64], epub[320], ecol[320], ecat[260], epath[1040];
            lb_json_escape((const char *)sqlite3_column_text(rs, 0), eid, sizeof(eid));
            lb_json_escape((const char *)sqlite3_column_text(rs, 1), et, sizeof(et));
            lb_json_escape((const char *)sqlite3_column_text(rs, 2), ek, sizeof(ek));
            lb_json_escape((const char *)sqlite3_column_text(rs, 3), epub, sizeof(epub));
            lb_json_escape((const char *)sqlite3_column_text(rs, 4), ecol, sizeof(ecol));
            lb_json_escape((const char *)sqlite3_column_text(rs, 5), ecat, sizeof(ecat));
            lb_json_escape((const char *)sqlite3_column_text(rs, 6), epath, sizeof(epath));
            lb_buf_fmt(&buf, &len, &cap,
                "%s{\"id\":\"%s\",\"title\":\"%s\",\"kind\":\"%s\",\"publisher\":\"%s\","
                "\"collection\":\"%s\",\"category\":\"%s\",\"path\":\"%s\","
                "\"bytes\":%" PRId64 ",\"pages\":%" PRId64 ",\"duration\":%" PRId64 "}",
                idx++ ? "," : "", eid, et, ek, epub, ecol, ecat, epath,
                sqlite3_column_int64(rs, 7), sqlite3_column_int64(rs, 8), sqlite3_column_int64(rs, 9));
        }
        sqlite3_finalize(rs);
    }
    sqlite3_close(db);
    lb_buf_fmt(&buf, &len, &cap, "]}");
    *json_out = buf;
    *len_out = len;
    return true;
}

#else /* !KORRA_SQLITE */

bool korra_lastbook_catalog_topics_json(const char *lastbook_dir, const char *cache_db,
                                        char **json_out, size_t *len_out,
                                        uint32_t *cat_cnt_out, uint32_t *item_cnt_out) {
    (void)lastbook_dir; (void)cache_db;
    if (json_out) *json_out = NULL;
    if (len_out) *len_out = 0;
    if (cat_cnt_out) *cat_cnt_out = 0;
    if (item_cnt_out) *item_cnt_out = 0;
    return false;
}

bool korra_lastbook_catalog_items_json(const char *lastbook_dir, const char *cache_db,
                                       const char *category, const char *kind, const char *query,
                                       size_t offset, size_t limit,
                                       char **json_out, size_t *len_out) {
    (void)lastbook_dir; (void)cache_db; (void)category; (void)kind; (void)query;
    (void)offset; (void)limit;
    if (json_out) *json_out = NULL;
    if (len_out) *len_out = 0;
    return false;
}

#endif /* KORRA_SQLITE */

/* ---- LastbookData SQLite FTS5 Search ---- */

/* Convert raw user text into safe FTS5 prefix-match expression:
   e.g. "water filter-kit" -> "\"water\"* \"filter\"* \"kit\"*" */
static bool build_safe_fts5_query(const char *raw, char *out, size_t osz) {
    if (!raw || !out || osz < 8) return false;
    size_t pos = 0;
    int tokens = 0;
    const unsigned char *p = (const unsigned char *)raw;
    while (*p && tokens < 10) {
        /* Skip ASCII punctuation/separators while keeping UTF-8 letters (>= 0x80) and ASCII alnum */
        while (*p && (*p < 0x80 && !isalnum(*p))) p++;
        if (!*p) break;
        const unsigned char *start = p;
        while (*p && (*p >= 0x80 || isalnum(*p))) p++;
        size_t tlen = (size_t)(p - start);
        if (tlen == 0) continue;
        if (tlen > 48) tlen = 48;
        if (pos + tlen + 5 >= osz) break;
        if (tokens > 0) out[pos++] = ' ';
        out[pos++] = '"';
        memcpy(out + pos, start, tlen);
        pos += tlen;
        out[pos++] = '"';
        out[pos++] = '*';
        tokens++;
    }
    out[pos] = '\0';
    return tokens > 0;
}

static void clean_snippet_ws(char *s) {
    char *r = s, *w = s;
    bool prev_sp = false;
    while (*r) {
        unsigned char c = (unsigned char)*r++;
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_sp) { *w++ = ' '; prev_sp = true; }
        } else if (c >= 32) {
            *w++ = (char)c;
            prev_sp = false;
        }
    }
    while (w > s && w[-1] == ' ') w--;
    *w = '\0';
}

size_t korra_lastbook_search(const char *lastbook_dir, const char *query,
                             korra_lb_hit_t *out, size_t max_hits) {
    if (!lastbook_dir || !query || !out || max_hits == 0) return 0;
    if (max_hits > 50) max_hits = 50;

    korra_lb_status_t st;
    resolve_lastbook_layout(lastbook_dir, &st);
    if (!st.has_search_db || !st.search_db[0]) return 0;

    char fts_q[512];
    if (!build_safe_fts5_query(query, fts_q, sizeof(fts_q))) return 0;

#ifdef KORRA_SQLITE
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(st.search_db, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return 0;
    }
    sqlite3_busy_timeout(db, 1000);

    static const char *sql =
        "SELECT COALESCE(doc_id,''), COALESCE(title,''), COALESCE(collection,''), "
        "COALESCE(category,''), COALESCE(path,''), COALESCE(page,0), "
        "COALESCE(snippet(pages, 6, '[', ']', ' ... ', 28), '') "
        "FROM pages WHERE pages MATCH ?1 ORDER BY bm25(pages) LIMIT ?2;";

    sqlite3_stmt *stmt = NULL;
    size_t cnt = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, fts_q, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 2, (int)max_hits);
        while (cnt < max_hits && sqlite3_step(stmt) == SQLITE_ROW) {
            korra_lb_hit_t *h = &out[cnt++];
            memset(h, 0, sizeof(*h));
            const char *s0 = (const char *)sqlite3_column_text(stmt, 0);
            const char *s1 = (const char *)sqlite3_column_text(stmt, 1);
            const char *s2 = (const char *)sqlite3_column_text(stmt, 2);
            const char *s3 = (const char *)sqlite3_column_text(stmt, 3);
            const char *s4 = (const char *)sqlite3_column_text(stmt, 4);
            const char *s6 = (const char *)sqlite3_column_text(stmt, 6);
            snprintf(h->doc_id, sizeof(h->doc_id), "%.127s", s0 ? s0 : "");
            snprintf(h->title, sizeof(h->title), "%.255s", s1 ? s1 : "");
            snprintf(h->collection, sizeof(h->collection), "%.95s", s2 ? s2 : "");
            snprintf(h->category, sizeof(h->category), "%.95s", s3 ? s3 : "");
            snprintf(h->path, sizeof(h->path), "%.511s", s4 ? s4 : "");
            h->page = sqlite3_column_int(stmt, 5);
            snprintf(h->snippet, sizeof(h->snippet), "%.511s", s6 ? s6 : "");
            clean_snippet_ws(h->snippet);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return cnt;
#else
    /* Fallback via read-only sqlite3 CLI (when compiled on hosts without sqlite3.h) */
    char sql_escaped[1024];
    size_t ej = 0;
    for (size_t i = 0; fts_q[i] && ej + 2 < sizeof(sql_escaped); i++) {
        if (fts_q[i] == '\'') {
            sql_escaped[ej++] = '\'';
            sql_escaped[ej++] = '\'';
        } else {
            sql_escaped[ej++] = fts_q[i];
        }
    }
    sql_escaped[ej] = '\0';

    char sql_cmd[1600];
    snprintf(sql_cmd, sizeof(sql_cmd),
        "SELECT replace(COALESCE(doc_id,''),char(10),' '), "
        "replace(COALESCE(title,''),char(10),' '), "
        "replace(COALESCE(collection,''),char(10),' '), "
        "replace(COALESCE(category,''),char(10),' '), "
        "replace(COALESCE(path,''),char(10),' '), "
        "COALESCE(page,0), "
        "replace(replace(COALESCE(snippet(pages,6,'[',']',' ... ',28),''),char(10),' '),char(13),' ') "
        "FROM pages WHERE pages MATCH '%s' ORDER BY bm25(pages) LIMIT %zu;",
        sql_escaped, max_hits);

    int pfd[2];
    if (pipe(pfd) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return 0; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        char *argv[] = {
            "sqlite3", "-readonly", "-noheader",
            "-separator", "\x1f",
            st.search_db, sql_cmd, NULL
        };
        execvp("sqlite3", argv);
        _exit(127);
    }
    close(pfd[1]);

    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    if (!buf) { close(pfd[0]); waitpid(pid, NULL, 0); return 0; }
    for (;;) {
        if (len + 4096 >= cap) {
            if (cap >= 262144) break;
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) break;
            buf = nb;
        }
        ssize_t n = read(pfd[0], buf + len, cap - len - 1);
        if (n <= 0) break;
        len += (size_t)n;
    }
    close(pfd[0]);
    int wstatus = 0;
    waitpid(pid, &wstatus, 0);
    buf[len] = '\0';

    size_t cnt = 0;
    char *line = buf;
    while (line && *line && cnt < max_hits) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *cols[7] = { NULL };
        int ci = 0;
        char *p = line;
        while (ci < 7) {
            cols[ci++] = p;
            char *sep = strchr(p, '\x1f');
            if (!sep) break;
            *sep = '\0';
            p = sep + 1;
        }
        if (ci >= 6 && cols[4] && cols[4][0]) {
            korra_lb_hit_t *h = &out[cnt++];
            memset(h, 0, sizeof(*h));
            snprintf(h->doc_id, sizeof(h->doc_id), "%.127s", cols[0] ? cols[0] : "");
            snprintf(h->title, sizeof(h->title), "%.255s", cols[1] ? cols[1] : "");
            snprintf(h->collection, sizeof(h->collection), "%.95s", cols[2] ? cols[2] : "");
            snprintf(h->category, sizeof(h->category), "%.95s", cols[3] ? cols[3] : "");
            snprintf(h->path, sizeof(h->path), "%.511s", cols[4] ? cols[4] : "");
            h->page = cols[5] ? atoi(cols[5]) : 0;
            snprintf(h->snippet, sizeof(h->snippet), "%.511s", cols[6] ? cols[6] : "");
            clean_snippet_ws(h->snippet);
        }
        line = nl ? (nl + 1) : NULL;
    }
    free(buf);
    return cnt;
#endif
}

/* ---- Pack Download Validation Helpers ---- */

bool korra_knowledge_valid_filename(const char *target, const char *filename) {
    if (!target || !filename || !filename[0]) return false;
    size_t len = strlen(filename);
    if (len < 5 || len > 180) return false;
    if (filename[0] == '.' || filename[0] == '-') return false;
    if (strstr(filename, "..") != NULL) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)filename[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    }
    if (strcmp(target, "zim") == 0) return has_ext_ci(filename, ".zim");
    if (strcmp(target, "maps") == 0) return has_ext_ci(filename, ".pmtiles");
    if (strcmp(target, "lastbook") == 0) {
        return has_ext_ci(filename, ".zip") || has_ext_ci(filename, ".bin") || has_ext_ci(filename, ".tar");
    }
    return false;
}

bool korra_knowledge_valid_url(const char *url) {
    if (!url || strncmp(url, "https://", 8) != 0) return false;
    size_t len = strlen(url);
    if (len < 12 || len > 1024) return false;
    const char *host_start = url + 8;
    if (!isalnum((unsigned char)host_start[0])) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 32 || c >= 127 || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\')
            return false;
    }
    const char *hend = host_start;
    while (*hend && *hend != '/' && *hend != '?' && *hend != '#') {
        if (*hend == '@') return false;
        hend++;
    }
    const char *col = memchr(host_start, ':', (size_t)(hend - host_start));
    size_t hlen = col ? (size_t)(col - host_start) : (size_t)(hend - host_start);
    if (hlen == 0 || hlen >= 256) return false;
    char host[256];
    memcpy(host, host_start, hlen);
    host[hlen] = '\0';
    if (strcasecmp(host, "localhost") == 0) return false;
    if ((hlen > 6 && strcasecmp(host + hlen - 6, ".local") == 0) ||
        (hlen > 4 && strcasecmp(host + hlen - 4, ".lan") == 0) ||
        (hlen > 9 && strcasecmp(host + hlen - 9, ".internal") == 0) ||
        (hlen > 10 && strcasecmp(host + hlen - 10, ".home.arpa") == 0)) {
        return false;
    }
    struct in_addr v4;
    if (inet_pton(AF_INET, host, &v4) == 1) {
        uint32_t h = ntohl(v4.s_addr);
        if ((h >> 24) == 0 || (h >> 24) == 10 || (h >> 22) == (100u << 2 | 1u) ||
            (h >> 24) == 127 || (h >> 16) == 0xA9FEu || (h >> 20) == 0xAC1u ||
            (h >> 16) == 0xC0A8u || (h >> 28) >= 14) {
            return false;
        }
    }
    return true;
}

/* ---- Native ZIP / ZIP64 Extractor (STORE & DEFLATE via zlib) ---- */

static void zip_set_err(char *err_out, size_t err_sz, const char *msg) {
    if (err_out && err_sz > 0) {
        snprintf(err_out, err_sz, "%s", msg ? msg : "zip_error");
    }
}

static bool zip_pread_full(int fd, void *buf, size_t len, uint64_t off) {
    if (off > (uint64_t)INT64_MAX || (uint64_t)len > (uint64_t)INT64_MAX - off) return false;
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + (uint64_t)done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        done += (size_t)n;
    }
    return true;
}

static bool zip_write_full(int fd, const uint8_t *buf, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, buf + done, len - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        done += (size_t)n;
    }
    return true;
}

static bool zip_safe_rel_path(const char *name, size_t nlen) {
    if (!name || nlen == 0 || name[0] == '/' || name[0] == '\\') return false;
    if (memchr(name, '\0', nlen) != NULL) return false;
    if (memchr(name, '\\', nlen) != NULL) return false;
    const char *p = name;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *sl = strchr(p, '/');
        size_t clen = sl ? (size_t)(sl - p) : strlen(p);
        if ((clen == 1 && p[0] == '.') || (clen == 2 && p[0] == '.' && p[1] == '.'))
            return false;
        if (!sl) break;
        p = sl + 1;
    }
    return true;
}

static bool zip_mkdir_p_nosym(const char *root_dir, const char *full_dir) {
    char tmp[4096];
    size_t rlen = strlen(root_dir);
    size_t flen = strlen(full_dir);
    if (flen == 0 || flen >= sizeof(tmp) || flen < rlen) return false;
    memcpy(tmp, full_dir, flen + 1);
    while (flen > 1 && tmp[flen - 1] == '/') tmp[--flen] = '\0';

    /* Ensure root_dir itself exists first */
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            bool under_root = ((size_t)(p - tmp) >= rlen);
            if (mkdir(tmp, 0775) != 0 && errno != EEXIST) return false;
            if (under_root) {
                struct stat st;
                if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0775) != 0 && errno != EEXIST) return false;
    struct stat st;
    if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    return true;
}

bool korra_knowledge_extract_zip(const char *zip_path, const char *dest_dir,
                                 char *err_out, size_t err_sz) {
    if (err_out && err_sz > 0) err_out[0] = '\0';
    if (!zip_path || !zip_path[0] || !dest_dir || !dest_dir[0]) {
        zip_set_err(err_out, err_sz, "zip_invalid_args");
        return false;
    }

    int zfd = open(zip_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (zfd < 0) {
        zip_set_err(err_out, err_sz, "zip_open_failed");
        return false;
    }
    struct stat zst;
    if (fstat(zfd, &zst) != 0 || !S_ISREG(zst.st_mode) || zst.st_size < 22) {
        zip_set_err(err_out, err_sz, "zip_too_small");
        close(zfd);
        return false;
    }
    uint64_t fsize = (uint64_t)zst.st_size;

    size_t tail_sz = (fsize < 65557ULL) ? (size_t)fsize : 65557U;
    uint8_t *tail = malloc(tail_sz);
    if (!tail) {
        zip_set_err(err_out, err_sz, "zip_oom");
        close(zfd);
        return false;
    }
    if (!zip_pread_full(zfd, tail, tail_sz, fsize - (uint64_t)tail_sz)) {
        zip_set_err(err_out, err_sz, "zip_read_tail_failed");
        free(tail);
        close(zfd);
        return false;
    }

    ssize_t eocd_pos = -1;
    for (ssize_t i = (ssize_t)tail_sz - 22; i >= 0; i--) {
        if (tail[i] == 0x50 && tail[i + 1] == 0x4B && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
            uint16_t cmt = rd_le16(tail + i + 20);
            if ((size_t)i + 22U + (size_t)cmt == tail_sz) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos < 0) {
        zip_set_err(err_out, err_sz, "zip_eocd_not_found");
        free(tail);
        close(zfd);
        return false;
    }

    uint64_t total_entries = rd_le16(tail + eocd_pos + 10);
    uint64_t cd_size = rd_le32(tail + eocd_pos + 12);
    uint64_t cd_off = rd_le32(tail + eocd_pos + 16);
    bool has_z64_eocd = false;

    if (eocd_pos >= 20 &&
        tail[eocd_pos - 20] == 0x50 && tail[eocd_pos - 19] == 0x4B &&
        tail[eocd_pos - 18] == 0x06 && tail[eocd_pos - 17] == 0x07) {
        uint64_t eocd64_off = rd_le64(tail + eocd_pos - 20 + 8);
        uint8_t eocd64[56];
        if (eocd64_off > fsize || fsize - eocd64_off < sizeof(eocd64) ||
            !zip_pread_full(zfd, eocd64, sizeof(eocd64), eocd64_off) ||
            memcmp(eocd64, "PK\x06\x06", 4) != 0) {
            zip_set_err(err_out, err_sz, "zip_bad_eocd64");
            free(tail);
            close(zfd);
            return false;
        }
        total_entries = rd_le64(eocd64 + 32);
        cd_size = rd_le64(eocd64 + 40);
        cd_off = rd_le64(eocd64 + 48);
        has_z64_eocd = true;
    }
    free(tail);

    if (!has_z64_eocd && (cd_off == 0xFFFFFFFFULL || cd_size == 0xFFFFFFFFULL || total_entries == 0xFFFFULL)) {
        zip_set_err(err_out, err_sz, "zip64_locator_missing");
        close(zfd);
        return false;
    }

    char clean_root[2048];
    size_t drlen = strlen(dest_dir);
    if (drlen == 0 || drlen >= sizeof(clean_root)) {
        zip_set_err(err_out, err_sz, "zip_dest_too_long");
        close(zfd);
        return false;
    }
    memcpy(clean_root, dest_dir, drlen + 1);
    while (drlen > 1 && clean_root[drlen - 1] == '/') clean_root[--drlen] = '\0';

    if (!zip_mkdir_p_nosym(clean_root, clean_root)) {
        zip_set_err(err_out, err_sz, "zip_mkdir_failed");
        close(zfd);
        return false;
    }

    if (total_entries == 0 && cd_size == 0) {
        close(zfd);
        return true;
    }

    if (cd_size == 0 || cd_size > 256ULL * 1024ULL * 1024ULL ||
        cd_off > fsize || cd_size > fsize - cd_off) {
        zip_set_err(err_out, err_sz, "zip_bad_cd_bounds");
        close(zfd);
        return false;
    }

    uint8_t *cd = malloc((size_t)cd_size);
    const size_t io_sz = 256U * 1024U;
    uint8_t *in_buf = malloc(io_sz);
    uint8_t *out_buf = malloc(io_sz);
    if (!cd || !in_buf || !out_buf) {
        zip_set_err(err_out, err_sz, "zip_oom");
        free(out_buf);
        free(in_buf);
        free(cd);
        close(zfd);
        return false;
    }

    if (!zip_pread_full(zfd, cd, (size_t)cd_size, cd_off)) {
        zip_set_err(err_out, err_sz, "zip_read_cd_failed");
        free(out_buf);
        free(in_buf);
        free(cd);
        close(zfd);
        return false;
    }

    uint64_t pos = 0, seen = 0;
    bool ok = true;

    while (pos < cd_size) {
        if (cd_size - pos < 46 || memcmp(cd + pos, "PK\x01\x02", 4) != 0) {
            zip_set_err(err_out, err_sz, "zip_corrupt_cd");
            ok = false;
            break;
        }
        uint16_t vmade = rd_le16(cd + pos + 4);
        uint16_t gpbf = rd_le16(cd + pos + 8);
        uint16_t method = rd_le16(cd + pos + 10);
        uint32_t expected_crc = rd_le32(cd + pos + 16);
        uint32_t csize32 = rd_le32(cd + pos + 20);
        uint32_t usize32 = rd_le32(cd + pos + 24);
        uint16_t nlen = rd_le16(cd + pos + 28);
        uint16_t elen = rd_le16(cd + pos + 30);
        uint16_t clen = rd_le16(cd + pos + 32);
        uint32_t ext_attr = rd_le32(cd + pos + 38);
        uint32_t lhoff32 = rd_le32(cd + pos + 42);

        uint64_t var_len = (uint64_t)nlen + (uint64_t)elen + (uint64_t)clen;
        if (cd_size - pos - 46 < var_len) {
            zip_set_err(err_out, err_sz, "zip_truncated_cd_entry");
            ok = false;
            break;
        }
        if (gpbf & 0x0001U) {
            zip_set_err(err_out, err_sz, "zip_encrypted_unsupported");
            ok = false;
            break;
        }
        if ((vmade >> 8) == 3 && S_ISLNK((mode_t)(ext_attr >> 16))) {
            zip_set_err(err_out, err_sz, "zip_symlink_rejected");
            ok = false;
            break;
        }

        char name[2048];
        if (nlen == 0 || nlen >= sizeof(name)) {
            zip_set_err(err_out, err_sz, "zip_bad_entry_name");
            ok = false;
            break;
        }
        memcpy(name, cd + pos + 46, nlen);
        name[nlen] = '\0';
        if (!zip_safe_rel_path(name, nlen)) {
            zip_set_err(err_out, err_sz, "zip_unsafe_path");
            ok = false;
            break;
        }

        uint64_t usize = usize32, csize = csize32, lh_off = lhoff32;
        bool need_u = (usize32 == 0xFFFFFFFFU);
        bool need_c = (csize32 == 0xFFFFFFFFU);
        bool need_o = (lhoff32 == 0xFFFFFFFFU);

        const uint8_t *ex = cd + pos + 46 + nlen;
        size_t epos = 0;
        while (epos + 4 <= elen) {
            uint16_t eid = rd_le16(ex + epos);
            uint16_t esz = rd_le16(ex + epos + 2);
            if ((size_t)elen - epos - 4 < esz) break;
            if (eid == 0x0001U) {
                const uint8_t *z64 = ex + epos + 4;
                size_t zp = 0;
                if (need_u && esz - zp >= 8) { usize = rd_le64(z64 + zp); zp += 8; need_u = false; }
                if (need_c && esz - zp >= 8) { csize = rd_le64(z64 + zp); zp += 8; need_c = false; }
                if (need_o && esz - zp >= 8) { lh_off = rd_le64(z64 + zp); zp += 8; need_o = false; }
                break;
            }
            epos += 4U + (size_t)esz;
        }
        if (need_u || need_c || need_o) {
            zip_set_err(err_out, err_sz, "zip64_extra_missing");
            ok = false;
            break;
        }

        pos += 46ULL + var_len;
        seen++;

        char full[4096];
        int fn = snprintf(full, sizeof(full), "%s/%s", clean_root, name);
        if (fn <= 0 || (size_t)fn >= sizeof(full)) {
            zip_set_err(err_out, err_sz, "zip_path_too_long");
            ok = false;
            break;
        }

        if (name[nlen - 1] == '/') {
            if (!zip_mkdir_p_nosym(clean_root, full)) {
                zip_set_err(err_out, err_sz, "zip_mkdir_failed");
                ok = false;
                break;
            }
            continue;
        }

        if (method != 0 && method != 8) {
            if (err_out && err_sz > 0) snprintf(err_out, err_sz, "zip_unsupported_method_%u", method);
            ok = false;
            break;
        }

        char *slash = strrchr(full, '/');
        if (slash && (size_t)(slash - full) > drlen) {
            *slash = '\0';
            bool md_ok = zip_mkdir_p_nosym(clean_root, full);
            *slash = '/';
            if (!md_ok) {
                zip_set_err(err_out, err_sz, "zip_mkdir_failed");
                ok = false;
                break;
            }
        }

        uint8_t lfh[30];
        if (lh_off > fsize || fsize - lh_off < sizeof(lfh) ||
            !zip_pread_full(zfd, lfh, sizeof(lfh), lh_off) ||
            memcmp(lfh, "PK\x03\x04", 4) != 0) {
            zip_set_err(err_out, err_sz, "zip_bad_local_header");
            ok = false;
            break;
        }
        uint16_t l_nlen = rd_le16(lfh + 26);
        uint16_t l_elen = rd_le16(lfh + 28);
        uint64_t l_hdr = 30ULL + (uint64_t)l_nlen + (uint64_t)l_elen;
        if (l_hdr > fsize - lh_off) {
            zip_set_err(err_out, err_sz, "zip_bad_local_header");
            ok = false;
            break;
        }
        uint64_t data_off = lh_off + l_hdr;
        if (csize > fsize - data_off) {
            zip_set_err(err_out, err_sz, "zip_entry_truncated");
            ok = false;
            break;
        }

        struct stat lst;
        if (lstat(full, &lst) == 0) {
            if (S_ISLNK(lst.st_mode) || S_ISDIR(lst.st_mode)) {
                zip_set_err(err_out, err_sz, "zip_target_conflict");
                ok = false;
                break;
            }
            if (unlink(full) != 0) {
                zip_set_err(err_out, err_sz, "zip_unlink_old_failed");
                ok = false;
                break;
            }
        }

        int outfd = open(full, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0664);
        if (outfd < 0) {
            zip_set_err(err_out, err_sz, "zip_create_file_failed");
            ok = false;
            break;
        }

        uLong crc = crc32(0L, Z_NULL, 0);
        uint64_t rem = csize;
        uint64_t roff = data_off;
        uint64_t written = 0;

        if (method == 0) {
            if (csize != usize) {
                zip_set_err(err_out, err_sz, "zip_store_size_mismatch");
                ok = false;
            }
            while (ok && rem > 0) {
                size_t chunk = (rem > (uint64_t)io_sz) ? io_sz : (size_t)rem;
                if (!zip_pread_full(zfd, in_buf, chunk, roff)) {
                    zip_set_err(err_out, err_sz, "zip_read_data_failed");
                    ok = false;
                    break;
                }
                crc = crc32(crc, in_buf, (uInt)chunk);
                if (!zip_write_full(outfd, in_buf, chunk)) {
                    zip_set_err(err_out, err_sz, "zip_write_failed");
                    ok = false;
                    break;
                }
                roff += (uint64_t)chunk;
                rem -= (uint64_t)chunk;
                written += (uint64_t)chunk;
            }
        } else {
            z_stream zs;
            memset(&zs, 0, sizeof(zs));
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                zip_set_err(err_out, err_sz, "zip_inflate_init_failed");
                ok = false;
            } else {
                int zret = Z_OK;
                while (ok && zret != Z_STREAM_END) {
                    if (zs.avail_in == 0 && rem > 0) {
                        size_t chunk = (rem > (uint64_t)io_sz) ? io_sz : (size_t)rem;
                        if (!zip_pread_full(zfd, in_buf, chunk, roff)) {
                            zip_set_err(err_out, err_sz, "zip_read_data_failed");
                            ok = false;
                            break;
                        }
                        roff += (uint64_t)chunk;
                        rem -= (uint64_t)chunk;
                        zs.next_in = in_buf;
                        zs.avail_in = (uInt)chunk;
                    }
                    zs.next_out = out_buf;
                    zs.avail_out = (uInt)io_sz;
                    zret = inflate(&zs, Z_NO_FLUSH);
                    if (zret != Z_OK && zret != Z_STREAM_END && zret != Z_BUF_ERROR) {
                        zip_set_err(err_out, err_sz, "zip_inflate_corrupt");
                        ok = false;
                        break;
                    }
                    size_t have = io_sz - (size_t)zs.avail_out;
                    if (have > 0) {
                        if (written > usize || (uint64_t)have > usize - written) {
                            zip_set_err(err_out, err_sz, "zip_inflate_size_mismatch");
                            ok = false;
                            break;
                        }
                        crc = crc32(crc, out_buf, (uInt)have);
                        if (!zip_write_full(outfd, out_buf, have)) {
                            zip_set_err(err_out, err_sz, "zip_write_failed");
                            ok = false;
                            break;
                        }
                        written += (uint64_t)have;
                    } else if (zret == Z_BUF_ERROR && rem == 0 && zs.avail_in == 0) {
                        zip_set_err(err_out, err_sz, "zip_inflate_truncated");
                        ok = false;
                        break;
                    }
                }
                inflateEnd(&zs);
                if (ok && (zret != Z_STREAM_END || written != usize)) {
                    zip_set_err(err_out, err_sz, "zip_inflate_size_mismatch");
                    ok = false;
                }
            }
        }

#ifdef POSIX_FADV_DONTNEED
        if (usize >= 4ULL * 1024ULL * 1024ULL) {
            (void)posix_fadvise(outfd, 0, 0, POSIX_FADV_DONTNEED);
            if (data_off <= (uint64_t)INT64_MAX && csize <= (uint64_t)INT64_MAX - data_off) {
                (void)posix_fadvise(zfd, (off_t)data_off, (off_t)csize, POSIX_FADV_DONTNEED);
            }
        }
#endif
        if (close(outfd) != 0 && ok) {
            zip_set_err(err_out, err_sz, "zip_write_failed");
            ok = false;
        }
        if (ok && (uint32_t)crc != expected_crc) {
            unlink(full);
            zip_set_err(err_out, err_sz, "zip_crc_mismatch");
            ok = false;
        }
        if (!ok) {
            unlink(full);
            break;
        }
    }

    if (ok && seen != total_entries) {
        zip_set_err(err_out, err_sz, "zip_entry_count_mismatch");
        ok = false;
    }

    free(out_buf);
    free(in_buf);
    free(cd);
    close(zfd);
    return ok;
}
