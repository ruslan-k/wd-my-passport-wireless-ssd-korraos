/*
 * KorraOS Offline Knowledge Backend:
 *   - ZIM archive discovery & bounded LRU handle cache (OpenZIM v5/v6)
 *   - PMTiles v3 header & metadata inspector (World offline vector/raster maps)
 *   - LastbookData detector, curated survival topics reader & SQLite FTS5 search
 *   - Strict filename / HTTPS URL validators for resumable pack downloader
 */

#define _GNU_SOURCE
#include "korra_knowledge.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#ifdef KORRA_ZSTD
#include <zstd.h>
#endif

#ifdef KORRA_SQLITE
#include <sqlite3.h>
#endif

#define PMTILES_HEADER_SIZE   127U
#define PMTILES_MAX_META_LEN  (256U * 1024U)
#define ZIM_HANDLE_CACHE_MAX  16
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

void korra_knowledge_zim_cache_clear(void) {
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid) {
            korra_zim_close(g_zim_cache[i].handle);
            memset(&g_zim_cache[i], 0, sizeof(g_zim_cache[i]));
        }
    }
    memset(g_map_id_cache, 0, sizeof(g_map_id_cache));
}

static zim_handle_slot_t *zim_acquire_slot(const char *path) {
    if (!path || !path[0]) return NULL;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;

    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (g_zim_cache[i].valid && strcmp(g_zim_cache[i].path, path) == 0) {
            if (g_zim_cache[i].ino == st.st_ino &&
                g_zim_cache[i].size == st.st_size &&
                g_zim_cache[i].mtime == st.st_mtime) {
                g_zim_cache[i].tick = ++g_zim_tick;
                return &g_zim_cache[i];
            }
            korra_zim_close(g_zim_cache[i].handle);
            memset(&g_zim_cache[i], 0, sizeof(g_zim_cache[i]));
            break;
        }
    }

    korra_zim_t *z = korra_zim_open(path);
    if (!z) return NULL;

    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < ZIM_HANDLE_CACHE_MAX; i++) {
        if (!g_zim_cache[i].valid) { slot = i; break; }
        if (g_zim_cache[i].tick < oldest) {
            oldest = g_zim_cache[i].tick;
            slot = i;
        }
    }
    if (g_zim_cache[slot].valid) {
        korra_zim_close(g_zim_cache[slot].handle);
    }
    memset(&g_zim_cache[slot], 0, sizeof(g_zim_cache[slot]));
    g_zim_cache[slot].valid = true;
    make_path_id(path, g_zim_cache[slot].id);
    snprintf(g_zim_cache[slot].path, sizeof(g_zim_cache[slot].path), "%.639s", path);
    g_zim_cache[slot].ino = st.st_ino;
    g_zim_cache[slot].size = st.st_size;
    g_zim_cache[slot].mtime = st.st_mtime;
    g_zim_cache[slot].tick = ++g_zim_tick;
    g_zim_cache[slot].handle = z;
    return &g_zim_cache[slot];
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

        zim_handle_slot_t *slot = zim_acquire_slot(full);
        if (!slot || !slot->handle) continue;
        if (!slot->has_info) {
            if (!korra_zim_inspect(slot->handle, &slot->info)) continue;
            slot->has_info = true;
        }
        korra_zim_info_t info = slot->info;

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
            if (*p == 'n') out[j++] = ' ';
            else if (*p == 't') out[j++] = ' ';
            else out[j++] = *p;
            p++;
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
    return true;
}
