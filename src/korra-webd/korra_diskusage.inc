/*
 * korra_diskusage.inc — Smart incremental disk usage analyzer for KorraOS
 *
 * Included by korra-webd.c. Provides:
 *   GET  /api/storage/usage[?rescan=1]  — instant cached tree + smart staleness trigger
 *   POST /api/storage/usage/scan        — force immediate background rescan
 *
 * Smart update algorithm:
 *   - Caches compacted 4-level directory tree in <data_root>/.korraos/disk-usage.json.
 *   - On every request, performs O(1) statvfs() + root lstat() check (< 0.1 ms).
 *   - Auto-triggers a low-priority (nice +10) forked background scan ONLY when:
 *       1) No cache exists yet;
 *       2) |fs_used - cached_fs_used| >= max(64 MiB, 0.5% of cached_fs_used);
 *       3) Top-level root mtime changed and cache is >= 5 min old;
 *       4) Cache is >= 24 hours old and >= 1 MiB changed.
 *   - Throttles auto-scans to >= 30s cooldown and skips auto-scan on battery <= 20%.
 */

#ifndef KORRA_DISKUSAGE_INC
#define KORRA_DISKUSAGE_INC

#define DU_MAX_DEPTH         4
#define DU_MAX_KEEP_DIRS     24
#define DU_MAX_KEEP_FILES    6
#define DU_MAX_WALK_DEPTH    48
#define DU_COOLDOWN_SEC      30
#define DU_MAX_CACHE_BYTES   (2 * 1024 * 1024)

static pid_t  g_du_scan_pid   = -1;
static time_t g_du_last_start = 0;

/* ---- Hardlink inode deduplication hash set (worker-only) ---- */
typedef struct {
    uint64_t *keys;
    size_t    cap;   /* power of 2 */
    size_t    len;
} du_inoset_t;

static void du_inoset_free(du_inoset_t *s) {
    free(s->keys);
    s->keys = NULL;
    s->cap = 0;
    s->len = 0;
}

static bool du_inoset_grow(du_inoset_t *s) {
    size_t ncap = s->cap ? (s->cap * 2) : 4096;
    if (ncap > (1u << 20)) return false;
    uint64_t *nk = (uint64_t *)calloc(ncap, sizeof(uint64_t));
    if (!nk) return false;
    size_t mask = ncap - 1;
    for (size_t i = 0; i < s->cap; i++) {
        uint64_t k = s->keys[i];
        if (!k) continue;
        size_t idx = (size_t)((k * 11400714819323198485ULL) >> 44) & mask;
        while (nk[idx]) idx = (idx + 1) & mask;
        nk[idx] = k;
    }
    free(s->keys);
    s->keys = nk;
    s->cap = ncap;
    return true;
}

/* Returns true if newly inserted, false if already seen. */
static bool du_inoset_add(du_inoset_t *s, uint64_t ino) {
    if (ino == 0) return true;
    if (s->len * 10 >= s->cap * 7) {
        if (!du_inoset_grow(s)) return true; /* graceful degrade if >1M hardlinks */
    }
    size_t mask = s->cap - 1;
    size_t idx = (size_t)((ino * 11400714819323198485ULL) >> 44) & mask;
    while (s->keys[idx]) {
        if (s->keys[idx] == ino) return false;
        idx = (idx + 1) & mask;
    }
    s->keys[idx] = ino;
    s->len++;
    return true;
}

/* ---- Directory tree node (worker-only) ---- */
typedef struct du_node {
    char            *name;
    uint64_t         bytes;
    uint64_t         items;
    int64_t          mtime;
    uint8_t          is_dir;
    uint8_t          is_synth; /* 1 for synthetic [Files] / [Other] buckets */
    struct du_node **kids;
    size_t           nkids;
    size_t           cap;
} du_node_t;

static du_node_t *du_node_new(const char *name, uint8_t is_dir, uint8_t is_synth, int64_t mtime) {
    du_node_t *n = (du_node_t *)calloc(1, sizeof(*n));
    if (!n) return NULL;
    n->name = strdup(name ? name : "");
    if (!n->name) { free(n); return NULL; }
    n->is_dir = is_dir;
    n->is_synth = is_synth;
    n->mtime = mtime;
    return n;
}

static void du_node_free(du_node_t *n) {
    if (!n) return;
    for (size_t i = 0; i < n->nkids; i++) du_node_free(n->kids[i]);
    free(n->kids);
    free(n->name);
    free(n);
}

static bool du_node_add_kid(du_node_t *parent, du_node_t *kid) {
    if (!parent || !kid) return false;
    if (parent->nkids == parent->cap) {
        size_t ncap = parent->cap ? (parent->cap * 2) : 8;
        du_node_t **nk = (du_node_t **)realloc(parent->kids, ncap * sizeof(*nk));
        if (!nk) return false;
        parent->kids = nk;
        parent->cap = ncap;
    }
    parent->kids[parent->nkids++] = kid;
    return true;
}

static int du_node_cmp_desc(const void *a, const void *b) {
    const du_node_t *na = *(const du_node_t *const *)a;
    const du_node_t *nb = *(const du_node_t *const *)b;
    if (nb->bytes > na->bytes) return 1;
    if (nb->bytes < na->bytes) return -1;
    return strcmp(na->name, nb->name);
}

static uint64_t du_stat_bytes(const struct stat *st) {
    if (st->st_blocks > 0) return (uint64_t)st->st_blocks * 512ULL;
    return st->st_size > 0 ? (uint64_t)st->st_size : 0ULL;
}

/* Zero-allocation deep summation below DU_MAX_DEPTH */
static void du_sum_deep(const char *path, dev_t root_dev, int depth,
                        du_inoset_t *inos, uint64_t *out_bytes, uint64_t *out_items,
                        int64_t *out_mtime) {
    if (depth > DU_MAX_WALK_DEPTH) return;
    DIR *dp = opendir(path);
    if (!dp) return;
    struct dirent *de;
    char child[PATH_MAX];
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == '\0' || (de->d_name[1] == '.' && de->d_name[2] == '\0'))) {
            continue;
        }
        int cn = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        if (cn <= 0 || (size_t)cn >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (st.st_dev != root_dev) continue;
        (*out_items)++;
        if ((int64_t)st.st_mtime > *out_mtime) *out_mtime = (int64_t)st.st_mtime;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            *out_bytes += du_stat_bytes(&st);
            du_sum_deep(child, root_dev, depth + 1, inos, out_bytes, out_items, out_mtime);
        } else {
            if (st.st_nlink > 1 && !du_inoset_add(inos, (uint64_t)st.st_ino)) continue;
            *out_bytes += du_stat_bytes(&st);
        }
    }
    closedir(dp);
}

/* Retain top DU_MAX_KEEP_DIRS dirs + top DU_MAX_KEEP_FILES direct files, fold tails */
static void du_walk_dir(const char *path, dev_t root_dev, int depth,
                        du_inoset_t *inos, du_node_t *node) {
    DIR *dp = opendir(path);
    if (!dp) return;

    du_node_t **top_files = NULL;
    size_t n_top_files = 0;
    uint64_t rest_file_bytes = 0;
    uint64_t rest_file_items = 0;
    int64_t  rest_file_mtime = 0;

    struct dirent *de;
    char child[PATH_MAX];
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == '\0' || (de->d_name[1] == '.' && de->d_name[2] == '\0'))) {
            continue;
        }
        int cn = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        if (cn <= 0 || (size_t)cn >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0) continue;
        if (st.st_dev != root_dev) continue;

        if ((int64_t)st.st_mtime > node->mtime) node->mtime = (int64_t)st.st_mtime;

        if (S_ISLNK(st.st_mode)) {
            node->items++;
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            uint64_t db = du_stat_bytes(&st);
            if (depth < DU_MAX_DEPTH) {
                du_node_t *kn = du_node_new(de->d_name, 1, 0, (int64_t)st.st_mtime);
                if (kn) {
                    kn->bytes = db;
                    du_walk_dir(child, root_dev, depth + 1, inos, kn);
                    node->bytes += kn->bytes;
                    node->items += kn->items + 1;
                    if (kn->mtime > node->mtime) node->mtime = kn->mtime;
                    if (!du_node_add_kid(node, kn)) du_node_free(kn);
                }
            } else {
                uint64_t sb = db, si = 1;
                int64_t sm = (int64_t)st.st_mtime;
                du_sum_deep(child, root_dev, depth + 1, inos, &sb, &si, &sm);
                node->bytes += sb;
                node->items += si;
                if (sm > node->mtime) node->mtime = sm;
            }
        } else {
            if (st.st_nlink > 1 && !du_inoset_add(inos, (uint64_t)st.st_ino)) {
                node->items++;
                continue;
            }
            uint64_t fb = du_stat_bytes(&st);
            node->bytes += fb;
            node->items++;
            if (depth < DU_MAX_DEPTH && fb > 0) {
                /* Keep up to DU_MAX_KEEP_FILES largest direct files if >= 1 MiB */
                if (fb >= (1024ULL * 1024ULL)) {
                    if (n_top_files < DU_MAX_KEEP_FILES) {
                        du_node_t **ntf = (du_node_t **)realloc(top_files, (n_top_files + 1) * sizeof(*ntf));
                        if (ntf) {
                            top_files = ntf;
                            du_node_t *fn = du_node_new(de->d_name, 0, 0, (int64_t)st.st_mtime);
                            if (fn) {
                                fn->bytes = fb;
                                fn->items = 1;
                                top_files[n_top_files++] = fn;
                            } else {
                                rest_file_bytes += fb;
                                rest_file_items++;
                            }
                        } else {
                            rest_file_bytes += fb;
                            rest_file_items++;
                        }
                    } else {
                        /* Find smallest in top_files */
                        size_t min_i = 0;
                        for (size_t i = 1; i < n_top_files; i++) {
                            if (top_files[i]->bytes < top_files[min_i]->bytes) min_i = i;
                        }
                        if (fb > top_files[min_i]->bytes) {
                            rest_file_bytes += top_files[min_i]->bytes;
                            rest_file_items += top_files[min_i]->items;
                            if (top_files[min_i]->mtime > rest_file_mtime) rest_file_mtime = top_files[min_i]->mtime;
                            du_node_free(top_files[min_i]);
                            du_node_t *fn = du_node_new(de->d_name, 0, 0, (int64_t)st.st_mtime);
                            if (fn) {
                                fn->bytes = fb;
                                fn->items = 1;
                                top_files[min_i] = fn;
                            } else {
                                top_files[min_i] = top_files[--n_top_files];
                                rest_file_bytes += fb;
                                rest_file_items++;
                            }
                        } else {
                            rest_file_bytes += fb;
                            rest_file_items++;
                            if ((int64_t)st.st_mtime > rest_file_mtime) rest_file_mtime = (int64_t)st.st_mtime;
                        }
                    }
                } else {
                    rest_file_bytes += fb;
                    rest_file_items++;
                    if ((int64_t)st.st_mtime > rest_file_mtime) rest_file_mtime = (int64_t)st.st_mtime;
                }
            }
        }
    }
    closedir(dp);

    /* Attach retained direct files and [Files] aggregate bucket */
    for (size_t i = 0; i < n_top_files; i++) {
        if (!du_node_add_kid(node, top_files[i])) du_node_free(top_files[i]);
    }
    free(top_files);

    if (rest_file_items > 0 && rest_file_bytes > 0) {
        du_node_t *fb_node = du_node_new("[Files]", 0, 1, rest_file_mtime);
        if (fb_node) {
            fb_node->bytes = rest_file_bytes;
            fb_node->items = rest_file_items;
            if (!du_node_add_kid(node, fb_node)) du_node_free(fb_node);
        }
    }

    if (node->nkids > 1) {
        qsort(node->kids, node->nkids, sizeof(node->kids[0]), du_node_cmp_desc);
    }

    /* Compact long tail (> DU_MAX_KEEP_DIRS children) into [Other] */
    if (node->nkids > DU_MAX_KEEP_DIRS) {
        uint64_t ob = 0, oi = 0;
        int64_t  om = 0;
        for (size_t i = DU_MAX_KEEP_DIRS; i < node->nkids; i++) {
            ob += node->kids[i]->bytes;
            oi += node->kids[i]->items + (node->kids[i]->is_dir ? 1 : 0);
            if (node->kids[i]->mtime > om) om = node->kids[i]->mtime;
            du_node_free(node->kids[i]);
        }
        node->nkids = DU_MAX_KEEP_DIRS;
        if (ob > 0) {
            du_node_t *oth = du_node_new("[Other]", 0, 1, om);
            if (oth) {
                oth->bytes = ob;
                oth->items = oi;
                if (!du_node_add_kid(node, oth)) du_node_free(oth);
            }
        }
    }
}

static void du_write_json_node(FILE *fp, const du_node_t *n) {
    char esc[512];
    json_escape(n->name, esc, sizeof(esc));
    fprintf(fp, "{\"n\":\"%s\",\"b\":%llu,\"f\":%llu,\"m\":%lld",
            esc,
            (unsigned long long)n->bytes,
            (unsigned long long)n->items,
            (long long)n->mtime);
    if (n->is_dir) fputs(",\"d\":1", fp);
    if (n->is_synth) fputs(",\"s\":1", fp);
    if (n->nkids > 0) {
        fputs(",\"c\":[", fp);
        for (size_t i = 0; i < n->nkids; i++) {
            if (i > 0) fputc(',', fp);
            du_write_json_node(fp, n->kids[i]);
        }
        fputc(']', fp);
    }
    fputc('}', fp);
}

static void du_cache_path(char *out, size_t osz) {
    snprintf(out, osz, "%s/.korraos/disk-usage.json", g_data_root);
}

static void du_run_scan_worker(void) {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    char dir_path[PATH_MAX];
    snprintf(dir_path, sizeof(dir_path), "%s/.korraos", g_data_root);
    mkdir(dir_path, 0711);

    struct stat rst;
    if (lstat(g_data_root, &rst) != 0) _exit(1);

    struct statvfs sv;
    uint64_t fs_used = 0;
    if (statvfs(g_data_root, &sv) == 0 && sv.f_blocks > 0) {
        uint64_t fr = sv.f_frsize ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
        fs_used = (uint64_t)(sv.f_blocks - sv.f_bfree) * fr;
    }

    du_inoset_t inos = {0};
    const char *rname = strrchr(g_data_root, '/');
    rname = (rname && rname[1]) ? (rname + 1) : "data";
    du_node_t *root = du_node_new(rname, 1, 0, (int64_t)rst.st_mtime);
    if (!root) _exit(1);

    du_walk_dir(g_data_root, rst.st_dev, 0, &inos, root);

    clock_gettime(CLOCK_MONOTONIC, &t1);
    long long scan_ms = (long long)(t1.tv_sec - t0.tv_sec) * 1000LL +
                        (long long)(t1.tv_nsec - t0.tv_nsec) / 1000000LL;
    if (scan_ms < 0) scan_ms = 0;

    char cache_path[PATH_MAX], tmp_path[PATH_MAX + 32];
    du_cache_path(cache_path, sizeof(cache_path));
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", cache_path, (long)getpid());

    FILE *fp = fopen(tmp_path, "wb");
    if (fp) {
        fprintf(fp, "{\"scanned_at\":%lld,\"scan_ms\":%lld,\"fs_used\":%llu,\"root_mtime\":%lld,\"tree\":",
                (long long)time(NULL),
                scan_ms,
                (unsigned long long)fs_used,
                (long long)rst.st_mtime);
        du_write_json_node(fp, root);
        fputs("}\n", fp);
        fflush(fp);
        fsync(fileno(fp));
        fclose(fp);
        chmod(tmp_path, 0644);
        if (rename(tmp_path, cache_path) != 0) unlink(tmp_path);
    }

    du_node_free(root);
    du_inoset_free(&inos);
    _exit(0);
}

static bool du_reap_scan(void) {
    if (g_du_scan_pid <= 0) return false;
    int status = 0;
    pid_t r = waitpid(g_du_scan_pid, &status, WNOHANG);
    if (r == 0) return true; /* still running */
    g_du_scan_pid = -1;
    return false;
}

static bool du_start_scan(void) {
    if (du_reap_scan()) return true;
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        close_worker_inherited_fds();
        if (nice(10) < 0) { /* best-effort lower priority */ }
        du_run_scan_worker();
        _exit(0);
    }
    g_du_scan_pid = pid;
    g_du_last_start = time(NULL);
    return true;
}

static bool du_battery_low_for_auto(void) {
    if (access("/run/korra-on-battery", F_OK) != 0) return false;
    char hw_json[1024];
    read_file_str(g_hwd_state, hw_json, sizeof(hw_json), "");
    const char *p = strstr(hw_json, "\"battery_percent\"");
    if (!p) return false;
    p = strchr(p, ':');
    if (!p) return false;
    int pct = atoi(p + 1);
    return (pct > 0 && pct <= 20);
}

static bool du_parse_u64_field(const char *hdr, const char *key, uint64_t *out) {
    const char *p = strstr(hdr, key);
    if (!p) return false;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return false;
    *out = strtoull(p, NULL, 10);
    return true;
}

static bool du_parse_i64_field(const char *hdr, const char *key, int64_t *out) {
    const char *p = strstr(hdr, key);
    if (!p) return false;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p != '-' && (*p < '0' || *p > '9')) return false;
    *out = strtoll(p, NULL, 10);
    return true;
}

static void handle_storage_usage(int cfd, const char *qs, bool force_scan) {
    if (!force_scan && qs && strstr(qs, "rescan=1")) force_scan = true;

    bool scanning = du_reap_scan();

    struct statvfs sv;
    uint64_t fs_total = 0, fs_used = 0, fs_avail = 0;
    if (statvfs(g_data_root, &sv) == 0 && sv.f_blocks > 0) {
        uint64_t fr = sv.f_frsize ? (uint64_t)sv.f_frsize : (uint64_t)sv.f_bsize;
        fs_total = (uint64_t)sv.f_blocks * fr;
        fs_used  = (uint64_t)(sv.f_blocks - sv.f_bfree) * fr;
        fs_avail = (uint64_t)sv.f_bavail * fr;
    }

    struct stat rst;
    int64_t cur_root_mtime = (lstat(g_data_root, &rst) == 0) ? (int64_t)rst.st_mtime : 0;

    char cache_path[PATH_MAX];
    du_cache_path(cache_path, sizeof(cache_path));

    char *cache_buf = NULL;
    size_t cache_len = 0;
    FILE *fp = fopen(cache_path, "rb");
    if (fp) {
        struct stat cst;
        if (fstat(fileno(fp), &cst) == 0 && cst.st_size > 10 && cst.st_size <= DU_MAX_CACHE_BYTES) {
            cache_buf = (char *)malloc((size_t)cst.st_size + 1);
            if (cache_buf) {
                cache_len = fread(cache_buf, 1, (size_t)cst.st_size, fp);
                cache_buf[cache_len] = '\0';
            }
        }
        fclose(fp);
    }

    int64_t  cached_at = 0, cached_ms = 0, cached_rmtime = 0;
    uint64_t cached_used = 0;
    const char *tree_ptr = NULL;

    if (cache_buf) {
        char hdr[512];
        size_t hlen = cache_len < sizeof(hdr) - 1 ? cache_len : sizeof(hdr) - 1;
        memcpy(hdr, cache_buf, hlen);
        hdr[hlen] = '\0';
        du_parse_i64_field(hdr, "\"scanned_at\"", &cached_at);
        du_parse_i64_field(hdr, "\"scan_ms\"", &cached_ms);
        du_parse_u64_field(hdr, "\"fs_used\"", &cached_used);
        du_parse_i64_field(hdr, "\"root_mtime\"", &cached_rmtime);
        tree_ptr = strstr(cache_buf, "\"tree\":");
        if (tree_ptr) tree_ptr += 7;
    }

    int64_t delta_bytes = (cached_at > 0) ? ((int64_t)fs_used - (int64_t)cached_used) : 0;
    uint64_t abs_delta  = (delta_bytes < 0) ? (uint64_t)(-delta_bytes) : (uint64_t)delta_bytes;
    time_t now = time(NULL);
    int64_t age = (cached_at > 0 && now >= cached_at) ? (int64_t)(now - cached_at) : 0;

    uint64_t delta_thresh = cached_used / 200ULL; /* 0.5% */
    if (delta_thresh < (64ULL * 1024ULL * 1024ULL)) delta_thresh = 64ULL * 1024ULL * 1024ULL;

    bool stale = false;
    const char *reason = "up_to_date";
    if (!tree_ptr || cached_at == 0) {
        stale = true;
        reason = "no_cache";
    } else if (abs_delta >= delta_thresh) {
        stale = true;
        reason = "size_delta";
    } else if (cur_root_mtime != 0 && cur_root_mtime != cached_rmtime && age >= 300) {
        stale = true;
        reason = "dir_changed";
    } else if (age >= 86400 && abs_delta >= (1024ULL * 1024ULL)) {
        stale = true;
        reason = "daily_refresh";
    }

    if (force_scan) {
        if (!scanning) scanning = du_start_scan();
        reason = "manual";
    } else if (stale && !scanning) {
        bool cooldown_ok = (now - g_du_last_start >= DU_COOLDOWN_SEC);
        bool bat_ok = !du_battery_low_for_auto();
        if (cooldown_ok && bat_ok) {
            scanning = du_start_scan();
        } else if (!bat_ok) {
            reason = "battery_hold";
        }
    }

    /* Strip trailing '}' + whitespace from cached file so tree_ptr is a clean JSON object */
    size_t tree_len = 0;
    if (tree_ptr) {
        tree_len = (size_t)((cache_buf + cache_len) - tree_ptr);
        while (tree_len > 0 && (tree_ptr[tree_len - 1] == '\n' || tree_ptr[tree_len - 1] == '\r' ||
                                tree_ptr[tree_len - 1] == ' ' || tree_ptr[tree_len - 1] == '\t')) {
            tree_len--;
        }
        if (tree_len > 0 && tree_ptr[tree_len - 1] == '}') {
            tree_len--; /* outer closing '}' of cache wrapper */
        }
    }

    size_t out_cap = 512 + (tree_len ? tree_len : 8);
    char *out = (char *)malloc(out_cap);
    if (!out) {
        free(cache_buf);
        send_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"oom\"}");
        return;
    }

    int off = snprintf(out, out_cap,
        "{\"ok\":true,\"scanning\":%s,\"stale\":%s,\"reason\":\"%s\","
        "\"fs_total\":%llu,\"fs_used\":%llu,\"fs_avail\":%llu,"
        "\"delta_bytes\":%lld,\"scanned_at\":%lld,\"scan_ms\":%lld,\"tree\":",
        scanning ? "true" : "false",
        stale ? "true" : "false",
        reason,
        (unsigned long long)fs_total,
        (unsigned long long)fs_used,
        (unsigned long long)fs_avail,
        (long long)delta_bytes,
        (long long)cached_at,
        (long long)cached_ms);

    if (off > 0 && (size_t)off + tree_len + 8 < out_cap) {
        if (tree_ptr && tree_len > 2) {
            memcpy(out + off, tree_ptr, tree_len);
            off += (int)tree_len;
        } else {
            memcpy(out + off, "null", 4);
            off += 4;
        }
        out[off++] = '}';
        out[off] = '\0';
        send_json(cfd, 200, "OK", out);
    } else {
        send_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"format\"}");
    }

    free(out);
    free(cache_buf);
}

static bool diskusage_dispatch(int cfd, const char *method, const char *target, const char *qs) {
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/storage/usage") == 0) {
        handle_storage_usage(cfd, qs, false);
        return true;
    }
    if (strcmp(method, "POST") == 0 && strcmp(target, "/api/storage/usage/scan") == 0) {
        handle_storage_usage(cfd, qs, true);
        return true;
    }
    return false;
}

#endif /* KORRA_DISKUSAGE_INC */
