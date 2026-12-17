/* Private, byte-for-byte KDBX snapshots. Never decrypt or hard-link a live database. */
#include <sys/file.h>
#ifdef KORRA_TLS
#include <gnutls/crypto.h>
#endif

#define VAULT_KEEP 31 /* current + 30 previous */
#define VAULT_ID 81  /* 16 hex sequence digits + SHA-256 + NUL */

typedef struct {
    int dir, count;
    char ids[VAULT_KEEP + 1][VAULT_ID];
    struct stat live;
} vault_history_t;

static void vault_hex(const uint8_t digest[32], char *out) {
    for (int i = 0; i < 32; i++) sprintf(out + 2*i, "%02x", digest[i]);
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

static int vault_private_dir(int parent, const char *name) {
    if (mkdirat(parent, name, 0700) == 0) {
        if (fsync(parent)) return -1;
    } else if (errno != EEXIST) return -1;
    int fd = openat(parent, name, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0077)) {
        close(fd); return -1;
    }
    return fd;
}

static int vault_dir(const char *full) {
    uint8_t digest[32];
    char key[65], root[PATH_MAX];
    if (!realpath(g_data_root, root)) return -1;
    size_t len = strlen(root);
    if (strncmp(root, full, len) || full[len] != '/' ||
        !sha256_compute((const uint8_t *)full + len, strlen(full + len), digest)) return -1;
    vault_hex(digest, key);
    int fd = open(root, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    int base = vault_private_dir(fd, VAULT_STORE);
    close(fd);
    if (base < 0) return -1;
    int dir = vault_private_dir(base, key);
    close(base);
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
        if (h->count > VAULT_KEEP || strlen(e->d_name) != VAULT_ID-1 ||
            strspn(e->d_name, "0123456789abcdef") != VAULT_ID-1) break;
        memcpy(h->ids[h->count++], e->d_name, VAULT_ID);
    }
    bool ok = !e && !errno;
    closedir(d);
    if (!ok) return false;
    qsort(h->ids, h->count, VAULT_ID, vault_id_cmp);
    /* Recover if power failed between publishing the new version and pruning. */
    if (h->count > VAULT_KEEP && unlinkat(dir, h->ids[--h->count], 0)) return false;
    int src = open(full, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return errno == ENOENT;
    char hash[65], check[65], id[VAULT_ID];
    ok = !fstat(src, &h->live) && vault_stream(src, -1, hash) && vault_unchanged(full, &h->live);
    if (ok && (!h->count || strcmp(hash, h->ids[0] + 16))) {
        memcpy(id, h->ids[0], 16); id[16] = 0;
        unsigned long long seq = strtoull(id, NULL, 16) + 1;
        snprintf(id, sizeof(id), "%016llx%s", seq, hash);
        unlinkat(dir, ".pending", 0);
        int tmp = openat(dir, ".pending", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        ok = tmp >= 0 && vault_stream(src, tmp, check) && !strcmp(hash, check) &&
             vault_unchanged(full, &h->live) && !fsync(tmp);
        if (tmp >= 0 && close(tmp)) ok = false;
        if (ok) ok = !renameat(dir, ".pending", dir, id) && !fsync(dir);
        if (!ok) unlinkat(dir, ".pending", 0);
        else {
            memmove(h->ids + 1, h->ids, h->count * VAULT_ID);
            memcpy(h->ids[0], id, VAULT_ID);
            if (++h->count > VAULT_KEEP) ok = !unlinkat(dir, h->ids[--h->count], 0);
        }
    }
    close(src);
    return ok;
}

/* An admin-owned 0750 folder beside the vault opts into export. Never restore from peers. */
static bool vault_export_copy(const vault_history_t *h, int dir, gid_t gid, const char *id) {
    char name[VAULT_ID + 5], hash[65];
    snprintf(name, sizeof(name), "%s.kdbx", id);
    struct stat saved, copy;
    if (fstatat(h->dir, id, &saved, AT_SYMLINK_NOFOLLOW) || !S_ISREG(saved.st_mode)) return false;
    if (!fstatat(dir, name, &copy, AT_SYMLINK_NOFOLLOW) && S_ISREG(copy.st_mode) &&
        copy.st_uid == geteuid() && copy.st_gid == gid && (copy.st_mode & 0777) == 0640 &&
        copy.st_size == saved.st_size && copy.st_mtime == saved.st_mtime) return true;
    int src = openat(h->dir, id, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return false;
    /* Stage outside Syncthing so peers never see a partial file. */
    unlinkat(h->dir, ".export", 0);
    int dst = openat(h->dir, ".export", O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    struct timespec times[2] = { saved.st_mtim, saved.st_mtim };
    bool ok = dst >= 0 && vault_stream(src, dst, hash) && !strcmp(hash, id + 16) &&
              !fchown(dst, (uid_t)-1, gid) && !fchmod(dst, 0640) && !futimens(dst, times) && !fsync(dst);
    close(src);
    if (dst < 0) return false;
    if (close(dst) || !ok || renameat(h->dir, ".export", dir, name)) {
        unlinkat(h->dir, ".export", 0); return false;
    }
    return true;
}

static bool vault_export(const char *full, const vault_history_t *h) {
    const char *leaf = strrchr(full, '/') + 1;
    char path[PATH_MAX];
    size_t n = leaf - full;
    if (!h->count || n + sizeof(VAULT_STORE) > sizeof(path)) return true;
    memcpy(path, full, n);
    memcpy(path + n, VAULT_STORE, sizeof(VAULT_STORE));
    int base = open(path, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (base < 0) return errno == ENOENT;
    struct stat st;
    if (fstat(base, &st) || st.st_uid != geteuid() || (st.st_mode & 0777) != 0750) {
        close(base); return true;
    }
    if (mkdirat(base, leaf, 0700) && errno != EEXIST) { close(base); return false; }
    int fd = openat(base, leaf, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(base);
    if (fd < 0) return false;
    struct stat sub;
    if (fstat(fd, &sub) || sub.st_uid != geteuid() || (sub.st_mode & 0027) ||
        (sub.st_gid != st.st_gid && fchown(fd, (uid_t)-1, st.st_gid)) ||
        ((sub.st_mode & 0777) != 0750 && fchmod(fd, 0750))) { close(fd); return false; }
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return false; }
    bool ok = true;
    for (int i = 0; i < h->count; i++) {
        if (!vault_export_copy(h, fd, st.st_gid, h->ids[i])) { ok = false; break; }
    }
    struct dirent *e;
    while (ok && (e = readdir(d))) {
        const char *name = e->d_name;
        if (strspn(name, "0123456789abcdef") == VAULT_ID-1 && !strcmp(name + VAULT_ID-1, ".kdbx") &&
            strncmp(name, h->ids[h->count-1], 16) < 0) ok = !unlinkat(fd, name, 0);
    }
    closedir(d);
    return ok;
}

/* Serialize the final compare + rename with forked upload workers. */
static bool vault_begin(const char *full, vault_history_t *h) {
    memset(h, 0, sizeof(*h));
    h->dir = vault_dir(full);
    if (h->dir < 0) return false;
    if (!flock(h->dir, LOCK_EX) && vault_snapshot(full, h)) {
        if (!vault_export(full, h)) fprintf(stderr, "[korra-webd] vault export failed; private history retained\n");
        return true;
    }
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
    int src = openat(h->dir, id, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (src < 0) return false;
    char hash[65];
    unlinkat(h->dir, ".restore", 0);
    int dst = openat(h->dir, ".restore", O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    bool ok = dst >= 0 && vault_stream(src, dst, hash) && !strcmp(hash, id + 16) &&
              !fchown(dst, h->live.st_uid, h->live.st_gid) && !fchmod(dst, h->live.st_mode & 0777) && !fsync(dst);
    close(src);
    if (dst < 0) return false;
    if (close(dst) || !ok || !vault_unchanged(full, &h->live) || renameat(h->dir, ".restore", AT_FDCWD, full)) {
        unlinkat(h->dir, ".restore", 0); return false;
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
            if (fstatat(h.dir, h.ids[i], &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode)) {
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
