/*
 * korra_cloud.inc — Cloud Backup HTTP API for KorraOS (included by korra-webd.c).
 *
 * Delegates all network/crypto/sync work to the zero-idle-RAM one-shot worker
 * /usr/sbin/korra-cloudd (override via KORRA_CLOUD_BIN env for host tests).
 * Reads metadata (counts, snapshots, tree) directly from cloud.db read-only.
 */

#ifdef KORRA_SQLITE
#include <sqlite3.h>
#endif

#define CLOUD_MAX_ACCOUNTS 16
#define CLOUD_MAX_JOBS     32

typedef struct {
    char    id[48];
    char    name[64];
    char    provider[24];
    char    client_id[256];
    char    client_secret[256];
    char    access_token[1024];
    char    refresh_token[1024];
    int64_t token_expiry;
    char    email[160];
    int64_t quota_total;
    int64_t quota_used;
    int64_t quota_trash;
    char    device_code[512];
    char    user_code[64];
    char    verification_url[256];
    int64_t device_expires;
    int     device_interval;
    char    pkce_verifier[160];
    char    pkce_redirect[256];
} cw_cloud_account_t;

#define CLOUD_MAX_OAUTH_STATES 8
typedef struct {
    char   state[33];
    char   account_id[48];
    char   redirect_uri[256];
    time_t expires_at;
    time_t done_at;
    int    status; /* 0=pending, 1=authorized, 2=error */
    char   email[160];
    char   err[160];
} cw_cloud_oauth_state_t;

static cw_cloud_oauth_state_t g_cloud_oauth_states[CLOUD_MAX_OAUTH_STATES];

typedef struct {
    char    id[48];
    char    name[64];
    char    account_id[48];
    char    local_path[512];
    char    remote_prefix[256];
    char    sync_mode[16];
    char    encrypt_mode[16];
    char    crypt_password[256];
    char    crypt_salt[256];
    bool    exclude_hidden;
    char    exclude_patterns[512];
    int     retain_days;
    int     max_snapshots;
    char    schedule[16];
    int     sched_hour;
    bool    power_guard;
    char    trusted_ssids[256];
    int     bwlimit_kbps;
    bool    enabled;
    int64_t last_run_at;
    char    last_status[32];
    char    last_error[200];
} cw_cloud_job_t;

static const char *cloud_bin_path(void) {
    const char *e = getenv("KORRA_CLOUD_BIN");
    return (e && e[0]) ? e : "/usr/sbin/korra-cloudd";
}

static const char *cloud_status_file(void) {
    const char *e = getenv("KORRA_CLOUD_STATUS");
    return (e && e[0]) ? e : "/run/korra-cloud-status.json";
}

static const char *cloud_pid_file(void) {
    const char *e = getenv("KORRA_CLOUD_PID");
    return (e && e[0]) ? e : "/run/korra-cloudd.pid";
}

static const char *cloud_stop_file(void) {
    const char *e = getenv("KORRA_CLOUD_STOP");
    return (e && e[0]) ? e : "/run/korra-cloudd.stop";
}

static const char *cloud_lock_file(void) {
    const char *e = getenv("KORRA_CLOUD_LOCK");
    return (e && e[0]) ? e : "/run/korra-cloudd.lock";
}

static void cloud_strip_ctl(char *s) {
    for (; s && *s; s++) {
        if (*s == '\r' || *s == '\n') *s = ' ';
    }
}

static bool cloud_valid_id(const char *s) {
    if (!s || !s[0]) return false;
    size_t n = strlen(s);
    if (n > 44) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

static bool cloud_valid_snap(const char *s) {
    if (!s || !s[0]) return false;
    if (!strcmp(s, "current")) return true;
    size_t n = strlen(s);
    if (n > 18) return false;
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool cloud_valid_provider(const char *s) {
    return s && !strcmp(s, "gdrive");
}

static bool cloud_safe_rel(const char *rel) {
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

static void cloud_rand_id(char out[17]) {
    uint8_t b[6] = {0};
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t rn = read(fd, b, sizeof(b));
        (void)rn;
        close(fd);
    } else {
        uint64_t x = (uint64_t)time(NULL) ^ (uint64_t)getpid();
        memcpy(b, &x, sizeof(b));
    }
    bytes_to_hex_lower(b, sizeof(b), out);
}

static bool cloud_rand_state(char out[33]) {
    uint8_t b[16] = {0};
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    size_t got = 0;
    while (got < sizeof(b)) {
        ssize_t r = read(fd, b + got, sizeof(b) - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { close(fd); return false; }
        got += (size_t)r;
    }
    close(fd);
    bytes_to_hex_lower(b, sizeof(b), out);
    return true;
}

static bool cloud_valid_hex32(const char *s) {
    if (!s || strlen(s) != 32) return false;
    for (int i = 0; i < 32; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool cloud_valid_callback_uri(const char *uri) {
    if (!uri || !uri[0]) return false;
    size_t n = strlen(uri);
    if (n > 240 || n < 32) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)uri[i];
        if (c <= 32 || c == '?' || c == '#' || c == '"' || c == '\'' || c == '\\' || c == '<' || c == '>')
            return false;
    }
    if (strncmp(uri, "https://", 8) != 0 &&
        strncmp(uri, "http://localhost", 16) != 0 &&
        strncmp(uri, "http://127.0.0.1", 16) != 0) return false;
    const char *suf = "/api/cloud/oauth/callback";
    size_t sl = strlen(suf);
    return n > sl && strcmp(uri + n - sl, suf) == 0;
}

static int cloud_detect_callback_urls(char urls[4][256]) {
    int n = 0;
    const char *files[2] = { g_ts_host_file, g_cf_host_file };
    for (int i = 0; i < 2 && n < 4; i++) {
        if (!files[i] || !files[i][0]) continue;
        int fd = open(files[i], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) continue;
        char host[256] = "";
        ssize_t r = read(fd, host, sizeof(host) - 1);
        close(fd);
        if (r <= 0) continue;
        host[r] = '\0';
        char *save = NULL;
        for (char *ln = strtok_r(host, "\r\n", &save); ln && n < 4; ln = strtok_r(NULL, "\r\n", &save)) {
            char *p = ln;
            while (*p == ' ' || *p == '\t') p++;
            size_t l = strlen(p);
            while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = '\0';
            if (l == 0 || l > 200) continue;
            struct in_addr v4;
            if (inet_pton(AF_INET, p, &v4) == 1) continue; /* Skip bare Tailscale IPv4 line */
            bool ok = true;
            for (size_t k = 0; k < l; k++) {
                unsigned char c = (unsigned char)p[k];
                if (!(isalnum(c) || c == '-' || c == '.')) { ok = false; break; }
            }
            if (!ok || p[0] == '.' || p[0] == '-' || !strchr(p, '.')) continue;
            char cand[256];
            int wn = snprintf(cand, sizeof(cand), "https://%.200s/api/cloud/oauth/callback", p);
            if (wn <= 0 || (size_t)wn >= sizeof(cand)) continue;
            bool dup = false;
            for (int j = 0; j < n; j++) if (!strcmp(urls[j], cand)) { dup = true; break; }
            if (!dup) snprintf(urls[n++], 256, "%s", cand);
        }
    }
    return n;
}

static bool cloud_load_oauth_default(const char *prov, char cid[256], char csec[256], char src[16]) {
    cid[0] = '\0';
    csec[0] = '\0';
    snprintf(src, 16, "none");
    char p0[PATH_MAX];
    snprintf(p0, sizeof(p0), "%.4000s/cloud/oauth_defaults.conf", g_cfg_dir);
    const char *paths[2] = { p0, "/etc/korraos/cloud-oauth.conf" };
    const char *srcs[2]  = { "custom", "builtin" };
    char want_sec[32];
    snprintf(want_sec, sizeof(want_sec), "[%.23s]", prov);
    for (int pi = 0; pi < 2; pi++) {
        int fd = open(paths[pi], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) continue;
        FILE *f = fdopen(fd, "r");
        if (!f) { close(fd); continue; }
        char line[1024];
        bool in_sec = false;
        char t_cid[256] = "", t_sec[256] = "";
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (line[0] == '[') { in_sec = (!strcmp(line, want_sec)); continue; }
            if (!in_sec) continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            if (!strcmp(line, "client_id")) snprintf(t_cid, sizeof(t_cid), "%.255s", eq + 1);
            else if (!strcmp(line, "client_secret")) snprintf(t_sec, sizeof(t_sec), "%.255s", eq + 1);
        }
        fclose(f);
        if (t_cid[0]) {
            snprintf(cid, 256, "%s", t_cid);
            snprintf(csec, 256, "%s", t_sec);
            snprintf(src, 16, "%s", srcs[pi]);
            return true;
        }
    }
    return false;
}

static void cloud_ensure_cfg_dir(char out[PATH_MAX]);

static bool cloud_save_oauth_default(const char *prov, const char *cid, const char *csec) {
    char old_cid[256] = "", old_sec[256] = "", old_src[16] = "";
    (void)cloud_load_oauth_default(prov, old_cid, old_sec, old_src);
    char final_cid[256] = "", final_sec[256] = "";
    snprintf(final_cid, sizeof(final_cid), "%.255s", cid ? cid : "");
    cloud_strip_ctl(final_cid);
    if (csec && csec[0]) {
        snprintf(final_sec, sizeof(final_sec), "%.255s", csec);
        cloud_strip_ctl(final_sec);
    } else if (final_cid[0] && !strcmp(old_src, "custom") && old_sec[0]) {
        snprintf(final_sec, sizeof(final_sec), "%.255s", old_sec);
    }

    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    cloud_ensure_cfg_dir(dir);
    snprintf(path, sizeof(path), "%.4000s/oauth_defaults.conf", dir);
    if (!final_cid[0]) {
        (void)unlink(path);
        return true;
    }
    snprintf(tmp, sizeof(tmp), "%.4000s/.oauth_defaults.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return false; }
    fprintf(f, "[%.23s]\nclient_id=%s\nclient_secret=%s\n", prov, final_cid, final_sec);
    (void)fflush(f);
    (void)fsync(fileno(f));
    bool ok = !ferror(f);
    fclose(f);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    (void)chmod(path, 0600);
    return true;
}

static void cloud_mask_client_id(const char *cid, char out[80]) {
    size_t n = strlen(cid);
    if (n == 0) { out[0] = '\0'; return; }
    if (n <= 20) { snprintf(out, 80, "%.20s", cid); return; }
    snprintf(out, 80, "%.8s...%.14s", cid, cid + n - 14);
}

static void cloud_ensure_cfg_dir(char out[PATH_MAX]) {
    snprintf(out, PATH_MAX, "%.4000s/cloud", g_cfg_dir);
    (void)mkdir(out, 0700);
    (void)chmod(out, 0700);
}

static void cloud_child_setenv(void) {
    if (!getenv("KORRA_CFG_DIR"))      (void)setenv("KORRA_CFG_DIR", g_cfg_dir, 1);
    if (!getenv("KORRA_DATA_ROOT"))    (void)setenv("KORRA_DATA_ROOT", g_data_root, 1);
    if (!getenv("KORRA_HWD_STATE"))    (void)setenv("KORRA_HWD_STATE", g_hwd_state, 1);
    if (!getenv("KORRA_CLOUD_STATUS")) (void)setenv("KORRA_CLOUD_STATUS", cloud_status_file(), 1);
    if (!getenv("KORRA_CLOUD_PID"))    (void)setenv("KORRA_CLOUD_PID", cloud_pid_file(), 1);
    if (!getenv("KORRA_CLOUD_STOP"))   (void)setenv("KORRA_CLOUD_STOP", cloud_stop_file(), 1);
    if (!getenv("KORRA_CLOUD_LOCK"))   (void)setenv("KORRA_CLOUD_LOCK", cloud_lock_file(), 1);
}

static int cloud_run_exec(char *const argv[], const char *stdin_data, char *out, size_t osz, int timeout_ms) {
    int in_p[2] = {-1, -1}, out_p[2] = {-1, -1};
    if (stdin_data && pipe(in_p) < 0) return -1;
    if (pipe(out_p) < 0) {
        if (in_p[0] >= 0) { close(in_p[0]); close(in_p[1]); }
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        if (in_p[0] >= 0) { close(in_p[0]); close(in_p[1]); }
        close(out_p[0]); close(out_p[1]);
        return -1;
    }
    if (pid == 0) {
        (void)setsid();
        if (in_p[0] >= 0) {
            close(in_p[1]);
            dup2(in_p[0], STDIN_FILENO);
            close(in_p[0]);
        } else {
            int dn0 = open("/dev/null", O_RDONLY);
            if (dn0 >= 0) { dup2(dn0, STDIN_FILENO); close(dn0); }
        }
        close(out_p[0]);
        dup2(out_p[1], STDOUT_FILENO);
        close(out_p[1]);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        close_extra_fds();
        cloud_child_setenv();
        execv(argv[0], argv);
        _exit(127);
    }
    if (in_p[0] >= 0) {
        close(in_p[0]);
        if (stdin_data[0]) {
            (void)write_all(in_p[1], stdin_data, strlen(stdin_data));
            (void)write_all(in_p[1], "\n", 1);
        }
        close(in_p[1]);
    }
    close(out_p[1]);
    int fl = fcntl(out_p[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(out_p[0], F_SETFL, fl | O_NONBLOCK);
    int64_t deadline = mono_now_ms() + (int64_t)timeout_ms;
    size_t total = 0;
    bool timed_out = false;
    while (total + 1 < osz) {
        int64_t rem = deadline - mono_now_ms();
        if (rem <= 0) { timed_out = true; break; }
        struct pollfd p = { .fd = out_p[0], .events = POLLIN };
        int pr = poll(&p, 1, (int)(rem > 500 ? 500 : rem));
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) continue;
        ssize_t n = read(out_p[0], out + total, osz - 1 - total);
        if (n > 0) total += (size_t)n;
        else if (n == 0) break;
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
    }
    out[total] = '\0';
    close(out_p[0]);
    if (timed_out) {
        (void)kill(-pid, SIGTERM);
        usleep(100000);
        (void)kill(-pid, SIGKILL);
        (void)waitpid(pid, NULL, WNOHANG);
        return -2;
    }
    int status = 0;
    for (int i = 0; i < 30; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (r < 0 && errno == ECHILD) return 0;
        usleep(10000);
    }
    (void)kill(-pid, SIGKILL);
    (void)waitpid(pid, NULL, WNOHANG);
    return -2;
}

static pid_t cloud_spawn_detached(char *const argv[]) {
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) return -1;
    pid_t mid = fork();
    if (mid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (mid == 0) {
        close(pfd[0]);
        (void)setsid();
        pid_t gpid = fork();
        if (gpid < 0) {
            close(pfd[1]);
            _exit(127);
        }
        if (gpid > 0) {
            size_t off = 0;
            const uint8_t *bp = (const uint8_t *)&gpid;
            while (off < sizeof(gpid)) {
                ssize_t w = write(pfd[1], bp + off, sizeof(gpid) - off);
                if (w < 0 && errno == EINTR) continue;
                if (w <= 0) break;
                off += (size_t)w;
            }
            close(pfd[1]);
            _exit(0);
        }
        /* Grandchild: write PID file and keep pfd[1] (O_CLOEXEC) open until execv() completes */
        int pidfd = open(cloud_pid_file(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (pidfd >= 0) {
            char pb[32];
            int pn = snprintf(pb, sizeof(pb), "%d\n", (int)getpid());
            if (pn > 0) { ssize_t wr = write(pidfd, pb, (size_t)pn); (void)wr; }
            close(pidfd);
        }
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) {
            if (dn != STDIN_FILENO)  dup2(dn, STDIN_FILENO);
            if (dn != STDOUT_FILENO) dup2(dn, STDOUT_FILENO);
            if (dn != STDERR_FILENO) dup2(dn, STDERR_FILENO);
            if (dn > STDERR_FILENO && dn != pfd[1]) close(dn);
        }
        long max_fd = sysconf(_SC_OPEN_MAX);
        if (max_fd < 256 || max_fd > 4096) max_fd = 1024;
        for (int fd = 3; fd < (int)max_fd; fd++) {
            if (fd != pfd[1]) close(fd);
        }
        cloud_child_setenv();
        execv(argv[0], argv);
        unlink(cloud_pid_file());
        _exit(127);
    }
    close(pfd[1]);
    pid_t gpid = -1;
    size_t off = 0;
    uint8_t *bp = (uint8_t *)&gpid;
    while (off < sizeof(gpid)) {
        ssize_t r = read(pfd[0], bp + off, sizeof(gpid) - off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        off += (size_t)r;
    }
    if (off != sizeof(gpid)) gpid = -1;
    /* Wait for EOF on pfd[0] (grandchild closed O_CLOEXEC pipe on execv or exited) */
    char drain;
    for (;;) {
        ssize_t r = read(pfd[0], &drain, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
    }
    close(pfd[0]);
    while (waitpid(mid, NULL, 0) < 0 && errno == EINTR) {}
    return (gpid > 0) ? gpid : -1;
}

static pid_t cloud_active_pid(void) {
    char buf[64] = "";
    int fd = open(cloud_pid_file(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    pid_t pid = (pid_t)strtol(buf, NULL, 10);
    if (pid <= 1 || kill(pid, 0) != 0) return 0;
    char cmdp[80], cmdline[256] = "";
    snprintf(cmdp, sizeof(cmdp), "/proc/%d/cmdline", (int)pid);
    fd = open(cmdp, O_RDONLY);
    if (fd >= 0) {
        ssize_t cn = read(fd, cmdline, sizeof(cmdline) - 1);
        close(fd);
        if (cn > 0) {
            for (ssize_t i = 0; i < cn - 1; i++) {
                if (cmdline[i] == '\0') cmdline[i] = ' ';
            }
            cmdline[cn] = '\0';
            if (!strstr(cmdline, "korra-cloudd")) return 0;
        }
    }
    return pid;
}

static int cloud_load_accounts(cw_cloud_account_t *arr, int max_n) {
    int count = 0;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/cloud/accounts.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    char line[2048];
    cw_cloud_account_t *cur = NULL;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcmp(line, "[account]")) {
            if (count >= max_n) { cur = NULL; continue; }
            cur = &arr[count++];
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
        if (!strcmp(k, "id"))                    snprintf(cur->id, sizeof(cur->id), "%.47s", v);
        else if (!strcmp(k, "name"))             snprintf(cur->name, sizeof(cur->name), "%.63s", v);
        else if (!strcmp(k, "provider"))         snprintf(cur->provider, sizeof(cur->provider), "%.23s", v);
        else if (!strcmp(k, "client_id"))        snprintf(cur->client_id, sizeof(cur->client_id), "%.255s", v);
        else if (!strcmp(k, "client_secret"))    snprintf(cur->client_secret, sizeof(cur->client_secret), "%.255s", v);
        else if (!strcmp(k, "access_token"))     snprintf(cur->access_token, sizeof(cur->access_token), "%.1023s", v);
        else if (!strcmp(k, "refresh_token"))    snprintf(cur->refresh_token, sizeof(cur->refresh_token), "%.1023s", v);
        else if (!strcmp(k, "token_expiry"))     cur->token_expiry = strtoll(v, NULL, 10);
        else if (!strcmp(k, "email"))            snprintf(cur->email, sizeof(cur->email), "%.159s", v);
        else if (!strcmp(k, "quota_total"))      cur->quota_total = strtoll(v, NULL, 10);
        else if (!strcmp(k, "quota_used"))       cur->quota_used = strtoll(v, NULL, 10);
        else if (!strcmp(k, "quota_trash"))      cur->quota_trash = strtoll(v, NULL, 10);
        else if (!strcmp(k, "device_code"))      snprintf(cur->device_code, sizeof(cur->device_code), "%.511s", v);
        else if (!strcmp(k, "user_code"))        snprintf(cur->user_code, sizeof(cur->user_code), "%.63s", v);
        else if (!strcmp(k, "verification_url")) snprintf(cur->verification_url, sizeof(cur->verification_url), "%.255s", v);
        else if (!strcmp(k, "device_expires"))   cur->device_expires = strtoll(v, NULL, 10);
        else if (!strcmp(k, "device_interval"))  cur->device_interval = atoi(v);
        else if (!strcmp(k, "pkce_verifier"))    snprintf(cur->pkce_verifier, sizeof(cur->pkce_verifier), "%.159s", v);
        else if (!strcmp(k, "pkce_redirect"))    snprintf(cur->pkce_redirect, sizeof(cur->pkce_redirect), "%.255s", v);
    }
    fclose(f);
    return count;
}

static bool cloud_save_accounts(cw_cloud_account_t *arr, int count) {
    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    cloud_ensure_cfg_dir(dir);
    snprintf(path, sizeof(path), "%.4000s/accounts.conf", dir);
    snprintf(tmp, sizeof(tmp), "%.4000s/.accounts.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return false; }
    for (int i = 0; i < count; i++) {
        cw_cloud_account_t *a = &arr[i];
        cloud_strip_ctl(a->name); cloud_strip_ctl(a->email);
        cloud_strip_ctl(a->client_id); cloud_strip_ctl(a->client_secret);
        fprintf(f,
                "[account]\n"
                "id=%s\nname=%s\nprovider=%s\nclient_id=%s\nclient_secret=%s\n"
                "access_token=%s\nrefresh_token=%s\ntoken_expiry=%lld\n"
                "email=%s\nquota_total=%lld\nquota_used=%lld\nquota_trash=%lld\n"
                "device_code=%s\nuser_code=%s\nverification_url=%s\ndevice_expires=%lld\n"
                "device_interval=%d\npkce_verifier=%s\npkce_redirect=%s\n",
                a->id, a->name, a->provider, a->client_id, a->client_secret,
                a->access_token, a->refresh_token, (long long)a->token_expiry,
                a->email, (long long)a->quota_total, (long long)a->quota_used, (long long)a->quota_trash,
                a->device_code, a->user_code, a->verification_url, (long long)a->device_expires,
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

static int cloud_load_jobs(cw_cloud_job_t *arr, int max_n) {
    int count = 0;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/cloud/jobs.conf", g_cfg_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    char line[2048];
    cw_cloud_job_t *cur = NULL;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strcmp(line, "[job]")) {
            if (count >= max_n) { cur = NULL; continue; }
            cur = &arr[count++];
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
        if (!strcmp(k, "id"))                    snprintf(cur->id, sizeof(cur->id), "%.47s", v);
        else if (!strcmp(k, "name"))             snprintf(cur->name, sizeof(cur->name), "%.63s", v);
        else if (!strcmp(k, "account_id"))       snprintf(cur->account_id, sizeof(cur->account_id), "%.47s", v);
        else if (!strcmp(k, "local_path"))       snprintf(cur->local_path, sizeof(cur->local_path), "%.511s", v);
        else if (!strcmp(k, "remote_prefix"))    snprintf(cur->remote_prefix, sizeof(cur->remote_prefix), "%.255s", v);
        else if (!strcmp(k, "sync_mode"))        snprintf(cur->sync_mode, sizeof(cur->sync_mode), "%.15s", v);
        else if (!strcmp(k, "encrypt_mode"))     snprintf(cur->encrypt_mode, sizeof(cur->encrypt_mode), "%.15s", v);
        else if (!strcmp(k, "crypt_password"))   snprintf(cur->crypt_password, sizeof(cur->crypt_password), "%.255s", v);
        else if (!strcmp(k, "crypt_salt"))       snprintf(cur->crypt_salt, sizeof(cur->crypt_salt), "%.255s", v);
        else if (!strcmp(k, "exclude_hidden"))   cur->exclude_hidden = (atoi(v) != 0);
        else if (!strcmp(k, "exclude_patterns")) snprintf(cur->exclude_patterns, sizeof(cur->exclude_patterns), "%.511s", v);
        else if (!strcmp(k, "retain_days"))      cur->retain_days = atoi(v);
        else if (!strcmp(k, "max_snapshots"))    cur->max_snapshots = atoi(v);
        else if (!strcmp(k, "schedule"))         snprintf(cur->schedule, sizeof(cur->schedule), "%.15s", v);
        else if (!strcmp(k, "sched_hour"))       cur->sched_hour = atoi(v);
        else if (!strcmp(k, "power_guard"))      cur->power_guard = (atoi(v) != 0);
        else if (!strcmp(k, "trusted_ssids"))    snprintf(cur->trusted_ssids, sizeof(cur->trusted_ssids), "%.255s", v);
        else if (!strcmp(k, "bwlimit_kbps"))     cur->bwlimit_kbps = atoi(v);
        else if (!strcmp(k, "enabled"))          cur->enabled = (atoi(v) != 0);
        else if (!strcmp(k, "last_run_at"))      cur->last_run_at = strtoll(v, NULL, 10);
        else if (!strcmp(k, "last_status"))      snprintf(cur->last_status, sizeof(cur->last_status), "%.31s", v);
        else if (!strcmp(k, "last_error"))       snprintf(cur->last_error, sizeof(cur->last_error), "%.199s", v);
    }
    fclose(f);
    return count;
}

static bool cloud_save_jobs(cw_cloud_job_t *arr, int count) {
    char dir[PATH_MAX], path[PATH_MAX], tmp[PATH_MAX];
    cloud_ensure_cfg_dir(dir);
    snprintf(path, sizeof(path), "%.4000s/jobs.conf", dir);
    snprintf(tmp, sizeof(tmp), "%.4000s/.jobs.conf.tmp", dir);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return false; }
    for (int i = 0; i < count; i++) {
        cw_cloud_job_t *j = &arr[i];
        cloud_strip_ctl(j->name); cloud_strip_ctl(j->local_path);
        cloud_strip_ctl(j->remote_prefix); cloud_strip_ctl(j->exclude_patterns);
        cloud_strip_ctl(j->trusted_ssids); cloud_strip_ctl(j->crypt_password);
        cloud_strip_ctl(j->crypt_salt); cloud_strip_ctl(j->last_error);
        fprintf(f,
                "[job]\n"
                "id=%s\nname=%s\naccount_id=%s\nlocal_path=%s\nremote_prefix=%s\n"
                "sync_mode=%s\nencrypt_mode=%s\ncrypt_password=%s\ncrypt_salt=%s\n"
                "exclude_hidden=%d\nexclude_patterns=%s\nretain_days=%d\nmax_snapshots=%d\n"
                "schedule=%s\nsched_hour=%d\npower_guard=%d\ntrusted_ssids=%s\n"
                "bwlimit_kbps=%d\nenabled=%d\nlast_run_at=%lld\n"
                "last_status=%s\nlast_error=%s\n",
                j->id, j->name, j->account_id, j->local_path, j->remote_prefix,
                j->sync_mode, j->encrypt_mode, j->crypt_password, j->crypt_salt,
                j->exclude_hidden ? 1 : 0, j->exclude_patterns, j->retain_days, j->max_snapshots,
                j->schedule, j->sched_hour, j->power_guard ? 1 : 0, j->trusted_ssids,
                j->bwlimit_kbps, j->enabled ? 1 : 0, (long long)j->last_run_at,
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

#ifdef KORRA_SQLITE
static sqlite3 *cloud_open_db_ro(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%.4000s/.korraos/cloud/cloud.db", g_data_root);
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 1500);
    return db;
}
#endif

static bool cloud_sb_append(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t sl = strlen(s);
    if (*len + sl + 1 > *cap) {
        size_t ncap = (*cap ? *cap * 2 : 4096);
        while (ncap < *len + sl + 1) ncap *= 2;
        if (ncap > 2 * 1024 * 1024) return false;
        char *nb = (char *)realloc(*buf, ncap);
        if (!nb) return false;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, s, sl);
    *len += sl;
    (*buf)[*len] = '\0';
    return true;
}

static bool cloud_sb_printf(char **buf, size_t *len, size_t *cap, const char *fmt, ...) {
    char stack[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(stack, sizeof(stack), fmt, ap);
    va_end(ap);
    if (n < 0) return false;
    if ((size_t)n < sizeof(stack)) return cloud_sb_append(buf, len, cap, stack);
    char *heap = (char *)malloc((size_t)n + 1);
    if (!heap) return false;
    va_start(ap, fmt);
    vsnprintf(heap, (size_t)n + 1, fmt, ap);
    va_end(ap);
    bool ok = cloud_sb_append(buf, len, cap, heap);
    free(heap);
    return ok;
}

static void cloud_handle_status(int fd) {
    cw_cloud_account_t *accs = (cw_cloud_account_t *)calloc(CLOUD_MAX_ACCOUNTS, sizeof(*accs));
    cw_cloud_job_t *jobs = (cw_cloud_job_t *)calloc(CLOUD_MAX_JOBS, sizeof(*jobs));
    if (!accs || !jobs) {
        free(accs); free(jobs);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        return;
    }
    int n_acc = cloud_load_accounts(accs, CLOUD_MAX_ACCOUNTS);
    int n_job = cloud_load_jobs(jobs, CLOUD_MAX_JOBS);

#ifdef KORRA_SQLITE
    sqlite3 *db = cloud_open_db_ro();
#endif
    char *out = NULL; size_t olen = 0, ocap = 0;
    char def_cid[256] = "", def_sec[256] = "", def_src[16] = "", def_hint[80] = "", edef_hint[160] = "";
    bool def_ok = cloud_load_oauth_default("gdrive", def_cid, def_sec, def_src);
    cloud_mask_client_id(def_cid, def_hint);
    json_escape(def_hint, edef_hint, sizeof(edef_hint));
    char cb_urls[4][256];
    int n_cb = cloud_detect_callback_urls(cb_urls);

    cloud_sb_printf(&out, &olen, &ocap,
        "{\"ok\":true,\"providers\":["
        "{\"id\":\"gdrive\",\"name\":\"Google Drive (API v3)\",\"auth_modes\":[\"callback\",\"device\",\"pkce\"],\"default_prefix\":\"KorraOS-Backup\"}"
        "],\"oauth_defaults\":{\"gdrive\":{\"configured\":%s,\"source\":\"%s\",\"client_id_hint\":\"%s\"}},\"callback_urls\":[",
        def_ok ? "true" : "false", def_src, edef_hint);
    for (int i = 0; i < n_cb; i++) {
        char ecu[600];
        json_escape(cb_urls[i], ecu, sizeof(ecu));
        if (i > 0) cloud_sb_append(&out, &olen, &ocap, ",");
        cloud_sb_printf(&out, &olen, &ocap, "\"%s\"", ecu);
    }
    cloud_sb_append(&out, &olen, &ocap, "],\"accounts\":[");

    for (int i = 0; i < n_acc; i++) {
        cw_cloud_account_t *a = &accs[i];
        bool uses_def = !a->client_id[0];
        char en[256], eid[128], ecid[600], eem[400], euc[160], euv[600];
        json_escape(a->id, eid, sizeof(eid));
        json_escape(a->name, en, sizeof(en));
        json_escape(a->client_id, ecid, sizeof(ecid));
        json_escape(a->email, eem, sizeof(eem));
        json_escape(a->user_code, euc, sizeof(euc));
        json_escape(a->verification_url, euv, sizeof(euv));
        if (i > 0) cloud_sb_append(&out, &olen, &ocap, ",");
        cloud_sb_printf(&out, &olen, &ocap,
            "{\"id\":\"%s\",\"name\":\"%s\",\"provider\":\"%s\",\"client_id\":\"%s\","
            "\"use_default_client\":%s,\"has_secret\":%s,\"has_token\":%s,\"email\":\"%s\","
            "\"quota_total\":%lld,\"quota_used\":%lld,\"quota_trash\":%lld,"
            "\"user_code\":\"%s\",\"verification_url\":\"%s\","
            "\"device_expires\":%lld,\"device_interval\":%d}",
            eid, en, a->provider, ecid,
            uses_def ? "true" : "false",
            (a->client_secret[0] || (uses_def && def_sec[0])) ? "true" : "false",
            (a->refresh_token[0] || a->access_token[0]) ? "true" : "false",
            eem, (long long)a->quota_total, (long long)a->quota_used, (long long)a->quota_trash,
            euc, euv, (long long)a->device_expires, a->device_interval);
    }

    cloud_sb_append(&out, &olen, &ocap, "],\"jobs\":[");
    for (int i = 0; i < n_job; i++) {
        cw_cloud_job_t *j = &jobs[i];
        int64_t t_files = 0, t_bytes = 0, s_cnt = 0, v_bytes = 0;
#ifdef KORRA_SQLITE
        if (db) {
            sqlite3_stmt *st = NULL;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*),COALESCE(SUM(size),0) FROM cloud_files WHERE job_id=?", -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, j->id, -1, SQLITE_STATIC);
                if (sqlite3_step(st) == SQLITE_ROW) {
                    t_files = sqlite3_column_int64(st, 0);
                    t_bytes = sqlite3_column_int64(st, 1);
                }
                sqlite3_finalize(st);
            }
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*),COALESCE(SUM(bytes_versions),0) FROM cloud_snapshots WHERE job_id=?", -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, j->id, -1, SQLITE_STATIC);
                if (sqlite3_step(st) == SQLITE_ROW) {
                    s_cnt = sqlite3_column_int64(st, 0);
                    v_bytes = sqlite3_column_int64(st, 1);
                }
                sqlite3_finalize(st);
            }
        }
#endif
        char eid[128], en[256], eaid[128], elp[1200], erp[600], epat[1200], ess[600], els[80], ele[512];
        json_escape(j->id, eid, sizeof(eid));
        json_escape(j->name, en, sizeof(en));
        json_escape(j->account_id, eaid, sizeof(eaid));
        json_escape(j->local_path, elp, sizeof(elp));
        json_escape(j->remote_prefix, erp, sizeof(erp));
        json_escape(j->exclude_patterns, epat, sizeof(epat));
        json_escape(j->trusted_ssids, ess, sizeof(ess));
        json_escape(j->last_status, els, sizeof(els));
        json_escape(j->last_error, ele, sizeof(ele));
        if (i > 0) cloud_sb_append(&out, &olen, &ocap, ",");
        cloud_sb_printf(&out, &olen, &ocap,
            "{\"id\":\"%s\",\"name\":\"%s\",\"account_id\":\"%s\",\"local_path\":\"%s\","
            "\"remote_prefix\":\"%s\",\"sync_mode\":\"%s\",\"encrypt_mode\":\"%s\","
            "\"has_password\":%s,\"has_salt\":%s,\"exclude_hidden\":%s,\"exclude_patterns\":\"%s\","
            "\"retain_days\":%d,\"max_snapshots\":%d,\"schedule\":\"%s\",\"sched_hour\":%d,"
            "\"power_guard\":%s,\"trusted_ssids\":\"%s\",\"bwlimit_kbps\":%d,\"enabled\":%s,"
            "\"last_run_at\":%lld,\"last_status\":\"%s\",\"last_error\":\"%s\","
            "\"tracked_files\":%lld,\"tracked_bytes\":%lld,\"snapshot_count\":%lld,\"versions_bytes\":%lld}",
            eid, en, eaid, elp, erp, j->sync_mode, j->encrypt_mode,
            j->crypt_password[0] ? "true" : "false",
            j->crypt_salt[0] ? "true" : "false",
            j->exclude_hidden ? "true" : "false", epat,
            j->retain_days, j->max_snapshots, j->schedule, j->sched_hour,
            j->power_guard ? "true" : "false", ess, j->bwlimit_kbps, j->enabled ? "true" : "false",
            (long long)j->last_run_at, els, ele,
            (long long)t_files, (long long)t_bytes, (long long)s_cnt, (long long)v_bytes);
    }
#ifdef KORRA_SQLITE
    if (db) sqlite3_close(db);
#endif

    pid_t apid = cloud_active_pid();
    char st_raw[2600] = "";
    int sfd = open(cloud_status_file(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (sfd >= 0) {
        ssize_t sn = read(sfd, st_raw, sizeof(st_raw) - 1);
        close(sfd);
        if (sn > 0) {
            st_raw[sn] = '\0';
            while (sn > 0 && (st_raw[sn - 1] == '\n' || st_raw[sn - 1] == '\r' || st_raw[sn - 1] == ' '))
                st_raw[--sn] = '\0';
        }
    }
    cloud_sb_append(&out, &olen, &ocap, "],\"worker\":");
    if (st_raw[0] == '{') {
        if (apid > 0) {
            const char *pos = strstr(st_raw, "\"running\":false");
            if (pos) {
                size_t pref = (size_t)(pos - st_raw);
                char patched[2700];
                snprintf(patched, sizeof(patched), "%.*s\"running\":true%s", (int)pref, st_raw, pos + 15);
                cloud_sb_append(&out, &olen, &ocap, patched);
            } else {
                cloud_sb_append(&out, &olen, &ocap, st_raw);
            }
        } else {
            /* Force running:false if PID is no longer alive */
            const char *pos = strstr(st_raw, "\"running\":true");
            if (pos) {
                size_t pref = (size_t)(pos - st_raw);
                char patched[2700];
                snprintf(patched, sizeof(patched), "%.*s\"running\":false%s", (int)pref, st_raw, pos + 14);
                cloud_sb_append(&out, &olen, &ocap, patched);
            } else {
                cloud_sb_append(&out, &olen, &ocap, st_raw);
            }
        }
    } else {
        cloud_sb_printf(&out, &olen, &ocap,
            "{\"running\":%s,\"job_id\":\"\",\"phase\":\"%s\",\"file\":\"\","
            "\"file_done\":0,\"file_total\":0,\"bytes_done\":0,\"bytes_total\":0,"
            "\"speed_bps\":0,\"files_done\":0,\"files_total\":0,\"updated_at\":0,\"error\":\"\"}",
            apid > 0 ? "true" : "false", apid > 0 ? "running" : "idle");
    }
    cloud_sb_printf(&out, &olen, &ocap, ",\"worker_pid\":%d}", (int)apid);
    send_json(fd, 200, "OK", out ? out : "{\"ok\":false}");
    free(out);
    free(accs);
    free(jobs);
}

static void cloud_handle_folders(int fd, const char *qs) {
    char raw_path[PATH_MAX] = "";
    (void)query_param(qs, "path", raw_path, sizeof(raw_path));
    char root_real[PATH_MAX];
    if (!realpath(g_data_root, root_real)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"data_root_unavailable\"}");
        return;
    }
    size_t rlen = strlen(root_real);
    const char *rel = raw_path;
    if (rel[0] == '/') {
        if (strncmp(rel, root_real, rlen) == 0 && (rel[rlen] == '\0' || rel[rlen] == '/')) {
            rel += rlen;
            if (*rel == '/') rel++;
        } else if (strncmp(rel, g_data_root, strlen(g_data_root)) == 0 &&
                   (rel[strlen(g_data_root)] == '\0' || rel[strlen(g_data_root)] == '/')) {
            rel += strlen(g_data_root);
            if (*rel == '/') rel++;
        } else {
            send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"path_outside_data_root\"}");
            return;
        }
    }
    while (*rel == '/') rel++;
    if (!cloud_safe_rel(rel)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    char target_real[PATH_MAX];
    if (!resolve_jailed_path(g_data_root, rel, target_real, sizeof(target_real), false)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"folder_not_found\"}");
        return;
    }
    DIR *d = opendir(target_real);
    if (!d) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"open_dir_failed\"}");
        return;
    }
    char rel_norm[PATH_MAX] = "";
    if (strlen(target_real) > rlen)
        snprintf(rel_norm, sizeof(rel_norm), "%.3900s", target_real + rlen + (target_real[rlen] == '/' ? 1 : 0));
    char parent[PATH_MAX] = "";
    if (rel_norm[0]) {
        snprintf(parent, sizeof(parent), "%s", rel_norm);
        char *sl = strrchr(parent, '/');
        if (sl) *sl = '\0'; else parent[0] = '\0';
    }

    char *out = NULL; size_t olen = 0, ocap = 0;
    char er[1200], ep[1200], ea[1200], epar[1200];
    json_escape(root_real, er, sizeof(er));
    json_escape(rel_norm, ep, sizeof(ep));
    json_escape(target_real, ea, sizeof(ea));
    json_escape(parent, epar, sizeof(epar));
    cloud_sb_printf(&out, &olen, &ocap,
        "{\"ok\":true,\"root\":\"%s\",\"path\":\"%s\",\"abs_path\":\"%s\",\"parent\":\"%s\",\"folders\":[",
        er, ep, ea, epar);

    struct dirent *de;
    bool first = true;
    int shown = 0;
    while ((de = readdir(d)) != NULL && shown < 400) {
        if (de->d_name[0] == '.') continue; /* Strictly hide hidden folders & . / .. */
        if (!strcmp(de->d_name, ".korraos") || !strcmp(de->d_name, ".korra-syncthing") ||
            !strcmp(de->d_name, ".korra-vaults") || !strcmp(de->d_name, ".korra-trash")) continue;
        char child[PATH_MAX];
        int cn = snprintf(child, sizeof(child), "%.3500s/%.512s", target_real, de->d_name);
        if (cn <= 0 || (size_t)cn >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0 || !S_ISDIR(st.st_mode)) continue; /* Reject symlinks */
        char crel[PATH_MAX];
        if (rel_norm[0]) snprintf(crel, sizeof(crel), "%.2000s/%.512s", rel_norm, de->d_name);
        else snprintf(crel, sizeof(crel), "%.512s", de->d_name);
        char efn[1200], ecr[1200], eca[1200];
        json_escape(de->d_name, efn, sizeof(efn));
        json_escape(crel, ecr, sizeof(ecr));
        json_escape(child, eca, sizeof(eca));
        if (!first) cloud_sb_append(&out, &olen, &ocap, ",");
        first = false;
        cloud_sb_printf(&out, &olen, &ocap,
            "{\"name\":\"%s\",\"rel_path\":\"%s\",\"abs_path\":\"%s\"}", efn, ecr, eca);
        shown++;
    }
    closedir(d);
    cloud_sb_append(&out, &olen, &ocap, "]}");
    send_json(fd, 200, "OK", out ? out : "{\"ok\":false}");
    free(out);
}

static void cloud_handle_oauth_defaults(int fd, const char *body) {
    char prov[24] = "gdrive", cid[256] = "", csec[256] = "";
    (void)json_get_str(body, "provider", prov, sizeof(prov));
    (void)json_get_str(body, "client_id", cid, sizeof(cid));
    (void)json_get_str(body, "client_secret", csec, sizeof(csec));
    if (!cloud_valid_provider(prov)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"unsupported_provider\"}");
        return;
    }
    if (!cloud_save_oauth_default(prov, cid, csec)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void cloud_handle_account_save(int fd, const char *body) {
    char id[48] = "", name[64] = "", prov[24] = "gdrive";
    char cid[256] = "", csec[256] = "";
    bool save_def = false;
    (void)json_get_str(body, "id", id, sizeof(id));
    (void)json_get_str(body, "name", name, sizeof(name));
    (void)json_get_str(body, "provider", prov, sizeof(prov));
    (void)json_get_str(body, "client_id", cid, sizeof(cid));
    (void)json_get_str(body, "client_secret", csec, sizeof(csec));
    (void)remote_json_get_bool(body, "save_as_default", &save_def);
    cloud_strip_ctl(name); cloud_strip_ctl(cid); cloud_strip_ctl(csec);

    if (!cloud_valid_provider(prov)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"unsupported_provider\"}");
        return;
    }
    if (!name[0]) snprintf(name, sizeof(name), "Google Drive");
    char def_cid[256] = "", def_sec[256] = "", def_src[16] = "";
    bool has_def = cloud_load_oauth_default(prov, def_cid, def_sec, def_src);
    if (!cid[0] && !has_def) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_client_id\"}");
        return;
    }
    if (id[0] && !cloud_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }

    cw_cloud_account_t *accs = (cw_cloud_account_t *)calloc(CLOUD_MAX_ACCOUNTS, sizeof(*accs));
    if (!accs) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    int n = cloud_load_accounts(accs, CLOUD_MAX_ACCOUNTS);
    cw_cloud_account_t *dst = NULL;
    if (id[0]) {
        for (int i = 0; i < n; i++) if (!strcmp(accs[i].id, id)) { dst = &accs[i]; break; }
    }
    if (!dst) {
        if (n >= CLOUD_MAX_ACCOUNTS) {
            free(accs);
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"too_many_accounts\"}");
            return;
        }
        dst = &accs[n++];
        memset(dst, 0, sizeof(*dst));
        if (id[0]) snprintf(dst->id, sizeof(dst->id), "%.44s", id);
        else cloud_rand_id(dst->id);
        dst->device_interval = 5;
    }
    snprintf(dst->name, sizeof(dst->name), "%.63s", name);
    snprintf(dst->provider, sizeof(dst->provider), "%.23s", prov);
    if (cid[0]) {
        snprintf(dst->client_id, sizeof(dst->client_id), "%.255s", cid);
        if (csec[0]) snprintf(dst->client_secret, sizeof(dst->client_secret), "%.255s", csec);
        if (save_def || !has_def) (void)cloud_save_oauth_default(prov, cid, csec);
    } else {
        dst->client_id[0] = '\0';
        dst->client_secret[0] = '\0';
    }

    bool ok = cloud_save_accounts(accs, n);
    char eid[128];
    json_escape(dst->id, eid, sizeof(eid));
    free(accs);
    if (!ok) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char resp[256];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"id\":\"%s\"}", eid);
    send_json(fd, 200, "OK", resp);
}

static void cloud_handle_account_delete(int fd, const char *body) {
    char id[48] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !cloud_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    cw_cloud_job_t *jobs = (cw_cloud_job_t *)calloc(CLOUD_MAX_JOBS, sizeof(*jobs));
    cw_cloud_account_t *accs = (cw_cloud_account_t *)calloc(CLOUD_MAX_ACCOUNTS, sizeof(*accs));
    if (!jobs || !accs) { free(jobs); free(accs); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    int nj = cloud_load_jobs(jobs, CLOUD_MAX_JOBS);
    for (int i = 0; i < nj; i++) {
        if (!strcmp(jobs[i].account_id, id)) {
            free(jobs); free(accs);
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"account_in_use\"}");
            return;
        }
    }
    int na = cloud_load_accounts(accs, CLOUD_MAX_ACCOUNTS);
    int w = 0;
    bool found = false;
    for (int i = 0; i < na; i++) {
        if (!strcmp(accs[i].id, id)) { found = true; continue; }
        if (w != i) accs[w] = accs[i];
        w++;
    }
    bool ok = found ? cloud_save_accounts(accs, w) : false;
    free(jobs); free(accs);
    if (!found) send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
    else if (!ok) send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
    else send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void cloud_forward_cli_json(int fd, char *const argv[], const char *stdin_data, int timeout_ms) {
    char out[8192] = "";
    int rc = cloud_run_exec(argv, stdin_data, out, sizeof(out), timeout_ms);
    while (out[0] && (out[strlen(out) - 1] == '\n' || out[strlen(out) - 1] == '\r'))
        out[strlen(out) - 1] = '\0';
    if (out[0] == '{') {
        send_json(fd, rc == 0 ? 200 : 400, rc == 0 ? "OK" : "Bad Request", out);
        return;
    }
    send_json(fd, 502, "Bad Gateway",
              rc == -2 ? "{\"ok\":false,\"error\":\"cloud_worker_timeout\"}"
                       : "{\"ok\":false,\"error\":\"cloud_worker_failed\"}");
}

static void cloud_html_escape(const char *src, char *dst, size_t dsz) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 6 < dsz; i++) {
        char c = src[i];
        if (c == '&')      { memcpy(dst + j, "&amp;", 5); j += 5; }
        else if (c == '<') { memcpy(dst + j, "&lt;", 4); j += 4; }
        else if (c == '>') { memcpy(dst + j, "&gt;", 4); j += 4; }
        else if (c == '"') { memcpy(dst + j, "&quot;", 6); j += 6; }
        else if (c == '\'') { memcpy(dst + j, "&#39;", 5); j += 5; }
        else dst[j++] = c;
    }
    dst[j] = '\0';
}

static void cloud_send_oauth_html(int fd, int code, const char *status, bool ok, const char *msg) {
    bool ru = ui_lang_is_ru();
    char emsg[1024], body[2048];
    cloud_html_escape(msg, emsg, sizeof(emsg));
    snprintf(body, sizeof(body),
        "<!doctype html><html lang=\"%s\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>KorraOS Cloud OAuth</title>"
        "<style>body{margin:0;min-height:100vh;display:flex;align-items:center;justify-content:center;"
        "background:#0f172a;color:#e2e8f0;font-family:system-ui,-apple-system,sans-serif;padding:24px}"
        ".c{max-width:440px;background:#1e293b;border:1px solid %s;border-radius:14px;padding:24px;text-align:center}"
        "h1{font-size:18px;margin:0 0 10px}p{font-size:14px;color:#94a3b8;line-height:1.5;margin:0}</style></head>"
        "<body><div class=\"c\"><h1>%s</h1><p>%s</p></div></body></html>",
        ru ? "ru" : "en",
        ok ? "#22c55e" : "#ef4444",
        ok ? (ru ? "Google Drive подключён" : "Google Drive Connected")
           : (ru ? "Ошибка авторизации" : "Authorization Error"),
        emsg);
    send_http(fd, code, status, "text/html; charset=utf-8", NULL, body, strlen(body));
}

static void cloud_handle_auth_start(int fd, const char *body) {
    char aid[48] = "", mode[16] = "device", redir[256] = "";
    if (!json_get_str(body, "account_id", aid, sizeof(aid)) || !cloud_valid_id(aid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_account_id\"}");
        return;
    }
    (void)json_get_str(body, "mode", mode, sizeof(mode));
    if (!strcmp(mode, "callback")) {
        (void)json_get_str(body, "redirect_uri", redir, sizeof(redir));
        if (!redir[0]) {
            char cbs[4][256];
            if (cloud_detect_callback_urls(cbs) > 0) snprintf(redir, sizeof(redir), "%s", cbs[0]);
        }
        if (!cloud_valid_callback_uri(redir)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_redirect_uri\"}");
            return;
        }
        char state[33] = "";
        if (!cloud_rand_state(state)) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
            return;
        }
        time_t now = time(NULL);
        int slot = 0;
        time_t oldest = g_cloud_oauth_states[0].expires_at;
        for (int i = 0; i < CLOUD_MAX_OAUTH_STATES; i++) {
            if (!g_cloud_oauth_states[i].state[0] || g_cloud_oauth_states[i].expires_at < now) {
                slot = i; break;
            }
            if (g_cloud_oauth_states[i].expires_at < oldest) {
                oldest = g_cloud_oauth_states[i].expires_at; slot = i;
            }
        }
        cw_cloud_oauth_state_t *st = &g_cloud_oauth_states[slot];
        memset(st, 0, sizeof(*st));
        snprintf(st->state, sizeof(st->state), "%.32s", state);
        snprintf(st->account_id, sizeof(st->account_id), "%.47s", aid);
        snprintf(st->redirect_uri, sizeof(st->redirect_uri), "%.255s", redir);
        st->expires_at = now + 600;
        st->status = 0;

        char *argv[] = { (char *)cloud_bin_path(), "--auth-start", aid, "callback", redir, state, NULL };
        char out[8192] = "";
        int rc = cloud_run_exec(argv, NULL, out, sizeof(out), 20000);
        char auth_url[2048] = "";
        if (rc != 0 || !json_get_str(out, "auth_url", auth_url, sizeof(auth_url)) || !auth_url[0]) {
            memset(st, 0, sizeof(*st));
            if (out[0] == '{') send_json(fd, 400, "Bad Request", out);
            else send_json(fd, 502, "Bad Gateway", "{\"ok\":false,\"error\":\"oauth_start_failed\"}");
            return;
        }
        char eau[4096], ered[560];
        json_escape(auth_url, eau, sizeof(eau));
        json_escape(redir, ered, sizeof(ered));
        char resp[4900];
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"mode\":\"callback\",\"auth_url\":\"%s\",\"state\":\"%s\",\"redirect_uri\":\"%s\"}",
                 eau, state, ered);
        send_json(fd, 200, "OK", resp);
        return;
    }
    if (strcmp(mode, "pkce") != 0) snprintf(mode, sizeof(mode), "device");
    char *argv[] = { (char *)cloud_bin_path(), "--auth-start", aid, mode, NULL };
    cloud_forward_cli_json(fd, argv, NULL, 20000);
}

static void cloud_handle_auth_callback_status(int fd, const char *qs) {
    char state[40] = "";
    if (!query_param(qs, "state", state, sizeof(state)) || !cloud_valid_hex32(state)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_state\"}");
        return;
    }
    time_t now = time(NULL);
    cw_cloud_oauth_state_t *hit = NULL;
    for (int i = 0; i < CLOUD_MAX_OAUTH_STATES; i++) {
        cw_cloud_oauth_state_t *s = &g_cloud_oauth_states[i];
        if (!s->state[0]) continue;
        if (s->status == 0 && s->expires_at <= now) continue;
        if (s->status != 0 && now - s->done_at > 120) continue;
        if (ct_streq(s->state, state)) hit = s;
    }
    if (!hit) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"state_not_found\"}");
        return;
    }
    const char *st_s = hit->status == 1 ? "authorized" : (hit->status == 2 ? "error" : "pending");
    char eem[360], eerr[360], resp[900];
    json_escape(hit->email, eem, sizeof(eem));
    json_escape(hit->err, eerr, sizeof(eerr));
    snprintf(resp, sizeof(resp),
             "{\"ok\":true,\"status\":\"%s\",\"email\":\"%s\",\"error\":\"%s\"}",
             st_s, eem, eerr);
    send_json(fd, 200, "OK", resp);
}

static void cloud_handle_oauth_callback(int fd, const char *qs) {
    char state[40] = "", code[1024] = "", errp[160] = "";
    (void)query_param(qs, "state", state, sizeof(state));
    (void)query_param(qs, "code", code, sizeof(code));
    (void)query_param(qs, "error", errp, sizeof(errp));

    bool ru = ui_lang_is_ru();
    if (!cloud_valid_hex32(state)) {
        cloud_send_oauth_html(fd, 400, "Bad Request", false,
                              ru ? "Некорректный параметр state." : "Invalid state parameter.");
        return;
    }
    time_t now = time(NULL);
    cw_cloud_oauth_state_t *hit = NULL;
    for (int i = 0; i < CLOUD_MAX_OAUTH_STATES; i++) {
        cw_cloud_oauth_state_t *s = &g_cloud_oauth_states[i];
        if (!s->state[0] || s->status != 0 || s->expires_at <= now) continue;
        if (ct_streq(s->state, state)) hit = s;
    }
    if (!hit) {
        cloud_send_oauth_html(fd, 400, "Bad Request", false,
                              ru ? "Ссылка авторизации устарела или уже использована."
                                 : "Authorization link has expired or was already used.");
        return;
    }
    /* Consume immediately to block replay */
    hit->status = 2;
    hit->done_at = now;

    if (errp[0] || !code[0]) {
        cloud_strip_ctl(errp);
        snprintf(hit->err, sizeof(hit->err), "%.159s", errp[0] ? errp : "missing_code");
        cloud_send_oauth_html(fd, 400, "Bad Request", false, hit->err);
        return;
    }
    cloud_strip_ctl(code);
    char aid[48];
    snprintf(aid, sizeof(aid), "%.47s", hit->account_id);
    char *argv[] = { (char *)cloud_bin_path(), "--auth-exchange", aid, NULL };
    char out[4096] = "";
    int rc = cloud_run_exec(argv, code, out, sizeof(out), 25000);
    char st_s[32] = "";
    if (rc == 0 && json_get_str(out, "status", st_s, sizeof(st_s)) && !strcmp(st_s, "authorized")) {
        hit->status = 1;
        hit->err[0] = '\0';
        (void)json_get_str(out, "email", hit->email, sizeof(hit->email));
        char msg[384];
        if (hit->email[0])
            snprintf(msg, sizeof(msg),
                     ru ? "Аккаунт %.159s успешно подключён. Можно закрыть эту вкладку — KorraOS обновится автоматически."
                        : "Account %.159s connected successfully. You may close this tab — KorraOS will update automatically.",
                     hit->email);
        else
            snprintf(msg, sizeof(msg), "%s",
                     ru ? "Авторизация завершена. Можно закрыть эту вкладку — KorraOS обновится автоматически."
                        : "Authorization complete. You may close this tab — KorraOS will update automatically.");
        cloud_send_oauth_html(fd, 200, "OK", true, msg);
        return;
    }
    if (!json_get_str(out, "error", hit->err, sizeof(hit->err)) || !hit->err[0])
        snprintf(hit->err, sizeof(hit->err), "exchange_failed");
    cloud_send_oauth_html(fd, 400, "Bad Request", false, hit->err);
}

static void cloud_handle_auth_poll(int fd, const char *body) {
    char aid[48] = "";
    if (!json_get_str(body, "account_id", aid, sizeof(aid)) || !cloud_valid_id(aid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_account_id\"}");
        return;
    }
    char *argv[] = { (char *)cloud_bin_path(), "--auth-poll", aid, NULL };
    cloud_forward_cli_json(fd, argv, NULL, 20000);
}

static void cloud_handle_auth_exchange(int fd, const char *body) {
    char aid[48] = "", code[1024] = "";
    if (!json_get_str(body, "account_id", aid, sizeof(aid)) || !cloud_valid_id(aid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_account_id\"}");
        return;
    }
    if (!json_get_str(body, "code", code, sizeof(code)) || !code[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_code\"}");
        return;
    }
    cloud_strip_ctl(code);
    char *argv[] = { (char *)cloud_bin_path(), "--auth-exchange", aid, NULL };
    cloud_forward_cli_json(fd, argv, code, 25000);
}

static void cloud_handle_quota(int fd, const char *body) {
    char aid[48] = "";
    if (!json_get_str(body, "account_id", aid, sizeof(aid)) || !cloud_valid_id(aid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_account_id\"}");
        return;
    }
    char *argv[] = { (char *)cloud_bin_path(), "--quota", aid, NULL };
    cloud_forward_cli_json(fd, argv, NULL, 20000);
}

static void cloud_handle_job_save(int fd, const char *body) {
    char id[48] = "", name[64] = "", aid[48] = "", lpath[512] = "", rpref[256] = "KorraOS-Backup";
    char smode[16] = "versioned", emode[16] = "rclone_crypt", pw[256] = "", salt[256] = "";
    char epat[512] = "", sched[16] = "manual", ssids[256] = "";
    bool ex_hid = true, pguard = true, enabled = true;
    long rdays = 30, maxs = 30, shour = 3, bw = 0;

    (void)json_get_str(body, "id", id, sizeof(id));
    (void)json_get_str(body, "name", name, sizeof(name));
    (void)json_get_str(body, "account_id", aid, sizeof(aid));
    (void)json_get_str(body, "local_path", lpath, sizeof(lpath));
    (void)json_get_str(body, "remote_prefix", rpref, sizeof(rpref));
    (void)json_get_str(body, "sync_mode", smode, sizeof(smode));
    (void)json_get_str(body, "encrypt_mode", emode, sizeof(emode));
    (void)json_get_str(body, "crypt_password", pw, sizeof(pw));
    (void)json_get_str(body, "crypt_salt", salt, sizeof(salt));
    (void)json_get_str(body, "exclude_patterns", epat, sizeof(epat));
    (void)json_get_str(body, "schedule", sched, sizeof(sched));
    (void)json_get_str(body, "trusted_ssids", ssids, sizeof(ssids));
    (void)remote_json_get_bool(body, "exclude_hidden", &ex_hid);
    (void)remote_json_get_bool(body, "power_guard", &pguard);
    (void)remote_json_get_bool(body, "enabled", &enabled);
    (void)json_get_int(body, "retain_days", &rdays);
    (void)json_get_int(body, "max_snapshots", &maxs);
    (void)json_get_int(body, "sched_hour", &shour);
    (void)json_get_int(body, "bwlimit_kbps", &bw);

    if (id[0] && !cloud_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    if (!cloud_valid_id(aid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_account_id\"}");
        return;
    }
    if (strcmp(smode, "versioned") && strcmp(smode, "mirror") && strcmp(smode, "copy"))
        snprintf(smode, sizeof(smode), "versioned");
    if (strcmp(emode, "rclone_crypt") && strcmp(emode, "none"))
        snprintf(emode, sizeof(emode), "rclone_crypt");
    if (strcmp(sched, "manual") && strcmp(sched, "hourly") && strcmp(sched, "every_6h") && strcmp(sched, "daily"))
        snprintf(sched, sizeof(sched), "manual");
    if (rdays < 0) rdays = 0;
    if (rdays > 3650) rdays = 3650;
    if (maxs < 0) maxs = 0;
    if (maxs > 500) maxs = 500;
    if (shour < 0 || shour > 23) shour = 3;
    if (bw < 0) bw = 0;
    if (bw > 200000) bw = 200000;

    /* Validate local_path is jailed inside g_data_root */
    char root_real[PATH_MAX], target_real[PATH_MAX];
    if (!realpath(g_data_root, root_real)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"data_root_unavailable\"}");
        return;
    }
    const char *rel = lpath;
    size_t rlen = strlen(root_real);
    if (rel[0] == '/') {
        if (!strncmp(rel, root_real, rlen) && (rel[rlen] == '\0' || rel[rlen] == '/')) {
            rel += rlen;
            if (*rel == '/') rel++;
        } else if (!strncmp(rel, g_data_root, strlen(g_data_root)) &&
                   (rel[strlen(g_data_root)] == '\0' || rel[strlen(g_data_root)] == '/')) {
            rel += strlen(g_data_root);
            if (*rel == '/') rel++;
        } else {
            send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"path_outside_data_root\"}");
            return;
        }
    }
    if (!cloud_safe_rel(rel) || !resolve_jailed_path(g_data_root, rel, target_real, sizeof(target_real), false)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_local_path\"}");
        return;
    }
    struct stat tst;
    if (stat(target_real, &tst) != 0 || !S_ISDIR(tst.st_mode)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"local_path_not_dir\"}");
        return;
    }

    cw_cloud_account_t *accs = (cw_cloud_account_t *)calloc(CLOUD_MAX_ACCOUNTS, sizeof(*accs));
    cw_cloud_job_t *jobs = (cw_cloud_job_t *)calloc(CLOUD_MAX_JOBS, sizeof(*jobs));
    if (!accs || !jobs) { free(accs); free(jobs); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }

    int na = cloud_load_accounts(accs, CLOUD_MAX_ACCOUNTS);
    bool acc_ok = false;
    for (int i = 0; i < na; i++) if (!strcmp(accs[i].id, aid)) { acc_ok = true; break; }
    secure_zero(accs, CLOUD_MAX_ACCOUNTS * sizeof(*accs));
    free(accs);
    if (!acc_ok) {
        secure_zero(pw, sizeof(pw));
        secure_zero(salt, sizeof(salt));
        secure_zero(jobs, CLOUD_MAX_JOBS * sizeof(*jobs));
        free(jobs);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"account_not_found\"}");
        return;
    }

    int nj = cloud_load_jobs(jobs, CLOUD_MAX_JOBS);
    cw_cloud_job_t *dst = NULL;
    bool is_new = false;
    if (id[0]) {
        for (int i = 0; i < nj; i++) if (!strcmp(jobs[i].id, id)) { dst = &jobs[i]; break; }
    }
    if (!dst) {
        if (nj >= CLOUD_MAX_JOBS) {
            secure_zero(pw, sizeof(pw));
            secure_zero(salt, sizeof(salt));
            secure_zero(jobs, CLOUD_MAX_JOBS * sizeof(*jobs));
            free(jobs);
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"too_many_jobs\"}");
            return;
        }
        dst = &jobs[nj++];
        memset(dst, 0, sizeof(*dst));
        if (id[0]) snprintf(dst->id, sizeof(dst->id), "%.44s", id);
        else cloud_rand_id(dst->id);
        is_new = true;
    }
    if (strcmp(emode, "rclone_crypt") == 0 && (is_new || strcmp(dst->encrypt_mode, "rclone_crypt") != 0) &&
        !pw[0] && !dst->crypt_password[0]) {
        secure_zero(pw, sizeof(pw));
        secure_zero(salt, sizeof(salt));
        secure_zero(jobs, CLOUD_MAX_JOBS * sizeof(*jobs));
        free(jobs);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_crypt_password\"}");
        return;
    }
    if (!name[0]) snprintf(name, sizeof(name), "Backup");
    while (rpref[0] == '/') memmove(rpref, rpref + 1, strlen(rpref));
    if (!rpref[0]) snprintf(rpref, sizeof(rpref), "KorraOS-Backup");

    snprintf(dst->name, sizeof(dst->name), "%.63s", name);
    snprintf(dst->account_id, sizeof(dst->account_id), "%.47s", aid);
    snprintf(dst->local_path, sizeof(dst->local_path), "%.511s", target_real);
    snprintf(dst->remote_prefix, sizeof(dst->remote_prefix), "%.255s", rpref);
    snprintf(dst->sync_mode, sizeof(dst->sync_mode), "%.15s", smode);
    snprintf(dst->encrypt_mode, sizeof(dst->encrypt_mode), "%.15s", emode);
    if (strcmp(emode, "none") == 0) {
        dst->crypt_password[0] = '\0';
        dst->crypt_salt[0] = '\0';
    } else {
        if (pw[0]) snprintf(dst->crypt_password, sizeof(dst->crypt_password), "%.255s", pw);
        if (salt[0]) snprintf(dst->crypt_salt, sizeof(dst->crypt_salt), "%.255s", salt);
    }
    dst->exclude_hidden = ex_hid;
    snprintf(dst->exclude_patterns, sizeof(dst->exclude_patterns), "%.511s", epat);
    dst->retain_days = (int)rdays;
    dst->max_snapshots = (int)maxs;
    snprintf(dst->schedule, sizeof(dst->schedule), "%.15s", sched);
    dst->sched_hour = (int)shour;
    dst->power_guard = pguard;
    snprintf(dst->trusted_ssids, sizeof(dst->trusted_ssids), "%.255s", ssids);
    dst->bwlimit_kbps = (int)bw;
    dst->enabled = enabled;

    bool ok = cloud_save_jobs(jobs, nj);
    char eid[128];
    json_escape(dst->id, eid, sizeof(eid));
    secure_zero(pw, sizeof(pw));
    secure_zero(salt, sizeof(salt));
    secure_zero(jobs, CLOUD_MAX_JOBS * sizeof(*jobs));
    free(jobs);
    if (!ok) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }
    char resp[256];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"id\":\"%s\"}", eid);
    send_json(fd, 200, "OK", resp);
}

static void cloud_handle_job_delete(int fd, const char *body) {
    char id[48] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !cloud_valid_id(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    cw_cloud_job_t *jobs = (cw_cloud_job_t *)calloc(CLOUD_MAX_JOBS, sizeof(*jobs));
    if (!jobs) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    int nj = cloud_load_jobs(jobs, CLOUD_MAX_JOBS);
    int w = 0; bool found = false;
    for (int i = 0; i < nj; i++) {
        if (!strcmp(jobs[i].id, id)) { found = true; continue; }
        if (w != i) jobs[w] = jobs[i];
        w++;
    }
    bool ok = found ? cloud_save_jobs(jobs, w) : false;
    secure_zero(jobs, CLOUD_MAX_JOBS * sizeof(*jobs));
    free(jobs);
    if (!found) send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
    else if (!ok) send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
    else send_json(fd, 200, "OK", "{\"ok\":true}");
}

static void cloud_write_starting_status(const char *jid, const char *phase) {
    char tmp[PATH_MAX], ejid[128], buf[512];
    snprintf(tmp, sizeof(tmp), "%.4000s.tmp", cloud_status_file());
    json_escape(jid ? jid : "", ejid, sizeof(ejid));
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    int n = snprintf(buf, sizeof(buf),
        "{\"running\":true,\"job_id\":\"%s\",\"phase\":\"%s\",\"file\":\"\","
        "\"file_done\":0,\"file_total\":0,\"bytes_done\":0,\"bytes_total\":0,"
        "\"speed_bps\":0,\"files_done\":0,\"files_total\":0,\"updated_at\":%lld,\"error\":\"\"}\n",
        ejid, phase, (long long)time(NULL));
    if (n > 0) { ssize_t w = write(fd, buf, (size_t)n); (void)w; }
    close(fd);
    (void)rename(tmp, cloud_status_file());
}

static void cloud_handle_job_run(int fd, const char *body) {
    char jid[48] = "";
    if (!json_get_str(body, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    if (cloud_active_pid() > 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"already_running\"}");
        return;
    }
    (void)unlink(cloud_stop_file());
    cloud_write_starting_status(jid, "starting");
    char *argv[] = { (char *)cloud_bin_path(), "--run-job", jid, NULL };
    pid_t pid = cloud_spawn_detached(argv);
    if (pid < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"spawn_failed\"}");
        return;
    }
    /* Pre-seed pidfile if worker hasn't written it yet, eliminating the 1-2ms post-exec status race */
    int pfd = open(cloud_pid_file(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (pfd >= 0) {
        char pb[32];
        int pn = snprintf(pb, sizeof(pb), "%d\n", (int)pid);
        if (pn > 0) { ssize_t w = write(pfd, pb, (size_t)pn); (void)w; }
        close(pfd);
    }
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"started\":true,\"pid\":%d}", (int)pid);
    send_json(fd, 200, "OK", resp);
}

static void cloud_handle_job_stop(int fd) {
    int sfd = open(cloud_stop_file(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (sfd >= 0) close(sfd);
    pid_t pid = cloud_active_pid();
    if (pid > 0) (void)kill(pid, SIGTERM);
    send_json(fd, 200, "OK", pid > 0 ? "{\"ok\":true,\"stopping\":true}" : "{\"ok\":true,\"stopping\":false}");
}

static void cloud_handle_job_prune(int fd, const char *body) {
    char jid[48] = "";
    bool dry = false;
    if (!json_get_str(body, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    (void)remote_json_get_bool(body, "dry_run", &dry);
    char *argv_dry[] = { (char *)cloud_bin_path(), "--prune", jid, "--dry-run", NULL };
    char *argv_run[] = { (char *)cloud_bin_path(), "--prune", jid, NULL };
    cloud_forward_cli_json(fd, dry ? argv_dry : argv_run, NULL, 60000);
}

static void cloud_handle_import_tree(int fd, const char *body) {
    char jid[48] = "";
    if (!json_get_str(body, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    char *argv[] = { (char *)cloud_bin_path(), "--import-tree", jid, NULL };
    cloud_forward_cli_json(fd, argv, NULL, 60000);
}

static void cloud_handle_restore(int fd, const char *body) {
    char jid[48] = "", snap[24] = "current", rel[PATH_MAX] = "", mode[16] = "safe";
    if (!json_get_str(body, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    (void)json_get_str(body, "snapshot", snap, sizeof(snap));
    (void)json_get_str(body, "path", rel, sizeof(rel));
    (void)json_get_str(body, "mode", mode, sizeof(mode));
    while (rel[0] == '/') memmove(rel, rel + 1, strlen(rel));
    if (!cloud_valid_snap(snap) || !cloud_safe_rel(rel)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_restore_params\"}");
        return;
    }
    if (strcmp(mode, "overwrite") != 0) snprintf(mode, sizeof(mode), "safe");
    if (cloud_active_pid() > 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"already_running\"}");
        return;
    }
    (void)unlink(cloud_stop_file());
    cloud_write_starting_status(jid, "restoring");
    char *argv[] = { (char *)cloud_bin_path(), "--restore", jid, snap, rel, mode, NULL };
    pid_t pid = cloud_spawn_detached(argv);
    if (pid < 0) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"spawn_failed\"}");
        return;
    }
    /* Pre-seed pidfile if worker hasn't written it yet, eliminating the 1-2ms post-exec status race */
    int pfd = open(cloud_pid_file(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (pfd >= 0) {
        char pb[32];
        int pn = snprintf(pb, sizeof(pb), "%d\n", (int)pid);
        if (pn > 0) { ssize_t w = write(pfd, pb, (size_t)pn); (void)w; }
        close(pfd);
    }
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"started\":true,\"pid\":%d}", (int)pid);
    send_json(fd, 200, "OK", resp);
}

static void cloud_handle_snapshots(int fd, const char *qs) {
    char jid[48] = "";
    if (!query_param(qs, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    char *out = NULL; size_t olen = 0, ocap = 0;
    int64_t cur_files = 0, cur_bytes = 0;
    cloud_sb_append(&out, &olen, &ocap, "{\"ok\":true,\"snapshots\":[");
#ifdef KORRA_SQLITE
    sqlite3 *db = cloud_open_db_ro();
    if (db) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*),COALESCE(SUM(size),0) FROM cloud_files WHERE job_id=?", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
            if (sqlite3_step(st) == SQLITE_ROW) {
                cur_files = sqlite3_column_int64(st, 0);
                cur_bytes = sqlite3_column_int64(st, 1);
            }
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db,
                "SELECT id,ts_label,created_at,files_added,files_modified,files_deleted,bytes_versions "
                "FROM cloud_snapshots WHERE job_id=? ORDER BY id DESC LIMIT 200", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
            bool first = true;
            while (sqlite3_step(st) == SQLITE_ROW) {
                int64_t sid = sqlite3_column_int64(st, 0);
                const char *lbl = (const char *)sqlite3_column_text(st, 1);
                char elbl[80];
                json_escape(lbl ? lbl : "", elbl, sizeof(elbl));
                if (!first) cloud_sb_append(&out, &olen, &ocap, ",");
                first = false;
                cloud_sb_printf(&out, &olen, &ocap,
                    "{\"id\":%lld,\"ts_label\":\"%s\",\"created_at\":%lld,"
                    "\"files_added\":%lld,\"files_modified\":%lld,\"files_deleted\":%lld,\"bytes_versions\":%lld}",
                    (long long)sid, elbl, (long long)sqlite3_column_int64(st, 2),
                    (long long)sqlite3_column_int64(st, 3), (long long)sqlite3_column_int64(st, 4),
                    (long long)sqlite3_column_int64(st, 5), (long long)sqlite3_column_int64(st, 6));
            }
            sqlite3_finalize(st);
        }
        sqlite3_close(db);
    }
#endif
    cloud_sb_printf(&out, &olen, &ocap, "],\"current_files\":%lld,\"current_bytes\":%lld}",
                    (long long)cur_files, (long long)cur_bytes);
    send_json(fd, 200, "OK", out ? out : "{\"ok\":false}");
    free(out);
}

static void cloud_handle_tree(int fd, const char *qs) {
    char jid[48] = "", snap[24] = "current", prefix[PATH_MAX] = "";
    if (!query_param(qs, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    (void)query_param(qs, "snapshot", snap, sizeof(snap));
    (void)query_param(qs, "path", prefix, sizeof(prefix));
    while (prefix[0] == '/') memmove(prefix, prefix + 1, strlen(prefix));
    size_t pl = strlen(prefix);
    while (pl > 0 && prefix[pl - 1] == '/') prefix[--pl] = '\0';
    if (!cloud_valid_snap(snap) || !cloud_safe_rel(prefix)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_params\"}");
        return;
    }

    char *out = NULL; size_t olen = 0, ocap = 0;
    char epref[1200];
    json_escape(prefix, epref, sizeof(epref));
    cloud_sb_printf(&out, &olen, &ocap, "{\"ok\":true,\"path\":\"%s\",\"dirs\":[", epref);

#ifdef KORRA_SQLITE
    sqlite3 *db = cloud_open_db_ro();
    if (db) {
        sqlite3_stmt *st = NULL;
        int sqrc = SQLITE_ERROR;
        char like[PATH_MAX];
        if (prefix[0]) snprintf(like, sizeof(like), "%.3500s/%%", prefix);
        else snprintf(like, sizeof(like), "%%");

        if (!strcmp(snap, "current")) {
            sqrc = sqlite3_prepare_v2(db,
                "SELECT rel_path,size,mtime,'' FROM cloud_files WHERE job_id=? AND rel_path LIKE ? ORDER BY rel_path",
                -1, &st, NULL);
            if (sqrc == SQLITE_OK) {
                sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
                sqlite3_bind_text(st, 2, like, -1, SQLITE_STATIC);
            }
        } else {
            int64_t sid = strtoll(snap, NULL, 10);
            sqrc = sqlite3_prepare_v2(db,
                "SELECT si.rel_path,si.size,si.mtime,si.reason FROM cloud_snapshot_items si "
                "JOIN cloud_snapshots s ON s.id=si.snapshot_id "
                "WHERE s.job_id=? AND si.snapshot_id=? AND si.rel_path LIKE ? ORDER BY si.rel_path",
                -1, &st, NULL);
            if (sqrc == SQLITE_OK) {
                sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
                sqlite3_bind_int64(st, 2, sid);
                sqlite3_bind_text(st, 3, like, -1, SQLITE_STATIC);
            }
        }

        if (sqrc == SQLITE_OK) {
            char **seen_dirs = NULL;
            size_t n_dirs = 0, cap_dirs = 0;
            char *files_buf = NULL; size_t flen = 0, fcap = 0;
            bool first_d = true, first_f = true;
            size_t skip = prefix[0] ? strlen(prefix) + 1 : 0;

            while (sqlite3_step(st) == SQLITE_ROW) {
                const char *rp = (const char *)sqlite3_column_text(st, 0);
                int64_t sz = sqlite3_column_int64(st, 1);
                int64_t mt = sqlite3_column_int64(st, 2);
                const char *rsn = (const char *)sqlite3_column_text(st, 3);
                if (!rp || strlen(rp) <= skip) continue;
                const char *sub = rp + skip;
                const char *sl = strchr(sub, '/');
                if (sl) {
                    size_t dn = (size_t)(sl - sub);
                    if (dn == 0 || dn > 500) continue;
                    char dname[512];
                    memcpy(dname, sub, dn); dname[dn] = '\0';
                    bool dup = false;
                    for (size_t i = 0; i < n_dirs; i++) {
                        if (!strcmp(seen_dirs[i], dname)) { dup = true; break; }
                    }
                    if (dup) continue;
                    if (n_dirs == cap_dirs) {
                        size_t nc = cap_dirs ? cap_dirs * 2 : 32;
                        char **nd = (char **)realloc(seen_dirs, nc * sizeof(char *));
                        if (!nd) continue;
                        seen_dirs = nd; cap_dirs = nc;
                    }
                    seen_dirs[n_dirs++] = strdup(dname);
                    char drel[PATH_MAX];
                    if (prefix[0]) snprintf(drel, sizeof(drel), "%.2000s/%.512s", prefix, dname);
                    else snprintf(drel, sizeof(drel), "%.512s", dname);
                    char edn[1200], edr[1200];
                    json_escape(dname, edn, sizeof(edn));
                    json_escape(drel, edr, sizeof(edr));
                    if (!first_d) cloud_sb_append(&out, &olen, &ocap, ",");
                    first_d = false;
                    cloud_sb_printf(&out, &olen, &ocap, "{\"name\":\"%s\",\"path\":\"%s\"}", edn, edr);
                } else {
                    char efn[1200], efp[1200], ersn[40];
                    json_escape(sub, efn, sizeof(efn));
                    json_escape(rp, efp, sizeof(efp));
                    json_escape(rsn ? rsn : "", ersn, sizeof(ersn));
                    if (!first_f) cloud_sb_append(&files_buf, &flen, &fcap, ",");
                    first_f = false;
                    cloud_sb_printf(&files_buf, &flen, &fcap,
                        "{\"name\":\"%s\",\"path\":\"%s\",\"size\":%lld,\"mtime\":%lld,\"reason\":\"%s\"}",
                        efn, efp, (long long)sz, (long long)mt, ersn);
                }
            }
            sqlite3_finalize(st);
            for (size_t i = 0; i < n_dirs; i++) free(seen_dirs[i]);
            free(seen_dirs);
            cloud_sb_append(&out, &olen, &ocap, "],\"files\":[");
            if (files_buf) { cloud_sb_append(&out, &olen, &ocap, files_buf); free(files_buf); }
            cloud_sb_append(&out, &olen, &ocap, "]}");
            sqlite3_close(db);
            send_json(fd, 200, "OK", out ? out : "{\"ok\":false}");
            free(out);
            return;
        }
        sqlite3_close(db);
    }
#endif
    cloud_sb_append(&out, &olen, &ocap, "],\"files\":[]}");
    send_json(fd, 200, "OK", out ? out : "{\"ok\":false}");
    free(out);
}

static void cloud_sanitize_filename(const char *rel, char out[256]) {
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    size_t j = 0;
    for (size_t i = 0; base[i] && j + 1 < 256; i++) {
        unsigned char c = (unsigned char)base[i];
        if (c < 32 || c == '"' || c == '\\' || c == ';' || c == '/' || c == '\r' || c == '\n')
            out[j++] = '_';
        else
            out[j++] = (char)c;
    }
    if (j == 0) { snprintf(out, 256, "download.bin"); return; }
    out[j] = '\0';
}

static void cloud_handle_download(int fd, const char *qs) {
    char jid[48] = "", snap[24] = "current", rel[PATH_MAX] = "";
    if (!query_param(qs, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid) ||
        !query_param(qs, "path", rel, sizeof(rel)) || !rel[0] || !cloud_safe_rel(rel)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_params\"}");
        return;
    }
    (void)query_param(qs, "snapshot", snap, sizeof(snap));
    if (!cloud_valid_snap(snap)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_snapshot\"}");
        return;
    }

    int64_t expected_size = -1;
#ifdef KORRA_SQLITE
    sqlite3 *db = cloud_open_db_ro();
    if (!db) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"index_missing\"}"); return; }
    sqlite3_stmt *st = NULL;
    if (!strcmp(snap, "current")) {
        if (sqlite3_prepare_v2(db, "SELECT size FROM cloud_files WHERE job_id=? AND rel_path=?", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
            sqlite3_bind_text(st, 2, rel, -1, SQLITE_STATIC);
            if (sqlite3_step(st) == SQLITE_ROW) expected_size = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    } else {
        int64_t sid = strtoll(snap, NULL, 10);
        if (sqlite3_prepare_v2(db,
                "SELECT si.size FROM cloud_snapshot_items si "
                "JOIN cloud_snapshots s ON s.id=si.snapshot_id "
                "WHERE s.job_id=? AND si.snapshot_id=? AND si.rel_path=?", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, jid, -1, SQLITE_STATIC);
            sqlite3_bind_int64(st, 2, sid);
            sqlite3_bind_text(st, 3, rel, -1, SQLITE_STATIC);
            if (sqlite3_step(st) == SQLITE_ROW) expected_size = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
#endif
    if (expected_size < 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"file_not_found\"}");
        return;
    }

    reap_workers();
    if (g_active_workers >= MAX_STREAM_WORKERS) {
        send_http(fd, 503, "Service Unavailable", "application/json; charset=utf-8",
                  "Retry-After: 5\r\n", "{\"ok\":false,\"error\":\"server_busy\"}", 35);
        return;
    }

    pid_t pid = fork();
    if (pid == 0) {
        close_worker_inherited_fds();
        signal(SIGPIPE, SIG_IGN);
        struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        int pfd[2];
        if (pipe(pfd) == 0) {
            pid_t cpid = fork();
            if (cpid == 0) {
                close(pfd[0]);
                dup2(pfd[1], STDOUT_FILENO);
                close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY);
                if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
                cloud_child_setenv();
                execl(cloud_bin_path(), cloud_bin_path(), "--stream-download", jid, snap, rel, (char *)NULL);
                _exit(127);
            }
            close(pfd[1]);
            uint8_t first_buf[16384];
            ssize_t fn = 0;
            while (fn == 0) {
                fn = read(pfd[0], first_buf, sizeof(first_buf));
                if (fn < 0 && errno == EINTR) { fn = 0; continue; }
                break;
            }
            if (fn < 0 || (fn == 0 && expected_size > 0)) {
                close(pfd[0]);
                int stc = 0;
                if (cpid > 0) (void)waitpid(cpid, &stc, 0);
                send_json(fd, 502, "Bad Gateway", "{\"ok\":false,\"error\":\"cloud_download_failed\"}");
            } else {
                char sname[256], hdr[640];
                cloud_sanitize_filename(rel, sname);
                int hn = snprintf(hdr, sizeof(hdr),
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: application/octet-stream\r\n"
                    "Content-Disposition: attachment; filename=\"%s\"\r\n"
                    "X-Content-Type-Options: nosniff\r\n"
                    "Cache-Control: no-store\r\n"
                    "Content-Length: %lld\r\n"
                    "Connection: close\r\n\r\n",
                    sname, (long long)expected_size);
                bool ok = (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn);
                if (ok && fn > 0) ok = (net_write_all(fd, first_buf, (size_t)fn) == fn);
                uint8_t buf[32768];
                while (ok) {
                    ssize_t r = read(pfd[0], buf, sizeof(buf));
                    if (r < 0 && errno == EINTR) continue;
                    if (r <= 0) break;
                    if (net_write_all(fd, buf, (size_t)r) != r) { ok = false; break; }
                }
                close(pfd[0]);
                if (cpid > 0) {
                    int stc = 0;
                    (void)waitpid(cpid, &stc, 0);
                }
            }
        } else {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"pipe_failed\"}");
        }
#ifdef KORRA_TLS
        if (g_client_conn.is_tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    } else if (pid > 0) {
        register_worker_pid(pid);
        g_client_conn.handed_off = true;
        return;
    }
    send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
}

static void cloud_handle_recovery_config(int fd, const char *qs) {
    char jid[48] = "";
    if (!query_param(qs, "job_id", jid, sizeof(jid)) || !cloud_valid_id(jid)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_job_id\"}");
        return;
    }
    char out[16384] = "";
    char *argv[] = { (char *)cloud_bin_path(), "--rclone-conf", jid, NULL };
    int rc = cloud_run_exec(argv, NULL, out, sizeof(out), 15000);
    if (rc != 0 || !out[0]) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"recovery_config_failed\"}");
        return;
    }
    char extra[160];
    snprintf(extra, sizeof(extra), "Content-Disposition: attachment; filename=\"rclone-%s.conf\"\r\n", jid);
    send_http(fd, 200, "OK", "text/plain; charset=utf-8", extra, out, strlen(out));
}

static bool cloud_dispatch(int fd, const char *method, const char *target, const char *qs, const char *body) {
    if (strncmp(target, "/api/cloud/", 11) != 0) return false;
    if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/status")) {
        cloud_handle_status(fd);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/folders")) {
        cloud_handle_folders(fd, qs);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/oauth-defaults")) {
        cloud_handle_oauth_defaults(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/accounts")) {
        cloud_handle_account_save(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/accounts/delete")) {
        cloud_handle_account_delete(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/auth/start")) {
        cloud_handle_auth_start(fd, body);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/auth/callback-status")) {
        cloud_handle_auth_callback_status(fd, qs);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/auth/poll")) {
        cloud_handle_auth_poll(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/auth/exchange")) {
        cloud_handle_auth_exchange(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/quota")) {
        cloud_handle_quota(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/jobs")) {
        cloud_handle_job_save(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/jobs/delete")) {
        cloud_handle_job_delete(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/jobs/run")) {
        cloud_handle_job_run(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/jobs/stop")) {
        cloud_handle_job_stop(fd);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/jobs/prune")) {
        cloud_handle_job_prune(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/import-tree")) {
        cloud_handle_import_tree(fd, body);
    } else if (!strcmp(method, "POST") && !strcmp(target, "/api/cloud/restore")) {
        cloud_handle_restore(fd, body);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/snapshots")) {
        cloud_handle_snapshots(fd, qs);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/tree")) {
        cloud_handle_tree(fd, qs);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/download")) {
        cloud_handle_download(fd, qs);
    } else if (!strcmp(method, "GET") && !strcmp(target, "/api/cloud/recovery-config")) {
        cloud_handle_recovery_config(fd, qs);
    } else {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_endpoint\"}");
    }
    return true;
}
