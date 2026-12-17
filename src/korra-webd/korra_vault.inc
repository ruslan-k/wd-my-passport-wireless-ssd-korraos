/* Byte-for-byte KDBX snapshots stored beside each vault in <folder>/.korra-vaults/<vault>/<id>.kdbx. */
#include <sys/file.h>
#ifdef KORRA_TLS
#include <gnutls/crypto.h>
#endif

#define VAULT_KEEP 31 /* current + 30 previous */
#define VAULT_ID 81   /* 16 hex sequence digits + SHA-256 + NUL */
#define VAULT_FILE (VAULT_ID + 5) /* <id>.kdbx */
#define VAULT_TMP_PENDING ".syncthing.korra-pending.tmp"
#define VAULT_TMP_RESTORE ".syncthing.korra-restore.tmp"

typedef struct {
    int dir, count;
    bool shared;
    gid_t gid;
    char ids[VAULT_KEEP + 1][VAULT_ID];
    struct stat live;
} vault_history_t;

static void vault_hex(const uint8_t digest[32], char *out) {
    for (int i = 0; i < 32; i++) sprintf(out + 2*i, "%02x", digest[i]);
}

static void vault_file_name(const char *id, char out[VAULT_FILE]) {
    snprintf(out, VAULT_FILE, "%.80s.kdbx", id);
}

static bool vault_stream(int src, int dst, char hash[65]) {
    struct stat st;
    if (fstat(src, &st) || !S_ISREG(st.st_mode) || lseek(src, 0, SEEK_SET) < 0) return false;
    uint8_t digest[32];
#ifdef KORRA_TLS
    gnutls_hash_hd_t h;
    if (gnutls_hash_init(&h, GNUTLS_DIG_SHA256) < 0) return false;
    uint8_t buf[IO_BUF_SZ];
    ssize_t n;
    off_t total = 0;
    while ((n = read(src, buf, sizeof(buf))) > 0) {
        if (gnutls_hash(h, buf, n) < 0 || (dst >= 0 && write_all(dst, buf, n) != n)) break;
        total += n;
    }
    gnutls_hash_deinit(h, digest);
    if (n || total != st.st_size) return false;
#else
    /* Minimal host builds without GnuTLS only have the one-shot hash helper. */
    if (st.st_size > 32*1024*1024) return false;
    size_t size = (size_t)st.st_size;
    uint8_t *buf = malloc(size + 1);
    if (!buf) return false;
    bool ok = read(src, buf, size) == (ssize_t)size && sha256_compute(buf, size, digest) &&
              (dst < 0 || write_all(dst, buf, size) == (ssize_t)size);
    free(buf);
    if (!ok) return false;
#endif
    vault_hex(digest, hash);
    return true;
}

static int vault_sub_dir(int parent, const char *name, bool shared, gid_t gid) {
    if (mkdirat(parent, name, 0700) == 0) {
        if (fsync(parent)) return -1;
    } else if (errno != EEXIST) return -1;
    int fd = openat(parent, name, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0027)) {
        close(fd); return -1;
    }
    if (shared && ((st.st_gid != gid && fchown(fd, (uid_t)-1, gid)) ||
                   ((st.st_mode & 0777) != 0750 && fchmod(fd, 0750)))) {
        close(fd); return -1;
    }
    return fd;
}

static int vault_dir(const char *full, bool *shared_out, gid_t *gid_out) {
    char root[PATH_MAX], parent_path[PATH_MAX];
    const char *slash = strrchr(full, '/');
    if (!slash || !slash[1] || !realpath(g_data_root, root)) return -1;
    size_t rlen = strlen(root), plen = (size_t)(slash - full);
    if (plen < rlen || plen >= sizeof(parent_path) || strncmp(root, full, rlen) ||
        (full[rlen] != '/' && full[rlen] != '\0')) return -1;
    memcpy(parent_path, full, plen);
    parent_path[plen] = 0;
    int pfd = open(parent_path, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (pfd < 0) return -1;
    struct stat pst;
    if (fstat(pfd, &pst)) { close(pfd); return -1; }
    bool shared = geteuid() == 0 && pst.st_gid != 0 && (pst.st_mode & S_IWGRP);
    int base = vault_sub_dir(pfd, VAULT_STORE, shared, pst.st_gid);
    close(pfd);
    if (base < 0) return -1;
    int dir = vault_sub_dir(base, slash + 1, shared, pst.st_gid);
    close(base);
    if (dir >= 0) {
        *shared_out = shared;
        *gid_out = pst.st_gid;
    }
    return dir;
}

static int vault_id_cmp(const void *a, const void *b) { return strcmp(b, a); }

static bool vault_unchanged(const char *full, const struct stat *before) {
    struct stat s;
    if (lstat(full, &s)) return errno == ENOENT && !before->st_mode;
    return s.st_dev == before->st_dev && s.st_ino == before->st_ino && s.st_size == before->st_size &&
           s.st_ctim.tv_sec == before->st_ctim.tv_sec && s.st_ctim.tv_nsec == before->st_ctim.tv_nsec;
}

static bool vault_snapshot(const char *full, vault_history_t *h) {
    int dir = h->dir;
    int copy = dup(dir);
    if (copy < 0) return false;
    DIR *d = fdopendir(copy);
    if (!d) { close(copy); return false; }
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (h->count > VAULT_KEEP || strlen(e->d_name) != VAULT_FILE - 1 ||
            strspn(e->d_name, "0123456789abcdef") != VAULT_ID - 1 ||
            strcmp(e->d_name + VAULT_ID - 1, ".kdbx")) break;
        memcpy(h->ids[h->count], e->d_name, VAULT_ID - 1);
        h->ids[h->count++][VAULT_ID - 1] = 0;
    }
    bool ok = !e && !errno;
    closedir(d);
    if (!ok) return false;
    qsort(h->ids, h->count, VAULT_ID, vault_id_cmp);
    char fname[VAULT_FILE];
    /* Recover if power failed between publishing the new version and pruning. */
    if (h->count > VAULT_KEEP) {
        vault_file_name(h->ids[--h->count], fname);
        if (unlinkat(dir, fname, 0)) return false;
    }
    int src = open(full, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return errno == ENOENT;
    char hash[65], check[65], id[VAULT_ID];
    ok = !fstat(src, &h->live) && vault_stream(src, -1, hash) && vault_unchanged(full, &h->live);
    if (ok && (!h->count || strcmp(hash, h->ids[0] + 16))) {
        memcpy(id, h->ids[0], 16); id[16] = 0;
        unsigned long long seq = strtoull(id, NULL, 16) + 1;
        snprintf(id, sizeof(id), "%016llx%s", seq, hash);
        vault_file_name(id, fname);
        unlinkat(dir, VAULT_TMP_PENDING, 0);
        int tmp = openat(dir, VAULT_TMP_PENDING, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        ok = tmp >= 0 && vault_stream(src, tmp, check) && !strcmp(hash, check) &&
             (!h->shared || (!fchown(tmp, (uid_t)-1, h->gid) && !fchmod(tmp, 0640))) &&
             vault_unchanged(full, &h->live) && !fsync(tmp);
        if (tmp >= 0 && close(tmp)) ok = false;
        if (ok) ok = !renameat(dir, VAULT_TMP_PENDING, dir, fname) && !fsync(dir);
        if (!ok) unlinkat(dir, VAULT_TMP_PENDING, 0);
        else {
            memmove(h->ids + 1, h->ids, h->count * VAULT_ID);
            memcpy(h->ids[0], id, VAULT_ID);
            if (++h->count > VAULT_KEEP) {
                vault_file_name(h->ids[--h->count], fname);
                ok = !unlinkat(dir, fname, 0);
            }
        }
    }
    close(src);
    return ok;
}

/* Serialize the final compare + rename with forked upload workers. */
static bool vault_begin(const char *full, vault_history_t *h) {
    memset(h, 0, sizeof(*h));
    h->dir = vault_dir(full, &h->shared, &h->gid);
    if (h->dir < 0) return false;
    if (!flock(h->dir, LOCK_EX) && vault_snapshot(full, h)) return true;
    close(h->dir);
    return false;
}

static int vault_replace(const char *tmp, const char *full, const struct stat *expected) {
    if (!vault_path(full)) return rename(tmp, full);
    vault_history_t h;
    if (!vault_begin(full, &h)) return -1;
    int rc = vault_unchanged(full, expected ? expected : &h.live) ? rename(tmp, full) : -1;
    close(h.dir);
    return rc;
}

static int vault_copy(const char *from, const char *full, const struct stat *expected) {
    int src = open(from, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return -1;
    char tmp[PATH_MAX], hash[65];
    int dst = vault_temp(full, tmp);
    bool ok = dst >= 0 && vault_stream(src, dst, hash) && !fsync(dst);
    close(src);
    if (dst < 0) return -1;
    if (close(dst) || !ok || vault_replace(tmp, full, expected)) {
        unlink(tmp); return -1;
    }
    return 0;
}

static bool vault_restore(const char *full, vault_history_t *h, const char *id) {
    int i = 1;
    while (i < h->count && strcmp(id, h->ids[i])) i++;
    if (i >= h->count) return false;
    char fname[VAULT_FILE], hash[65];
    vault_file_name(id, fname);
    int src = openat(h->dir, fname, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return false;
    unlinkat(h->dir, VAULT_TMP_RESTORE, 0);
    int dst = openat(h->dir, VAULT_TMP_RESTORE, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    bool ok = dst >= 0 && vault_stream(src, dst, hash) && !strcmp(hash, id + 16) &&
              !fchown(dst, h->live.st_uid, h->live.st_gid) && !fchmod(dst, h->live.st_mode & 0777) && !fsync(dst);
    close(src);
    if (dst < 0) return false;
    if (close(dst) || !ok || !vault_unchanged(full, &h->live) ||
        renameat(h->dir, VAULT_TMP_RESTORE, AT_FDCWD, full)) {
        unlinkat(h->dir, VAULT_TMP_RESTORE, 0); return false;
    }
    return true;
}

/* Watch only directories with discovered vaults, not the whole SSD. */
static int vault_in_fd = -1;
static struct { int wd; char *path; } vault_dirs[64];

static void vault_watch(const char *full) {
    if (vault_in_fd < 0 || !vault_path(full)) return;
    char dir[PATH_MAX];
    size_t len = strrchr(full, '/') - full;
    memcpy(dir, full, len); dir[len] = 0;
    int wd = inotify_add_watch(vault_in_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR | IN_DONT_FOLLOW);
    if (wd < 0) return;
    int slot = -1;
    for (int i = 0; i < 64; i++) {
        if (vault_dirs[i].wd == wd) return;
        if (!vault_dirs[i].path) slot = i;
    }
    if (slot < 0 || !(vault_dirs[slot].path = strdup(dir))) {
        inotify_rm_watch(vault_in_fd, wd); return;
    }
    vault_dirs[slot].wd = wd;
}

static void vault_track(const char *full) {
    char real[PATH_MAX];
    if (!realpath(full, real) || strcmp(full, real)) return;
    vault_watch(full);
    vault_history_t h;
    if (vault_begin(full, &h)) close(h.dir);
    else fprintf(stderr, "[korra-webd] vault snapshot failed\n");
}

static void vault_drain(void) {
    _Alignas(struct inotify_event) char buf[4096];
    ssize_t n = read(vault_in_fd, buf, sizeof(buf));
    for (ssize_t off = 0; off < n; ) {
        struct inotify_event *ev = (void *)(buf + off);
        off += sizeof(*ev) + ev->len;
        if (!(ev->mask & IN_IGNORED) && (!ev->len || (ev->mask & IN_ISDIR) || !vault_path(ev->name))) continue;
        for (int i = 0; i < 64; i++) {
            if (vault_dirs[i].wd != ev->wd) continue;
            if (ev->mask & IN_IGNORED) {
                free(vault_dirs[i].path);
                vault_dirs[i].path = NULL;
                vault_dirs[i].wd = 0;
            } else {
                char full[PATH_MAX];
                int m = snprintf(full, sizeof(full), "%s/%s", vault_dirs[i].path, ev->name);
                if (m > 0 && (size_t)m < sizeof(full)) vault_track(full);
            }
            break;
        }
    }
}

static void handle_vault_history(int fd, const char *qs, const char *body) {
    char rel[PATH_MAX], full[PATH_MAX], root[PATH_MAX], id[VAULT_ID+1], current[VAULT_ID+1];
    if (!(body ? json_get_str(body, "path", rel, sizeof(rel)) : query_param(qs, "path", rel, sizeof(rel))) ||
        !vault_path(rel) || dav_is_forbidden_rel(rel) || !realpath(g_data_root, root) ||
        !resolve_jailed_path(g_data_root, rel, full, sizeof(full), false) || strcmp(full + strlen(root), rel) ||
        (body && (!json_get_str(body, "id", id, sizeof(id)) || !json_get_str(body, "current", current, sizeof(current))))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path_or_id\"}"); return;
    }
    vault_watch(full);
    if (body && dav_lock_find(rel, time(NULL))) {
        send_json(fd, 423, "Locked", "{\"ok\":false,\"error\":\"locked\"}"); return;
    }
    vault_history_t h;
    if (!vault_begin(full, &h)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"history_unavailable\"}"); return;
    }
    if (!h.live.st_mode || (body && (strcmp(current, h.ids[0]) || !vault_restore(full, &h, id)))) {
        close(h.dir);
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"restore_failed\"}"); return;
    }
    char buf[VAULT_KEEP * 160 + 64];
    size_t len = 0;
    if (!body) {
        len = snprintf(buf, sizeof(buf), "{\"ok\":true,\"versions\":[");
        for (int i = 0; i < h.count; i++) {
            struct stat st;
            char fname[VAULT_FILE];
            vault_file_name(h.ids[i], fname);
            if (fstatat(h.dir, fname, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode)) {
                close(h.dir); send_json(fd, 500, "Error", "{\"ok\":false}"); return;
            }
            len += snprintf(buf + len, sizeof(buf) - len,
                "%s{\"id\":\"%s\",\"time\":%lld,\"size\":%lld}", i ? "," : "", h.ids[i], (long long)st.st_mtime, (long long)st.st_size);
        }
        strcpy(buf + len, "]}");
    }
    close(h.dir);
    send_json(fd, 200, "OK", body ? "{\"ok\":true}" : buf);
}
