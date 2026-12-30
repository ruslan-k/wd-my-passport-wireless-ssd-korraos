/*
 * korra-cloudd — Zero-idle-RAM one-shot encrypted cloud backup worker for KorraOS.
 *
 * - Portable multi-provider architecture via cloud_provider_ops_t (ships Google Drive v3).
 * - 100% rclone crypt-compatible client-side encryption (scrypt + XSalsa20-Poly1305 + AES-256-EME).
 * - Zero-bandwidth cloud versioning: current/ + versions/<timestamp>/ via Drive metadata PATCH.
 * - Persistent 512 KiB resumable uploads (308 Resume Incomplete) with deterministic nonce seek.
 * - Strictly excludes hidden files & folders (.*) by default, plus symlinks and custom globs.
 */

#define _GNU_SOURCE
#include "cloud_crypt.h"
#include "cloud_provider.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef KORRA_CLOUD_HTTP_FALLBACK
#include <curl/curl.h>
#endif

#define MAX_ACCOUNTS 16
#define MAX_JOBS     32

typedef struct {
    char id[48];
    char name[64];
    char account_id[48];
    char local_path[512];
    char remote_prefix[256];
    char sync_mode[16];     /* versioned | mirror | copy */
    char encrypt_mode[16];  /* rclone_crypt | none */
    char crypt_password[256];
    char crypt_salt[256];
    bool exclude_hidden;
    char exclude_patterns[512];
    int  retain_days;
    int  max_snapshots;
    char schedule[16];      /* manual | hourly | every_6h | daily */
    int  sched_hour;
    bool power_guard;
    char trusted_ssids[256];
    int  bwlimit_kbps;
    bool enabled;
    int64_t last_run_at;
    char last_status[32];
    char last_error[200];
} cloud_job_t;

typedef struct {
    char    *rel_path;
    uint64_t size;
    int64_t  mtime;
} local_file_t;

typedef struct {
    local_file_t *arr;
    size_t        len;
    size_t        cap;
} local_list_t;

typedef struct {
    char    *rel_path;
    uint64_t size;
    int64_t  mtime;
    char    *remote_id;
    char    *remote_parent_id;
    char    *enc_name;
    uint64_t enc_size;
} remote_rec_t;

static char *xstrdup_safe(const char *s) {
    return strdup(s ? s : "");
}

static void free_local_list(local_list_t *l) {
    for (size_t i = 0; i < l->len; i++) free(l->arr[i].rel_path);
    free(l->arr);
    l->arr = NULL;
    l->len = 0;
    l->cap = 0;
}

static void free_remote_list(remote_rec_t *arr, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(arr[i].rel_path);
        free(arr[i].remote_id);
        free(arr[i].remote_parent_id);
        free(arr[i].enc_name);
    }
    free(arr);
}

static volatile sig_atomic_t g_stop = 0;

static char g_cfg_dir[PATH_MAX]     = "/config/korraos";
static char g_data_root[PATH_MAX]   = "/mnt/data";
static char g_status_path[PATH_MAX] = "/run/korra-cloud-status.json";
static char g_lock_path[PATH_MAX]   = "/run/korra-cloudd.lock";
static char g_pid_path[PATH_MAX]    = "/run/korra-cloudd.pid";
static char g_stop_path[PATH_MAX]   = "/run/korra-cloudd.stop";
static char g_hwd_path[PATH_MAX]    = "/run/korra-hwd.json";

static cloud_account_t g_accounts[MAX_ACCOUNTS];
static int             g_n_accounts = 0;
static cloud_job_t     g_jobs[MAX_JOBS];
static int             g_n_jobs = 0;

static void on_sig(int s) { (void)s; g_stop = 1; }

static bool should_stop(void) {
    return g_stop != 0 || (g_stop_path[0] && access(g_stop_path, F_OK) == 0);
}

static void init_paths_from_env(void) {
    const char *e;
    if ((e = getenv("KORRA_CFG_DIR")) && e[0])      snprintf(g_cfg_dir, sizeof(g_cfg_dir), "%s", e);
    if ((e = getenv("KORRA_DATA_ROOT")) && e[0])    snprintf(g_data_root, sizeof(g_data_root), "%s", e);
    if ((e = getenv("KORRA_CLOUD_STATUS")) && e[0]) snprintf(g_status_path, sizeof(g_status_path), "%s", e);
    if ((e = getenv("KORRA_CLOUD_LOCK")) && e[0])   snprintf(g_lock_path, sizeof(g_lock_path), "%s", e);
    if ((e = getenv("KORRA_CLOUD_PID")) && e[0])    snprintf(g_pid_path, sizeof(g_pid_path), "%s", e);
    if ((e = getenv("KORRA_CLOUD_STOP")) && e[0])   snprintf(g_stop_path, sizeof(g_stop_path), "%s", e);
    if ((e = getenv("KORRA_HWD_STATE")) && e[0])    snprintf(g_hwd_path, sizeof(g_hwd_path), "%s", e);
}

static void mkdir_p(const char *path, mode_t mode) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, mode);
            *p = '/';
        }
    }
    (void)mkdir(tmp, mode);
}

static bool mkdir_p_nosym(const char *root_dir, const char *full_dir, mode_t mode) {
    char root_real[PATH_MAX], tmp[PATH_MAX];
    if (!root_dir || !full_dir || !realpath(root_dir, root_real)) return false;
    size_t rlen = strlen(root_real);
    while (rlen > 1 && root_real[rlen - 1] == '/') root_real[--rlen] = '\0';
    size_t flen = strlen(full_dir);
    if (flen == 0 || flen >= sizeof(tmp)) return false;
    memcpy(tmp, full_dir, flen + 1);
    while (flen > 1 && tmp[flen - 1] == '/') tmp[--flen] = '\0';
    if (flen < rlen || strncmp(tmp, root_real, rlen) != 0 ||
        (tmp[rlen] != '\0' && tmp[rlen] != '/')) {
        size_t olen = strlen(root_dir);
        while (olen > 1 && root_dir[olen - 1] == '/') olen--;
        if (flen < olen || strncmp(tmp, root_dir, olen) != 0 ||
            (tmp[olen] != '\0' && tmp[olen] != '/')) {
            return false;
        }
        char rebased[PATH_MAX];
        if (rlen + (flen - olen) >= sizeof(rebased)) return false;
        memcpy(rebased, root_real, rlen);
        memcpy(rebased + rlen, tmp + olen, flen - olen + 1);
        snprintf(tmp, sizeof(tmp), "%s", rebased);
    }

    for (char *p = tmp + rlen; *p; p++) {
        if (*p == '/' && p > tmp + rlen) {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) return false;
            struct stat st;
            if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) return false;
    struct stat st;
    if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    char dir_real[PATH_MAX];
    if (!realpath(tmp, dir_real)) return false;
    if (strncmp(dir_real, root_real, rlen) != 0) return false;
    if (dir_real[rlen] != '\0' && dir_real[rlen] != '/') return false;
    return true;
}

static void strip_ctl(char *s) {
    for (; s && *s; s++) {
        if (*s == '\r' || *s == '\n') *s = ' ';
    }
}

static bool safe_rel_path(const char *rel) {
    if (!rel) return false;
    if (!rel[0]) return true;
    if (rel[0] == '/') return false;
    const char *p = rel;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) return false;
        if (p[0] == '.' && (p[1] == '/' || p[1] == '\0')) return false;
        while (*p && *p != '/') p++;
        if (*p == '/') p++;
    }
    return true;
}

static void bytes_to_hex(const uint8_t *in, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2]     = hx[in[i] >> 4];
        out[i * 2 + 1] = hx[in[i] & 0xf];
    }
    out[n * 2] = '\0';
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t n) {
    if (!hex || strlen(hex) != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}

static ssize_t write_all_fd(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, p + done, len - done);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        done += (size_t)w;
    }
    return (ssize_t)done;
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void format_ts_label(time_t t, char out[32]) {
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, 32, "%Y-%m-%dT%H-%M-%SZ", &tmv);
}

static bool cloud_lang_is_ru(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/lang", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[16];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return strncmp(buf, "ru", 2) == 0 && (buf[2] == '\0' || buf[2] == '\n' || buf[2] == '\r');
}

static void notify_tg(const char *sev, const char *key, int cooldown, const char *msg) {
    if (access("/usr/sbin/korra-notify", X_OK) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
        char cd[16];
        snprintf(cd, sizeof(cd), "%d", cooldown);
        execl("/usr/sbin/korra-notify", "korra-notify", "tasks", sev, key, cd, msg, (char *)NULL);
        _exit(127);
    }
}

/* ---- Config Load & Save (0600, O_NOFOLLOW, atomic rename) ---- */

static void cfg_cloud_dir(char out[PATH_MAX]) {
    snprintf(out, PATH_MAX, "%.4000s/cloud", g_cfg_dir);
    mkdir_p(out, 0700);
    (void)chmod(out, 0700);
}

static void load_accounts(void) {
    g_n_accounts = 0;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/cloud/accounts.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return; }
    char line[2048];
    cloud_account_t *cur = NULL;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcmp(line, "[account]")) {
            if (g_n_accounts >= MAX_ACCOUNTS) { cur = NULL; continue; }
            cur = &g_accounts[g_n_accounts++];
            memset(cur, 0, sizeof(*cur));
            snprintf(cur->provider, sizeof(cur->provider), "gdrive");
            cur->device_interval = 5;
            continue;
        }
        if (!cur) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "id"))               snprintf(cur->id, sizeof(cur->id), "%.47s", v);
        else if (!strcmp(k, "name"))        snprintf(cur->name, sizeof(cur->name), "%.63s", v);
        else if (!strcmp(k, "provider"))    snprintf(cur->provider, sizeof(cur->provider), "%.23s", v);
        else if (!strcmp(k, "client_id"))   snprintf(cur->client_id, sizeof(cur->client_id), "%.255s", v);
        else if (!strcmp(k, "client_secret")) snprintf(cur->client_secret, sizeof(cur->client_secret), "%.255s", v);
        else if (!strcmp(k, "access_token"))  snprintf(cur->access_token, sizeof(cur->access_token), "%.1023s", v);
        else if (!strcmp(k, "refresh_token")) snprintf(cur->refresh_token, sizeof(cur->refresh_token), "%.1023s", v);
        else if (!strcmp(k, "token_expiry"))  cur->token_expiry = strtoll(v, NULL, 10);
        else if (!strcmp(k, "email"))       snprintf(cur->email, sizeof(cur->email), "%.159s", v);
        else if (!strcmp(k, "quota_total")) cur->quota_total = strtoll(v, NULL, 10);
        else if (!strcmp(k, "quota_used"))  cur->quota_used = strtoll(v, NULL, 10);
        else if (!strcmp(k, "quota_trash")) cur->quota_trash = strtoll(v, NULL, 10);
        else if (!strcmp(k, "device_code")) snprintf(cur->device_code, sizeof(cur->device_code), "%.511s", v);
        else if (!strcmp(k, "user_code"))   snprintf(cur->user_code, sizeof(cur->user_code), "%.63s", v);
        else if (!strcmp(k, "verification_url")) snprintf(cur->verification_url, sizeof(cur->verification_url), "%.255s", v);
        else if (!strcmp(k, "device_expires"))   cur->device_expires = strtoll(v, NULL, 10);
        else if (!strcmp(k, "device_interval"))  cur->device_interval = atoi(v);
        else if (!strcmp(k, "pkce_verifier"))    snprintf(cur->pkce_verifier, sizeof(cur->pkce_verifier), "%.159s", v);
        else if (!strcmp(k, "pkce_redirect"))    snprintf(cur->pkce_redirect, sizeof(cur->pkce_redirect), "%.255s", v);
    }
    fclose(f);
    /* Populate default OAuth client credentials in memory for accounts without custom client_id */
    for (int i = 0; i < g_n_accounts; i++) {
        cloud_account_t *a = &g_accounts[i];
        if (!a->client_id[0]) {
            a->use_default_client = true;
            const char *paths[2];
            char p0[PATH_MAX];
            snprintf(p0, sizeof(p0), "%.4000s/cloud/oauth_defaults.conf", g_cfg_dir);
            paths[0] = p0;
            paths[1] = "/etc/korraos/cloud-oauth.conf";
            for (int pi = 0; pi < 2 && !a->client_id[0]; pi++) {
                int dfd = open(paths[pi], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
                if (dfd < 0) continue;
                FILE *df = fdopen(dfd, "r");
                if (!df) { close(dfd); continue; }
                char dline[1024];
                bool in_sec = false;
                char want_sec[32];
                snprintf(want_sec, sizeof(want_sec), "[%.23s]", a->provider);
                while (fgets(dline, sizeof(dline), df)) {
                    dline[strcspn(dline, "\r\n")] = '\0';
                    if (dline[0] == '[') { in_sec = (!strcmp(dline, want_sec)); continue; }
                    if (!in_sec) continue;
                    char *deq = strchr(dline, '=');
                    if (!deq) continue;
                    *deq = '\0';
                    if (!strcmp(dline, "client_id") && deq[1])
                        snprintf(a->client_id, sizeof(a->client_id), "%.255s", deq + 1);
                    else if (!strcmp(dline, "client_secret"))
                        snprintf(a->client_secret, sizeof(a->client_secret), "%.255s", deq + 1);
                }
                fclose(df);
            }
        }
    }
}

static bool save_accounts(void) {
    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    cfg_cloud_dir(dir);
    snprintf(path, sizeof(path), "%.4000s/accounts.conf", dir);
    snprintf(tmp, sizeof(tmp), "%.4000s/.accounts.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return false; }
    for (int i = 0; i < g_n_accounts; i++) {
        cloud_account_t *a = &g_accounts[i];
        strip_ctl(a->name); strip_ctl(a->email);
        fprintf(f,
                "[account]\n"
                "id=%s\nname=%s\nprovider=%s\nclient_id=%s\nclient_secret=%s\n"
                "access_token=%s\nrefresh_token=%s\ntoken_expiry=%" PRId64 "\n"
                "email=%s\nquota_total=%" PRId64 "\nquota_used=%" PRId64 "\nquota_trash=%" PRId64 "\n"
                "device_code=%s\nuser_code=%s\nverification_url=%s\ndevice_expires=%" PRId64 "\n"
                "device_interval=%d\npkce_verifier=%s\npkce_redirect=%s\n",
                a->id, a->name, a->provider,
                a->use_default_client ? "" : a->client_id,
                a->use_default_client ? "" : a->client_secret,
                a->access_token, a->refresh_token, a->token_expiry,
                a->email, a->quota_total, a->quota_used, a->quota_trash,
                a->device_code, a->user_code, a->verification_url, a->device_expires,
                a->device_interval, a->pkce_verifier, a->pkce_redirect);
    }
    (void)fflush(f);
    (void)fsync(fileno(f));
    bool ok = !ferror(f);
    fclose(f);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    (void)chmod(path, 0600);
    return true;
}

static void load_jobs(void) {
    g_n_jobs = 0;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/cloud/jobs.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return; }
    char line[2048];
    cloud_job_t *cur = NULL;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcmp(line, "[job]")) {
            if (g_n_jobs >= MAX_JOBS) { cur = NULL; continue; }
            cur = &g_jobs[g_n_jobs++];
            memset(cur, 0, sizeof(*cur));
            snprintf(cur->sync_mode, sizeof(cur->sync_mode), "versioned");
            snprintf(cur->encrypt_mode, sizeof(cur->encrypt_mode), "rclone_crypt");
            snprintf(cur->schedule, sizeof(cur->schedule), "manual");
            cur->exclude_hidden = true;
            cur->retain_days = 30;
            cur->max_snapshots = 30;
            cur->sched_hour = 3;
            cur->power_guard = true;
            cur->enabled = true;
            continue;
        }
        if (!cur) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!strcmp(k, "id"))                   snprintf(cur->id, sizeof(cur->id), "%.47s", v);
        else if (!strcmp(k, "name"))            snprintf(cur->name, sizeof(cur->name), "%.63s", v);
        else if (!strcmp(k, "account_id"))      snprintf(cur->account_id, sizeof(cur->account_id), "%.47s", v);
        else if (!strcmp(k, "local_path"))      snprintf(cur->local_path, sizeof(cur->local_path), "%.511s", v);
        else if (!strcmp(k, "remote_prefix"))   snprintf(cur->remote_prefix, sizeof(cur->remote_prefix), "%.255s", v);
        else if (!strcmp(k, "sync_mode"))       snprintf(cur->sync_mode, sizeof(cur->sync_mode), "%.15s", v);
        else if (!strcmp(k, "encrypt_mode"))    snprintf(cur->encrypt_mode, sizeof(cur->encrypt_mode), "%.15s", v);
        else if (!strcmp(k, "crypt_password"))  snprintf(cur->crypt_password, sizeof(cur->crypt_password), "%.255s", v);
        else if (!strcmp(k, "crypt_salt"))      snprintf(cur->crypt_salt, sizeof(cur->crypt_salt), "%.255s", v);
        else if (!strcmp(k, "exclude_hidden"))  cur->exclude_hidden = (atoi(v) != 0);
        else if (!strcmp(k, "exclude_patterns")) snprintf(cur->exclude_patterns, sizeof(cur->exclude_patterns), "%.511s", v);
        else if (!strcmp(k, "retain_days"))     cur->retain_days = atoi(v);
        else if (!strcmp(k, "max_snapshots"))   cur->max_snapshots = atoi(v);
        else if (!strcmp(k, "schedule"))        snprintf(cur->schedule, sizeof(cur->schedule), "%.15s", v);
        else if (!strcmp(k, "sched_hour"))      cur->sched_hour = atoi(v);
        else if (!strcmp(k, "power_guard"))     cur->power_guard = (atoi(v) != 0);
        else if (!strcmp(k, "trusted_ssids"))   snprintf(cur->trusted_ssids, sizeof(cur->trusted_ssids), "%.255s", v);
        else if (!strcmp(k, "bwlimit_kbps"))    cur->bwlimit_kbps = atoi(v);
        else if (!strcmp(k, "enabled"))         cur->enabled = (atoi(v) != 0);
        else if (!strcmp(k, "last_run_at"))     cur->last_run_at = strtoll(v, NULL, 10);
        else if (!strcmp(k, "last_status"))     snprintf(cur->last_status, sizeof(cur->last_status), "%.31s", v);
        else if (!strcmp(k, "last_error"))      snprintf(cur->last_error, sizeof(cur->last_error), "%.199s", v);
    }
    fclose(f);
}

static bool save_jobs(void) {
    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    cfg_cloud_dir(dir);
    snprintf(path, sizeof(path), "%.4000s/jobs.conf", dir);
    snprintf(tmp, sizeof(tmp), "%.4000s/.jobs.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return false; }
    for (int i = 0; i < g_n_jobs; i++) {
        cloud_job_t *j = &g_jobs[i];
        strip_ctl(j->name); strip_ctl(j->last_error); strip_ctl(j->exclude_patterns);
        fprintf(f,
                "[job]\n"
                "id=%s\nname=%s\naccount_id=%s\nlocal_path=%s\nremote_prefix=%s\n"
                "sync_mode=%s\nencrypt_mode=%s\ncrypt_password=%s\ncrypt_salt=%s\n"
                "exclude_hidden=%d\nexclude_patterns=%s\nretain_days=%d\nmax_snapshots=%d\n"
                "schedule=%s\nsched_hour=%d\npower_guard=%d\ntrusted_ssids=%s\n"
                "bwlimit_kbps=%d\nenabled=%d\nlast_run_at=%" PRId64 "\n"
                "last_status=%s\nlast_error=%s\n",
                j->id, j->name, j->account_id, j->local_path, j->remote_prefix,
                j->sync_mode, j->encrypt_mode, j->crypt_password, j->crypt_salt,
                j->exclude_hidden ? 1 : 0, j->exclude_patterns, j->retain_days, j->max_snapshots,
                j->schedule, j->sched_hour, j->power_guard ? 1 : 0, j->trusted_ssids,
                j->bwlimit_kbps, j->enabled ? 1 : 0, j->last_run_at,
                j->last_status, j->last_error);
    }
    (void)fflush(f);
    (void)fsync(fileno(f));
    bool ok = !ferror(f);
    fclose(f);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    (void)chmod(path, 0600);
    return true;
}

static cloud_account_t *find_account(const char *id) {
    for (int i = 0; i < g_n_accounts; i++)
        if (strcmp(g_accounts[i].id, id) == 0) return &g_accounts[i];
    return NULL;
}

static cloud_job_t *find_job(const char *id) {
    for (int i = 0; i < g_n_jobs; i++)
        if (strcmp(g_jobs[i].id, id) == 0) return &g_jobs[i];
    return NULL;
}

/* ---- Status JSON (volatile RAM file /run/korra-cloud-status.json) ---- */

static void write_status(bool running, const char *job_id, const char *phase,
                         const char *cur_file, uint64_t f_done, uint64_t f_total,
                         uint64_t b_done, uint64_t b_total, uint64_t speed_bps,
                         int files_done, int files_total, const char *last_err) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.4000s.tmp", g_status_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    char ejid[128], eph[64], efn[1024], eerr[512];
    cloud_json_escape(job_id ? job_id : "", ejid, sizeof(ejid));
    cloud_json_escape(phase ? phase : "idle", eph, sizeof(eph));
    cloud_json_escape(cur_file ? cur_file : "", efn, sizeof(efn));
    cloud_json_escape(last_err ? last_err : "", eerr, sizeof(eerr));
    char buf[2400];
    int n = snprintf(buf, sizeof(buf),
                     "{\"running\":%s,\"job_id\":\"%s\",\"phase\":\"%s\",\"file\":\"%s\","
                     "\"file_done\":%" PRIu64 ",\"file_total\":%" PRIu64 ","
                     "\"bytes_done\":%" PRIu64 ",\"bytes_total\":%" PRIu64 ","
                     "\"speed_bps\":%" PRIu64 ",\"files_done\":%d,\"files_total\":%d,"
                     "\"updated_at\":%lld,\"error\":\"%s\"}\n",
                     running ? "true" : "false", ejid, eph, efn,
                     f_done, f_total, b_done, b_total, speed_bps,
                     files_done, files_total, (long long)time(NULL), eerr);
    if (n > 0) (void)write_all_fd(fd, buf, (size_t)n);
    close(fd);
    (void)rename(tmp, g_status_path);
}

/* ---- SQLite Database ---- */

static sqlite3 *open_cloud_db(void) {
    char dir[PATH_MAX], path[PATH_MAX];
    snprintf(dir, sizeof(dir), "%.4000s/.korraos/cloud", g_data_root);
    mkdir_p(dir, 0711);
    snprintf(path, sizeof(path), "%.4000s/cloud.db", dir);
    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 5000);
    const char *schema =
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "CREATE TABLE IF NOT EXISTS cloud_files ("
        "  job_id TEXT NOT NULL, rel_path TEXT NOT NULL, size INTEGER NOT NULL,"
        "  mtime INTEGER NOT NULL, remote_id TEXT NOT NULL, remote_parent_id TEXT NOT NULL,"
        "  enc_name TEXT NOT NULL, enc_size INTEGER NOT NULL,"
        "  PRIMARY KEY(job_id, rel_path));"
        "CREATE TABLE IF NOT EXISTS cloud_snapshots ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT, job_id TEXT NOT NULL,"
        "  ts_label TEXT NOT NULL, created_at INTEGER NOT NULL, remote_root_id TEXT NOT NULL,"
        "  files_added INTEGER NOT NULL DEFAULT 0, files_modified INTEGER NOT NULL DEFAULT 0,"
        "  files_deleted INTEGER NOT NULL DEFAULT 0, bytes_versions INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS cloud_snapshot_items ("
        "  snapshot_id INTEGER NOT NULL, rel_path TEXT NOT NULL, reason TEXT NOT NULL,"
        "  size INTEGER NOT NULL, mtime INTEGER NOT NULL, remote_id TEXT NOT NULL,"
        "  remote_parent_id TEXT NOT NULL, enc_name TEXT NOT NULL, enc_size INTEGER NOT NULL,"
        "  PRIMARY KEY(snapshot_id, rel_path));"
        "CREATE TABLE IF NOT EXISTS cloud_upload_sessions ("
        "  job_id TEXT NOT NULL, rel_path TEXT NOT NULL, size INTEGER NOT NULL,"
        "  mtime INTEGER NOT NULL, enc_size INTEGER NOT NULL, file_nonce_hex TEXT NOT NULL,"
        "  session_uri TEXT NOT NULL, uploaded_bytes INTEGER NOT NULL, updated_at INTEGER NOT NULL,"
        "  PRIMARY KEY(job_id, rel_path));"
        "CREATE TABLE IF NOT EXISTS cloud_dir_cache ("
        "  job_id TEXT NOT NULL, scope_key TEXT NOT NULL, rel_dir TEXT NOT NULL,"
        "  remote_id TEXT NOT NULL, PRIMARY KEY(job_id, scope_key, rel_dir));";
    char *emsg = NULL;
    if (sqlite3_exec(db, schema, NULL, NULL, &emsg) != SQLITE_OK) {
        sqlite3_free(emsg);
        sqlite3_close(db);
        return NULL;
    }
    (void)chmod(path, 0600);
    return db;
}

/* ---- Local Path Jail & File Walker ---- */

static bool resolve_jailed_dir(const char *raw, char out[PATH_MAX]) {
    char root_real[PATH_MAX], target_real[PATH_MAX];
    if (!realpath(g_data_root, root_real)) return false;
    if (!raw || !raw[0]) return false;
    if (!realpath(raw, target_real)) return false;
    size_t rlen = strlen(root_real);
    if (strncmp(target_real, root_real, rlen) != 0) return false;
    if (target_real[rlen] != '\0' && target_real[rlen] != '/') return false;
    snprintf(out, PATH_MAX, "%s", target_real);
    return true;
}

static bool match_exclude_patterns(const char *patterns, const char *base, const char *rel) {
    if (!patterns || !patterns[0]) return false;
    char buf[512];
    snprintf(buf, sizeof(buf), "%.511s", patterns);
    char *save = NULL;
    for (char *tok = strtok_r(buf, ",;", &save); tok; tok = strtok_r(NULL, ",;", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        size_t l = strlen(tok);
        while (l > 0 && (tok[l - 1] == ' ' || tok[l - 1] == '\t')) tok[--l] = '\0';
        if (!*tok) continue;
        if (fnmatch(tok, base, 0) == 0 || fnmatch(tok, rel, 0) == 0) return true;
    }
    return false;
}

static bool is_excluded(const cloud_job_t *job, const char *rel, const char *base, bool is_dir) {
    if (!strcmp(base, ".korraos") || !strcmp(base, ".korra-syncthing") ||
        !strcmp(base, ".korra-vaults") || !strcmp(base, ".korra-trash"))
        return true;
    if (job->exclude_hidden && base[0] == '.')
        return true;
    if (!is_dir) {
        if (fnmatch("*.incomplete", base, 0) == 0 || fnmatch("*.part", base, 0) == 0)
            return true;
    }
    return match_exclude_patterns(job->exclude_patterns, base, rel);
}

static void walk_local_dir(const cloud_job_t *job, const char *base_abs, const char *rel_dir, local_list_t *out, int depth) {
    if (should_stop() || depth > 32) return;
    char cur_abs[PATH_MAX];
    if (rel_dir[0]) snprintf(cur_abs, sizeof(cur_abs), "%.3000s/%.1000s", base_abs, rel_dir);
    else snprintf(cur_abs, sizeof(cur_abs), "%.4000s", base_abs);

    DIR *d = opendir(cur_abs);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (should_stop()) break;
        const char *name = de->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char rel[PATH_MAX], abs[PATH_MAX];
        if (rel_dir[0]) snprintf(rel, sizeof(rel), "%.3000s/%.1000s", rel_dir, name);
        else snprintf(rel, sizeof(rel), "%.4000s", name);
        snprintf(abs, sizeof(abs), "%.3000s/%.1000s", cur_abs, name);

        struct stat st;
        if (lstat(abs, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue; /* never follow symlinks */
        if (S_ISDIR(st.st_mode)) {
            if (is_excluded(job, rel, name, true)) continue;
            walk_local_dir(job, base_abs, rel, out, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            if (is_excluded(job, rel, name, false)) continue;
            if (out->len == out->cap) {
                size_t ncap = out->cap ? out->cap * 2 : 128;
                local_file_t *na = realloc(out->arr, ncap * sizeof(*na));
                if (!na) break;
                out->arr = na;
                out->cap = ncap;
            }
            char *rp = strdup(rel);
            if (!rp) break;
            local_file_t *lf = &out->arr[out->len++];
            lf->rel_path = rp;
            lf->size = (uint64_t)st.st_size;
            lf->mtime = (int64_t)st.st_mtime;
        }
    }
    closedir(d);
}

static int cmp_local(const void *a, const void *b) {
    return strcmp(((const local_file_t *)a)->rel_path, ((const local_file_t *)b)->rel_path);
}

/* ---- Remote Directory Cache & Encrypted Folder Resolution ---- */

static bool db_dir_get(sqlite3 *db, const char *job_id, const char *scope, const char *rel_dir, char out[160]) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT remote_id FROM cloud_dir_cache WHERE job_id=? AND scope_key=? AND rel_dir=?",
                           -1, &st, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, job_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, scope, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 3, rel_dir, -1, SQLITE_STATIC);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const char *t = (const char *)sqlite3_column_text(st, 0);
        if (t && t[0]) { snprintf(out, 160, "%.159s", t); found = true; }
    }
    sqlite3_finalize(st);
    return found;
}

static void db_dir_put(sqlite3 *db, const char *job_id, const char *scope, const char *rel_dir, const char *rid) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO cloud_dir_cache(job_id,scope_key,rel_dir,remote_id) VALUES(?,?,?,?)",
                           -1, &st, NULL) != SQLITE_OK) return;
    sqlite3_bind_text(st, 1, job_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, scope, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 3, rel_dir, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 4, rid, -1, SQLITE_STATIC);
    (void)sqlite3_step(st);
    sqlite3_finalize(st);
}

static bool ensure_plain_chain(const cloud_provider_ops_t *ops, cloud_account_t *acc, sqlite3 *db,
                               const char *job_id, const char *scope, const char *plain_path,
                               char id_out[160], char *err, size_t err_sz) {
    if (db_dir_get(db, job_id, scope, "__root__", id_out)) return true;
    char cur_id[160] = "root";
    char buf[512];
    snprintf(buf, sizeof(buf), "%.511s", plain_path);
    char *save = NULL;
    for (char *seg = strtok_r(buf, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!*seg) continue;
        char next_id[160] = "";
        if (!ops->ensure_folder(acc, cur_id, seg, next_id, sizeof(next_id), err, err_sz)) return false;
        snprintf(cur_id, sizeof(cur_id), "%s", next_id);
    }
    db_dir_put(db, job_id, scope, "__root__", cur_id);
    snprintf(id_out, 160, "%s", cur_id);
    return true;
}

static bool ensure_remote_dir(const cloud_provider_ops_t *ops, cloud_account_t *acc, sqlite3 *db,
                              const cloud_job_t *job, const cloud_crypt_ctx_t *cctx,
                              const char *scope, const char *root_plain_path, const char *rel_dir,
                              char id_out[160], char *err, size_t err_sz) {
    if (db_dir_get(db, job->id, scope, rel_dir, id_out)) return true;
    char parent_id[160] = "";
    if (!ensure_plain_chain(ops, acc, db, job->id, scope, root_plain_path, parent_id, err, err_sz))
        return false;
    if (!rel_dir[0]) {
        snprintf(id_out, 160, "%s", parent_id);
        return true;
    }

    char accum[PATH_MAX] = "";
    char copy[PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", rel_dir);
    char *save = NULL;
    for (char *seg = strtok_r(copy, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!*seg) continue;
        char prev[PATH_MAX];
        snprintf(prev, sizeof(prev), "%s", accum);
        if (accum[0]) {
            size_t al = strlen(accum);
            snprintf(accum + al, sizeof(accum) - al, "/%.1000s", seg);
        } else {
            snprintf(accum, sizeof(accum), "%.1000s", seg);
        }
        char cached[160] = "";
        if (db_dir_get(db, job->id, scope, accum, cached)) {
            snprintf(parent_id, sizeof(parent_id), "%s", cached);
            continue;
        }
        char rname[512];
        if (cctx && cctx->initialized) {
            if (!cloud_crypt_enc_segment(cctx, seg, rname, sizeof(rname))) {
                snprintf(err, err_sz, "enc_dirname_failed");
                return false;
            }
        } else {
            snprintf(rname, sizeof(rname), "%.511s", seg);
        }
        char next_id[160] = "";
        if (!ops->ensure_folder(acc, parent_id, rname, next_id, sizeof(next_id), err, err_sz)) return false;
        db_dir_put(db, job->id, scope, accum, next_id);
        snprintf(parent_id, sizeof(parent_id), "%s", next_id);
    }
    snprintf(id_out, 160, "%s", parent_id);
    return true;
}

/* ---- Virtual Encrypted Streaming Reader (Zero Temp Files, Random-Access Resume) ---- */

typedef struct upload_pool_s upload_pool_t;

typedef struct {
    int               fd;
    uint64_t          plain_size;
    const cloud_crypt_ctx_t *cctx;
    uint8_t           base_nonce[24];
    bool              have_blk;
    uint64_t          cached_blk;
    uint8_t           ct_buf[RCLONE_CRYPT_BLOCK_CT];
    size_t            ct_len;
    uint8_t           pt_buf[RCLONE_CRYPT_BLOCK_PT];
    upload_pool_t    *pool;
    int               worker_idx;
    const char       *rel_path;
    uint64_t          enc_size;
    uint64_t          last_reported_off;
} enc_reader_t;

static void pool_report_live_bytes(upload_pool_t *pool, int worker_idx,
                                   const char *rel_path, uint64_t file_off, uint64_t file_total);

static ssize_t enc_stream_read(void *ctx, uint64_t offset, uint8_t *buf, size_t len) {
    enc_reader_t *r = (enc_reader_t *)ctx;
    if (!r->cctx || !r->cctx->initialized) {
        if (offset >= r->plain_size) return 0;
        uint64_t rem = r->plain_size - offset;
        size_t want = rem < len ? (size_t)rem : len;
        ssize_t got = pread(r->fd, buf, want, (off_t)offset);
        if (got > 0 && r->pool) {
            uint64_t end_off = offset + (uint64_t)got;
            if (end_off >= r->plain_size || end_off - r->last_reported_off >= 262144ULL || end_off < r->last_reported_off) {
                r->last_reported_off = end_off;
                pool_report_live_bytes(r->pool, r->worker_idx, r->rel_path, end_off, r->plain_size);
            }
        }
        return got;
    }

    uint64_t enc_total = cloud_crypt_enc_size(r->plain_size);
    if (offset >= enc_total) return 0;

    size_t done = 0;
    while (done < len && offset + done < enc_total) {
        uint64_t pos = offset + done;
        if (pos < RCLONE_CRYPT_HEADER_LEN) {
            uint8_t hdr[RCLONE_CRYPT_HEADER_LEN];
            memcpy(hdr, "RCLONE\x00\x00", 8);
            memcpy(hdr + 8, r->base_nonce, 24);
            size_t avail = RCLONE_CRYPT_HEADER_LEN - (size_t)pos;
            size_t take = (len - done) < avail ? (len - done) : avail;
            memcpy(buf + done, hdr + pos, take);
            done += take;
            continue;
        }
        uint64_t cpos = pos - RCLONE_CRYPT_HEADER_LEN;
        uint64_t blk_idx = cpos / RCLONE_CRYPT_BLOCK_CT;
        size_t in_blk = (size_t)(cpos % RCLONE_CRYPT_BLOCK_CT);

        if (!r->have_blk || r->cached_blk != blk_idx) {
            uint64_t p_off = blk_idx * RCLONE_CRYPT_BLOCK_PT;
            if (p_off >= r->plain_size) break;
            uint64_t p_rem = r->plain_size - p_off;
            size_t p_want = p_rem > RCLONE_CRYPT_BLOCK_PT ? RCLONE_CRYPT_BLOCK_PT : (size_t)p_rem;
            size_t p_got = 0;
            while (p_got < p_want) {
                ssize_t n = pread(r->fd, r->pt_buf + p_got, p_want - p_got, (off_t)(p_off + p_got));
                if (n < 0) {
                    if (errno == EINTR) continue;
                    return -1;
                }
                if (n == 0) return -1;
                p_got += (size_t)n;
            }
            uint8_t bn[24];
            cloud_crypt_nonce_add64(r->base_nonce, blk_idx, bn);
            cloud_crypt_seal_block(r->cctx->data_key, bn, r->pt_buf, p_got, r->ct_buf);
            r->ct_len = p_got + RCLONE_CRYPT_BLOCK_MAC;
            r->cached_blk = blk_idx;
            r->have_blk = true;
        }

        if (in_blk >= r->ct_len) break;
        size_t avail = r->ct_len - in_blk;
        size_t take = (len - done) < avail ? (len - done) : avail;
        memcpy(buf + done, r->ct_buf + in_blk, take);
        done += take;
    }
    if (done > 0 && r->pool) {
        uint64_t end_off = offset + (uint64_t)done;
        if (end_off >= enc_total || end_off - r->last_reported_off >= 262144ULL || end_off < r->last_reported_off) {
            r->last_reported_off = end_off;
            pool_report_live_bytes(r->pool, r->worker_idx, r->rel_path, end_off, enc_total);
        }
    }
    return (ssize_t)done;
}

/* ---- Streaming Decrypt Writer (Verifies Poly1305 MAC per 64 KiB block) ---- */

typedef struct {
    int               out_fd;
    const cloud_crypt_ctx_t *cctx;
    bool              hdr_done;
    uint8_t           hdr[RCLONE_CRYPT_HEADER_LEN];
    size_t            hdr_len;
    uint8_t           base_nonce[24];
    uint64_t          blk_idx;
    uint8_t           ct_buf[RCLONE_CRYPT_BLOCK_CT];
    size_t            ct_len;
    uint8_t           pt_buf[RCLONE_CRYPT_BLOCK_PT];
    bool              failed;
    char              err[128];
} dec_writer_t;

static bool dec_flush_block(dec_writer_t *w, bool is_final) {
    if (w->ct_len == 0) return true;
    if (!is_final && w->ct_len < RCLONE_CRYPT_BLOCK_CT) return true;
    if (w->ct_len < RCLONE_CRYPT_BLOCK_MAC) {
        w->failed = true;
        snprintf(w->err, sizeof(w->err), "truncated_crypt_block");
        return false;
    }
    uint8_t bn[24];
    cloud_crypt_nonce_add64(w->base_nonce, w->blk_idx++, bn);
    if (!cloud_crypt_open_block(w->cctx->data_key, bn, w->ct_buf, w->ct_len, w->pt_buf)) {
        w->failed = true;
        snprintf(w->err, sizeof(w->err), "decrypt_mac_mismatch");
        return false;
    }
    size_t pt_len = w->ct_len - RCLONE_CRYPT_BLOCK_MAC;
    if (pt_len > 0 && write_all_fd(w->out_fd, w->pt_buf, pt_len) != (ssize_t)pt_len) {
        w->failed = true;
        snprintf(w->err, sizeof(w->err), "local_write_failed");
        return false;
    }
    w->ct_len = 0;
    return true;
}

static bool dec_stream_write(void *ctx, const uint8_t *buf, size_t len) {
    dec_writer_t *w = (dec_writer_t *)ctx;
    if (w->failed) return false;
    if (!w->cctx || !w->cctx->initialized) {
        if (write_all_fd(w->out_fd, buf, len) != (ssize_t)len) {
            w->failed = true;
            snprintf(w->err, sizeof(w->err), "local_write_failed");
            return false;
        }
        return true;
    }
    size_t off = 0;
    while (off < len) {
        if (!w->hdr_done) {
            size_t need = RCLONE_CRYPT_HEADER_LEN - w->hdr_len;
            size_t take = (len - off) < need ? (len - off) : need;
            memcpy(w->hdr + w->hdr_len, buf + off, take);
            w->hdr_len += take;
            off += take;
            if (w->hdr_len == RCLONE_CRYPT_HEADER_LEN) {
                if (memcmp(w->hdr, "RCLONE\x00\x00", 8) != 0) {
                    w->failed = true;
                    snprintf(w->err, sizeof(w->err), "invalid_rclone_header");
                    return false;
                }
                memcpy(w->base_nonce, w->hdr + 8, 24);
                w->hdr_done = true;
            }
            continue;
        }
        size_t need = RCLONE_CRYPT_BLOCK_CT - w->ct_len;
        size_t take = (len - off) < need ? (len - off) : need;
        memcpy(w->ct_buf + w->ct_len, buf + off, take);
        w->ct_len += take;
        off += take;
        if (w->ct_len == RCLONE_CRYPT_BLOCK_CT) {
            if (!dec_flush_block(w, false)) return false;
        }
    }
    return true;
}

static bool dec_stream_finish(dec_writer_t *w) {
    if (w->failed) return false;
    if (!w->cctx || !w->cctx->initialized) return true;
    if (!w->hdr_done) {
        w->failed = true;
        snprintf(w->err, sizeof(w->err), "missing_rclone_header");
        return false;
    }
    return dec_flush_block(w, true);
}

/* ---- Parallel Upload Pool & Progress Checkpoint Context ---- */

#define CLOUD_MAX_WORKERS     4
#define CLOUD_DEFAULT_WORKERS 3

typedef struct {
    const local_file_t *lf;
    char                overwrite_id[160];
    bool                is_modified;
    uint64_t            enc_size;
} upload_task_t;

struct upload_pool_s {
    pthread_mutex_t             db_mu;
    pthread_mutex_t             dir_mu;
    const cloud_provider_ops_t *ops;
    cloud_account_t            *acc;
    sqlite3                    *db;
    const cloud_job_t          *job;
    const cloud_crypt_ctx_t    *cctx;
    bool                        use_crypt;
    const char                 *abs_root;
    const char                 *cur_root_plain;
    const upload_task_t        *tasks;
    size_t                      n_tasks;
    size_t                      next_idx;
    uint64_t                    total_upload_bytes;
    uint64_t                    bytes_done_all;
    uint64_t                    in_flight[CLOUD_MAX_WORKERS];
    int                         files_done;
    int                         files_added;
    int                         files_modified;
    int                         n_workers;
    int64_t                     start_ms;
    int64_t                     last_status_ms;
    bool                        failed;
    bool                        paused;
    char                        err[200];
};

typedef struct {
    upload_pool_t *pool;
    int            worker_idx;
    const char    *rel_path;
    uint64_t       plain_size;
    int64_t        mtime;
    uint64_t       enc_size;
    char           nonce_hex[49];
} prog_ctx_t;

static uint64_t pool_sum_in_flight_locked(const upload_pool_t *pool) {
    uint64_t sum = 0;
    for (int i = 0; i < pool->n_workers && i < CLOUD_MAX_WORKERS; i++)
        sum += pool->in_flight[i];
    return sum;
}

static void pool_report_live_bytes(upload_pool_t *pool, int worker_idx,
                                   const char *rel_path, uint64_t file_off, uint64_t file_total) {
    uint64_t wait_ms = 0;
    pthread_mutex_lock(&pool->db_mu);
    if (worker_idx >= 0 && worker_idx < CLOUD_MAX_WORKERS)
        pool->in_flight[worker_idx] = file_off;
    int64_t now_ms = mono_ms();
    int64_t elapsed_ms = now_ms - pool->start_ms;
    if (elapsed_ms < 1) elapsed_ms = 1;
    uint64_t cur_all = pool->bytes_done_all + pool_sum_in_flight_locked(pool);
    if (cur_all > pool->total_upload_bytes && pool->total_upload_bytes > 0)
        cur_all = pool->total_upload_bytes;
    if (now_ms - pool->last_status_ms >= 400) {
        pool->last_status_ms = now_ms;
        uint64_t spd = (uint64_t)((double)cur_all * 1000.0 / (double)elapsed_ms);
        write_status(true, pool->job->id, "uploading", rel_path, file_off, file_total,
                     cur_all, pool->total_upload_bytes, spd, pool->files_done, (int)pool->n_tasks, "");
    }
    if (pool->job->bwlimit_kbps > 0 && cur_all > 0) {
        uint64_t target_ms = (cur_all * 1000ULL) / ((uint64_t)pool->job->bwlimit_kbps * 1024ULL);
        if (target_ms > (uint64_t)elapsed_ms) {
            wait_ms = target_ms - (uint64_t)elapsed_ms;
            if (wait_ms > 2000) wait_ms = 2000;
        }
    }
    pthread_mutex_unlock(&pool->db_mu);
    if (wait_ms > 0) usleep((useconds_t)(wait_ms * 1000ULL));
}

static bool on_upload_progress(void *ctx, const char *session_uri, uint64_t uploaded, uint64_t total) {
    prog_ctx_t *p = (prog_ctx_t *)ctx;
    upload_pool_t *pool = p->pool;
    uint64_t wait_ms = 0;

    pthread_mutex_lock(&pool->db_mu);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(pool->db,
            "INSERT OR REPLACE INTO cloud_upload_sessions"
            "(job_id,rel_path,size,mtime,enc_size,file_nonce_hex,session_uri,uploaded_bytes,updated_at)"
            " VALUES(?,?,?,?,?,?,?,?,?)", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, pool->job->id, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, p->rel_path, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 3, (sqlite3_int64)p->plain_size);
        sqlite3_bind_int64(st, 4, (sqlite3_int64)p->mtime);
        sqlite3_bind_int64(st, 5, (sqlite3_int64)p->enc_size);
        sqlite3_bind_text(st, 6, p->nonce_hex, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 7, session_uri, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 8, (sqlite3_int64)uploaded);
        sqlite3_bind_int64(st, 9, (sqlite3_int64)time(NULL));
        (void)sqlite3_step(st);
        sqlite3_finalize(st);
    }

    if (p->worker_idx >= 0 && p->worker_idx < CLOUD_MAX_WORKERS)
        pool->in_flight[p->worker_idx] = uploaded;

    int64_t now_ms = mono_ms();
    int64_t elapsed_ms = now_ms - pool->start_ms;
    if (elapsed_ms < 1) elapsed_ms = 1;
    uint64_t cur_all = pool->bytes_done_all + pool_sum_in_flight_locked(pool);
    if (cur_all > pool->total_upload_bytes && pool->total_upload_bytes > 0)
        cur_all = pool->total_upload_bytes;
    pool->last_status_ms = now_ms;
    uint64_t spd = (uint64_t)((double)cur_all * 1000.0 / (double)elapsed_ms);
    write_status(true, pool->job->id, "uploading", p->rel_path, uploaded, total,
                 cur_all, pool->total_upload_bytes, spd, pool->files_done, (int)pool->n_tasks, "");

    if (pool->job->bwlimit_kbps > 0 && cur_all > 0) {
        uint64_t target_ms = (cur_all * 1000ULL) / ((uint64_t)pool->job->bwlimit_kbps * 1024ULL);
        if (target_ms > (uint64_t)elapsed_ms) {
            wait_ms = target_ms - (uint64_t)elapsed_ms;
            if (wait_ms > 5000) wait_ms = 5000;
        }
    }
    bool keep_going = !should_stop() && !pool->failed && !pool->paused;
    pthread_mutex_unlock(&pool->db_mu);

    if (wait_ms > 0 && keep_going) usleep((useconds_t)(wait_ms * 1000ULL));
    return keep_going && !should_stop();
}

static int cloud_worker_count(void) {
    const char *e = getenv("KORRA_CLOUD_WORKERS");
    if (e && e[0]) {
        int v = atoi(e);
        if (v >= 1 && v <= CLOUD_MAX_WORKERS) return v;
    }
    return CLOUD_DEFAULT_WORKERS;
}

static bool pool_ensure_remote_dir(upload_pool_t *pool, const char *rel_dir,
                                   char id_out[160], char *err, size_t err_sz) {
    pthread_mutex_lock(&pool->db_mu);
    bool cached = db_dir_get(pool->db, pool->job->id, "current", rel_dir, id_out);
    pthread_mutex_unlock(&pool->db_mu);
    if (cached) return true;

    pthread_mutex_lock(&pool->dir_mu);
    pthread_mutex_lock(&pool->db_mu);
    cached = db_dir_get(pool->db, pool->job->id, "current", rel_dir, id_out);
    pthread_mutex_unlock(&pool->db_mu);
    if (cached) {
        pthread_mutex_unlock(&pool->dir_mu);
        return true;
    }

    char parent_id[160] = "";
    pthread_mutex_lock(&pool->db_mu);
    bool have_root = db_dir_get(pool->db, pool->job->id, "current", "__root__", parent_id);
    pthread_mutex_unlock(&pool->db_mu);
    if (!have_root) {
        char cur_id[160] = "root";
        char buf[512];
        snprintf(buf, sizeof(buf), "%.511s", pool->cur_root_plain);
        char *save = NULL;
        for (char *seg = strtok_r(buf, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
            if (!*seg) continue;
            char next_id[160] = "";
            if (!pool->ops->ensure_folder(pool->acc, cur_id, seg, next_id, sizeof(next_id), err, err_sz)) {
                pthread_mutex_unlock(&pool->dir_mu);
                return false;
            }
            snprintf(cur_id, sizeof(cur_id), "%s", next_id);
        }
        pthread_mutex_lock(&pool->db_mu);
        db_dir_put(pool->db, pool->job->id, "current", "__root__", cur_id);
        pthread_mutex_unlock(&pool->db_mu);
        snprintf(parent_id, sizeof(parent_id), "%s", cur_id);
    }
    if (!rel_dir[0]) {
        snprintf(id_out, 160, "%s", parent_id);
        pthread_mutex_unlock(&pool->dir_mu);
        return true;
    }

    char accum[PATH_MAX] = "", copy[PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", rel_dir);
    char *save = NULL;
    for (char *seg = strtok_r(copy, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!*seg) continue;
        if (accum[0]) {
            size_t al = strlen(accum);
            snprintf(accum + al, sizeof(accum) - al, "/%.1000s", seg);
        } else {
            snprintf(accum, sizeof(accum), "%.1000s", seg);
        }
        char hit[160] = "";
        pthread_mutex_lock(&pool->db_mu);
        bool okc = db_dir_get(pool->db, pool->job->id, "current", accum, hit);
        pthread_mutex_unlock(&pool->db_mu);
        if (okc) {
            snprintf(parent_id, sizeof(parent_id), "%s", hit);
            continue;
        }
        char rname[512];
        if (pool->use_crypt && pool->cctx && pool->cctx->initialized) {
            if (!cloud_crypt_enc_segment(pool->cctx, seg, rname, sizeof(rname))) {
                snprintf(err, err_sz, "enc_dirname_failed");
                pthread_mutex_unlock(&pool->dir_mu);
                return false;
            }
        } else {
            snprintf(rname, sizeof(rname), "%.511s", seg);
        }
        char next_id[160] = "";
        if (!pool->ops->ensure_folder(pool->acc, parent_id, rname, next_id, sizeof(next_id), err, err_sz)) {
            pthread_mutex_unlock(&pool->dir_mu);
            return false;
        }
        pthread_mutex_lock(&pool->db_mu);
        db_dir_put(pool->db, pool->job->id, "current", accum, next_id);
        pthread_mutex_unlock(&pool->db_mu);
        snprintf(parent_id, sizeof(parent_id), "%s", next_id);
    }
    snprintf(id_out, 160, "%s", parent_id);
    pthread_mutex_unlock(&pool->dir_mu);
    return true;
}

typedef struct {
    upload_pool_t *pool;
    int            worker_idx;
} worker_arg_t;

static void split_rel_path(const char *rel, char dir_out[PATH_MAX], char base_out[512]);
static bool hex_to_bytes(const char *hex, uint8_t *out, size_t nbytes);
static void bytes_to_hex(const uint8_t *in, size_t n, char *out);

static void *upload_worker_fn(void *varg) {
    worker_arg_t *wa = (worker_arg_t *)varg;
    upload_pool_t *pool = wa->pool;
    int wid = wa->worker_idx;

    for (;;) {
        pthread_mutex_lock(&pool->db_mu);
        if (should_stop()) pool->paused = true;
        if (pool->failed || pool->paused || pool->next_idx >= pool->n_tasks) {
            pool->in_flight[wid] = 0;
            pthread_mutex_unlock(&pool->db_mu);
            break;
        }
        const upload_task_t *task = &pool->tasks[pool->next_idx++];
        pool->in_flight[wid] = 0;
        pthread_mutex_unlock(&pool->db_mu);

        const local_file_t *lf = task->lf;
        char dir_rel[PATH_MAX], base[512], cur_dir_id[160] = "", rname[512], werr[200] = "";
        split_rel_path(lf->rel_path, dir_rel, base);
        if (!pool_ensure_remote_dir(pool, dir_rel, cur_dir_id, werr, sizeof(werr))) {
            pthread_mutex_lock(&pool->db_mu);
            if (!strcmp(werr, "stopped") || should_stop()) pool->paused = true;
            else if (!pool->failed) { pool->failed = true; snprintf(pool->err, sizeof(pool->err), "%.199s", werr); }
            pthread_mutex_unlock(&pool->db_mu);
            break;
        }
        if (pool->use_crypt) {
            if (!cloud_crypt_enc_segment(pool->cctx, base, rname, sizeof(rname))) {
                pthread_mutex_lock(&pool->db_mu);
                if (!pool->failed) { pool->failed = true; snprintf(pool->err, sizeof(pool->err), "enc_filename_failed"); }
                pthread_mutex_unlock(&pool->db_mu);
                break;
            }
        } else {
            snprintf(rname, sizeof(rname), "%.511s", base);
        }

        char abs_file[PATH_MAX];
        snprintf(abs_file, sizeof(abs_file), "%.3000s/%.1000s", pool->abs_root, lf->rel_path);
        int fd = open(abs_file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) continue; /* disappeared mid-scan */

        uint64_t enc_size = task->enc_size;
        char session_uri[1024] = "", nonce_hex[49] = "";
        uint8_t file_nonce[24];
        uint64_t uploaded = 0;

        pthread_mutex_lock(&pool->db_mu);
        sqlite3_stmt *qs = NULL;
        if (sqlite3_prepare_v2(pool->db,
                "SELECT size,mtime,file_nonce_hex,session_uri,uploaded_bytes FROM cloud_upload_sessions "
                "WHERE job_id=? AND rel_path=?", -1, &qs, NULL) == SQLITE_OK) {
            sqlite3_bind_text(qs, 1, pool->job->id, -1, SQLITE_STATIC);
            sqlite3_bind_text(qs, 2, lf->rel_path, -1, SQLITE_STATIC);
            if (sqlite3_step(qs) == SQLITE_ROW) {
                uint64_t ss_sz = (uint64_t)sqlite3_column_int64(qs, 0);
                int64_t ss_mt = (int64_t)sqlite3_column_int64(qs, 1);
                const char *nh = (const char *)sqlite3_column_text(qs, 2);
                const char *su = (const char *)sqlite3_column_text(qs, 3);
                if (ss_sz == lf->size && ss_mt == lf->mtime && su && su[0]) {
                    snprintf(session_uri, sizeof(session_uri), "%.1023s", su);
                    snprintf(nonce_hex, sizeof(nonce_hex), "%.48s", nh ? nh : "");
                    uploaded = (uint64_t)sqlite3_column_int64(qs, 4);
                }
            }
            sqlite3_finalize(qs);
        }
        pthread_mutex_unlock(&pool->db_mu);

        if (pool->use_crypt) {
            if (!nonce_hex[0] || !hex_to_bytes(nonce_hex, file_nonce, 24)) {
                session_uri[0] = '\0';
                uploaded = 0;
                if (!cloud_csprng(file_nonce, 24)) {
                    close(fd);
                    pthread_mutex_lock(&pool->db_mu);
                    if (!pool->failed) { pool->failed = true; snprintf(pool->err, sizeof(pool->err), "rng_failed"); }
                    pthread_mutex_unlock(&pool->db_mu);
                    break;
                }
                bytes_to_hex(file_nonce, 24, nonce_hex);
            }
        } else {
            memset(file_nonce, 0, sizeof(file_nonce));
        }

        enc_reader_t *er = calloc(1, sizeof(*er));
        if (!er) {
            close(fd);
            pthread_mutex_lock(&pool->db_mu);
            if (!pool->failed) { pool->failed = true; snprintf(pool->err, sizeof(pool->err), "oom"); }
            pthread_mutex_unlock(&pool->db_mu);
            break;
        }
        er->fd = fd;
        er->plain_size = lf->size;
        er->cctx = pool->use_crypt ? pool->cctx : NULL;
        memcpy(er->base_nonce, file_nonce, 24);
        er->pool = pool;
        er->worker_idx = wid;
        er->rel_path = lf->rel_path;
        er->enc_size = enc_size;

        prog_ctx_t pc = {
            .pool = pool, .worker_idx = wid, .rel_path = lf->rel_path,
            .plain_size = lf->size, .mtime = lf->mtime, .enc_size = enc_size,
        };
        snprintf(pc.nonce_hex, sizeof(pc.nonce_hex), "%s", nonce_hex);

        pthread_mutex_lock(&pool->db_mu);
        pool->in_flight[wid] = uploaded;
        int64_t now_ms = mono_ms();
        if (now_ms - pool->last_status_ms >= 400 || pool->files_done == 0) {
            pool->last_status_ms = now_ms;
            int64_t el_ms = now_ms - pool->start_ms;
            uint64_t cur_all = pool->bytes_done_all + pool_sum_in_flight_locked(pool);
            uint64_t cur_spd = (el_ms > 0 && cur_all > 0)
                ? (uint64_t)((double)cur_all * 1000.0 / (double)el_ms) : 0;
            write_status(true, pool->job->id, "uploading", lf->rel_path, uploaded, enc_size,
                         cur_all, pool->total_upload_bytes, cur_spd, pool->files_done, (int)pool->n_tasks, "");
        }
        pthread_mutex_unlock(&pool->db_mu);

        char new_id[160] = "";
        bool file_paused = false;
        bool uok = pool->ops->upload_stream(pool->acc, cur_dir_id, rname,
                                            task->overwrite_id[0] ? task->overwrite_id : NULL,
                                            enc_size, session_uri, sizeof(session_uri), &uploaded,
                                            enc_stream_read, er,
                                            on_upload_progress, &pc,
                                            new_id, sizeof(new_id), &file_paused, werr, sizeof(werr));
        free(er);
        close(fd);

        pthread_mutex_lock(&pool->db_mu);
        pool->in_flight[wid] = 0;
        if (file_paused || should_stop()) {
            pool->paused = true;
            pthread_mutex_unlock(&pool->db_mu);
            break;
        }
        if (!uok) {
            if (!pool->failed) {
                pool->failed = true;
                snprintf(pool->err, sizeof(pool->err), "%.199s", werr[0] ? werr : "upload_failed");
            }
            pthread_mutex_unlock(&pool->db_mu);
            break;
        }

        sqlite3_stmt *us = NULL;
        if (sqlite3_prepare_v2(pool->db,
                "INSERT OR REPLACE INTO cloud_files(job_id,rel_path,size,mtime,remote_id,remote_parent_id,enc_name,enc_size)"
                " VALUES(?,?,?,?,?,?,?,?)", -1, &us, NULL) == SQLITE_OK) {
            sqlite3_bind_text(us, 1, pool->job->id, -1, SQLITE_STATIC);
            sqlite3_bind_text(us, 2, lf->rel_path, -1, SQLITE_STATIC);
            sqlite3_bind_int64(us, 3, (sqlite3_int64)lf->size);
            sqlite3_bind_int64(us, 4, (sqlite3_int64)lf->mtime);
            sqlite3_bind_text(us, 5, new_id, -1, SQLITE_STATIC);
            sqlite3_bind_text(us, 6, cur_dir_id, -1, SQLITE_STATIC);
            sqlite3_bind_text(us, 7, rname, -1, SQLITE_STATIC);
            sqlite3_bind_int64(us, 8, (sqlite3_int64)enc_size);
            (void)sqlite3_step(us);
            sqlite3_finalize(us);
        }
        if (sqlite3_prepare_v2(pool->db, "DELETE FROM cloud_upload_sessions WHERE job_id=? AND rel_path=?", -1, &us, NULL) == SQLITE_OK) {
            sqlite3_bind_text(us, 1, pool->job->id, -1, SQLITE_STATIC);
            sqlite3_bind_text(us, 2, lf->rel_path, -1, SQLITE_STATIC);
            (void)sqlite3_step(us);
            sqlite3_finalize(us);
        }
        if (task->is_modified) pool->files_modified++; else pool->files_added++;
        pool->bytes_done_all += enc_size;
        pool->files_done++;
        int64_t fin_ms = mono_ms();
        pool->last_status_ms = fin_ms;
        int64_t el_ms = fin_ms - pool->start_ms;
        uint64_t cur_all = pool->bytes_done_all + pool_sum_in_flight_locked(pool);
        uint64_t cur_spd = (el_ms > 0 && cur_all > 0)
            ? (uint64_t)((double)cur_all * 1000.0 / (double)el_ms) : 0;
        write_status(true, pool->job->id, "uploading", lf->rel_path, enc_size, enc_size,
                     cur_all, pool->total_upload_bytes, cur_spd, pool->files_done, (int)pool->n_tasks, "");
        pthread_mutex_unlock(&pool->db_mu);
    }

    gdrive_thread_cleanup();
    return NULL;
}

/* ---- Split rel_path into parent dir & basename ---- */

static void split_rel_path(const char *rel, char dir_out[PATH_MAX], char base_out[512]) {
    const char *sl = strrchr(rel, '/');
    if (!sl) {
        dir_out[0] = '\0';
        snprintf(base_out, 512, "%.511s", rel);
    } else {
        size_t dl = (size_t)(sl - rel);
        if (dl >= PATH_MAX) dl = PATH_MAX - 1;
        memcpy(dir_out, rel, dl);
        dir_out[dl] = '\0';
        snprintf(base_out, 512, "%.511s", sl + 1);
    }
}

/* ---- Retention Prune Engine ---- */

static bool run_prune_job(const cloud_job_t *job, bool dry_run, int *deleted_out, uint64_t *freed_out,
                          char *err, size_t err_sz) {
    *deleted_out = 0;
    *freed_out = 0;
    cloud_account_t *acc = find_account(job->account_id);
    if (!acc) { snprintf(err, err_sz, "account_not_found"); return false; }
    const cloud_provider_ops_t *ops = cloud_find_provider(acc->provider);
    if (!ops) { snprintf(err, err_sz, "provider_not_supported"); return false; }

    sqlite3 *db = open_cloud_db();
    if (!db) { snprintf(err, err_sz, "db_open_failed"); return false; }

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT id, created_at, remote_root_id, bytes_versions FROM cloud_snapshots "
            "WHERE job_id=? ORDER BY created_at DESC, id DESC", -1, &st, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        snprintf(err, err_sz, "db_query_failed");
        return false;
    }
    sqlite3_bind_text(st, 1, job->id, -1, SQLITE_STATIC);

    typedef struct { int64_t id; int64_t created_at; char rid[160]; uint64_t bytes; } snap_t;
    snap_t *snaps = NULL;
    size_t n = 0, cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (n == cap) {
            size_t nc = cap ? cap * 2 : 32;
            snap_t *na = realloc(snaps, nc * sizeof(*na));
            if (!na) break;
            snaps = na; cap = nc;
        }
        snaps[n].id = sqlite3_column_int64(st, 0);
        snaps[n].created_at = sqlite3_column_int64(st, 1);
        const char *rid = (const char *)sqlite3_column_text(st, 2);
        snprintf(snaps[n].rid, sizeof(snaps[n].rid), "%.159s", rid ? rid : "");
        snaps[n].bytes = (uint64_t)sqlite3_column_int64(st, 3);
        n++;
    }
    sqlite3_finalize(st);

    int64_t now = (int64_t)time(NULL);
    int64_t cutoff = (job->retain_days > 0) ? (now - (int64_t)job->retain_days * 86400LL) : 0;
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        bool expire = false;
        if (job->retain_days > 0 && snaps[i].created_at < cutoff) expire = true;
        if (job->max_snapshots > 0 && (int)i >= job->max_snapshots) expire = true;
        if (!expire) continue;

        if (!dry_run && snaps[i].rid[0]) {
            if (!ops->delete_item(acc, snaps[i].rid, err, err_sz)) {
                ok = false;
                break;
            }
            sqlite3_stmt *ds = NULL;
            if (sqlite3_prepare_v2(db, "DELETE FROM cloud_snapshot_items WHERE snapshot_id=?", -1, &ds, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(ds, 1, snaps[i].id);
                (void)sqlite3_step(ds);
                sqlite3_finalize(ds);
            }
            if (sqlite3_prepare_v2(db, "DELETE FROM cloud_snapshots WHERE id=?", -1, &ds, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(ds, 1, snaps[i].id);
                (void)sqlite3_step(ds);
                sqlite3_finalize(ds);
            }
        }
        (*deleted_out)++;
        *freed_out += snaps[i].bytes;
    }

    if (!dry_run) (void)save_accounts();
    free(snaps);
    sqlite3_close(db);
    return ok;
}

/* ---- Power & Wi-Fi SSID Guard Checks (used by --cron) ---- */

static bool check_power_guard_ok(const cloud_job_t *job) {
    if (!job->power_guard) return true;
    int fd = open(g_hwd_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return true; /* non-WD/host environments pass */
    char buf[1024] = "";
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return true;
    buf[n] = '\0';
    bool chg = false, ac = false;
    int64_t bat = 100;
    (void)cloud_json_get_bool(buf, buf + n, "charging", &chg);
    (void)cloud_json_get_bool(buf, buf + n, "ac_present", &ac);
    (void)cloud_json_get_i64(buf, buf + n, "battery_percent", &bat);
    if (chg || ac || access("/run/korra-on-battery", F_OK) != 0) return true;
    return bat >= 30;
}

static bool check_ssid_guard_ok(const cloud_job_t *job) {
    if (!job->trusted_ssids[0]) return true;
    FILE *p = popen("iwgetid -r 2>/dev/null || true", "r");
    if (!p) return true;
    char cur[128] = "";
    if (!fgets(cur, sizeof(cur), p)) cur[0] = '\0';
    pclose(p);
    cur[strcspn(cur, "\r\n")] = '\0';
    if (!cur[0]) return false;

    char list[256];
    snprintf(list, sizeof(list), "%.255s", job->trusted_ssids);
    char *save = NULL;
    for (char *tok = strtok_r(list, ",;", &save); tok; tok = strtok_r(NULL, ",;", &save)) {
        while (*tok == ' ') tok++;
        size_t l = strlen(tok);
        while (l > 0 && tok[l - 1] == ' ') tok[--l] = '\0';
        if (tok[0] && strcmp(tok, cur) == 0) return true;
    }
    return false;
}

/* ---- Core Sync Job Runner ---- */

static int run_single_job(const char *job_id, bool respect_guards) {
    load_accounts();
    load_jobs();
    cloud_job_t *job = find_job(job_id);
    if (!job) {
        printf("{\"ok\":false,\"error\":\"job_not_found\"}\n");
        return 1;
    }
    cloud_account_t *acc = find_account(job->account_id);
    if (!acc) {
        printf("{\"ok\":false,\"error\":\"account_not_found\"}\n");
        return 1;
    }
    const cloud_provider_ops_t *ops = cloud_find_provider(acc->provider);
    if (!ops) {
        printf("{\"ok\":false,\"error\":\"provider_not_supported\"}\n");
        return 1;
    }
    if (respect_guards && !check_power_guard_ok(job)) {
        snprintf(job->last_status, sizeof(job->last_status), "skipped_battery");
        (void)save_jobs();
        printf("{\"ok\":true,\"skipped\":true,\"reason\":\"low_battery\"}\n");
        return 0;
    }
    if (respect_guards && !check_ssid_guard_ok(job)) {
        snprintf(job->last_status, sizeof(job->last_status), "skipped_wifi");
        (void)save_jobs();
        printf("{\"ok\":true,\"skipped\":true,\"reason\":\"untrusted_wifi\"}\n");
        return 0;
    }

    char abs_root[PATH_MAX];
    if (!resolve_jailed_dir(job->local_path, abs_root)) {
        snprintf(job->last_status, sizeof(job->last_status), "error");
        snprintf(job->last_error, sizeof(job->last_error), "invalid_local_path");
        (void)save_jobs();
        printf("{\"ok\":false,\"error\":\"invalid_local_path\"}\n");
        return 1;
    }

    /* Acquire exclusive lock so two workers never run simultaneously */
    int lfd = open(g_lock_path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        if (lfd >= 0) close(lfd);
        printf("{\"ok\":false,\"error\":\"worker_busy\"}\n");
        return 1;
    }
    (void)unlink(g_stop_path);
    int pfd = open(g_pid_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (pfd >= 0) {
        char pbuf[32];
        int pn = snprintf(pbuf, sizeof(pbuf), "%d\n", (int)getpid());
        if (pn > 0) (void)write_all_fd(pfd, pbuf, (size_t)pn);
        close(pfd);
    }

    write_status(true, job->id, "preparing", "", 0, 0, 0, 0, 0, 0, 0, "");

    bool use_crypt = (strcmp(job->encrypt_mode, "rclone_crypt") == 0);
    cloud_crypt_ctx_t cctx;
    memset(&cctx, 0, sizeof(cctx));
    if (use_crypt) {
        if (!cloud_crypt_derive(&cctx, job->crypt_password, job->crypt_salt)) {
            snprintf(job->last_status, sizeof(job->last_status), "error");
            snprintf(job->last_error, sizeof(job->last_error), "missing_crypt_password");
            (void)save_jobs();
            write_status(false, job->id, "error", "", 0, 0, 0, 0, 0, 0, 0, "missing_crypt_password");
            unlink(g_pid_path); close(lfd);
            printf("{\"ok\":false,\"error\":\"missing_crypt_password\"}\n");
            return 1;
        }
    }

    sqlite3 *db = open_cloud_db();
    if (!db) {
        cloud_secure_zero(&cctx, sizeof(cctx));
        write_status(false, job->id, "error", "", 0, 0, 0, 0, 0, 0, 0, "db_open_failed");
        unlink(g_pid_path); close(lfd);
        printf("{\"ok\":false,\"error\":\"db_open_failed\"}\n");
        return 1;
    }

    write_status(true, job->id, "scanning", "", 0, 0, 0, 0, 0, 0, 0, "");
    snprintf(job->last_status, sizeof(job->last_status), "running");
    job->last_error[0] = '\0';
    (void)save_jobs();
    local_list_t loc = {0};
    walk_local_dir(job, abs_root, "", &loc, 0);
    if (loc.len > 1) qsort(loc.arr, loc.len, sizeof(*loc.arr), cmp_local);

    /* Load existing indexed remote files */
    remote_rec_t *rem = NULL;
    size_t rem_len = 0, rem_cap = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT rel_path,size,mtime,remote_id,remote_parent_id,enc_name,enc_size "
            "FROM cloud_files WHERE job_id=? ORDER BY rel_path ASC", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, job->id, -1, SQLITE_STATIC);
        while (sqlite3_step(st) == SQLITE_ROW) {
            if (rem_len == rem_cap) {
                size_t nc = rem_cap ? rem_cap * 2 : 128;
                remote_rec_t *na = realloc(rem, nc * sizeof(*na));
                if (!na) break;
                rem = na; rem_cap = nc;
            }
            remote_rec_t *r = &rem[rem_len++];
            r->rel_path         = xstrdup_safe((const char *)sqlite3_column_text(st, 0));
            r->size             = (uint64_t)sqlite3_column_int64(st, 1);
            r->mtime            = (int64_t)sqlite3_column_int64(st, 2);
            r->remote_id        = xstrdup_safe((const char *)sqlite3_column_text(st, 3));
            r->remote_parent_id = xstrdup_safe((const char *)sqlite3_column_text(st, 4));
            r->enc_name         = xstrdup_safe((const char *)sqlite3_column_text(st, 5));
            r->enc_size         = (uint64_t)sqlite3_column_int64(st, 6);
            if (!r->rel_path || !r->remote_id || !r->remote_parent_id || !r->enc_name) {
                free(r->rel_path);
                free(r->remote_id);
                free(r->remote_parent_id);
                free(r->enc_name);
                rem_len--;
                break;
            }
        }
        sqlite3_finalize(st);
    }

    bool is_versioned = (strcmp(job->sync_mode, "versioned") == 0);
    bool is_mirror = (strcmp(job->sync_mode, "mirror") == 0);
    char prefix[256];
    snprintf(prefix, sizeof(prefix), "%.255s", job->remote_prefix[0] ? job->remote_prefix : "KorraOS-Backup");
    /* Strip leading/trailing slashes */
    size_t pl = strlen(prefix);
    while (pl > 0 && prefix[pl - 1] == '/') prefix[--pl] = '\0';
    char *pf = prefix;
    while (*pf == '/') pf++;

    char cur_root_plain[512], ver_root_plain[512], ts_label[32], ver_scope[64];
    time_t run_ts = time(NULL);
    format_ts_label(run_ts, ts_label);
    snprintf(cur_root_plain, sizeof(cur_root_plain), "%.255s/current", pf);
    snprintf(ver_root_plain, sizeof(ver_root_plain), "%.255s/versions/%s", pf, ts_label);
    snprintf(ver_scope, sizeof(ver_scope), "ver:%s", ts_label);

    /* Compute diff indices */
    uint64_t total_upload_bytes = 0;
    int upload_count = 0;
    size_t li = 0, ri = 0;
    while (li < loc.len || ri < rem_len) {
        int c;
        if (li >= loc.len) c = 1;
        else if (ri >= rem_len) c = -1;
        else c = strcmp(loc.arr[li].rel_path, rem[ri].rel_path);
        if (c < 0) {
            total_upload_bytes += use_crypt ? cloud_crypt_enc_size(loc.arr[li].size) : loc.arr[li].size;
            upload_count++;
            li++;
        } else if (c == 0) {
            if (loc.arr[li].size != rem[ri].size || loc.arr[li].mtime != rem[ri].mtime) {
                total_upload_bytes += use_crypt ? cloud_crypt_enc_size(loc.arr[li].size) : loc.arr[li].size;
                upload_count++;
            }
            li++; ri++;
        } else {
            ri++;
        }
    }

    int64_t snap_id = 0;
    char ver_root_id[160] = "";
    int files_added = 0, files_modified = 0, files_deleted = 0;
    uint64_t bytes_versions = 0, bytes_done_all = 0;
    int files_done = 0;
    char err[200] = "";
    bool failed = false, paused = false;
    int64_t start_ms = mono_ms();

    /* Helper macro to lazily create snapshot row & version root folder */
    #define ENSURE_SNAPSHOT() do { \
        if (is_versioned && snap_id == 0) { \
            if (!ensure_plain_chain(ops, acc, db, job->id, ver_scope, ver_root_plain, ver_root_id, err, sizeof(err))) { \
                failed = true; break; \
            } \
            sqlite3_stmt *ss = NULL; \
            if (sqlite3_prepare_v2(db, "INSERT INTO cloud_snapshots(job_id,ts_label,created_at,remote_root_id) VALUES(?,?,?,?)", -1, &ss, NULL) == SQLITE_OK) { \
                sqlite3_bind_text(ss, 1, job->id, -1, SQLITE_STATIC); \
                sqlite3_bind_text(ss, 2, ts_label, -1, SQLITE_STATIC); \
                sqlite3_bind_int64(ss, 3, (sqlite3_int64)run_ts); \
                sqlite3_bind_text(ss, 4, ver_root_id, -1, SQLITE_STATIC); \
                if (sqlite3_step(ss) == SQLITE_DONE) snap_id = sqlite3_last_insert_rowid(db); \
                sqlite3_finalize(ss); \
            } \
        } \
    } while (0)

    upload_task_t *tasks = NULL;
    size_t tasks_len = 0, tasks_cap = 0;

    li = 0; ri = 0;
    while ((li < loc.len || ri < rem_len) && !failed && !paused) {
        if (should_stop()) { paused = true; break; }
        int c;
        if (li >= loc.len) c = 1;
        else if (ri >= rem_len) c = -1;
        else c = strcmp(loc.arr[li].rel_path, rem[ri].rel_path);

        if (c > 0) {
            /* Remote file was deleted locally */
            remote_rec_t *old = &rem[ri++];
            if (strcmp(job->sync_mode, "copy") == 0) continue;

            if (is_versioned) {
                ENSURE_SNAPSHOT();
                if (failed) break;
                char dir_rel[PATH_MAX], base[512], ver_dir_id[160] = "";
                split_rel_path(old->rel_path, dir_rel, base);
                if (!ensure_remote_dir(ops, acc, db, job, &cctx, ver_scope, ver_root_plain, dir_rel, ver_dir_id, err, sizeof(err))) {
                    failed = true; break;
                }
                if (!ops->move_item(acc, old->remote_id, old->remote_parent_id, ver_dir_id, NULL, err, sizeof(err))) {
                    failed = true; break;
                }
                sqlite3_stmt *is = NULL;
                if (sqlite3_prepare_v2(db,
                        "INSERT OR REPLACE INTO cloud_snapshot_items(snapshot_id,rel_path,reason,size,mtime,remote_id,remote_parent_id,enc_name,enc_size)"
                        " VALUES(?,?,?,?,?,?,?,?,?)", -1, &is, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(is, 1, snap_id);
                    sqlite3_bind_text(is, 2, old->rel_path, -1, SQLITE_STATIC);
                    sqlite3_bind_text(is, 3, "deleted", -1, SQLITE_STATIC);
                    sqlite3_bind_int64(is, 4, (sqlite3_int64)old->size);
                    sqlite3_bind_int64(is, 5, (sqlite3_int64)old->mtime);
                    sqlite3_bind_text(is, 6, old->remote_id, -1, SQLITE_STATIC);
                    sqlite3_bind_text(is, 7, ver_dir_id, -1, SQLITE_STATIC);
                    sqlite3_bind_text(is, 8, old->enc_name, -1, SQLITE_STATIC);
                    sqlite3_bind_int64(is, 9, (sqlite3_int64)old->enc_size);
                    (void)sqlite3_step(is);
                    sqlite3_finalize(is);
                }
                bytes_versions += old->enc_size;
                files_deleted++;
            } else if (is_mirror) {
                if (!ops->delete_item(acc, old->remote_id, err, sizeof(err))) {
                    failed = true; break;
                }
                files_deleted++;
            }
            sqlite3_stmt *ds = NULL;
            if (sqlite3_prepare_v2(db, "DELETE FROM cloud_files WHERE job_id=? AND rel_path=?", -1, &ds, NULL) == SQLITE_OK) {
                sqlite3_bind_text(ds, 1, job->id, -1, SQLITE_STATIC);
                sqlite3_bind_text(ds, 2, old->rel_path, -1, SQLITE_STATIC);
                (void)sqlite3_step(ds);
                sqlite3_finalize(ds);
            }
            continue;
        }

        local_file_t *lf = &loc.arr[li++];
        remote_rec_t *old = NULL;
        if (c == 0) {
            old = &rem[ri++];
            if (lf->size == old->size && lf->mtime == old->mtime) continue;
        }

        /* Modified file in versioned mode: move old file to versions/<ts>/ first (0 upload bytes!) */
        char overwrite_id[160] = "";
        if (old && is_versioned) {
            ENSURE_SNAPSHOT();
            if (failed) break;
            char dir_rel[PATH_MAX], base[512], ver_dir_id[160] = "";
            split_rel_path(old->rel_path, dir_rel, base);
            if (!ensure_remote_dir(ops, acc, db, job, &cctx, ver_scope, ver_root_plain, dir_rel, ver_dir_id, err, sizeof(err))) {
                failed = true; break;
            }
            if (!ops->move_item(acc, old->remote_id, old->remote_parent_id, ver_dir_id, NULL, err, sizeof(err))) {
                failed = true; break;
            }
            sqlite3_stmt *is = NULL;
            if (sqlite3_prepare_v2(db,
                    "INSERT OR REPLACE INTO cloud_snapshot_items(snapshot_id,rel_path,reason,size,mtime,remote_id,remote_parent_id,enc_name,enc_size)"
                    " VALUES(?,?,?,?,?,?,?,?,?)", -1, &is, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(is, 1, snap_id);
                sqlite3_bind_text(is, 2, old->rel_path, -1, SQLITE_STATIC);
                sqlite3_bind_text(is, 3, "modified", -1, SQLITE_STATIC);
                sqlite3_bind_int64(is, 4, (sqlite3_int64)old->size);
                sqlite3_bind_int64(is, 5, (sqlite3_int64)old->mtime);
                sqlite3_bind_text(is, 6, old->remote_id, -1, SQLITE_STATIC);
                sqlite3_bind_text(is, 7, ver_dir_id, -1, SQLITE_STATIC);
                sqlite3_bind_text(is, 8, old->enc_name, -1, SQLITE_STATIC);
                sqlite3_bind_int64(is, 9, (sqlite3_int64)old->enc_size);
                (void)sqlite3_step(is);
                sqlite3_finalize(is);
            }
            bytes_versions += old->enc_size;
        } else if (old) {
            snprintf(overwrite_id, sizeof(overwrite_id), "%s", old->remote_id);
        }

        if (tasks_len == tasks_cap) {
            size_t nc = tasks_cap ? tasks_cap * 2 : 128;
            upload_task_t *nt = realloc(tasks, nc * sizeof(*nt));
            if (!nt) { snprintf(err, sizeof(err), "oom"); failed = true; break; }
            tasks = nt;
            tasks_cap = nc;
        }
        upload_task_t *t = &tasks[tasks_len++];
        t->lf = lf;
        snprintf(t->overwrite_id, sizeof(t->overwrite_id), "%s", overwrite_id);
        t->is_modified = (old != NULL);
        t->enc_size = use_crypt ? cloud_crypt_enc_size(lf->size) : lf->size;
    }

    if (!failed && !paused && tasks_len > 0) {
        int n_workers = cloud_worker_count();
        if ((size_t)n_workers > tasks_len) n_workers = (int)tasks_len;
        if (n_workers < 1) n_workers = 1;

        upload_pool_t pool;
        memset(&pool, 0, sizeof(pool));
        pthread_mutex_init(&pool.db_mu, NULL);
        pthread_mutex_init(&pool.dir_mu, NULL);
        pool.ops = ops;
        pool.acc = acc;
        pool.db = db;
        pool.job = job;
        pool.cctx = &cctx;
        pool.use_crypt = use_crypt;
        pool.abs_root = abs_root;
        pool.cur_root_plain = cur_root_plain;
        pool.tasks = tasks;
        pool.n_tasks = tasks_len;
        pool.total_upload_bytes = total_upload_bytes;
        pool.n_workers = n_workers;
        pool.start_ms = start_ms;

        if (n_workers == 1) {
            worker_arg_t wa = { .pool = &pool, .worker_idx = 0 };
            upload_worker_fn(&wa);
        } else {
            pthread_t tids[CLOUD_MAX_WORKERS];
            worker_arg_t wargs[CLOUD_MAX_WORKERS];
            int spawned = 0;
            for (int w = 0; w < n_workers; w++) {
                wargs[w].pool = &pool;
                wargs[w].worker_idx = w;
                if (pthread_create(&tids[w], NULL, upload_worker_fn, &wargs[w]) == 0) {
                    spawned++;
                } else {
                    break;
                }
            }
            if (spawned == 0) {
                worker_arg_t wa = { .pool = &pool, .worker_idx = 0 };
                upload_worker_fn(&wa);
            } else {
                for (int w = 0; w < spawned; w++) (void)pthread_join(tids[w], NULL);
            }
        }

        bytes_done_all = pool.bytes_done_all;
        files_done = pool.files_done;
        files_added = pool.files_added;
        files_modified = pool.files_modified;
        if (pool.paused) paused = true;
        if (pool.failed) {
            failed = true;
            if (pool.err[0]) snprintf(err, sizeof(err), "%.199s", pool.err);
        }
        pthread_mutex_destroy(&pool.dir_mu);
        pthread_mutex_destroy(&pool.db_mu);
    }
    free(tasks);

    if (snap_id > 0) {
        sqlite3_stmt *ss = NULL;
        if (sqlite3_prepare_v2(db,
                "UPDATE cloud_snapshots SET files_added=?,files_modified=?,files_deleted=?,bytes_versions=? WHERE id=?",
                -1, &ss, NULL) == SQLITE_OK) {
            sqlite3_bind_int(ss, 1, files_added);
            sqlite3_bind_int(ss, 2, files_modified);
            sqlite3_bind_int(ss, 3, files_deleted);
            sqlite3_bind_int64(ss, 4, (sqlite3_int64)bytes_versions);
            sqlite3_bind_int64(ss, 5, snap_id);
            (void)sqlite3_step(ss);
            sqlite3_finalize(ss);
        }
    }

    sqlite3_close(db);
    free_local_list(&loc);
    free_remote_list(rem, rem_len);
    cloud_secure_zero(&cctx, sizeof(cctx));

    /* Auto-prune expired snapshots on clean versioned completion */
    int pruned = 0;
    uint64_t freed = 0;
    if (!failed && !paused && is_versioned && (job->retain_days > 0 || job->max_snapshots > 0)) {
        char perr[160] = "";
        (void)run_prune_job(job, false, &pruned, &freed, perr, sizeof(perr));
    }

    job->last_run_at = (int64_t)time(NULL);
    if (paused) {
        snprintf(job->last_status, sizeof(job->last_status), "paused");
        job->last_error[0] = '\0';
    } else if (failed) {
        snprintf(job->last_status, sizeof(job->last_status), "error");
        snprintf(job->last_error, sizeof(job->last_error), "%.199s", err[0] ? err : "sync_failed");
        char nmsg[320];
        snprintf(nmsg, sizeof(nmsg),
                 cloud_lang_is_ru()
                     ? "⚠️ Ошибка Cloud Backup (%s): %s"
                     : "⚠️ Cloud Backup error (%s): %s",
                 job->name[0] ? job->name : job->id, job->last_error);
        notify_tg("warn", "cloud_err", 300, nmsg);
    } else {
        snprintf(job->last_status, sizeof(job->last_status), "ok");
        job->last_error[0] = '\0';
    }
    (void)save_accounts();
    (void)save_jobs();
    (void)unlink(g_stop_path);
    (void)unlink(g_pid_path);
    write_status(false, job->id, paused ? "paused" : (failed ? "error" : "idle"),
                 "", 0, 0, bytes_done_all, total_upload_bytes, 0, files_done, upload_count,
                 failed ? job->last_error : "");
    close(lfd);

    char eerr[400];
    cloud_json_escape(err, eerr, sizeof(eerr));
    printf("{\"ok\":%s,\"paused\":%s,\"added\":%d,\"modified\":%d,\"deleted\":%d,"
           "\"uploaded_bytes\":%" PRIu64 ",\"pruned\":%d,\"error\":\"%s\"}\n",
           failed ? "false" : "true", paused ? "true" : "false",
           files_added, files_modified, files_deleted, bytes_done_all, pruned, eerr);
    return failed ? 1 : 0;
}

/* ---- Import Remote Tree (rebuild cloud_files on fresh SSD) ---- */

static bool import_dir_rec(const cloud_provider_ops_t *ops, cloud_account_t *acc, sqlite3 *db,
                           const cloud_job_t *job, const cloud_crypt_ctx_t *cctx,
                           const char *folder_id, const char *rel_dir, int *imported,
                           char *err, size_t err_sz) {
    cloud_remote_item_t *items = NULL;
    size_t cnt = 0;
    if (!ops->list_folder(acc, folder_id, &items, &cnt, err, err_sz)) return false;

    for (size_t i = 0; i < cnt; i++) {
        char dec_name[512];
        if (cctx && cctx->initialized) {
            if (!cloud_crypt_dec_segment(cctx, items[i].name, dec_name, sizeof(dec_name))) continue;
        } else {
            snprintf(dec_name, sizeof(dec_name), "%.511s", items[i].name);
        }
        char rel[PATH_MAX];
        if (rel_dir[0]) snprintf(rel, sizeof(rel), "%.3000s/%.511s", rel_dir, dec_name);
        else snprintf(rel, sizeof(rel), "%.511s", dec_name);

        if (items[i].is_dir) {
            db_dir_put(db, job->id, "current", rel, items[i].id);
            if (!import_dir_rec(ops, acc, db, job, cctx, items[i].id, rel, imported, err, err_sz)) {
                free(items);
                return false;
            }
        } else {
            uint64_t psize = items[i].size;
            if (cctx && cctx->initialized) {
                if (psize <= RCLONE_CRYPT_HEADER_LEN) psize = 0;
                else {
                    uint64_t body = psize - RCLONE_CRYPT_HEADER_LEN;
                    uint64_t blks = (body + RCLONE_CRYPT_BLOCK_CT - 1) / RCLONE_CRYPT_BLOCK_CT;
                    psize = body > blks * RCLONE_CRYPT_BLOCK_MAC ? body - blks * RCLONE_CRYPT_BLOCK_MAC : 0;
                }
            }
            sqlite3_stmt *st = NULL;
            if (sqlite3_prepare_v2(db,
                    "INSERT OR REPLACE INTO cloud_files(job_id,rel_path,size,mtime,remote_id,remote_parent_id,enc_name,enc_size)"
                    " VALUES(?,?,?,?,?,?,?,?)", -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, job->id, -1, SQLITE_STATIC);
                sqlite3_bind_text(st, 2, rel, -1, SQLITE_STATIC);
                sqlite3_bind_int64(st, 3, (sqlite3_int64)psize);
                sqlite3_bind_int64(st, 4, (sqlite3_int64)items[i].mtime);
                sqlite3_bind_text(st, 5, items[i].id, -1, SQLITE_STATIC);
                sqlite3_bind_text(st, 6, folder_id, -1, SQLITE_STATIC);
                sqlite3_bind_text(st, 7, items[i].name, -1, SQLITE_STATIC);
                sqlite3_bind_int64(st, 8, (sqlite3_int64)items[i].size);
                (void)sqlite3_step(st);
                sqlite3_finalize(st);
            }
            (*imported)++;
        }
    }
    free(items);
    return true;
}

/* ---- Lookup Remote File Record (current or snapshot) ---- */

static bool lookup_remote_file(sqlite3 *db, const char *job_id, const char *snap_str,
                               const char *rel_path, char rid[160], uint64_t *psize_out) {
    sqlite3_stmt *st = NULL;
    if (!snap_str || !snap_str[0] || strcmp(snap_str, "current") == 0) {
        if (sqlite3_prepare_v2(db, "SELECT remote_id,size FROM cloud_files WHERE job_id=? AND rel_path=?",
                               -1, &st, NULL) != SQLITE_OK) return false;
        sqlite3_bind_text(st, 1, job_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, rel_path, -1, SQLITE_STATIC);
    } else {
        int64_t sid = strtoll(snap_str, NULL, 10);
        if (sqlite3_prepare_v2(db,
                "SELECT si.remote_id,si.size FROM cloud_snapshot_items si "
                "JOIN cloud_snapshots s ON s.id=si.snapshot_id "
                "WHERE s.job_id=? AND si.snapshot_id=? AND si.rel_path=?",
                -1, &st, NULL) != SQLITE_OK) return false;
        sqlite3_bind_text(st, 1, job_id, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, sid);
        sqlite3_bind_text(st, 3, rel_path, -1, SQLITE_STATIC);
    }
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const char *r = (const char *)sqlite3_column_text(st, 0);
        if (r && r[0]) {
            snprintf(rid, 160, "%.159s", r);
            if (psize_out) *psize_out = (uint64_t)sqlite3_column_int64(st, 1);
            found = true;
        }
    }
    sqlite3_finalize(st);
    return found;
}

static bool restore_one_file(const cloud_provider_ops_t *ops, cloud_account_t *acc,
                             const cloud_crypt_ctx_t *cctx, const char *remote_id,
                             const char *dest_base, const char *dest_abs, char *err, size_t err_sz) {
    char dir[PATH_MAX], part[PATH_MAX], base[512];
    split_rel_path(dest_abs, dir, base);
    if (dir[0] && !mkdir_p_nosym(dest_base, dir, 0775)) {
        snprintf(err, err_sz, "unsafe_restore_path");
        return false;
    }
    struct stat dst_st;
    if (lstat(dest_abs, &dst_st) == 0 && S_ISLNK(dst_st.st_mode)) {
        snprintf(err, err_sz, "symlink_dest_blocked");
        return false;
    }
    snprintf(part, sizeof(part), "%.4000s.part", dest_abs);

    int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0664);
    if (fd < 0) { snprintf(err, err_sz, "open_dest_failed"); return false; }

    dec_writer_t dw;
    memset(&dw, 0, sizeof(dw));
    dw.out_fd = fd;
    dw.cctx = (cctx && cctx->initialized) ? cctx : NULL;

    bool ok = ops->download_stream(acc, remote_id, dec_stream_write, &dw, err, err_sz);
    if (ok) ok = dec_stream_finish(&dw);
    (void)fsync(fd);
    close(fd);
    if (!ok) {
        if (dw.err[0]) snprintf(err, err_sz, "%s", dw.err);
        unlink(part);
        return false;
    }
    if (rename(part, dest_abs) != 0) {
        unlink(part);
        snprintf(err, err_sz, "rename_failed");
        return false;
    }
    return true;
}

/* ---- CLI Entry Point ---- */

static int cmd_rclone_conf(const char *job_id) {
    load_accounts();
    load_jobs();
    cloud_job_t *job = find_job(job_id);
    if (!job) { fprintf(stderr, "job_not_found\n"); return 1; }
    cloud_account_t *acc = find_account(job->account_id);
    if (!acc) { fprintf(stderr, "account_not_found\n"); return 1; }

    char token_json[2400], eacc[1024], ert[1024];
    cloud_json_escape(acc->access_token, eacc, sizeof(eacc));
    cloud_json_escape(acc->refresh_token, ert, sizeof(ert));
    snprintf(token_json, sizeof(token_json),
             "{\"access_token\":\"%s\",\"token_type\":\"Bearer\",\"refresh_token\":\"%s\"}",
             eacc, ert);

    const char *pf = job->remote_prefix[0] ? job->remote_prefix : "KorraOS-Backup";
    while (*pf == '/') pf++;

    printf("[korra-%s]\n"
           "type = drive\n"
           "scope = drive.file\n"
           "client_id = %s\n"
           "client_secret = %s\n"
           "token = %s\n\n",
           acc->id, acc->client_id, acc->client_secret, token_json);

    if (strcmp(job->encrypt_mode, "rclone_crypt") == 0 && job->crypt_password[0]) {
        char obs_pw[768] = "", obs_salt[768] = "";
        (void)cloud_rclone_obscure(job->crypt_password, obs_pw, sizeof(obs_pw));
        if (job->crypt_salt[0]) (void)cloud_rclone_obscure(job->crypt_salt, obs_salt, sizeof(obs_salt));
        printf("[korra-%s-crypt]\n"
               "type = crypt\n"
               "remote = korra-%s:%s/current\n"
               "filename_encryption = standard\n"
               "directory_name_encryption = true\n"
               "password = %s\n",
               job->id, acc->id, pf, obs_pw);
        if (obs_salt[0]) printf("password2 = %s\n", obs_salt);
    }
    return 0;
}

static bool job_schedule_due(const cloud_job_t *j, time_t now) {
    if (!j->enabled || strcmp(j->schedule, "manual") == 0) return false;
    if (!strcmp(j->schedule, "hourly"))   return (now - j->last_run_at) >= 3500;
    if (!strcmp(j->schedule, "every_6h")) return (now - j->last_run_at) >= 21500;
    if (!strcmp(j->schedule, "daily")) {
        struct tm tmv;
        localtime_r(&now, &tmv);
        return tmv.tm_hour == j->sched_hour && (now - j->last_run_at) >= 72000;
    }
    return false;
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);
    init_paths_from_env();

    if (argc < 2) {
        fprintf(stderr, "Usage: korra-cloudd --self-test | --run-job <id> | --cron | --auth-start <acc> <device|pkce> | --auth-poll <acc> | --auth-exchange <acc> | --quota <acc> | --prune <job> [--dry-run] | --import-tree <job> | --restore <job> <snap> <rel> <safe|overwrite> | --stream-download <job> <snap> <rel> | --rclone-conf <job>\n");
        return 2;
    }

    const char *cmd = argv[1];
    if (!strcmp(cmd, "--self-test")) {
        if (!cloud_crypt_self_test()) {
            fprintf(stderr, "korra-cloudd: self-test FAILED\n");
            return 1;
        }
        printf("{\"ok\":true,\"self_test\":\"PASS\"}\n");
        return 0;
    }

#ifndef KORRA_CLOUD_HTTP_FALLBACK
    curl_global_init(CURL_GLOBAL_DEFAULT);
#endif

    int rc = 0;
    if (!strcmp(cmd, "--run-job") && argc >= 3) {
        bool respect = (argc >= 4 && strcmp(argv[3], "--respect-guards") == 0);
        rc = run_single_job(argv[2], respect);
    } else if (!strcmp(cmd, "--cron")) {
        load_jobs();
        time_t now = time(NULL);
        for (int i = 0; i < g_n_jobs && !should_stop(); i++) {
            if (job_schedule_due(&g_jobs[i], now)) {
                (void)run_single_job(g_jobs[i].id, true);
            }
        }
    } else if (!strcmp(cmd, "--auth-start") && argc >= 4) {
        load_accounts();
        cloud_account_t *acc = find_account(argv[2]);
        if (!acc) { printf("{\"ok\":false,\"error\":\"account_not_found\"}\n"); rc = 1; }
        else {
            char err[200] = "";
            if (!strcmp(argv[3], "pkce") || !strcmp(argv[3], "callback")) {
                const char *redir = (argc >= 5) ? argv[4] : NULL;
                const char *st = (argc >= 6) ? argv[5] : NULL;
                char url[1536] = "";
                if (gdrive_oauth_pkce_url(acc, redir, st, url, sizeof(url), err, sizeof(err)) && save_accounts()) {
                    char eu[3072];
                    cloud_json_escape(url, eu, sizeof(eu));
                    printf("{\"ok\":true,\"mode\":\"%s\",\"auth_url\":\"%s\"}\n", argv[3], eu);
                } else {
                    char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                    printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
                }
            } else {
                if (gdrive_oauth_device_start(acc, err, sizeof(err)) && save_accounts()) {
                    char euc[128], euv[512];
                    cloud_json_escape(acc->user_code, euc, sizeof(euc));
                    cloud_json_escape(acc->verification_url, euv, sizeof(euv));
                    printf("{\"ok\":true,\"mode\":\"device\",\"user_code\":\"%s\",\"verification_url\":\"%s\",\"interval\":%d}\n",
                           euc, euv, acc->device_interval);
                } else {
                    char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                    printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
                }
            }
        }
    } else if (!strcmp(cmd, "--auth-poll") && argc >= 3) {
        load_accounts();
        cloud_account_t *acc = find_account(argv[2]);
        if (!acc) { printf("{\"ok\":false,\"error\":\"account_not_found\"}\n"); rc = 1; }
        else {
            bool pending = false;
            char err[200] = "";
            if (gdrive_oauth_device_poll(acc, &pending, err, sizeof(err))) {
                (void)save_accounts();
                char em[320]; cloud_json_escape(acc->email, em, sizeof(em));
                printf("{\"ok\":true,\"status\":\"%s\",\"email\":\"%s\"}\n", pending ? "pending" : "authorized", em);
            } else {
                char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
            }
        }
    } else if (!strcmp(cmd, "--auth-exchange") && argc >= 3) {
        load_accounts();
        cloud_account_t *acc = find_account(argv[2]);
        if (!acc) { printf("{\"ok\":false,\"error\":\"account_not_found\"}\n"); rc = 1; }
        else {
            char code_in[2048] = "";
            if (!fgets(code_in, sizeof(code_in), stdin)) code_in[0] = '\0';
            code_in[strcspn(code_in, "\r\n")] = '\0';
            char err[200] = "";
            if (gdrive_oauth_pkce_exchange(acc, code_in, err, sizeof(err)) && save_accounts()) {
                char em[320]; cloud_json_escape(acc->email, em, sizeof(em));
                printf("{\"ok\":true,\"status\":\"authorized\",\"email\":\"%s\"}\n", em);
            } else {
                char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
            }
        }
    } else if (!strcmp(cmd, "--quota") && argc >= 3) {
        load_accounts();
        cloud_account_t *acc = find_account(argv[2]);
        if (!acc) { printf("{\"ok\":false,\"error\":\"account_not_found\"}\n"); rc = 1; }
        else {
            const cloud_provider_ops_t *ops = cloud_find_provider(acc->provider);
            cloud_quota_t q;
            char err[200] = "";
            if (ops && ops->get_quota(acc, &q, err, sizeof(err))) {
                acc->quota_total = q.total;
                acc->quota_used = q.used;
                acc->quota_trash = q.trash;
                if (q.email[0]) snprintf(acc->email, sizeof(acc->email), "%.159s", q.email);
                (void)save_accounts();
                char em[320]; cloud_json_escape(acc->email, em, sizeof(em));
                printf("{\"ok\":true,\"email\":\"%s\",\"quota_total\":%" PRId64 ",\"quota_used\":%" PRId64 ",\"quota_trash\":%" PRId64 "}\n",
                       em, q.total, q.used, q.trash);
            } else {
                char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
            }
        }
    } else if (!strcmp(cmd, "--prune") && argc >= 3) {
        load_accounts();
        load_jobs();
        cloud_job_t *job = find_job(argv[2]);
        bool dry = (argc >= 4 && !strcmp(argv[3], "--dry-run"));
        if (!job) { printf("{\"ok\":false,\"error\":\"job_not_found\"}\n"); rc = 1; }
        else {
            int del = 0; uint64_t freed = 0; char err[200] = "";
            if (run_prune_job(job, dry, &del, &freed, err, sizeof(err))) {
                printf("{\"ok\":true,\"dry_run\":%s,\"deleted_snapshots\":%d,\"freed_bytes\":%" PRIu64 "}\n",
                       dry ? "true" : "false", del, freed);
            } else {
                char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
                printf("{\"ok\":false,\"error\":\"%s\"}\n", ee); rc = 1;
            }
        }
    } else if (!strcmp(cmd, "--import-tree") && argc >= 3) {
        load_accounts();
        load_jobs();
        cloud_job_t *job = find_job(argv[2]);
        cloud_account_t *acc = job ? find_account(job->account_id) : NULL;
        const cloud_provider_ops_t *ops = acc ? cloud_find_provider(acc->provider) : NULL;
        if (!job || !acc || !ops) { printf("{\"ok\":false,\"error\":\"not_found\"}\n"); rc = 1; }
        else {
            cloud_crypt_ctx_t cctx;
            memset(&cctx, 0, sizeof(cctx));
            bool ok = true;
            char err[200] = "";
            if (!strcmp(job->encrypt_mode, "rclone_crypt"))
                ok = cloud_crypt_derive(&cctx, job->crypt_password, job->crypt_salt);
            sqlite3 *db = ok ? open_cloud_db() : NULL;
            if (!db) { snprintf(err, sizeof(err), "db_or_key_error"); ok = false; }
            int imported = 0;
            if (ok) {
                sqlite3_stmt *ds = NULL;
                if (sqlite3_prepare_v2(db, "DELETE FROM cloud_files WHERE job_id=?", -1, &ds, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(ds, 1, job->id, -1, SQLITE_STATIC);
                    (void)sqlite3_step(ds);
                    sqlite3_finalize(ds);
                }
                if (sqlite3_prepare_v2(db, "DELETE FROM cloud_dir_cache WHERE job_id=? AND scope_key='current'", -1, &ds, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(ds, 1, job->id, -1, SQLITE_STATIC);
                    (void)sqlite3_step(ds);
                    sqlite3_finalize(ds);
                }
                const char *pf = job->remote_prefix[0] ? job->remote_prefix : "KorraOS-Backup";
                while (*pf == '/') pf++;
                char cur_root[512], cur_id[160] = "";
                snprintf(cur_root, sizeof(cur_root), "%.255s/current", pf);
                if (ensure_plain_chain(ops, acc, db, job->id, "current", cur_root, cur_id, err, sizeof(err))) {
                    ok = import_dir_rec(ops, acc, db, job, cctx.initialized ? &cctx : NULL, cur_id, "", &imported, err, sizeof(err));
                } else {
                    ok = false;
                }
                (void)save_accounts();
                sqlite3_close(db);
            }
            cloud_secure_zero(&cctx, sizeof(cctx));
            char ee[400]; cloud_json_escape(err, ee, sizeof(ee));
            printf("{\"ok\":%s,\"imported\":%d,\"error\":\"%s\"}\n", ok ? "true" : "false", imported, ee);
            rc = ok ? 0 : 1;
        }
    } else if (!strcmp(cmd, "--restore") && argc >= 6) {
        load_accounts();
        load_jobs();
        cloud_job_t *job = find_job(argv[2]);
        cloud_account_t *acc = job ? find_account(job->account_id) : NULL;
        const cloud_provider_ops_t *ops = acc ? cloud_find_provider(acc->provider) : NULL;
        const char *snap_s = argv[3];
        const char *rel = argv[4];
        bool overwrite = (!strcmp(argv[5], "overwrite"));
        if (!job || !acc || !ops || !safe_rel_path(rel)) {
            printf("{\"ok\":false,\"error\":\"invalid_restore_params\"}\n"); rc = 1;
        } else {
            cloud_crypt_ctx_t cctx;
            memset(&cctx, 0, sizeof(cctx));
            bool ok = true;
            char err[200] = "";
            if (!strcmp(job->encrypt_mode, "rclone_crypt"))
                ok = cloud_crypt_derive(&cctx, job->crypt_password, job->crypt_salt);
            sqlite3 *db = ok ? open_cloud_db() : NULL;
            if (!db) { snprintf(err, sizeof(err), "db_or_key_error"); ok = false; }

            char dest_base[PATH_MAX];
            if (overwrite) {
                if (!resolve_jailed_dir(job->local_path, dest_base)) {
                    snprintf(err, sizeof(err), "invalid_local_path"); ok = false;
                }
            } else {
                char ts[32];
                format_ts_label(time(NULL), ts);
                snprintf(dest_base, sizeof(dest_base), "%.3000s/Restored/%s", g_data_root, ts);
                if (ok && !mkdir_p_nosym(g_data_root, dest_base, 0775)) {
                    snprintf(err, sizeof(err), "unsafe_restore_path"); ok = false;
                }
            }

            int restored = 0;
            int pfd = open(g_pid_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
            if (pfd >= 0) {
                char pb[32];
                int pn = snprintf(pb, sizeof(pb), "%d\n", (int)getpid());
                if (pn > 0) (void)write_all_fd(pfd, pb, (size_t)pn);
                close(pfd);
            }
            write_status(true, job->id, "restoring", rel, 0, 0, 0, 0, 0, 0, 0, "");
            if (ok) {
                char rid[160] = "";
                if (rel[0] && lookup_remote_file(db, job->id, snap_s, rel, rid, NULL)) {
                    char dst[PATH_MAX];
                    snprintf(dst, sizeof(dst), "%.3000s/%.1000s", dest_base, rel);
                    write_status(true, job->id, "restoring", rel, 0, 0, 0, 0, 0, 0, 1, "");
                    ok = restore_one_file(ops, acc, cctx.initialized ? &cctx : NULL, rid, dest_base, dst, err, sizeof(err));
                    if (ok) restored = 1;
                } else {
                    /* Folder / prefix restore */
                    char pat[PATH_MAX];
                    if (rel[0]) snprintf(pat, sizeof(pat), "%.3000s/%%", rel);
                    else snprintf(pat, sizeof(pat), "%%");
                    sqlite3_stmt *st = NULL;
                    int sqrc;
                    if (!strcmp(snap_s, "current")) {
                        sqrc = sqlite3_prepare_v2(db, "SELECT rel_path,remote_id FROM cloud_files WHERE job_id=? AND rel_path LIKE ?", -1, &st, NULL);
                        if (sqrc == SQLITE_OK) { sqlite3_bind_text(st, 1, job->id, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, pat, -1, SQLITE_STATIC); }
                    } else {
                        int64_t sid = strtoll(snap_s, NULL, 10);
                        sqrc = sqlite3_prepare_v2(db,
                            "SELECT si.rel_path,si.remote_id FROM cloud_snapshot_items si "
                            "JOIN cloud_snapshots s ON s.id=si.snapshot_id "
                            "WHERE s.job_id=? AND si.snapshot_id=? AND si.rel_path LIKE ?", -1, &st, NULL);
                        if (sqrc == SQLITE_OK) {
                            sqlite3_bind_text(st, 1, job->id, -1, SQLITE_STATIC);
                            sqlite3_bind_int64(st, 2, sid);
                            sqlite3_bind_text(st, 3, pat, -1, SQLITE_STATIC);
                        }
                    }
                    if (sqrc == SQLITE_OK) {
                        while (sqlite3_step(st) == SQLITE_ROW && ok && !should_stop()) {
                            const char *rp = (const char *)sqlite3_column_text(st, 0);
                            const char *fr = (const char *)sqlite3_column_text(st, 1);
                            if (!rp || !fr || !safe_rel_path(rp)) continue;
                            char dst[PATH_MAX];
                            snprintf(dst, sizeof(dst), "%.3000s/%.1000s", dest_base, rp);
                            write_status(true, job->id, "restoring", rp, 0, 0, 0, 0, 0, restored, 0, "");
                            ok = restore_one_file(ops, acc, cctx.initialized ? &cctx : NULL, fr, dest_base, dst, err, sizeof(err));
                            if (ok) restored++;
                        }
                        sqlite3_finalize(st);
                    }
                }
                (void)save_accounts();
                sqlite3_close(db);
            }
            cloud_secure_zero(&cctx, sizeof(cctx));
            write_status(false, job->id, ok ? "restored" : "error", dest_base, 0, 0, 0, 0, 0, restored, restored, err);
            unlink(g_pid_path);
            if (ok && restored > 0) {
                bool ru = cloud_lang_is_ru();
                char nmsg[320];
                snprintf(nmsg, sizeof(nmsg),
                         ru ? "✅ Восстановлено файлов из Cloud Backup: %d (%s)"
                            : "✅ Restored %d file(s) from Cloud Backup (%s)",
                         restored, overwrite ? (ru ? "перезапись" : "overwrite") : "Restored/");
                notify_tg("info", "cloud_restore", 5, nmsg);
            }
            char ee[400], ed[1024];
            cloud_json_escape(err, ee, sizeof(ee));
            cloud_json_escape(dest_base, ed, sizeof(ed));
            printf("{\"ok\":%s,\"restored\":%d,\"dest\":\"%s\",\"error\":\"%s\"}\n", ok ? "true" : "false", restored, ed, ee);
            rc = ok ? 0 : 1;
        }
    } else if (!strcmp(cmd, "--stream-download") && argc >= 5) {
        load_accounts();
        load_jobs();
        cloud_job_t *job = find_job(argv[2]);
        cloud_account_t *acc = job ? find_account(job->account_id) : NULL;
        const cloud_provider_ops_t *ops = acc ? cloud_find_provider(acc->provider) : NULL;
        if (!job || !acc || !ops || !safe_rel_path(argv[4]) || !argv[4][0]) {
            rc = 1;
        } else {
            cloud_crypt_ctx_t cctx;
            memset(&cctx, 0, sizeof(cctx));
            bool ok = true;
            if (!strcmp(job->encrypt_mode, "rclone_crypt"))
                ok = cloud_crypt_derive(&cctx, job->crypt_password, job->crypt_salt);
            sqlite3 *db = ok ? open_cloud_db() : NULL;
            char rid[160] = "", err[200] = "";
            if (db && lookup_remote_file(db, job->id, argv[3], argv[4], rid, NULL)) {
                dec_writer_t dw;
                memset(&dw, 0, sizeof(dw));
                dw.out_fd = STDOUT_FILENO;
                dw.cctx = cctx.initialized ? &cctx : NULL;
                ok = ops->download_stream(acc, rid, dec_stream_write, &dw, err, sizeof(err));
                if (ok) ok = dec_stream_finish(&dw);
                if (!ok) fprintf(stderr, "stream-download failed: %s\n", dw.err[0] ? dw.err : err);
            } else {
                ok = false;
            }
            if (db) sqlite3_close(db);
            cloud_secure_zero(&cctx, sizeof(cctx));
            rc = ok ? 0 : 1;
        }
    } else if (!strcmp(cmd, "--rclone-conf") && argc >= 3) {
        rc = cmd_rclone_conf(argv[2]);
    } else {
        fprintf(stderr, "Unknown or incomplete command: %s\n", cmd);
        rc = 2;
    }

    gdrive_thread_cleanup();
#ifndef KORRA_CLOUD_HTTP_FALLBACK
    curl_global_cleanup();
#endif
    return rc;
}
