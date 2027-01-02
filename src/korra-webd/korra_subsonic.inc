/* korra_subsonic.inc — OpenSubsonic 1.16.1 REST API + Offline Radio endpoints.
 *
 * Included into korra-webd.c right after korra_radio.inc.
 * - Zero permanent RAM overhead: reads korra_music_mmap_tracks() zero-copy.
 * - Auth strictly via revocable scoped "subsonic" App Passwords (OpenSubsonic
 *   apiKeyAuthentication, HTTPS/LAN plaintext/enc:hex p=, or Basic). Never stores
 *   plaintext secrets on SSD; returns Subsonic code 41 for legacy MD5 tokens so
 *   OpenSubsonic clients (e.g. fiio-m6-gabagoolOS) negotiate apiKey automatically.
 * - Persistent starred.tsv, scrobbles.tsv and .m3u8 playlists in .korraos/music/.
 */

#define SUB_API_VERSION    "1.16.1"
#define SUB_SERVER_TYPE    "KorraOS"
#define SUB_SERVER_VERSION "1.10.0"

#define SUB_MAX_STARRED    4096
#define SUB_MAX_SCROBBLES  8192
#define SUB_MAX_PLAYLISTS  128

static bool korra_lb_submit_track(const korra_track_t *tr, int64_t ts,
                                  bool is_submission, const char **reason_out);
static bool korra_lfm_submit_track(const korra_track_t *tr, int64_t ts,
                                   bool is_submission, const char **reason_out);

/* ---- Persistent Starred & Scrobble State ---- */

typedef struct {
    char    kind;       /* 's' = song, 'a' = album, 'r' = artist */
    char    id[24];
    int64_t ts;
} sub_star_rec_t;

typedef struct {
    char     id[17];
    uint32_t count;
    int64_t  last_played;
} sub_scrob_rec_t;

typedef struct {
    sub_star_rec_t *items;
    size_t          len;
    size_t          cap;
    int32_t        *htab;
    size_t          hcap;
    ino_t           ino;
    time_t          mtime;
    off_t           sz;
    int64_t         last_stat_ms;
    int64_t         last_use_ms;
    bool            loaded;
} sub_star_store_t;

typedef struct {
    sub_scrob_rec_t *items;
    size_t           len;
    size_t           cap;
    int32_t         *htab;
    size_t           hcap;
    ino_t            ino;
    time_t           mtime;
    off_t            sz;
    int64_t          last_stat_ms;
    int64_t          last_use_ms;
    bool             loaded;
} sub_scrob_store_t;

static sub_star_store_t  g_sub_stars  = {0};
static sub_scrob_store_t g_sub_scrobs = {0};

static uint64_t sub_star_hash(char kind, const char *id) {
    uint64_t h = 1469598103934665603ULL;
    h ^= (uint8_t)kind; h *= 1099511628211ULL;
    h ^= 0xFFU;         h *= 1099511628211ULL;
    for (const unsigned char *p = (const unsigned char *)id; *p; p++) {
        h ^= *p; h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t sub_str_hash(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= *p; h *= 1099511628211ULL;
    }
    return h;
}

static void sub_stars_rebuild_hash(void) {
    if (g_sub_stars.len == 0) {
        if (g_sub_stars.htab && g_sub_stars.hcap > 0)
            memset(g_sub_stars.htab, 0xFF, g_sub_stars.hcap * sizeof(int32_t));
        return;
    }
    size_t want = 128;
    while (want < g_sub_stars.len * 2 + 16) want *= 2;
    if (want != g_sub_stars.hcap || !g_sub_stars.htab) {
        int32_t *nh = realloc(g_sub_stars.htab, want * sizeof(int32_t));
        if (!nh) {
            free(g_sub_stars.htab);
            g_sub_stars.htab = NULL;
            g_sub_stars.hcap = 0;
            return;
        }
        g_sub_stars.htab = nh;
        g_sub_stars.hcap = want;
    }
    memset(g_sub_stars.htab, 0xFF, g_sub_stars.hcap * sizeof(int32_t));
    size_t mask = g_sub_stars.hcap - 1;
    for (size_t i = 0; i < g_sub_stars.len; i++) {
        size_t slot = (size_t)(sub_star_hash(g_sub_stars.items[i].kind, g_sub_stars.items[i].id) & mask);
        while (g_sub_stars.htab[slot] >= 0) slot = (slot + 1) & mask;
        g_sub_stars.htab[slot] = (int32_t)i;
    }
}

static ssize_t sub_stars_find_idx(char kind, const char *id) {
    if (g_sub_stars.len == 0) return -1;
    if (g_sub_stars.htab && g_sub_stars.hcap > 0) {
        size_t mask = g_sub_stars.hcap - 1;
        size_t slot = (size_t)(sub_star_hash(kind, id) & mask);
        while (g_sub_stars.htab[slot] >= 0) {
            size_t idx = (size_t)g_sub_stars.htab[slot];
            if (idx < g_sub_stars.len && g_sub_stars.items[idx].kind == kind &&
                strcmp(g_sub_stars.items[idx].id, id) == 0) return (ssize_t)idx;
            slot = (slot + 1) & mask;
        }
        return -1;
    }
    for (size_t i = 0; i < g_sub_stars.len; i++) {
        if (g_sub_stars.items[i].kind == kind && strcmp(g_sub_stars.items[i].id, id) == 0)
            return (ssize_t)i;
    }
    return -1;
}

static void sub_scrobs_rebuild_hash(void) {
    if (g_sub_scrobs.len == 0) {
        if (g_sub_scrobs.htab && g_sub_scrobs.hcap > 0)
            memset(g_sub_scrobs.htab, 0xFF, g_sub_scrobs.hcap * sizeof(int32_t));
        return;
    }
    size_t want = 256;
    while (want < g_sub_scrobs.len * 2 + 16) want *= 2;
    if (want != g_sub_scrobs.hcap || !g_sub_scrobs.htab) {
        int32_t *nh = realloc(g_sub_scrobs.htab, want * sizeof(int32_t));
        if (!nh) {
            free(g_sub_scrobs.htab);
            g_sub_scrobs.htab = NULL;
            g_sub_scrobs.hcap = 0;
            return;
        }
        g_sub_scrobs.htab = nh;
        g_sub_scrobs.hcap = want;
    }
    memset(g_sub_scrobs.htab, 0xFF, g_sub_scrobs.hcap * sizeof(int32_t));
    size_t mask = g_sub_scrobs.hcap - 1;
    for (size_t i = 0; i < g_sub_scrobs.len; i++) {
        size_t slot = (size_t)(sub_str_hash(g_sub_scrobs.items[i].id) & mask);
        while (g_sub_scrobs.htab[slot] >= 0) slot = (slot + 1) & mask;
        g_sub_scrobs.htab[slot] = (int32_t)i;
    }
}

static ssize_t sub_scrobs_find_idx(const char *track_id) {
    if (g_sub_scrobs.len == 0) return -1;
    if (g_sub_scrobs.htab && g_sub_scrobs.hcap > 0) {
        size_t mask = g_sub_scrobs.hcap - 1;
        size_t slot = (size_t)(sub_str_hash(track_id) & mask);
        while (g_sub_scrobs.htab[slot] >= 0) {
            size_t idx = (size_t)g_sub_scrobs.htab[slot];
            if (idx < g_sub_scrobs.len && strcmp(g_sub_scrobs.items[idx].id, track_id) == 0)
                return (ssize_t)idx;
            slot = (slot + 1) & mask;
        }
        return -1;
    }
    for (size_t i = 0; i < g_sub_scrobs.len; i++) {
        if (strcmp(g_sub_scrobs.items[i].id, track_id) == 0) return (ssize_t)i;
    }
    return -1;
}

static bool korra_subsonic_reap_idle(int max_idle_sec) {
    int64_t now_ms = mono_now_ms();
    int64_t max_ms = (int64_t)max_idle_sec * 1000LL;
    bool freed = false;
    if ((g_sub_stars.items || g_sub_stars.htab) &&
        (max_idle_sec <= 0 || now_ms - g_sub_stars.last_use_ms >= max_ms)) {
        free(g_sub_stars.items);
        free(g_sub_stars.htab);
        memset(&g_sub_stars, 0, sizeof(g_sub_stars));
        freed = true;
    }
    if ((g_sub_scrobs.items || g_sub_scrobs.htab) &&
        (max_idle_sec <= 0 || now_ms - g_sub_scrobs.last_use_ms >= max_ms)) {
        free(g_sub_scrobs.items);
        free(g_sub_scrobs.htab);
        memset(&g_sub_scrobs, 0, sizeof(g_sub_scrobs));
        freed = true;
    }
    return freed;
}

static void sub_state_path(const char *name, char *out, size_t osz) {
    char cdir[540];
    web_music_cache_dir(cdir, sizeof(cdir));
    snprintf(out, osz, "%s/%s", cdir, name);
}

static void sub_ensure_cache_dir(void) {
    char base[540], mdir[560];
    snprintf(base, sizeof(base), "%.480s/.korraos", g_data_root);
    mkdir(base, 0711);
    snprintf(mdir, sizeof(mdir), "%s/music", base);
    mkdir(mdir, 0700);
}

static void sub_stars_load(void) {
    int64_t now_ms = mono_now_ms();
    g_sub_stars.last_use_ms = now_ms;
    if (g_sub_stars.loaded && now_ms - g_sub_stars.last_stat_ms < 2000) return;
    g_sub_stars.last_stat_ms = now_ms;

    char path[600];
    sub_state_path("starred.tsv", path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0) {
        g_sub_stars.len = 0; g_sub_stars.ino = 0; g_sub_stars.mtime = 0; g_sub_stars.sz = 0;
        sub_stars_rebuild_hash();
        g_sub_stars.loaded = true;
        return;
    }
    if (g_sub_stars.loaded && g_sub_stars.ino == st.st_ino &&
        g_sub_stars.mtime == st.st_mtime && g_sub_stars.sz == st.st_size) return;

    g_sub_stars.len = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) { sub_stars_rebuild_hash(); g_sub_stars.loaded = true; return; }
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); sub_stars_rebuild_hash(); g_sub_stars.loaded = true; return; }
    char line[128];
    while (g_sub_stars.len < SUB_MAX_STARRED && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0] || line[0] == '#') continue;
        char k = line[0];
        if ((k != 's' && k != 'a' && k != 'r') || line[1] != '\t') continue;
        char *id = line + 2;
        char *tab = strchr(id, '\t');
        int64_t ts = 0;
        if (tab) { *tab = '\0'; ts = strtoll(tab + 1, NULL, 10); }
        if (!id[0] || strlen(id) >= 24) continue;
        if (g_sub_stars.len >= g_sub_stars.cap) {
            size_t nc = g_sub_stars.cap ? g_sub_stars.cap * 2 : 64;
            if (nc > SUB_MAX_STARRED) nc = SUB_MAX_STARRED;
            sub_star_rec_t *ni = realloc(g_sub_stars.items, nc * sizeof(sub_star_rec_t));
            if (!ni) break;
            g_sub_stars.items = ni; g_sub_stars.cap = nc;
        }
        g_sub_stars.items[g_sub_stars.len].kind = k;
        snprintf(g_sub_stars.items[g_sub_stars.len].id, 24, "%.23s", id);
        g_sub_stars.items[g_sub_stars.len].ts = ts;
        g_sub_stars.len++;
    }
    fclose(f);
    sub_stars_rebuild_hash();
    g_sub_stars.ino = st.st_ino; g_sub_stars.mtime = st.st_mtime; g_sub_stars.sz = st.st_size;
    g_sub_stars.loaded = true;
}

static bool sub_stars_save(void) {
    sub_ensure_cache_dir();
    char path[600], tmp[620];
    sub_state_path("starred.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t i = 0; i < g_sub_stars.len && ok; i++) {
        char line[96];
        int n = snprintf(line, sizeof(line), "%c\t%s\t%lld\n",
                         g_sub_stars.items[i].kind, g_sub_stars.items[i].id,
                         (long long)g_sub_stars.items[i].ts);
        if (n <= 0 || write_all(fd, line, (size_t)n) != n) ok = false;
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    struct stat st;
    if (stat(path, &st) == 0) {
        g_sub_stars.ino = st.st_ino; g_sub_stars.mtime = st.st_mtime; g_sub_stars.sz = st.st_size;
        g_sub_stars.last_stat_ms = mono_now_ms();
    }
    return true;
}

static int64_t sub_star_ts(char kind, const char *id) {
    if (!id || !id[0]) return 0;
    sub_stars_load();
    ssize_t idx = sub_stars_find_idx(kind, id);
    if (idx >= 0) return g_sub_stars.items[idx].ts ? g_sub_stars.items[idx].ts : 1;
    return 0;
}

static bool sub_is_song_starred(const char *track_id) {
    return sub_star_ts('s', track_id) > 0;
}

static void sub_star_set(char kind, const char *id, bool on) {
    if (!id || !id[0] || strlen(id) >= 24) return;
    sub_stars_load();
    ssize_t idx = sub_stars_find_idx(kind, id);
    if (idx >= 0) {
        if (!on) {
            g_sub_stars.items[idx] = g_sub_stars.items[--g_sub_stars.len];
            sub_stars_rebuild_hash();
        } else {
            g_sub_stars.items[idx].ts = (int64_t)time(NULL);
        }
        sub_stars_save();
        return;
    }
    if (!on || g_sub_stars.len >= SUB_MAX_STARRED) return;
    if (g_sub_stars.len >= g_sub_stars.cap) {
        size_t nc = g_sub_stars.cap ? g_sub_stars.cap * 2 : 64;
        if (nc > SUB_MAX_STARRED) nc = SUB_MAX_STARRED;
        sub_star_rec_t *ni = realloc(g_sub_stars.items, nc * sizeof(sub_star_rec_t));
        if (!ni) return;
        g_sub_stars.items = ni; g_sub_stars.cap = nc;
    }
    g_sub_stars.items[g_sub_stars.len].kind = kind;
    snprintf(g_sub_stars.items[g_sub_stars.len].id, 24, "%s", id);
    g_sub_stars.items[g_sub_stars.len].ts = (int64_t)time(NULL);
    g_sub_stars.len++;
    sub_stars_rebuild_hash();
    sub_stars_save();
}

static void sub_scrobs_load(void) {
    int64_t now_ms = mono_now_ms();
    g_sub_scrobs.last_use_ms = now_ms;
    if (g_sub_scrobs.loaded && now_ms - g_sub_scrobs.last_stat_ms < 2000) return;
    g_sub_scrobs.last_stat_ms = now_ms;

    char path[600];
    sub_state_path("scrobbles.tsv", path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0) {
        g_sub_scrobs.len = 0; g_sub_scrobs.ino = 0; g_sub_scrobs.mtime = 0; g_sub_scrobs.sz = 0;
        sub_scrobs_rebuild_hash();
        g_sub_scrobs.loaded = true;
        return;
    }
    if (g_sub_scrobs.loaded && g_sub_scrobs.ino == st.st_ino &&
        g_sub_scrobs.mtime == st.st_mtime && g_sub_scrobs.sz == st.st_size) return;

    g_sub_scrobs.len = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) { sub_scrobs_rebuild_hash(); g_sub_scrobs.loaded = true; return; }
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); sub_scrobs_rebuild_hash(); g_sub_scrobs.loaded = true; return; }
    char line[128];
    while (g_sub_scrobs.len < SUB_MAX_SCROBBLES && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1++ = '\0';
        char *t2 = strchr(t1, '\t');
        if (!t2) continue;
        *t2++ = '\0';
        if (strlen(line) != 16) continue;
        if (g_sub_scrobs.len >= g_sub_scrobs.cap) {
            size_t nc = g_sub_scrobs.cap ? g_sub_scrobs.cap * 2 : 128;
            if (nc > SUB_MAX_SCROBBLES) nc = SUB_MAX_SCROBBLES;
            sub_scrob_rec_t *ni = realloc(g_sub_scrobs.items, nc * sizeof(sub_scrob_rec_t));
            if (!ni) break;
            g_sub_scrobs.items = ni; g_sub_scrobs.cap = nc;
        }
        snprintf(g_sub_scrobs.items[g_sub_scrobs.len].id, 17, "%.16s", line);
        g_sub_scrobs.items[g_sub_scrobs.len].count = (uint32_t)strtoul(t1, NULL, 10);
        g_sub_scrobs.items[g_sub_scrobs.len].last_played = strtoll(t2, NULL, 10);
        g_sub_scrobs.len++;
    }
    fclose(f);
    sub_scrobs_rebuild_hash();
    g_sub_scrobs.ino = st.st_ino; g_sub_scrobs.mtime = st.st_mtime; g_sub_scrobs.sz = st.st_size;
    g_sub_scrobs.loaded = true;
}

static bool sub_scrobs_save(void) {
    sub_ensure_cache_dir();
    char path[600], tmp[620];
    sub_state_path("scrobbles.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t i = 0; i < g_sub_scrobs.len && ok; i++) {
        char line[96];
        int n = snprintf(line, sizeof(line), "%s\t%u\t%lld\n",
                         g_sub_scrobs.items[i].id, g_sub_scrobs.items[i].count,
                         (long long)g_sub_scrobs.items[i].last_played);
        if (n <= 0 || write_all(fd, line, (size_t)n) != n) ok = false;
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    struct stat st;
    if (stat(path, &st) == 0) {
        g_sub_scrobs.ino = st.st_ino; g_sub_scrobs.mtime = st.st_mtime; g_sub_scrobs.sz = st.st_size;
        g_sub_scrobs.last_stat_ms = mono_now_ms();
    }
    return true;
}

static uint32_t sub_scrob_count(const char *track_id) {
    if (!track_id || strlen(track_id) != 16) return 0;
    sub_scrobs_load();
    ssize_t idx = sub_scrobs_find_idx(track_id);
    return (idx >= 0) ? g_sub_scrobs.items[idx].count : 0;
}

static int64_t sub_scrob_last_played(const char *track_id) {
    if (!track_id || strlen(track_id) != 16) return 0;
    sub_scrobs_load();
    ssize_t idx = sub_scrobs_find_idx(track_id);
    return (idx >= 0) ? g_sub_scrobs.items[idx].last_played : 0;
}

static void sub_scrob_record(const char *track_id, int64_t when) {
    if (!track_id || strlen(track_id) != 16) return;
    if (when <= 0) when = (int64_t)time(NULL);
    /* Subsonic time parameter is often in milliseconds */
    if (when > 100000000000LL) when /= 1000;
    sub_scrobs_load();
    ssize_t idx = sub_scrobs_find_idx(track_id);
    if (idx >= 0) {
        g_sub_scrobs.items[idx].count++;
        if (when > g_sub_scrobs.items[idx].last_played) g_sub_scrobs.items[idx].last_played = when;
        sub_scrobs_save();
        return;
    }
    if (g_sub_scrobs.len >= SUB_MAX_SCROBBLES) return;
    if (g_sub_scrobs.len >= g_sub_scrobs.cap) {
        size_t nc = g_sub_scrobs.cap ? g_sub_scrobs.cap * 2 : 128;
        if (nc > SUB_MAX_SCROBBLES) nc = SUB_MAX_SCROBBLES;
        sub_scrob_rec_t *ni = realloc(g_sub_scrobs.items, nc * sizeof(sub_scrob_rec_t));
        if (!ni) return;
        g_sub_scrobs.items = ni; g_sub_scrobs.cap = nc;
    }
    snprintf(g_sub_scrobs.items[g_sub_scrobs.len].id, 17, "%s", track_id);
    g_sub_scrobs.items[g_sub_scrobs.len].count = 1;
    g_sub_scrobs.items[g_sub_scrobs.len].last_played = when;
    g_sub_scrobs.len++;
    sub_scrobs_rebuild_hash();
    sub_scrobs_save();
}

/* ---- Query/Form parameter extraction ---- */

static bool sub_param(const char *qs, const char *body, const char *key, char *out, size_t osz) {
    if (qs && qs[0] && query_param(qs, key, out, osz)) return true;
    if (body && body[0] && query_param(body, key, out, osz)) return true;
    return false;
}

/* Iterate all occurrences of repeated parameter `key` in qs + body (e.g. star?id=a&id=b) */
static size_t sub_param_all(const char *qs, const char *body, const char *key,
                            char out[][64], size_t max_out) {
    const char *srcs[2] = { qs, body };
    size_t klen = strlen(key), cnt = 0;
    for (int s = 0; s < 2 && cnt < max_out; s++) {
        const char *p = srcs[s];
        if (!p) continue;
        while (*p && cnt < max_out) {
            const char *amp = strchr(p, '&');
            size_t slen = amp ? (size_t)(amp - p) : strlen(p);
            if (slen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
                char seg[256];
                size_t cl = slen < sizeof(seg) - 1 ? slen : sizeof(seg) - 1;
                memcpy(seg, p, cl); seg[cl] = '\0';
                if (query_param(seg, key, out[cnt], 64) && out[cnt][0]) cnt++;
            }
            if (!amp) break;
            p = amp + 1;
        }
    }
    return cnt;
}

static bool sub_hex_decode(const char *hex, char *out, size_t osz) {
    size_t n = strlen(hex);
    if (!n || (n & 1) || n / 2 >= osz) return false;
    for (size_t i = 0; i < n; i += 2) {
        int hi = isdigit((unsigned char)hex[i]) ? hex[i] - '0' :
                 (tolower((unsigned char)hex[i]) >= 'a' && tolower((unsigned char)hex[i]) <= 'f') ? tolower((unsigned char)hex[i]) - 'a' + 10 : -1;
        int lo = isdigit((unsigned char)hex[i+1]) ? hex[i+1] - '0' :
                 (tolower((unsigned char)hex[i+1]) >= 'a' && tolower((unsigned char)hex[i+1]) <= 'f') ? tolower((unsigned char)hex[i+1]) - 'a' + 10 : -1;
        if (hi < 0 || lo < 0) return false;
        out[i / 2] = (char)((hi << 4) | lo);
    }
    out[n / 2] = '\0';
    return true;
}

/* ---- OpenSubsonic Authentication (scoped "subsonic" App Passwords only) ---- */

static bool sub_verify_apikey_or_pw(const char *user, const char *secret, bool is_apikey,
                                    uint32_t peer_ip, char user_out[48], bool *rate_limited) {
    if (rate_limited) *rate_limited = false;
    if (!secret || !secret[0]) return false;

    time_t now = time(NULL);
    login_rate_t *lr = get_login_slot(peer_ip);
    if (lr->locked_until > now) {
        if (rate_limited) *rate_limited = true;
        return false;
    }

    /* Support "korra-<id>:<secret>" in apiKey as well as raw "<secret>" */
    char parsed_user[48] = "";
    char parsed_pw[160] = "";
    if (is_apikey && strncmp(secret, "korra-", 6) == 0) {
        const char *colon = strchr(secret, ':');
        if (colon && colon > secret + 6 && colon[1]) {
            size_t ul = (size_t)(colon - secret);
            if (ul >= sizeof(parsed_user)) ul = sizeof(parsed_user) - 1;
            memcpy(parsed_user, secret, ul); parsed_user[ul] = '\0';
            snprintf(parsed_pw, sizeof(parsed_pw), "%s", colon + 1);
        }
    }
    if (!parsed_pw[0]) {
        if (user && user[0]) snprintf(parsed_user, sizeof(parsed_user), "%.47s", user);
        snprintf(parsed_pw, sizeof(parsed_pw), "%.159s", secret);
    }

    /* Fast keyed SHA-256 auth cache (invalidated automatically when app_tokens.conf changes) */
    if (!g_basic_nonce_ok) g_basic_nonce_ok = read_urandom(g_basic_nonce, sizeof(g_basic_nonce));
    uint8_t key_dig[32];
    ino_t h_ino = 0, t_ino = 0; time_t h_mtime = 0, t_mtime = 0; off_t h_sz = 0, t_sz = 0;
    bool have_dig = false;
    if (g_basic_nonce_ok) {
        uint8_t kbuf[32 + 12 + 48 + 160];
        size_t pos = 0;
        memcpy(kbuf + pos, g_basic_nonce, 32); pos += 32;
        memcpy(kbuf + pos, "subsonic|", 9); pos += 9;
        size_t ul = strlen(parsed_user);
        memcpy(kbuf + pos, parsed_user, ul); pos += ul;
        kbuf[pos++] = '|';
        size_t pl = strlen(parsed_pw);
        memcpy(kbuf + pos, parsed_pw, pl); pos += pl;
        have_dig = sha256_compute(kbuf, pos, key_dig);
        secure_zero(kbuf, sizeof(kbuf));
        if (have_dig) {
            basic_auth_hash_stat(&h_ino, &h_mtime, &h_sz, &t_ino, &t_mtime, &t_sz);
            for (int i = 0; i < BASIC_AUTH_CACHE_SLOTS; i++) {
                basic_auth_slot_t *s = &g_basic_cache[i];
                if (s->expires_at > now && s->hash_ino == h_ino &&
                    s->hash_mtime == h_mtime && s->hash_size == h_sz &&
                    s->tok_ino == t_ino && s->tok_mtime == t_mtime && s->tok_size == t_sz &&
                    ct_memeq32(s->digest, key_dig)) {
                    lr->fails = 0; lr->locked_until = 0; lr->window_start = 0;
                    if (user_out) snprintf(user_out, 48, "%s", parsed_user[0] ? parsed_user : "korra-music");
                    secure_zero(parsed_pw, sizeof(parsed_pw));
                    return true;
                }
            }
        }
    }

    bool ok = false;
    char matched_user[48] = "";
    if (strncmp(parsed_user, "korra-", 6) == 0) {
        ok = verify_app_token(parsed_user, parsed_pw, "subsonic");
        if (ok) snprintf(matched_user, sizeof(matched_user), "%s", parsed_user);
    } else if (is_apikey) {
        /* OpenSubsonic apiKey without username: check against all scoped "subsonic" tokens */
        app_token_rec_t arr[MAX_APP_TOKENS];
        int cnt = load_app_tokens(arr, MAX_APP_TOKENS);
        for (int i = 0; i < cnt; i++) {
            if (strcmp(arr[i].scope, "subsonic") != 0) continue;
            char *h = crypt(parsed_pw, arr[i].hash);
            if (h && ct_streq(h, arr[i].hash)) {
                ok = true;
                snprintf(matched_user, sizeof(matched_user), "korra-%s", arr[i].id);
                break;
            }
        }
        secure_zero(arr, sizeof(arr));
    }

    secure_zero(parsed_pw, sizeof(parsed_pw));
    if (ok) {
        lr->fails = 0; lr->locked_until = 0; lr->window_start = 0;
        if (have_dig) {
            basic_auth_slot_t *s = &g_basic_cache[g_basic_cache_next % BASIC_AUTH_CACHE_SLOTS];
            g_basic_cache_next++;
            memcpy(s->digest, key_dig, 32);
            s->expires_at = now + 300;
            s->hash_ino = h_ino; s->hash_mtime = h_mtime; s->hash_size = h_sz;
            s->tok_ino = t_ino; s->tok_mtime = t_mtime; s->tok_size = t_sz;
        }
        if (user_out) snprintf(user_out, 48, "%s", matched_user[0] ? matched_user : "korra-music");
        return true;
    }

    if (lr->window_start == 0 || now - lr->window_start > 300) {
        lr->window_start = now;
        lr->fails = 1;
    } else {
        lr->fails++;
    }
    if (lr->fails >= 10) lr->locked_until = now + 60;
    return false;
}

/* ---- Subsonic JSON response helpers ---- */

static void sub_sb_begin(abs_sb_t *sb, bool ok) {
    abs_sb_init(sb, 2048);
    abs_sb_printf(sb, "{\"subsonic-response\":{\"status\":\"%s\",\"version\":\"%s\","
                      "\"type\":\"%s\",\"serverVersion\":\"%s\",\"openSubsonic\":true",
                  ok ? "ok" : "failed", SUB_API_VERSION, SUB_SERVER_TYPE, SUB_SERVER_VERSION);
}

static void sub_send_sb(int fd, abs_sb_t *sb, const char *fmt_param) {
    (void)fmt_param;
    abs_sb_puts(sb, "}}");
    if (sb->oom || !sb->b) {
        send_json(fd, 500, "Error", "{\"subsonic-response\":{\"status\":\"failed\",\"version\":\"1.16.1\",\"error\":{\"code\":0,\"message\":\"Out of memory\"}}}");
    } else {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", "Cache-Control: no-store\r\n", sb->b, sb->len);
    }
    free(sb->b);
    sb->b = NULL;
}

static void sub_send_err(int fd, int code, const char *msg) {
    abs_sb_t sb;
    sub_sb_begin(&sb, false);
    abs_sb_printf(&sb, ",\"error\":{\"code\":%d,\"message\":", code);
    abs_sb_jstr(&sb, msg ? msg : "Error");
    abs_sb_puts(&sb, "}");
    sub_send_sb(fd, &sb, "json");
}

static void sub_sb_song(abs_sb_t *sb, const korra_track_t *t) {
    const char *artist = korra_radio_track_artist(t);
    char aid[20], alid[20], dt[32];
    korra_radio_artist_id(artist, aid);
    korra_radio_album_id(t, alid);
    iso8601_utc(t->mtime > 0 ? t->mtime : (int64_t)time(NULL), dt, sizeof(dt));

    abs_sb_puts(sb, "{\"id\":"); abs_sb_jstr(sb, t->id);
    abs_sb_puts(sb, ",\"parent\":"); abs_sb_jstr(sb, alid);
    abs_sb_puts(sb, ",\"isDir\":false,\"type\":\"music\",\"mediaType\":\"song\"");
    abs_sb_puts(sb, ",\"title\":"); abs_sb_jstr(sb, t->title[0] ? t->title : t->rel_path);
    abs_sb_puts(sb, ",\"album\":"); abs_sb_jstr(sb, t->album[0] ? t->album : (t->folder[0] ? t->folder : "Unknown Album"));
    abs_sb_puts(sb, ",\"artist\":"); abs_sb_jstr(sb, t->artist[0] ? t->artist : artist);
    abs_sb_puts(sb, ",\"albumId\":"); abs_sb_jstr(sb, alid);
    abs_sb_puts(sb, ",\"artistId\":"); abs_sb_jstr(sb, aid);
    if (t->track_no > 0) abs_sb_printf(sb, ",\"track\":%u", (unsigned)t->track_no);
    if (t->disc_no > 0)  abs_sb_printf(sb, ",\"discNumber\":%u", (unsigned)t->disc_no);
    if (t->year[0] && atoi(t->year) > 0) abs_sb_printf(sb, ",\"year\":%d", atoi(t->year));
    const radio_meta_rec_t *rm = korra_radio_meta_get(t->folder_id);
    char eff_s[340], eff_m[240];
    korra_radio_eff_styles(t, rm, eff_s, sizeof(eff_s));
    korra_radio_eff_moods(t, rm, eff_m, sizeof(eff_m));
    uint16_t eff_bpm = korra_radio_eff_bpm(t, rm);
    if (eff_s[0]) { abs_sb_puts(sb, ",\"genre\":"); abs_sb_jstr(sb, eff_s); }
    if (eff_m[0]) {
        abs_sb_puts(sb, ",\"moods\":[");
        char mtoks[8][48];
        size_t nm = korra_radio_split_tokens(eff_m, mtoks, 8);
        for (size_t k = 0; k < nm; k++) { if (k) abs_sb_puts(sb, ","); abs_sb_jstr(sb, mtoks[k]); }
        abs_sb_puts(sb, "]");
    }
    if (eff_bpm > 0) abs_sb_printf(sb, ",\"bpm\":%u", (unsigned)eff_bpm);
    if (t->cover_ext[0]) { abs_sb_puts(sb, ",\"coverArt\":"); abs_sb_jstr(sb, t->cover_id); }
    abs_sb_printf(sb, ",\"size\":%llu,\"contentType\":", (unsigned long long)t->size);
    abs_sb_jstr(sb, korra_music_mime(t->fmt));
    abs_sb_puts(sb, ",\"suffix\":"); abs_sb_jstr(sb, t->fmt[0] ? t->fmt : "mp3");
    abs_sb_printf(sb, ",\"duration\":%u", (unsigned)t->duration_s);
    if (t->bitrate_kbps > 0) abs_sb_printf(sb, ",\"bitRate\":%u", (unsigned)t->bitrate_kbps);
    if (t->sample_rate > 0) abs_sb_printf(sb, ",\"samplingRate\":%u", (unsigned)t->sample_rate);
    abs_sb_puts(sb, ",\"path\":"); abs_sb_jstr(sb, t->rel_path);
    abs_sb_puts(sb, ",\"created\":"); abs_sb_jstr(sb, dt);
    uint32_t pc = sub_scrob_count(t->id);
    if (pc > 0) abs_sb_printf(sb, ",\"playCount\":%u", (unsigned)pc);
    int64_t sts = sub_star_ts('s', t->id);
    if (sts > 0) {
        char sdt[32]; iso8601_utc(sts, sdt, sizeof(sdt));
        abs_sb_puts(sb, ",\"starred\":"); abs_sb_jstr(sb, sdt);
    }
    abs_sb_puts(sb, "}");
}

/* ---- Derived Artist & Album Aggregates (streaming over mmap, freed immediately) ---- */

typedef struct {
    char     id[20];
    char     name[128];
    char     cover_id[17];
    uint32_t album_count;
    uint64_t last_folder_h;
} sub_artist_agg_t;

typedef struct {
    char     id[20];
    char     folder_id[17];
    char     name[160];
    char     artist[128];
    char     artist_id[20];
    char     cover_id[17];
    char     genre[64];
    int      year;
    uint32_t song_count;
    uint32_t duration;
    int64_t  newest_mtime;
    uint32_t play_count;
    int64_t  last_played;
    int64_t  starred_ts;
} sub_album_agg_t;

static int cmp_sub_artist_name(const void *a, const void *b) {
    return strcasecmp(((const sub_artist_agg_t *)a)->name, ((const sub_artist_agg_t *)b)->name);
}
static int cmp_sub_album_newest(const void *a, const void *b) {
    const sub_album_agg_t *aa = (const sub_album_agg_t *)a, *bb = (const sub_album_agg_t *)b;
    if (bb->newest_mtime != aa->newest_mtime) return (bb->newest_mtime > aa->newest_mtime) ? 1 : -1;
    return strcasecmp(aa->name, bb->name);
}
static int cmp_sub_album_recent(const void *a, const void *b) {
    const sub_album_agg_t *aa = (const sub_album_agg_t *)a, *bb = (const sub_album_agg_t *)b;
    if (bb->last_played != aa->last_played) return (bb->last_played > aa->last_played) ? 1 : -1;
    return cmp_sub_album_newest(a, b);
}
static int cmp_sub_album_frequent(const void *a, const void *b) {
    const sub_album_agg_t *aa = (const sub_album_agg_t *)a, *bb = (const sub_album_agg_t *)b;
    if (bb->play_count != aa->play_count) return (bb->play_count > aa->play_count) ? 1 : -1;
    return strcasecmp(aa->name, bb->name);
}
static int cmp_sub_album_name(const void *a, const void *b) {
    return strcasecmp(((const sub_album_agg_t *)a)->name, ((const sub_album_agg_t *)b)->name);
}
static int cmp_sub_album_artist(const void *a, const void *b) {
    int c = strcasecmp(((const sub_album_agg_t *)a)->artist, ((const sub_album_agg_t *)b)->artist);
    return c ? c : strcasecmp(((const sub_album_agg_t *)a)->name, ((const sub_album_agg_t *)b)->name);
}
static int cmp_sub_album_year(const void *a, const void *b) {
    const sub_album_agg_t *aa = (const sub_album_agg_t *)a, *bb = (const sub_album_agg_t *)b;
    if (bb->year != aa->year) return (bb->year > aa->year) ? 1 : -1;
    return strcasecmp(aa->name, bb->name);
}
static int cmp_sub_track_order(const void *a, const void *b) {
    const korra_track_t *ta = *(const korra_track_t *const *)a;
    const korra_track_t *tb = *(const korra_track_t *const *)b;
    if (ta->disc_no != tb->disc_no) return (int)ta->disc_no - (int)tb->disc_no;
    if (ta->track_no != tb->track_no) return (int)ta->track_no - (int)tb->track_no;
    return strcasecmp(ta->title, tb->title);
}

static size_t sub_collect_artists(const korra_track_t *tracks, size_t n, sub_artist_agg_t **out_arr) {
    *out_arr = NULL;
    if (!tracks || !n) return 0;
    size_t cap = 256, cnt = 0, hcap = 1024;
    sub_artist_agg_t *arr = calloc(cap, sizeof(sub_artist_agg_t));
    int32_t *htab = malloc(hcap * sizeof(int32_t));
    if (!arr || !htab) { free(arr); free(htab); return 0; }
    memset(htab, 0xFF, hcap * sizeof(int32_t));

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        const char *aname = korra_radio_track_artist(&tracks[i]);
        char aid[20];
        korra_radio_artist_id(aname, aid);
        uint64_t ah = korra_music_fnv1a(aid, 19);

        if ((cnt + 1) * 10 > hcap * 6) {
            size_t nh = hcap * 2;
            int32_t *nht = malloc(nh * sizeof(int32_t));
            if (nht) {
                memset(nht, 0xFF, nh * sizeof(int32_t));
                for (size_t j = 0; j < cnt; j++) {
                    size_t sl = (size_t)(korra_music_fnv1a(arr[j].id, 19) & (nh - 1));
                    while (nht[sl] >= 0) sl = (sl + 1) & (nh - 1);
                    nht[sl] = (int32_t)j;
                }
                free(htab); htab = nht; hcap = nh;
            }
        }
        size_t sl = (size_t)(ah & (hcap - 1));
        int32_t idx = -1;
        while (htab[sl] >= 0) {
            if (strcmp(arr[htab[sl]].id, aid) == 0) { idx = htab[sl]; break; }
            sl = (sl + 1) & (hcap - 1);
        }
        if (idx < 0) {
            if (cnt >= cap) {
                size_t nc = cap * 2;
                sub_artist_agg_t *na = realloc(arr, nc * sizeof(sub_artist_agg_t));
                if (!na) continue;
                arr = na; cap = nc;
            }
            idx = (int32_t)cnt++;
            memset(&arr[idx], 0, sizeof(sub_artist_agg_t));
            snprintf(arr[idx].id, sizeof(arr[idx].id), "%s", aid);
            snprintf(arr[idx].name, sizeof(arr[idx].name), "%s", aname);
            htab[sl] = idx;
        }
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        if (arr[idx].last_folder_h != fh) {
            arr[idx].album_count++;
            arr[idx].last_folder_h = fh;
        }
        if (!arr[idx].cover_id[0] && tracks[i].cover_ext[0])
            snprintf(arr[idx].cover_id, sizeof(arr[idx].cover_id), "%s", tracks[i].cover_id);
    }
    free(htab);
    if (cnt > 1) qsort(arr, cnt, sizeof(sub_artist_agg_t), cmp_sub_artist_name);
    *out_arr = arr;
    return cnt;
}

static size_t sub_collect_albums(const korra_track_t *tracks, size_t n,
                                 const char *filter_artist_id, sub_album_agg_t **out_arr) {
    *out_arr = NULL;
    if (!tracks || !n) return 0;
    size_t cap = 256, cnt = 0;
    sub_album_agg_t *arr = calloc(cap, sizeof(sub_album_agg_t));
    if (!arr) return 0;

    /* music.idx is sorted by (root_idx, folder, disc_no, track_no) so folder_id is contiguous */
    for (size_t i = 0; i < n; i++) {
        const korra_track_t *t = &tracks[i];
        if (t->root_idx != 0) continue;
        const char *aname = korra_radio_track_artist(t);
        char aid[20];
        korra_radio_artist_id(aname, aid);
        if (filter_artist_id && filter_artist_id[0] && strcmp(aid, filter_artist_id) != 0)
            continue;

        sub_album_agg_t *al = (cnt > 0 && strcmp(arr[cnt - 1].folder_id, t->folder_id) == 0) ? &arr[cnt - 1] : NULL;
        if (!al) {
            for (size_t j = 0; j < cnt; j++) {
                if (strcmp(arr[j].folder_id, t->folder_id) == 0) { al = &arr[j]; break; }
            }
        }
        if (!al) {
            if (cnt >= cap) {
                size_t nc = cap * 2;
                sub_album_agg_t *na = realloc(arr, nc * sizeof(sub_album_agg_t));
                if (!na) continue;
                arr = na; cap = nc;
            }
            al = &arr[cnt++];
            memset(al, 0, sizeof(*al));
            korra_radio_album_id(t, al->id);
            snprintf(al->folder_id, sizeof(al->folder_id), "%s", t->folder_id);
            const char *leaf = strrchr(t->folder, '/');
            snprintf(al->name, sizeof(al->name), "%s",
                     t->album[0] ? t->album : (leaf ? leaf + 1 : (t->folder[0] ? t->folder : "Unknown Album")));
            snprintf(al->artist, sizeof(al->artist), "%s", aname);
            snprintf(al->artist_id, sizeof(al->artist_id), "%s", aid);
            const radio_meta_rec_t *rm = korra_radio_meta_get(t->folder_id);
            korra_radio_eff_styles(t, rm, al->genre, sizeof(al->genre));
            if (t->year[0]) al->year = atoi(t->year);
            al->starred_ts = sub_star_ts('a', al->id);
        }
        al->song_count++;
        al->duration += t->duration_s;
        if (t->mtime > al->newest_mtime) al->newest_mtime = t->mtime;
        if (!al->cover_id[0] && t->cover_ext[0]) snprintf(al->cover_id, sizeof(al->cover_id), "%s", t->cover_id);
        if (!al->genre[0] && t->genre[0]) snprintf(al->genre, sizeof(al->genre), "%s", t->genre);
        if (!al->year && t->year[0]) al->year = atoi(t->year);
        uint32_t pc = sub_scrob_count(t->id);
        al->play_count += pc;
        int64_t lp = sub_scrob_last_played(t->id);
        if (lp > al->last_played) al->last_played = lp;
    }
    *out_arr = arr;
    return cnt;
}

static void sub_sb_album(abs_sb_t *sb, const sub_album_agg_t *al, bool with_songs_open) {
    char dt[32];
    iso8601_utc(al->newest_mtime > 0 ? al->newest_mtime : (int64_t)time(NULL), dt, sizeof(dt));
    abs_sb_puts(sb, "{\"id\":"); abs_sb_jstr(sb, al->id);
    abs_sb_puts(sb, ",\"name\":"); abs_sb_jstr(sb, al->name);
    abs_sb_puts(sb, ",\"title\":"); abs_sb_jstr(sb, al->name);
    abs_sb_puts(sb, ",\"artist\":"); abs_sb_jstr(sb, al->artist);
    abs_sb_puts(sb, ",\"artistId\":"); abs_sb_jstr(sb, al->artist_id);
    if (al->cover_id[0]) { abs_sb_puts(sb, ",\"coverArt\":"); abs_sb_jstr(sb, al->cover_id); }
    abs_sb_printf(sb, ",\"songCount\":%u,\"duration\":%u", (unsigned)al->song_count, (unsigned)al->duration);
    if (al->year > 0) abs_sb_printf(sb, ",\"year\":%d", al->year);
    if (al->genre[0]) { abs_sb_puts(sb, ",\"genre\":"); abs_sb_jstr(sb, al->genre); }
    abs_sb_puts(sb, ",\"created\":"); abs_sb_jstr(sb, dt);
    if (al->play_count > 0) abs_sb_printf(sb, ",\"playCount\":%u", (unsigned)al->play_count);
    if (al->starred_ts > 0) {
        char sdt[32]; iso8601_utc(al->starred_ts, sdt, sizeof(sdt));
        abs_sb_puts(sb, ",\"starred\":"); abs_sb_jstr(sb, sdt);
    }
    if (!with_songs_open) abs_sb_puts(sb, "}");
}

/* ---- User Playlists (.m3u8 in .korraos/music/playlists/) + Virtual Smart Mood Playlists ---- */

typedef struct {
    char     id[48];
    char     name[128];
    char     comment[160];
    char     file_path[PATH_MAX];
    char     mood_slug[32];
    bool     is_virtual;
    uint32_t song_count;
    uint32_t duration;
    int64_t  changed;
    char     cover_id[17];
} sub_pl_info_t;

static void sub_playlists_dir(char *out, size_t osz) {
    char cdir[540];
    web_music_cache_dir(cdir, sizeof(cdir));
    snprintf(out, osz, "%s/playlists", cdir);
}

static size_t sub_read_m3u_tracks(const char *m3u_path, const korra_track_t *tracks, size_t n,
                                  size_t *out_idx, size_t max_out, uint32_t *dur_out, char cover_out[17]) {
    if (dur_out) *dur_out = 0;
    if (cover_out) cover_out[0] = '\0';
    int fd = open(m3u_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }

    int32_t *id_ht = NULL, *path_ht = NULL;
    size_t hcap = 0;
    bool ht_tried = false;

    char line[600];
    size_t cnt = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0] || line[0] == '#') continue;

        if (!ht_tried && n > 64) {
            ht_tried = true;
            size_t hc = 128;
            while (hc < n * 2 + 16) hc *= 2;
            id_ht = malloc(hc * sizeof(int32_t));
            path_ht = malloc(hc * sizeof(int32_t));
            if (id_ht && path_ht) {
                hcap = hc;
                memset(id_ht, 0xFF, hc * sizeof(int32_t));
                memset(path_ht, 0xFF, hc * sizeof(int32_t));
                size_t mask = hc - 1;
                for (size_t i = 0; i < n; i++) {
                    if (tracks[i].root_idx != 0) continue;
                    size_t s1 = (size_t)(sub_str_hash(tracks[i].id) & mask);
                    while (id_ht[s1] >= 0) s1 = (s1 + 1) & mask;
                    id_ht[s1] = (int32_t)i;
                    size_t s2 = (size_t)(sub_str_hash(tracks[i].rel_path) & mask);
                    while (path_ht[s2] >= 0) s2 = (s2 + 1) & mask;
                    path_ht[s2] = (int32_t)i;
                }
            } else {
                free(id_ht); free(path_ht);
                id_ht = path_ht = NULL;
            }
        }

        /* Match by 16-hex track ID or by rel_path suffix (Music root only) */
        size_t hit = n;
        if (hcap > 0) {
            size_t mask = hcap - 1;
            if (strlen(line) == 16) {
                size_t s1 = (size_t)(sub_str_hash(line) & mask);
                while (id_ht[s1] >= 0) {
                    size_t idx = (size_t)id_ht[s1];
                    if (strcmp(tracks[idx].id, line) == 0) { hit = idx; break; }
                    s1 = (s1 + 1) & mask;
                }
            }
            if (hit == n) {
                size_t s2 = (size_t)(sub_str_hash(line) & mask);
                while (path_ht[s2] >= 0) {
                    size_t idx = (size_t)path_ht[s2];
                    if (strcmp(tracks[idx].rel_path, line) == 0) { hit = idx; break; }
                    s2 = (s2 + 1) & mask;
                }
            }
        } else {
            if (strlen(line) == 16) {
                for (size_t i = 0; i < n; i++) {
                    if (tracks[i].root_idx != 0) continue;
                    if (strcmp(tracks[i].id, line) == 0) { hit = i; break; }
                }
            }
            if (hit == n) {
                for (size_t i = 0; i < n; i++) {
                    if (tracks[i].root_idx != 0) continue;
                    if (strcmp(tracks[i].rel_path, line) == 0) { hit = i; break; }
                }
            }
        }
        if (hit < n) {
            if (out_idx && cnt < max_out) out_idx[cnt] = hit;
            if (dur_out) *dur_out += tracks[hit].duration_s;
            if (cover_out && !cover_out[0] && tracks[hit].cover_ext[0])
                snprintf(cover_out, 17, "%s", tracks[hit].cover_id);
            cnt++;
        }
    }
    free(id_ht);
    free(path_ht);
    fclose(f);
    return cnt;
}

static size_t sub_collect_playlists(const korra_track_t *tracks, size_t n,
                                    sub_pl_info_t *out, size_t max_out) {
    size_t cnt = 0;
    /* 1. User .m3u8 playlists stored in .korraos/music/playlists/ */
    char pdir[600];
    sub_playlists_dir(pdir, sizeof(pdir));
    DIR *d = opendir(pdir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL && cnt < max_out) {
            if (de->d_name[0] == '.') continue;
            size_t dl = strlen(de->d_name);
            if (dl < 6 || strcasecmp(de->d_name + dl - 5, ".m3u8") != 0) continue;
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%.3800s/%.255s", pdir, de->d_name);
            struct stat st;
            if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            sub_pl_info_t *pl = &out[cnt];
            memset(pl, 0, sizeof(*pl));
            size_t stem = dl - 5;
            if (stem >= sizeof(pl->name)) stem = sizeof(pl->name) - 1;
            memcpy(pl->name, de->d_name, stem); pl->name[stem] = '\0';
            uint64_t h = korra_music_fnv1a(pl->name, strlen(pl->name));
            snprintf(pl->id, sizeof(pl->id), "pl-%016llx", (unsigned long long)h);
            snprintf(pl->file_path, sizeof(pl->file_path), "%s", full);
            pl->changed = (int64_t)st.st_mtime;
            pl->song_count = (uint32_t)sub_read_m3u_tracks(full, tracks, n, NULL, 0, &pl->duration, pl->cover_id);
            cnt++;
        }
        closedir(d);
    }

    /* 2. Virtual Smart Radio Playlists (Mood Radio — playable & offline-pinnable in any Subsonic client!) */
    korra_radio_mood_info_t moods[16];
    size_t nm = korra_radio_list_moods(tracks, n, moods, 12);
    int64_t now_ts = (int64_t)time(NULL);
    for (size_t i = 0; i < nm && cnt < max_out; i++) {
        sub_pl_info_t *pl = &out[cnt++];
        memset(pl, 0, sizeof(*pl));
        snprintf(pl->id, sizeof(pl->id), "pl-mood-%.39s", moods[i].slug);
        snprintf(pl->name, sizeof(pl->name), "Radio: %.55s", moods[i].label);
        snprintf(pl->comment, sizeof(pl->comment), "KorraOS dynamic %.47s mood radio mix", moods[i].label);
        snprintf(pl->mood_slug, sizeof(pl->mood_slug), "%.31s", moods[i].slug);
        pl->is_virtual = true;
        pl->song_count = moods[i].track_count > 50 ? 50 : moods[i].track_count;
        pl->duration = pl->song_count * 210;
        pl->changed = now_ts;
    }
    return cnt;
}

static bool sub_safe_playlist_filename(const char *name, char *out, size_t osz) {
    if (!name || !name[0]) return false;
    size_t w = 0;
    for (size_t i = 0; name[i] && w + 1 < osz && w < 80; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == '/' || c == '\\' || c < 0x20 || c == 0x7F) continue;
        if (w == 0 && c == '.') continue;
        out[w++] = (char)c;
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    return w > 0;
}

/* ---- Main OpenSubsonic Route Dispatcher (/rest/...) ---- */

static bool sub_is_route(const char *target) {
    return strncmp(target, "/rest/", 6) == 0;
}

static void handle_subsonic(int fd, const char *method, const char *target,
                            const char *qs, const char *hdrs, const char *body, uint32_t peer_ip) {
    if (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0) {
        send_http(fd, 405, "Method Not Allowed", "text/plain", NULL, "Method Not Allowed", 18);
        return;
    }
    /* Extract method name: strip leading "/rest/" and optional ".view" suffix */
    char op[64] = "";
    const char *mstart = target + 6;
    size_t mlen = strlen(mstart);
    if (mlen >= 5 && strcasecmp(mstart + mlen - 5, ".view") == 0) mlen -= 5;
    if (mlen == 0 || mlen >= sizeof(op)) { sub_send_err(fd, 0, "Unknown endpoint"); return; }
    memcpy(op, mstart, mlen);
    op[mlen] = '\0';

    char fmt_p[16] = "json";
    sub_param(qs, body, "f", fmt_p, sizeof(fmt_p));

    /* OpenSubsonic spec: getOpenSubsonicExtensions is accessible without authentication */
    if (strcmp(op, "getOpenSubsonicExtensions") == 0) {
        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"openSubsonicExtensions\":["
                         "{\"name\":\"apiKeyAuthentication\",\"versions\":[1]},"
                         "{\"name\":\"formPost\",\"versions\":[1]}]");
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* Authenticate via apiKey, u+p/p=enc:, or Basic (strictly scoped "subsonic" App Passwords) */
    char u[64] = "", p[200] = "", tok[64] = "", salt[64] = "", apikey[200] = "";
    sub_param(qs, body, "u", u, sizeof(u));
    sub_param(qs, body, "p", p, sizeof(p));
    sub_param(qs, body, "t", tok, sizeof(tok));
    sub_param(qs, body, "s", salt, sizeof(salt));
    sub_param(qs, body, "apiKey", apikey, sizeof(apikey));

    bool authed = false, rate_limited = false;
    char auth_user[48] = "korra-music";

    if (apikey[0]) {
        authed = sub_verify_apikey_or_pw(u, apikey, true, peer_ip, auth_user, &rate_limited);
        secure_zero(apikey, sizeof(apikey));
    } else if (p[0]) {
        char decoded[200] = "";
        const char *pw = p;
        if (strncmp(p, "enc:", 4) == 0 && sub_hex_decode(p + 4, decoded, sizeof(decoded))) pw = decoded;
        authed = sub_verify_apikey_or_pw(u, pw, false, peer_ip, auth_user, &rate_limited);
        secure_zero(decoded, sizeof(decoded));
        secure_zero(p, sizeof(p));
    } else if (tok[0] || salt[0]) {
        /* Tell OpenSubsonic clients to switch to apiKeyAuthentication (error code 41) */
        sub_send_err(fd, 41, "Token authentication not supported; use OpenSubsonic apiKey or password");
        return;
    } else {
        /* Try HTTP Basic auth with scoped subsonic app password */
        char ahdr[256] = "";
        if (extract_header_val(hdrs, "Authorization", ahdr, sizeof(ahdr)) && strncasecmp(ahdr, "Basic ", 6) == 0) {
            char dec[256] = "";
            web_b64_decode(ahdr + 6, dec, sizeof(dec));
            char *col = strchr(dec, ':');
            if (col) {
                *col = '\0';
                authed = sub_verify_apikey_or_pw(dec, col + 1, false, peer_ip, auth_user, &rate_limited);
            }
            secure_zero(dec, sizeof(dec));
        }
        secure_zero(ahdr, sizeof(ahdr));
    }

    if (rate_limited) {
        send_json(fd, 429, "Too Many Requests", "{\"subsonic-response\":{\"status\":\"failed\",\"version\":\"1.16.1\",\"error\":{\"code\":40,\"message\":\"Too many failed attempts\"}}}");
        return;
    }
    if (!authed) {
        sub_send_err(fd, 40, "Wrong username or password");
        return;
    }

    /* Fast non-library endpoints */
    if (strcmp(op, "ping") == 0) {
        abs_sb_t sb; sub_sb_begin(&sb, true); sub_send_sb(fd, &sb, fmt_p); return;
    }
    if (strcmp(op, "getLicense") == 0) {
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"license\":{\"valid\":true,\"email\":\"local@korraos.local\"}");
        sub_send_sb(fd, &sb, fmt_p); return;
    }
    if (strcmp(op, "getUser") == 0) {
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"user\":{\"username\":"); abs_sb_jstr(&sb, auth_user);
        abs_sb_puts(&sb, ",\"scrobblingEnabled\":true,\"adminRole\":false,\"settingsRole\":false,"
                         "\"downloadRole\":true,\"uploadRole\":false,\"playlistRole\":true,"
                         "\"coverArtRole\":false,\"commentRole\":false,\"podcastRole\":false,"
                         "\"streamRole\":true,\"jukeboxRole\":false,\"shareRole\":false}");
        sub_send_sb(fd, &sb, fmt_p); return;
    }
    if (strcmp(op, "getMusicFolders") == 0) {
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"musicFolders\":{\"musicFolder\":[{\"id\":1,\"name\":\"Music\"}]}");
        sub_send_sb(fd, &sb, fmt_p); return;
    }

    /* Media delivery endpoints: stream, download, getCoverArt */
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));

    if (strcmp(op, "stream") == 0 || strcmp(op, "download") == 0) {
        char id[32] = "";
        korra_track_t tr;
        if (!sub_param(qs, body, "id", id, sizeof(id)) || strlen(id) != 16 ||
            !korra_music_get_by_id(cache_dir, id, &tr) || tr.root_idx != 0) {
            sub_send_err(fd, 70, "Track not found");
            return;
        }
        char fqs[48];
        snprintf(fqs, sizeof(fqs), "id=%s", id);
        handle_music_stream(fd, fqs, hdrs);
        return;
    }

    if (strcmp(op, "getCoverArt") == 0) {
        char id[48] = "";
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !id[0]) {
            send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
            return;
        }
        char cid[17] = "";
        size_t ntr = 0;
        const korra_track_t *trs = korra_music_mmap_tracks(cache_dir, &ntr);
        if (strlen(id) == 16) {
            /* Strictly restrict cover delivery to Music root (root_idx == 0) */
            for (size_t i = 0; i < ntr; i++) {
                if (trs[i].root_idx != 0 || !trs[i].cover_ext[0]) continue;
                if (strcmp(trs[i].cover_id, id) == 0 || strcmp(trs[i].id, id) == 0) {
                    snprintf(cid, sizeof(cid), "%s", trs[i].cover_id);
                    break;
                }
            }
        } else if (strncmp(id, "al-", 3) == 0 && strlen(id) == 19) {
            for (size_t i = 0; i < ntr; i++) {
                if (trs[i].root_idx != 0 || !trs[i].cover_ext[0]) continue;
                if (strcmp(trs[i].folder_id, id + 3) == 0) {
                    snprintf(cid, sizeof(cid), "%s", trs[i].cover_id);
                    break;
                }
            }
        } else if (strncmp(id, "ar-", 3) == 0 && strlen(id) == 19) {
            for (size_t i = 0; i < ntr; i++) {
                if (trs[i].root_idx != 0 || !trs[i].cover_ext[0]) continue;
                char aid[20];
                korra_radio_artist_id(korra_radio_track_artist(&trs[i]), aid);
                if (strcmp(aid, id) == 0) {
                    snprintf(cid, sizeof(cid), "%s", trs[i].cover_id);
                    break;
                }
            }
        }
        if (strlen(cid) != 16) {
            send_http(fd, 404, "Not Found", "text/plain", NULL, "No Cover", 8);
            return;
        }
        char fqs[48];
        snprintf(fqs, sizeof(fqs), "id=%s", cid);
        handle_music_cover(fd, fqs);
        return;
    }

    /* Zero-copy read-only mmap view of music.idx */
    size_t ntracks = 0;
    const korra_track_t *tracks = korra_music_mmap_tracks(cache_dir, &ntracks);

    /* ---- korraSyncManifest (KorraOS fast incremental library sync over OpenSubsonic) ---- */
    if (strcmp(op, "korraSyncManifest") == 0) {
        char raw_p[384] = "", sub_p[384] = "";
        (void)sub_param(qs, body, "path", raw_p, sizeof(raw_p));
        /* Trim leading/trailing spaces and slashes */
        const char *s = raw_p;
        while (*s == ' ' || *s == '\t' || *s == '/') s++;
        size_t slen = strlen(s);
        while (slen > 0 && (s[slen - 1] == ' ' || s[slen - 1] == '\t' || s[slen - 1] == '/')) slen--;
        if (slen >= sizeof(sub_p)) { sub_send_err(fd, 10, "Sync path too long"); return; }
        memcpy(sub_p, s, slen);
        sub_p[slen] = '\0';
        /* Reject control chars, backslashes, or dot-dot traversal */
        for (size_t i = 0; i < slen; i++) {
            unsigned char c = (unsigned char)sub_p[i];
            if (c < 0x20 || c == 0x7f || c == '\\') { sub_send_err(fd, 10, "Invalid sync path"); return; }
            if (sub_p[i] == '.' && sub_p[i + 1] == '.' &&
                (i == 0 || sub_p[i - 1] == '/') &&
                (sub_p[i + 2] == '\0' || sub_p[i + 2] == '/')) {
                sub_send_err(fd, 10, "Invalid sync path");
                return;
            }
        }
        /* Allow optional leading "Music" or "Music/" to map cleanly to Music root */
        if (strcasecmp(sub_p, "Music") == 0) {
            sub_p[0] = '\0';
            slen = 0;
        } else if (strncasecmp(sub_p, "Music/", 6) == 0) {
            memmove(sub_p, sub_p + 6, slen - 5);
            slen -= 6;
            while (sub_p[0] == '/') { memmove(sub_p, sub_p + 1, slen); slen--; }
        }

        uint64_t total_count = 0, total_bytes = 0;
        for (size_t i = 0; i < ntracks; i++) {
            if (tracks[i].root_idx != 0) continue;
            const char *rel = tracks[i].rel_path;
            if (slen > 0) {
                if (strncasecmp(rel, sub_p, slen) != 0 || rel[slen] != '/') continue;
                rel += slen + 1;
            }
            if (!rel[0] || strpbrk(rel, "\t\r\n") != NULL || strstr(rel, "..") != NULL) continue;
            total_count++;
            total_bytes += tracks[i].size;
        }

        korra_music_stats_t mst;
        memset(&mst, 0, sizeof(mst));
        (void)korra_music_get_stats(cache_dir, &mst);

        abs_sb_t sb;
        memset(&sb, 0, sizeof(sb));
        abs_sb_printf(&sb, "KSM1\t%llu\t%llu\t%lld\n",
                      (unsigned long long)total_count,
                      (unsigned long long)total_bytes,
                      (long long)mst.built_at);
        for (size_t i = 0; i < ntracks && !sb.oom; i++) {
            if (tracks[i].root_idx != 0) continue;
            const char *rel = tracks[i].rel_path;
            if (slen > 0) {
                if (strncasecmp(rel, sub_p, slen) != 0 || rel[slen] != '/') continue;
                rel += slen + 1;
            }
            if (!rel[0] || strpbrk(rel, "\t\r\n") != NULL || strstr(rel, "..") != NULL) continue;
            abs_sb_printf(&sb, "%s\t%llu\t%lld\t%s\t%s\t%s\n",
                          tracks[i].id,
                          (unsigned long long)tracks[i].size,
                          (long long)tracks[i].mtime,
                          tracks[i].cover_id,
                          tracks[i].cover_ext,
                          rel);
        }
        if (sb.oom || !sb.b) {
            send_http(fd, 500, "Internal Server Error", "text/plain", NULL, "OOM", 3);
        } else {
            send_http(fd, 200, "OK", "text/tab-separated-values; charset=utf-8",
                      "Cache-Control: no-store\r\n", sb.b, sb.len);
        }
        free(sb.b);
        return;
    }

    korra_radio_meta_load();

    /* ---- KorraOS extension: compact album-level Mood/Genre/Similar catalog for offline player radio ---- */
    if (strcmp(op, "korraRadioCatalog") == 0) {
        char idx_path[600], meta_path[600];
        snprintf(idx_path, sizeof(idx_path), "%.540s/music.idx", cache_dir);
        snprintf(meta_path, sizeof(meta_path), "%.540s/radio-meta.tsv", cache_dir);
        struct stat ist, mst_s;
        memset(&ist, 0, sizeof(ist));
        memset(&mst_s, 0, sizeof(mst_s));
        (void)stat(idx_path, &ist);
        (void)stat(meta_path, &mst_s);
        char ver[32];
        snprintf(ver, sizeof(ver), "%08llx%08llx",
                 (unsigned long long)((uint64_t)ist.st_mtime ^ ((uint64_t)mst_s.st_mtime * 2654435761ULL)),
                 (unsigned long long)((uint64_t)ist.st_size ^ ((uint64_t)mst_s.st_size * 40503ULL)));

        char since_p[48] = "";
        (void)sub_param(qs, body, "since", since_p, sizeof(since_p));
        if (since_p[0] && strcmp(since_p, ver) == 0) {
            char unch[64];
            int ulen = snprintf(unch, sizeof(unch), "KRC1\tUNCHANGED\t%s\n", ver);
            send_http(fd, 200, "OK", "text/tab-separated-values; charset=utf-8",
                      "Cache-Control: no-store\r\n", unch, (size_t)ulen);
            return;
        }

        korra_radio_mood_info_t moods[48];
        size_t nm = korra_radio_list_moods(tracks, ntracks, moods, 48);
        korra_radio_genre_info_t *genres = calloc(100, sizeof(*genres));
        size_t ng = genres ? korra_radio_list_genres(tracks, ntracks, genres, 100) : 0;

        /* Count unique Music/ album folders first for header */
        size_t nal = 0;
        char last_fid[17] = "";
        for (size_t i = 0; i < ntracks; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (last_fid[0] && strcmp(tracks[i].folder_id, last_fid) == 0) continue;
            snprintf(last_fid, sizeof(last_fid), "%.16s", tracks[i].folder_id);
            nal++;
        }

        abs_sb_t sb;
        memset(&sb, 0, sizeof(sb));
        abs_sb_printf(&sb, "KRC1\t%s\t%zu\t%zu\t%zu\n", ver, nm, ng, nal);

        for (size_t i = 0; i < nm && !sb.oom; i++) {
            abs_sb_printf(&sb, "M\t%s\t%s\t%u\n",
                          moods[i].slug, moods[i].label, (unsigned)moods[i].track_count);
        }
        for (size_t i = 0; i < ng && !sb.oom; i++) {
            abs_sb_printf(&sb, "G\t%s\t%u\t%u\n",
                          genres[i].name, (unsigned)genres[i].song_count, (unsigned)genres[i].album_count);
        }
        free(genres);

        /* Emit one compact homonym-safe album row per unique folder_id */
        last_fid[0] = '\0';
        for (size_t i = 0; i < ntracks && !sb.oom; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (last_fid[0] && strcmp(tracks[i].folder_id, last_fid) == 0) continue;
            snprintf(last_fid, sizeof(last_fid), "%.16s", tracks[i].folder_id);

            const korra_track_t *t = &tracks[i];
            if (!t->folder[0] || strpbrk(t->folder, "\t\r\n") != NULL) continue;
            const radio_meta_rec_t *rm = korra_radio_meta_get(t->folder_id);

            char eff_s[340], eff_m[240], eff_s_low[340], eff_m_low[240];
            korra_radio_eff_styles(t, rm, eff_s, sizeof(eff_s));
            korra_radio_eff_moods(t, rm, eff_m, sizeof(eff_m));
            korra_radio_norm_lower(eff_s, eff_s_low, sizeof(eff_s_low));
            korra_radio_norm_lower(eff_m, eff_m_low, sizeof(eff_m_low));

            int yr = t->year[0] ? atoi(t->year) : 0;
            uint16_t bpm = korra_radio_eff_bpm(t, rm);

            /* Precompute exact matched mood slugs (built-in + valid custom mood slugs) */
            char mslugs[256] = "";
            size_t mlen = 0;
            for (size_t m = 0; m < KORRA_BUILTIN_MOODS; m++) {
                if (!k_korra_moods[m].in_mood_list) continue;
                if (korra_radio_mood_score_pre(eff_s_low, eff_m_low, yr, bpm, &k_korra_moods[m]) >= 0.45) {
                    int w = snprintf(mslugs + mlen, sizeof(mslugs) - mlen, "%s%s",
                                     mlen ? "|" : "", k_korra_moods[m].slug);
                    if (w > 0 && mlen + (size_t)w < sizeof(mslugs)) mlen += (size_t)w;
                }
            }
            if (eff_m[0]) {
                char toks[8][48];
                size_t nt = korra_radio_split_tokens(eff_m, toks, 8);
                for (size_t k = 0; k < nt; k++) {
                    if (korra_radio_find_mood(toks[k]) || !korra_radio_is_valid_mood_tag(toks[k])) continue;
                    char sl[48];
                    korra_radio_norm_lower(toks[k], sl, sizeof(sl));
                    for (char *q = sl; *q; q++) if (*q == ' ') *q = '-';
                    if (!sl[0] || strstr(mslugs, sl) != NULL) continue;
                    int w = snprintf(mslugs + mlen, sizeof(mslugs) - mlen, "%s%s",
                                     mlen ? "|" : "", sl);
                    if (w > 0 && mlen + (size_t)w < sizeof(mslugs)) mlen += (size_t)w;
                }
            }

            /* Sanitize tabs/newlines out of styles, similar, artist_key */
            char st_out[256], sim_out[256], akey_out[48];
            snprintf(st_out, sizeof(st_out), "%.255s", eff_s);
            snprintf(sim_out, sizeof(sim_out), "%.255s", (rm && rm->similar[0]) ? rm->similar : "");
            snprintf(akey_out, sizeof(akey_out), "%.47s", (rm && rm->artist_key[0]) ? rm->artist_key : "");
            for (char *q = st_out; *q; q++) if (*q == '\t' || *q == '\r' || *q == '\n') *q = ' ';
            for (char *q = sim_out; *q; q++) if (*q == '\t' || *q == '\r' || *q == '\n') *q = ' ';
            for (char *q = akey_out; *q; q++) if (*q == '\t' || *q == '\r' || *q == '\n') *q = ' ';

            abs_sb_printf(&sb, "A\t%s\t%s\t%s\t%s\t%s\t%d\t%u\n",
                          t->folder, akey_out, mslugs, st_out, sim_out, yr, (unsigned)bpm);
        }

        if (sb.oom || !sb.b) {
            send_http(fd, 500, "Internal Server Error", "text/plain", NULL, "OOM", 3);
        } else {
            send_http(fd, 200, "OK", "text/tab-separated-values; charset=utf-8",
                      "Cache-Control: no-store\r\n", sb.b, sb.len);
        }
        free(sb.b);
        return;
    }

    /* ---- getArtists / getIndexes ---- */
    if (strcmp(op, "getArtists") == 0 || strcmp(op, "getIndexes") == 0) {
        sub_artist_agg_t *arts = NULL;
        size_t na = sub_collect_artists(tracks, ntracks, &arts);
        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        bool is_idx = (strcmp(op, "getIndexes") == 0);
        abs_sb_printf(&sb, ",\"%s\":{\"ignoredArticles\":\"The An A\",\"index\":[", is_idx ? "indexes" : "artists");
        char cur_bucket = 0;
        bool open_grp = false;
        for (size_t i = 0; i < na; i++) {
            unsigned char ch = (unsigned char)arts[i].name[0];
            char b = (ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') :
                     (ch >= 'A' && ch <= 'Z') ? (char)ch : '#';
            if (b != cur_bucket) {
                if (open_grp) abs_sb_puts(&sb, "]}");
                abs_sb_printf(&sb, "%s{\"name\":\"%c\",\"artist\":[", open_grp ? "," : "", b);
                cur_bucket = b;
                open_grp = true;
            } else {
                abs_sb_puts(&sb, ",");
            }
            abs_sb_puts(&sb, "{\"id\":"); abs_sb_jstr(&sb, arts[i].id);
            abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, arts[i].name);
            abs_sb_printf(&sb, ",\"albumCount\":%u", (unsigned)arts[i].album_count);
            if (arts[i].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, arts[i].cover_id); }
            int64_t sts = sub_star_ts('r', arts[i].id);
            if (sts > 0) {
                char sdt[32]; iso8601_utc(sts, sdt, sizeof(sdt));
                abs_sb_puts(&sb, ",\"starred\":"); abs_sb_jstr(&sb, sdt);
            }
            abs_sb_puts(&sb, "}");
        }
        if (open_grp) abs_sb_puts(&sb, "]}");
        abs_sb_puts(&sb, "]}");
        free(arts);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getArtist ---- */
    if (strcmp(op, "getArtist") == 0) {
        char id[48] = "";
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !id[0]) { sub_send_err(fd, 10, "Missing id"); return; }
        sub_album_agg_t *als = NULL;
        size_t nal = sub_collect_albums(tracks, ntracks, id, &als);
        if (nal == 0) { free(als); sub_send_err(fd, 70, "Artist not found"); return; }
        if (nal > 1) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_year);
        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"artist\":{\"id\":"); abs_sb_jstr(&sb, id);
        abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, als[0].artist);
        abs_sb_printf(&sb, ",\"albumCount\":%zu", nal);
        if (als[0].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, als[0].cover_id); }
        int64_t sts = sub_star_ts('r', id);
        if (sts > 0) {
            char sdt[32]; iso8601_utc(sts, sdt, sizeof(sdt));
            abs_sb_puts(&sb, ",\"starred\":"); abs_sb_jstr(&sb, sdt);
        }
        abs_sb_puts(&sb, ",\"album\":[");
        for (size_t i = 0; i < nal; i++) {
            if (i) abs_sb_puts(&sb, ",");
            sub_sb_album(&sb, &als[i], false);
        }
        abs_sb_puts(&sb, "]}");
        free(als);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getAlbumList2 / getAlbumList ---- */
    if (strcmp(op, "getAlbumList2") == 0 || strcmp(op, "getAlbumList") == 0) {
        char type[32] = "newest", sz_s[16] = "40", off_s[16] = "0", gen[64] = "", fy_s[16] = "", ty_s[16] = "";
        sub_param(qs, body, "type", type, sizeof(type));
        sub_param(qs, body, "size", sz_s, sizeof(sz_s));
        sub_param(qs, body, "offset", off_s, sizeof(off_s));
        sub_param(qs, body, "genre", gen, sizeof(gen));
        sub_param(qs, body, "fromYear", fy_s, sizeof(fy_s));
        sub_param(qs, body, "toYear", ty_s, sizeof(ty_s));
        long sz = atol(sz_s); if (sz <= 0) sz = 40; if (sz > 500) sz = 500;
        long off = atol(off_s); if (off < 0) off = 0;

        sub_album_agg_t *als = NULL;
        size_t nal = sub_collect_albums(tracks, ntracks, NULL, &als);

        /* Filter in-place for starred / byGenre / byYear */
        size_t kept = 0;
        int fy = atoi(fy_s), ty = atoi(ty_s);
        for (size_t i = 0; i < nal; i++) {
            bool ok = true;
            if (strcmp(type, "starred") == 0) ok = (als[i].starred_ts > 0);
            else if (strcmp(type, "byGenre") == 0 && gen[0]) ok = korra_radio_str_icontains(als[i].genre, gen);
            else if (strcmp(type, "byYear") == 0) {
                int lo = fy <= ty ? fy : ty, hi = fy <= ty ? ty : fy;
                ok = (als[i].year > 0 && (lo <= 0 || als[i].year >= lo) && (hi <= 0 || als[i].year <= hi));
            }
            if (ok) als[kept++] = als[i];
        }
        nal = kept;

        if (strcmp(type, "random") == 0 && nal > 1) {
            uint64_t rng = korra_radio_rng_seed();
            for (size_t i = nal - 1; i > 0; i--) {
                size_t j = (size_t)(korra_radio_rng_next(&rng) % (i + 1));
                sub_album_agg_t tmp = als[i]; als[i] = als[j]; als[j] = tmp;
            }
        } else if (nal > 1) {
            if (strcmp(type, "alphabeticalByName") == 0) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_name);
            else if (strcmp(type, "alphabeticalByArtist") == 0) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_artist);
            else if (strcmp(type, "recent") == 0) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_recent);
            else if (strcmp(type, "frequent") == 0) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_frequent);
            else if (strcmp(type, "byYear") == 0) qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_year);
            else qsort(als, nal, sizeof(sub_album_agg_t), cmp_sub_album_newest);
        }

        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"album\":[", strcmp(op, "getAlbumList") == 0 ? "albumList" : "albumList2");
        size_t end = (size_t)off + (size_t)sz;
        if (end > nal) end = nal;
        for (size_t i = (size_t)off; i < end; i++) {
            if (i > (size_t)off) abs_sb_puts(&sb, ",");
            sub_sb_album(&sb, &als[i], false);
        }
        abs_sb_puts(&sb, "]}");
        free(als);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getAlbum ---- */
    if (strcmp(op, "getAlbum") == 0) {
        char id[48] = "";
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !id[0]) { sub_send_err(fd, 10, "Missing id"); return; }
        const char *fid = (strncmp(id, "al-", 3) == 0) ? (id + 3) : id;
        const korra_track_t **list = NULL;
        size_t lcap = 32, ln = 0;
        list = malloc(lcap * sizeof(*list));
        sub_album_agg_t al;
        memset(&al, 0, sizeof(al));
        for (size_t i = 0; i < ntracks && list; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (strcmp(tracks[i].folder_id, fid) != 0) continue;
            if (ln == 0) {
                korra_radio_album_id(&tracks[i], al.id);
                snprintf(al.folder_id, sizeof(al.folder_id), "%s", tracks[i].folder_id);
                const char *leaf = strrchr(tracks[i].folder, '/');
                snprintf(al.name, sizeof(al.name), "%s",
                         tracks[i].album[0] ? tracks[i].album : (leaf ? leaf + 1 : tracks[i].folder));
                snprintf(al.artist, sizeof(al.artist), "%s", korra_radio_track_artist(&tracks[i]));
                korra_radio_artist_id(al.artist, al.artist_id);
                if (tracks[i].genre[0]) snprintf(al.genre, sizeof(al.genre), "%s", tracks[i].genre);
                if (tracks[i].year[0]) al.year = atoi(tracks[i].year);
                al.starred_ts = sub_star_ts('a', al.id);
            }
            if (ln >= lcap) {
                size_t nc = lcap * 2;
                const korra_track_t **nl = realloc(list, nc * sizeof(*list));
                if (!nl) break;
                list = nl; lcap = nc;
            }
            list[ln++] = &tracks[i];
            al.song_count++;
            al.duration += tracks[i].duration_s;
            if (tracks[i].mtime > al.newest_mtime) al.newest_mtime = tracks[i].mtime;
            if (!al.cover_id[0] && tracks[i].cover_ext[0]) snprintf(al.cover_id, sizeof(al.cover_id), "%s", tracks[i].cover_id);
            al.play_count += sub_scrob_count(tracks[i].id);
        }
        if (ln == 0) { free(list); sub_send_err(fd, 70, "Album not found"); return; }
        if (ln > 1) qsort(list, ln, sizeof(*list), cmp_sub_track_order);

        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"album\":");
        sub_sb_album(&sb, &al, true);
        abs_sb_puts(&sb, ",\"song\":[");
        for (size_t i = 0; i < ln; i++) {
            if (i) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, list[i]);
        }
        abs_sb_puts(&sb, "]}");
        free(list);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getSong ---- */
    if (strcmp(op, "getSong") == 0) {
        char id[32] = "";
        korra_track_t t;
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !korra_music_get_by_id(cache_dir, id, &t) || t.root_idx != 0) {
            sub_send_err(fd, 70, "Song not found"); return;
        }
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"song\":"); sub_sb_song(&sb, &t);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- search3 / search2 ---- */
    if (strcmp(op, "search3") == 0 || strcmp(op, "search2") == 0) {
        char q[128] = "", ac_s[16] = "20", alc_s[16] = "20", sc_s[16] = "40";
        sub_param(qs, body, "query", q, sizeof(q));
        sub_param(qs, body, "artistCount", ac_s, sizeof(ac_s));
        sub_param(qs, body, "albumCount", alc_s, sizeof(alc_s));
        sub_param(qs, body, "songCount", sc_s, sizeof(sc_s));
        /* Strip surrounding quotes some Subsonic clients send (e.g. query="") */
        size_t ql = strlen(q);
        if (ql >= 2 && q[0] == '"' && q[ql - 1] == '"') { memmove(q, q + 1, ql - 2); q[ql - 2] = '\0'; }
        long ac = atol(ac_s); if (ac < 0) ac = 0; if (ac > 200) ac = 200;
        long alc = atol(alc_s); if (alc < 0) alc = 0; if (alc > 200) alc = 200;
        long sc = atol(sc_s); if (sc < 0) sc = 0; if (sc > 200) sc = 200;

        abs_sb_t sb;
        sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"artist\":[", strcmp(op, "search2") == 0 ? "searchResult2" : "searchResult3");

        if (ac > 0) {
            sub_artist_agg_t *arts = NULL;
            size_t na = sub_collect_artists(tracks, ntracks, &arts);
            long out_a = 0;
            for (size_t i = 0; i < na && out_a < ac; i++) {
                if (q[0] && !korra_radio_str_icontains(arts[i].name, q)) continue;
                if (out_a++) abs_sb_puts(&sb, ",");
                abs_sb_puts(&sb, "{\"id\":"); abs_sb_jstr(&sb, arts[i].id);
                abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, arts[i].name);
                abs_sb_printf(&sb, ",\"albumCount\":%u", (unsigned)arts[i].album_count);
                if (arts[i].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, arts[i].cover_id); }
                abs_sb_puts(&sb, "}");
            }
            free(arts);
        }
        abs_sb_puts(&sb, "],\"album\":[");
        if (alc > 0) {
            sub_album_agg_t *als = NULL;
            size_t nal = sub_collect_albums(tracks, ntracks, NULL, &als);
            long out_al = 0;
            for (size_t i = 0; i < nal && out_al < alc; i++) {
                if (q[0] && !korra_radio_str_icontains(als[i].name, q) &&
                    !korra_radio_str_icontains(als[i].artist, q) &&
                    !korra_radio_str_icontains(als[i].genre, q)) continue;
                if (out_al++) abs_sb_puts(&sb, ",");
                sub_sb_album(&sb, &als[i], false);
            }
            free(als);
        }
        abs_sb_puts(&sb, "],\"song\":[");
        if (sc > 0) {
            long out_s = 0;
            for (size_t i = 0; i < ntracks && out_s < sc; i++) {
                const korra_track_t *t = &tracks[i];
                if (t->root_idx != 0) continue;
                if (q[0] && !korra_radio_str_icontains(t->title, q) &&
                    !korra_radio_str_icontains(t->artist, q) &&
                    !korra_radio_str_icontains(t->album, q) &&
                    !korra_radio_str_icontains(t->genre, q) &&
                    !korra_radio_str_icontains(t->mood, q)) continue;
                if (out_s++) abs_sb_puts(&sb, ",");
                sub_sb_song(&sb, t);
            }
        }
        abs_sb_puts(&sb, "]}");
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getGenres (Top 100 Style Radio directory, alphabetical) ---- */
    if (strcmp(op, "getGenres") == 0) {
        korra_radio_genre_info_t *gs = calloc(100, sizeof(*gs));
        size_t ng = gs ? korra_radio_list_genres(tracks, ntracks, gs, 100) : 0;
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"genres\":{\"genre\":[");
        for (size_t i = 0; i < ng; i++) {
            if (i) abs_sb_puts(&sb, ",");
            abs_sb_puts(&sb, "{\"value\":"); abs_sb_jstr(&sb, gs[i].name);
            abs_sb_printf(&sb, ",\"songCount\":%u,\"albumCount\":%u}", (unsigned)gs[i].song_count, (unsigned)gs[i].album_count);
        }
        abs_sb_puts(&sb, "]}");
        free(gs);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getSongsByGenre / getRandomSongs (Style Radio, Mood Radio & Era Mix) ---- */
    if (strcmp(op, "getRandomSongs") == 0 || strcmp(op, "getSongsByGenre") == 0) {
        char gen[64] = "", sz_s[16] = "50", fy_s[16] = "", ty_s[16] = "";
        sub_param(qs, body, "genre", gen, sizeof(gen));
        if (!sub_param(qs, body, "size", sz_s, sizeof(sz_s)))
            sub_param(qs, body, "count", sz_s, sizeof(sz_s));
        sub_param(qs, body, "fromYear", fy_s, sizeof(fy_s));
        sub_param(qs, body, "toYear", ty_s, sizeof(ty_s));
        long sz = atol(sz_s); if (sz <= 0) sz = 50; if (sz > 200) sz = 200;

        size_t *picks = malloc((size_t)sz * sizeof(size_t));
        size_t got = picks ? korra_radio_style(tracks, ntracks, gen, atoi(fy_s), atoi(ty_s),
                                               sub_is_song_starred, sub_scrob_last_played,
                                               picks, (size_t)sz) : 0;
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"song\":[",
                      strcmp(op, "getSongsByGenre") == 0 ? "songsByGenre" : "randomSongs");
        for (size_t i = 0; i < got; i++) {
            if (i) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, &tracks[picks[i]]);
        }
        abs_sb_puts(&sb, "]}");
        free(picks);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getSimilarSongs2 / getSimilarSongs (Artist Radio) ---- */
    if (strcmp(op, "getSimilarSongs2") == 0 || strcmp(op, "getSimilarSongs") == 0) {
        char id[128] = "", cnt_s[16] = "50";
        sub_param(qs, body, "id", id, sizeof(id));
        sub_param(qs, body, "count", cnt_s, sizeof(cnt_s));
        long cnt = atol(cnt_s); if (cnt <= 0) cnt = 50; if (cnt > 200) cnt = 200;

        size_t *picks = malloc((size_t)cnt * sizeof(size_t));
        size_t got = (picks && id[0]) ? korra_radio_artist(tracks, ntracks, id,
                                                           sub_is_song_starred, sub_scrob_last_played,
                                                           picks, (size_t)cnt, NULL, 0, NULL) : 0;
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"song\":[",
                      strcmp(op, "getSimilarSongs") == 0 ? "similarSongs" : "similarSongs2");
        for (size_t i = 0; i < got; i++) {
            if (i) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, &tracks[picks[i]]);
        }
        abs_sb_puts(&sb, "]}");
        free(picks);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getArtistInfo2 / getArtistInfo (Similar Artists graph) ---- */
    if (strcmp(op, "getArtistInfo2") == 0 || strcmp(op, "getArtistInfo") == 0) {
        char id[128] = "", cnt_s[16] = "20";
        sub_param(qs, body, "id", id, sizeof(id));
        sub_param(qs, body, "count", cnt_s, sizeof(cnt_s));
        long cnt = atol(cnt_s); if (cnt <= 0) cnt = 20; if (cnt > 50) cnt = 50;

        korra_radio_similar_artist_t sims[50];
        size_t nsims = 0;
        if (id[0]) {
            (void)korra_radio_artist(tracks, ntracks, id, NULL, NULL, NULL, 0, sims, (size_t)cnt, &nsims);
        }
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"similarArtist\":[",
                      strcmp(op, "getArtistInfo") == 0 ? "artistInfo" : "artistInfo2");
        for (size_t i = 0; i < nsims; i++) {
            if (i) abs_sb_puts(&sb, ",");
            abs_sb_puts(&sb, "{\"id\":"); abs_sb_jstr(&sb, sims[i].artist_id);
            abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, sims[i].name);
            abs_sb_printf(&sb, ",\"albumCount\":%u", (unsigned)sims[i].album_count);
            if (sims[i].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, sims[i].cover_id); }
            abs_sb_puts(&sb, "}");
        }
        abs_sb_puts(&sb, "]}");
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getTopSongs ---- */
    if (strcmp(op, "getTopSongs") == 0) {
        char artist[128] = "", cnt_s[16] = "50";
        sub_param(qs, body, "artist", artist, sizeof(artist));
        sub_param(qs, body, "count", cnt_s, sizeof(cnt_s));
        long cnt = atol(cnt_s); if (cnt <= 0) cnt = 50; if (cnt > 200) cnt = 200;

        typedef struct { size_t idx; uint32_t score; } top_s_t;
        top_s_t *cand = malloc((ntracks ? ntracks : 1) * sizeof(top_s_t));
        size_t nc = 0;
        for (size_t i = 0; i < ntracks && cand && artist[0]; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (strcasecmp(korra_radio_track_artist(&tracks[i]), artist) != 0 &&
                strcasecmp(tracks[i].artist, artist) != 0) continue;
            cand[nc].idx = i;
            cand[nc].score = sub_scrob_count(tracks[i].id) * 10U + (sub_is_song_starred(tracks[i].id) ? 50U : 0U);
            nc++;
        }
        /* Simple partial selection of top cnt */
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"topSongs\":{\"song\":[");
        size_t limit = nc < (size_t)cnt ? nc : (size_t)cnt;
        for (size_t k = 0; k < limit; k++) {
            size_t best = k;
            for (size_t j = k + 1; j < nc; j++)
                if (cand[j].score > cand[best].score) best = j;
            if (best != k) { top_s_t t = cand[k]; cand[k] = cand[best]; cand[best] = t; }
            if (k) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, &tracks[cand[k].idx]);
        }
        abs_sb_puts(&sb, "]}");
        free(cand);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- getPlaylists / getPlaylist / createPlaylist / updatePlaylist / deletePlaylist ---- */
    if (strcmp(op, "getPlaylists") == 0) {
        sub_pl_info_t *pls = calloc(SUB_MAX_PLAYLISTS, sizeof(sub_pl_info_t));
        size_t np = pls ? sub_collect_playlists(tracks, ntracks, pls, SUB_MAX_PLAYLISTS) : 0;
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"playlists\":{\"playlist\":[");
        for (size_t i = 0; i < np; i++) {
            char dt[32]; iso8601_utc(pls[i].changed, dt, sizeof(dt));
            if (i) abs_sb_puts(&sb, ",");
            abs_sb_puts(&sb, "{\"id\":"); abs_sb_jstr(&sb, pls[i].id);
            abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, pls[i].name);
            if (pls[i].comment[0]) { abs_sb_puts(&sb, ",\"comment\":"); abs_sb_jstr(&sb, pls[i].comment); }
            abs_sb_puts(&sb, ",\"owner\":"); abs_sb_jstr(&sb, pls[i].is_virtual ? "KorraOS Radio" : auth_user);
            abs_sb_printf(&sb, ",\"public\":true,\"songCount\":%u,\"duration\":%u,\"created\":",
                          (unsigned)pls[i].song_count, (unsigned)pls[i].duration);
            abs_sb_jstr(&sb, dt);
            abs_sb_puts(&sb, ",\"changed\":"); abs_sb_jstr(&sb, dt);
            if (pls[i].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, pls[i].cover_id); }
            abs_sb_puts(&sb, "}");
        }
        abs_sb_puts(&sb, "]}");
        free(pls);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    if (strcmp(op, "getPlaylist") == 0) {
        char id[64] = "";
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !id[0]) { sub_send_err(fd, 10, "Missing id"); return; }
        sub_pl_info_t *pls = calloc(SUB_MAX_PLAYLISTS, sizeof(sub_pl_info_t));
        size_t np = pls ? sub_collect_playlists(tracks, ntracks, pls, SUB_MAX_PLAYLISTS) : 0;
        const sub_pl_info_t *hit = NULL;
        for (size_t i = 0; i < np; i++) if (strcmp(pls[i].id, id) == 0) { hit = &pls[i]; break; }
        if (!hit) { free(pls); sub_send_err(fd, 70, "Playlist not found"); return; }

        size_t *picks = malloc(500 * sizeof(size_t));
        size_t got = 0;
        uint32_t dur = 0;
        char cover[17] = "";
        if (picks) {
            if (hit->is_virtual && hit->mood_slug[0]) {
                got = korra_radio_mood(tracks, ntracks, hit->mood_slug,
                                       sub_is_song_starred, sub_scrob_last_played, picks, 50);
                for (size_t i = 0; i < got; i++) {
                    dur += tracks[picks[i]].duration_s;
                    if (!cover[0] && tracks[picks[i]].cover_ext[0])
                        snprintf(cover, sizeof(cover), "%s", tracks[picks[i]].cover_id);
                }
            } else {
                got = sub_read_m3u_tracks(hit->file_path, tracks, ntracks, picks, 500, &dur, cover);
            }
        }
        char dt[32]; iso8601_utc(hit->changed, dt, sizeof(dt));
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_puts(&sb, ",\"playlist\":{\"id\":"); abs_sb_jstr(&sb, hit->id);
        abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, hit->name);
        if (hit->comment[0]) { abs_sb_puts(&sb, ",\"comment\":"); abs_sb_jstr(&sb, hit->comment); }
        abs_sb_puts(&sb, ",\"owner\":"); abs_sb_jstr(&sb, hit->is_virtual ? "KorraOS Radio" : auth_user);
        abs_sb_printf(&sb, ",\"public\":true,\"songCount\":%zu,\"duration\":%u,\"created\":", got, (unsigned)dur);
        abs_sb_jstr(&sb, dt);
        abs_sb_puts(&sb, ",\"changed\":"); abs_sb_jstr(&sb, dt);
        if (cover[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, cover); }
        abs_sb_puts(&sb, ",\"entry\":[");
        for (size_t i = 0; i < got; i++) {
            if (i) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, &tracks[picks[i]]);
        }
        abs_sb_puts(&sb, "]}");
        free(picks);
        free(pls);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    if (strcmp(op, "createPlaylist") == 0 || strcmp(op, "updatePlaylist") == 0) {
        char pl_id[64] = "", name[128] = "", safe_name[96] = "";
        sub_param(qs, body, "playlistId", pl_id, sizeof(pl_id));
        sub_param(qs, body, "name", name, sizeof(name));
        if (strncmp(pl_id, "pl-mood-", 8) == 0) { sub_send_err(fd, 50, "Virtual radio playlist is read-only"); return; }

        char pdir[600];
        sub_playlists_dir(pdir, sizeof(pdir));
        sub_ensure_cache_dir();
        mkdir(pdir, 0755);

        char fpath[PATH_MAX] = "";
        if (pl_id[0]) {
            sub_pl_info_t *pls = calloc(SUB_MAX_PLAYLISTS, sizeof(sub_pl_info_t));
            size_t np = pls ? sub_collect_playlists(tracks, ntracks, pls, SUB_MAX_PLAYLISTS) : 0;
            for (size_t i = 0; i < np; i++) {
                if (!pls[i].is_virtual && strcmp(pls[i].id, pl_id) == 0) {
                    snprintf(fpath, sizeof(fpath), "%s", pls[i].file_path);
                    snprintf(safe_name, sizeof(safe_name), "%.95s", pls[i].name);
                    break;
                }
            }
            free(pls);
            if (!fpath[0]) { sub_send_err(fd, 70, "Playlist not found"); return; }
        } else {
            if (!sub_safe_playlist_filename(name, safe_name, sizeof(safe_name))) {
                sub_send_err(fd, 10, "Missing playlist name"); return;
            }
            snprintf(fpath, sizeof(fpath), "%.3800s/%.95s.m3u8", pdir, safe_name);
        }

        char song_ids[64][64];
        size_t nadd = sub_param_all(qs, body,
                                    strcmp(op, "updatePlaylist") == 0 ? "songIdToAdd" : "songId",
                                    song_ids, 64);
        char rm_idx_s[64][64];
        size_t nrm = strcmp(op, "updatePlaylist") == 0
                     ? sub_param_all(qs, body, "songIndexToRemove", rm_idx_s, 64) : 0;

        /* Build final track ID list */
        char (*cur_ids)[17] = calloc(2048, 17);
        size_t ncur = 0;
        if (!cur_ids) { sub_send_err(fd, 0, "Out of memory"); return; }

        if (strcmp(op, "updatePlaylist") == 0) {
            size_t *eidxs = malloc(2048 * sizeof(size_t));
            if (eidxs) {
                size_t ne = sub_read_m3u_tracks(fpath, tracks, ntracks, eidxs, 2048, NULL, NULL);
                for (size_t row = 0; row < ne && ncur < 2048; row++) {
                    bool drop = false;
                    for (size_t k = 0; k < nrm; k++) {
                        if (strtoul(rm_idx_s[k], NULL, 10) == row) { drop = true; break; }
                    }
                    if (!drop) snprintf(cur_ids[ncur++], 17, "%s", tracks[eidxs[row]].id);
                }
                free(eidxs);
            }
        }
        for (size_t i = 0; i < nadd && ncur < 2048; i++) {
            korra_track_t tr;
            if (korra_music_get_by_id(cache_dir, song_ids[i], &tr) && tr.root_idx == 0) {
                snprintf(cur_ids[ncur++], 17, "%s", tr.id);
            }
        }

        int pfd = open(fpath, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (pfd < 0) { free(cur_ids); sub_send_err(fd, 0, "Could not save playlist"); return; }
        (void)write_all(pfd, "#EXTM3U\n", 8);
        for (size_t i = 0; i < ncur; i++) {
            char ln[32];
            int n = snprintf(ln, sizeof(ln), "%s\n", cur_ids[i]);
            if (n > 0) (void)write_all(pfd, ln, (size_t)n);
        }
        (void)fsync(pfd);
        close(pfd);

        uint64_t h = korra_music_fnv1a(safe_name, strlen(safe_name));
        char out_id[32];
        snprintf(out_id, sizeof(out_id), "pl-%016llx", (unsigned long long)h);
        abs_sb_t sb; sub_sb_begin(&sb, true);
        if (strcmp(op, "createPlaylist") == 0) {
            uint64_t total_dur = 0;
            for (size_t i = 0; i < ncur; i++) {
                korra_track_t tr;
                if (korra_music_get_by_id(cache_dir, cur_ids[i], &tr)) total_dur += tr.duration_s;
            }
            char dt[32]; iso8601_utc((int64_t)time(NULL), dt, sizeof(dt));
            abs_sb_puts(&sb, ",\"playlist\":{\"id\":"); abs_sb_jstr(&sb, out_id);
            abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, safe_name);
            abs_sb_printf(&sb, ",\"owner\":\"korra\",\"public\":false,\"songCount\":%u,\"duration\":%llu,\"created\":",
                          (unsigned)ncur, (unsigned long long)total_dur);
            abs_sb_jstr(&sb, dt);
            abs_sb_puts(&sb, ",\"changed\":"); abs_sb_jstr(&sb, dt);
            abs_sb_puts(&sb, ",\"entry\":[");
            size_t emitted = 0;
            for (size_t i = 0; i < ncur; i++) {
                korra_track_t tr;
                if (korra_music_get_by_id(cache_dir, cur_ids[i], &tr)) {
                    if (emitted++) abs_sb_puts(&sb, ",");
                    sub_sb_song(&sb, &tr);
                }
            }
            abs_sb_puts(&sb, "]}");
        }
        free(cur_ids);
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    if (strcmp(op, "deletePlaylist") == 0) {
        char id[64] = "";
        if (!sub_param(qs, body, "id", id, sizeof(id)) || !id[0]) { sub_send_err(fd, 10, "Missing id"); return; }
        if (strncmp(id, "pl-mood-", 8) == 0) { sub_send_err(fd, 50, "Virtual radio playlist cannot be deleted"); return; }
        sub_pl_info_t *pls = calloc(SUB_MAX_PLAYLISTS, sizeof(sub_pl_info_t));
        size_t np = pls ? sub_collect_playlists(tracks, ntracks, pls, SUB_MAX_PLAYLISTS) : 0;
        bool deleted = false;
        for (size_t i = 0; i < np; i++) {
            if (!pls[i].is_virtual && strcmp(pls[i].id, id) == 0) {
                if (unlink(pls[i].file_path) == 0) deleted = true;
                break;
            }
        }
        free(pls);
        if (!deleted) { sub_send_err(fd, 70, "Playlist not found"); return; }
        abs_sb_t sb; sub_sb_begin(&sb, true); sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- star / unstar / getStarred2 / getStarred ---- */
    if (strcmp(op, "star") == 0 || strcmp(op, "unstar") == 0) {
        bool on = (strcmp(op, "star") == 0);
        char ids[32][64];
        size_t n1 = sub_param_all(qs, body, "id", ids, 32);
        for (size_t i = 0; i < n1; i++) sub_star_set('s', ids[i], on);
        size_t n2 = sub_param_all(qs, body, "albumId", ids, 32);
        for (size_t i = 0; i < n2; i++) sub_star_set('a', ids[i], on);
        size_t n3 = sub_param_all(qs, body, "artistId", ids, 32);
        for (size_t i = 0; i < n3; i++) sub_star_set('r', ids[i], on);
        abs_sb_t sb; sub_sb_begin(&sb, true); sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    if (strcmp(op, "getStarred2") == 0 || strcmp(op, "getStarred") == 0) {
        abs_sb_t sb; sub_sb_begin(&sb, true);
        abs_sb_printf(&sb, ",\"%s\":{\"artist\":[", strcmp(op, "getStarred") == 0 ? "starred" : "starred2");
        sub_artist_agg_t *arts = NULL;
        size_t na = sub_collect_artists(tracks, ntracks, &arts);
        size_t cnt = 0;
        for (size_t i = 0; i < na; i++) {
            int64_t sts = sub_star_ts('r', arts[i].id);
            if (!sts) continue;
            char sdt[32]; iso8601_utc(sts, sdt, sizeof(sdt));
            if (cnt++) abs_sb_puts(&sb, ",");
            abs_sb_puts(&sb, "{\"id\":"); abs_sb_jstr(&sb, arts[i].id);
            abs_sb_puts(&sb, ",\"name\":"); abs_sb_jstr(&sb, arts[i].name);
            abs_sb_printf(&sb, ",\"albumCount\":%u,\"starred\":", (unsigned)arts[i].album_count);
            abs_sb_jstr(&sb, sdt);
            if (arts[i].cover_id[0]) { abs_sb_puts(&sb, ",\"coverArt\":"); abs_sb_jstr(&sb, arts[i].cover_id); }
            abs_sb_puts(&sb, "}");
        }
        free(arts);

        abs_sb_puts(&sb, "],\"album\":[");
        sub_album_agg_t *als = NULL;
        size_t nal = sub_collect_albums(tracks, ntracks, NULL, &als);
        cnt = 0;
        for (size_t i = 0; i < nal; i++) {
            if (als[i].starred_ts <= 0) continue;
            if (cnt++) abs_sb_puts(&sb, ",");
            sub_sb_album(&sb, &als[i], false);
        }
        free(als);

        abs_sb_puts(&sb, "],\"song\":[");
        cnt = 0;
        for (size_t i = 0; i < ntracks; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (!sub_is_song_starred(tracks[i].id)) continue;
            if (cnt++) abs_sb_puts(&sb, ",");
            sub_sb_song(&sb, &tracks[i]);
        }
        abs_sb_puts(&sb, "]}");
        sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    /* ---- scrobble ---- */
    if (strcmp(op, "scrobble") == 0) {
        char id[32] = "", ts_s[32] = "", subm[16] = "true";
        sub_param(qs, body, "id", id, sizeof(id));
        sub_param(qs, body, "time", ts_s, sizeof(ts_s));
        sub_param(qs, body, "submission", subm, sizeof(subm));
        bool is_subm = (strcasecmp(subm, "false") != 0 && strcmp(subm, "0") != 0);
        if (id[0]) {
            korra_track_t tr;
            if (korra_music_get_by_id(cache_dir, id, &tr) && tr.root_idx == 0) {
                int64_t ts = strtoll(ts_s, NULL, 10);
                if (is_subm) sub_scrob_record(id, ts);
                web_music_cfg_t lbc;
                web_music_cfg_load(&lbc);
                bool lb_fwd = (lbc.lb_enabled && lbc.lb_subsonic_fwd && lbc.lb_token[0] != '\0');
                bool lfm_fwd = (lbc.lfm_enabled && lbc.lfm_subsonic_fwd &&
                                lbc.lfm_api_key[0] != '\0' && lbc.lfm_api_secret[0] != '\0' && lbc.lfm_sk[0] != '\0');
                secure_zero(&lbc, sizeof(lbc));
                if (lb_fwd) (void)korra_lb_submit_track(&tr, ts, is_subm, NULL);
                if (lfm_fwd) (void)korra_lfm_submit_track(&tr, ts, is_subm, NULL);
            }
        }
        abs_sb_t sb; sub_sb_begin(&sb, true); sub_send_sb(fd, &sb, fmt_p);
        return;
    }

    sub_send_err(fd, 0, "Unsupported Subsonic method");
}

/* ---- KorraOS Web UI Radio, Album-First Enricher & Auto-Resume API ---- */

static time_t g_music_enrich_resume_at = 0;

static bool music_enrich_has_route(void) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return true;
    char line[256];
    bool ok = false;
    if (fgets(line, sizeof(line), f)) {
        while (fgets(line, sizeof(line), f)) {
            char iface[32] = "";
            unsigned long dest = 1, gw = 0, flags = 0;
            if (sscanf(line, "%31s %lx %lx %lx", iface, &dest, &gw, &flags) >= 4) {
                if (dest == 0 && (flags & 0x3UL) == 0x3UL) { ok = true; break; }
            }
        }
    }
    fclose(f);
    return ok;
}

static bool music_enrich_want_read(const char *cache_dir, int64_t *force_before_out) {
    char path[600];
    snprintf(path, sizeof(path), "%.540s/.enrich-want", cache_dir);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[96] = "";
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n > 0) buf[n] = '\0';
    if (force_before_out) {
        *force_before_out = 0;
        const char *p = strstr(buf, "force_before_ts=");
        if (p) *force_before_out = strtoll(p + 16, NULL, 10);
    }
    return true;
}

static void music_enrich_want_write(const char *cache_dir, int64_t force_before_ts) {
    sub_ensure_cache_dir();
    char path[600], tmp[620];
    snprintf(path, sizeof(path), "%.540s/.enrich-want", cache_dir);
    snprintf(tmp, sizeof(tmp), "%.590s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "force_before_ts=%lld\n", (long long)force_before_ts);
    if (n > 0) (void)write_all(fd, buf, (size_t)n);
    (void)fsync(fd);
    close(fd);
    if (rename(tmp, path) != 0) unlink(tmp);
}

static void music_enrich_want_clear(const char *cache_dir) {
    char path[600];
    snprintf(path, sizeof(path), "%.540s/.enrich-want", cache_dir);
    unlink(path);
}

static bool music_is_enriching(void) {
    if (g_music_enrich_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_music_enrich_pid, &st, WNOHANG);
    if (r == g_music_enrich_pid || (r < 0 && errno == ECHILD)) {
        g_music_enrich_pid = -1;
        /* If worker paused/interrupted (marker still on disk), schedule automatic resume */
        char cache_dir[540];
        web_music_cache_dir(cache_dir, sizeof(cache_dir));
        if (music_enrich_want_read(cache_dir, NULL)) {
            g_music_enrich_resume_at = time(NULL) + (g_music_api_base[0] ? 1 : 20);
        }
        return false;
    }
    return true;
}

static bool music_radio_enrich_spawn(const char *cache_dir, int64_t force_before_ts) {
    web_music_cfg_t c;
    web_music_cfg_load(&c);
    char stop_path[600];
    snprintf(stop_path, sizeof(stop_path), "%.540s/.enrich-stop", cache_dir);
    unlink(stop_path);

    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        bool ok = korra_music_radio_enrich(cache_dir, c.discogs_token, force_before_ts,
                                           g_music_api_base[0] ? g_music_api_base : NULL);
        _exit(ok ? 0 : 1);
    } else if (pid > 0) {
        g_music_enrich_pid = pid;
        return true;
    }
    return false;
}

static void music_enrich_init_resume(void) {
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    if (music_enrich_want_read(cache_dir, NULL)) {
        g_music_enrich_resume_at = time(NULL) + (g_music_api_base[0] ? 1 : 15);
    }
}

static void music_enrich_maybe_resume(void) {
    (void)music_is_enriching();
    if (g_music_enrich_resume_at <= 0) return;
    time_t now = time(NULL);
    if (now < g_music_enrich_resume_at) return;

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    int64_t force_before_ts = 0;
    if (!music_enrich_want_read(cache_dir, &force_before_ts)) {
        g_music_enrich_resume_at = 0;
        return;
    }
    if (music_is_enriching() || music_is_scanning()) {
        g_music_enrich_resume_at = now + (g_music_api_base[0] ? 1 : 15);
        return;
    }
    if (!g_music_api_base[0] && (access("/run/korra-on-battery", F_OK) == 0 || !music_enrich_has_route())) {
        g_music_enrich_resume_at = now + 20;
        return;
    }
    g_music_enrich_resume_at = 0;
    if (!music_radio_enrich_spawn(cache_dir, force_before_ts)) {
        g_music_enrich_resume_at = now + 30;
    }
}

static void handle_music_radio_enrich_status(int fd) {
    bool running = music_is_enriching();
    char cache_dir[540], path[600];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    if (strncmp(cache_dir, "/mnt/data/", 10) == 0 && access("/run", W_OK) == 0)
        snprintf(path, sizeof(path), "/run/korra-radio-enrich.status");
    else
        snprintf(path, sizeof(path), "%.540s/radio-enrich.status", cache_dir);
    bool pending = (!running && music_enrich_want_read(cache_dir, NULL));

    korra_radio_meta_load();
    size_t enriched_cached = 0;
    for (size_t i = 0; i < g_radio_meta.len; i++)
        if (g_radio_meta.items[i].sources[0]) enriched_cached++;

    char buf[1024] = "";
    int rfd = open(path, O_RDONLY | O_NOFOLLOW);
    if (rfd >= 0) {
        ssize_t n = read(rfd, buf, sizeof(buf) - 1);
        if (n > 0) buf[n] = '\0';
        close(rfd);
    }
    if (buf[0] == '{') {
        char out[1344];
        char *br = strrchr(buf, '}');
        if (br) *br = '\0';
        snprintf(out, sizeof(out), "%s,\"ok\":true,\"active\":%s,\"pending_resume\":%s,\"cached_albums\":%zu}",
                 buf, running ? "true" : "false", pending ? "true" : "false", enriched_cached);
        send_json(fd, 200, "OK", out);
        return;
    }
    char out[320];
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"running\":%s,\"active\":%s,\"pending_resume\":%s,\"done\":0,\"total\":0,\"enriched\":0,"
             "\"skipped\":0,\"errors\":0,\"current\":\"\",\"reason\":\"\",\"cached_albums\":%zu}",
             running ? "true" : "false", running ? "true" : "false", pending ? "true" : "false", enriched_cached);
    send_json(fd, 200, "OK", out);
}

static void handle_music_radio_enrich_start(int fd, const char *body) {
    if (music_is_enriching()) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"running\":true,\"already_running\":true}");
        return;
    }
    bool force = false;
    (void)book_json_get_bool(body, "force", &force);
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));

    int64_t force_before_ts = force ? (int64_t)time(NULL) : 0;
    music_enrich_want_write(cache_dir, force_before_ts);
    g_music_enrich_resume_at = 0;

    if (music_radio_enrich_spawn(cache_dir, force_before_ts)) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"running\":true}");
    } else {
        music_enrich_want_clear(cache_dir);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"fork_failed\"}");
    }
}

static void handle_music_radio_enrich_stop(int fd) {
    char cache_dir[540], stop_path[600];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    music_enrich_want_clear(cache_dir);
    g_music_enrich_resume_at = 0;
    snprintf(stop_path, sizeof(stop_path), "%.540s/.enrich-stop", cache_dir);
    if (music_is_enriching()) {
        int sfd = open(stop_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (sfd >= 0) close(sfd);
    } else {
        unlink(stop_path);
    }
    send_json(fd, 200, "OK", "{\"ok\":true,\"stopping\":true,\"pending_resume\":false}");
}

typedef struct {
    uint64_t prof_h;
    uint64_t name_h;
    char     id[20];
    char     name[128];
    char     label[48];
    uint32_t album_count;
    uint64_t last_folder_h;
} radio_opt_artist_t;

static int cmp_radio_opt_artist(const void *a, const void *b) {
    const radio_opt_artist_t *xa = (const radio_opt_artist_t *)a;
    const radio_opt_artist_t *xb = (const radio_opt_artist_t *)b;
    int c = strcasecmp(xa->name, xb->name);
    if (c != 0) return c;
    return strcasecmp(xa->label, xb->label);
}

typedef struct {
    char   *suffix;
    size_t  len;
    ino_t   idx_ino;
    time_t  idx_mtime;
    off_t   idx_sz;
    ino_t   meta_ino;
    time_t  meta_mtime;
    off_t   meta_sz;
    bool    valid;
} radio_opts_cache_t;

static radio_opts_cache_t g_radio_opts_cache = {0};

static void handle_music_radio_options(int fd) {
    char cache_dir[540], idx_path[600], meta_path[600];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    snprintf(idx_path, sizeof(idx_path), "%.540s/music.idx", cache_dir);
    snprintf(meta_path, sizeof(meta_path), "%.540s/radio-meta.tsv", cache_dir);

    struct stat ist, mst;
    memset(&ist, 0, sizeof(ist));
    memset(&mst, 0, sizeof(mst));
    (void)stat(idx_path, &ist);
    (void)stat(meta_path, &mst);

    bool cache_hit = (g_radio_opts_cache.valid && g_radio_opts_cache.suffix &&
                      g_radio_opts_cache.idx_ino == ist.st_ino &&
                      g_radio_opts_cache.idx_mtime == ist.st_mtime &&
                      g_radio_opts_cache.idx_sz == ist.st_size &&
                      g_radio_opts_cache.meta_ino == mst.st_ino &&
                      g_radio_opts_cache.meta_mtime == mst.st_mtime &&
                      g_radio_opts_cache.meta_sz == mst.st_size);

    if (!cache_hit) {
        size_t ntracks = 0;
        const korra_track_t *tracks = korra_music_mmap_tracks(cache_dir, &ntracks);
        korra_radio_meta_load();
        radio_homonym_set_t hset;
        korra_radio_homonyms_build(tracks, ntracks, &hset);

        korra_radio_mood_info_t moods[32];
        size_t nm = korra_radio_list_moods(tracks, ntracks, moods, 32);
        korra_radio_genre_info_t *genres = calloc(100, sizeof(*genres));
        size_t ng = genres ? korra_radio_list_genres(tracks, ntracks, genres, 100) : 0;

        size_t acap = 256, na = 0, ahcap = 512, total_albums = 0, enriched_albums = 0;
        radio_opt_artist_t *arts = calloc(acap, sizeof(*arts));
        int32_t *ahtab = malloc(ahcap * sizeof(int32_t));
        if (ahtab) memset(ahtab, 0xFF, ahcap * sizeof(int32_t));
        uint64_t last_global_fh = 0;
        for (size_t i = 0; i < ntracks && arts && ahtab; i++) {
            if (tracks[i].root_idx != 0) continue;
            const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
            uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
            if (fh != last_global_fh) {
                last_global_fh = fh;
                total_albums++;
                if (rm && rm->sources[0]) enriched_albums++;
            }
            const char *aname = korra_radio_track_artist(&tracks[i]);
            char anorm[140], rid[20];
            korra_radio_norm_lower(aname, anorm, sizeof(anorm));
            uint64_t nh = korra_music_fnv1a(anorm, strlen(anorm));
            if (!nh) nh = 1;
            uint64_t ph = korra_radio_track_prof_key_h(&tracks[i], rm, &hset, NULL, rid);

            size_t mask = ahcap - 1;
            size_t slot = (size_t)(ph & mask);
            int32_t hit = -1;
            while (ahtab[slot] >= 0) {
                int32_t idx = ahtab[slot];
                if (arts[idx].prof_h == ph) { hit = idx; break; }
                slot = (slot + 1) & mask;
            }
            if (hit < 0) {
                if (na >= acap) {
                    size_t nc = acap * 2;
                    radio_opt_artist_t *nr = realloc(arts, nc * sizeof(*arts));
                    if (!nr) continue;
                    arts = nr; acap = nc;
                }
                if ((na + 1) * 2 >= ahcap) {
                    size_t nhc = ahcap * 2;
                    int32_t *nht = malloc(nhc * sizeof(int32_t));
                    if (!nht) continue;
                    memset(nht, 0xFF, nhc * sizeof(int32_t));
                    size_t nmask = nhc - 1;
                    for (size_t j = 0; j < na; j++) {
                        size_t s = (size_t)(arts[j].prof_h & nmask);
                        while (nht[s] >= 0) s = (s + 1) & nmask;
                        nht[s] = (int32_t)j;
                    }
                    free(ahtab);
                    ahtab = nht; ahcap = nhc;
                    mask = nmask;
                    slot = (size_t)(ph & mask);
                    while (ahtab[slot] >= 0) slot = (slot + 1) & mask;
                }
                memset(&arts[na], 0, sizeof(arts[na]));
                arts[na].prof_h = ph;
                arts[na].name_h = nh;
                snprintf(arts[na].id, sizeof(arts[na].id), "%s", rid);
                snprintf(arts[na].name, sizeof(arts[na].name), "%.127s", aname);
                if (rm && rm->artist_label[0])
                    snprintf(arts[na].label, sizeof(arts[na].label), "%.47s", rm->artist_label);
                arts[na].album_count = 1;
                arts[na].last_folder_h = fh;
                ahtab[slot] = (int32_t)na;
                na++;
            } else if (arts[hit].last_folder_h != fh) {
                arts[hit].album_count++;
                arts[hit].last_folder_h = fh;
                if (rm && rm->artist_label[0] &&
                    (!arts[hit].label[0] || strlen(rm->artist_label) > strlen(arts[hit].label)))
                    snprintf(arts[hit].label, sizeof(arts[hit].label), "%.47s", rm->artist_label);
            }
        }
        free(ahtab);
        korra_radio_homonyms_free(&hset);
        if (na > 1) qsort(arts, na, sizeof(*arts), cmp_radio_opt_artist);

        abs_sb_t suf;
        abs_sb_init(&suf, 8192);
        abs_sb_printf(&suf, ",\"enriched_albums\":%zu,\"total_albums\":%zu,\"moods\":[",
                      enriched_albums, total_albums);
        for (size_t i = 0; i < nm; i++) {
            if (i) abs_sb_puts(&suf, ",");
            abs_sb_puts(&suf, "{\"slug\":"); abs_sb_jstr(&suf, moods[i].slug);
            abs_sb_puts(&suf, ",\"label\":"); abs_sb_jstr(&suf, moods[i].label);
            abs_sb_printf(&suf, ",\"count\":%u,\"custom\":%s}", (unsigned)moods[i].track_count,
                          moods[i].custom ? "true" : "false");
        }
        abs_sb_puts(&suf, "],\"genres\":[");
        for (size_t i = 0; i < ng; i++) {
            if (i) abs_sb_puts(&suf, ",");
            abs_sb_puts(&suf, "{\"name\":"); abs_sb_jstr(&suf, genres[i].name);
            abs_sb_printf(&suf, ",\"songs\":%u,\"albums\":%u}",
                          (unsigned)genres[i].song_count, (unsigned)genres[i].album_count);
        }
        abs_sb_puts(&suf, "],\"artists\":[");
        for (size_t i = 0; i < na; i++) {
            bool dup = (i > 0 && arts[i - 1].name_h == arts[i].name_h) ||
                       (i + 1 < na && arts[i + 1].name_h == arts[i].name_h);
            char disp[180];
            if (dup && arts[i].label[0])
                snprintf(disp, sizeof(disp), "%.120s (%.47s)", arts[i].name, arts[i].label);
            else
                snprintf(disp, sizeof(disp), "%.127s", arts[i].name);
            if (i) abs_sb_puts(&suf, ",");
            abs_sb_puts(&suf, "{\"id\":"); abs_sb_jstr(&suf, arts[i].id);
            abs_sb_puts(&suf, ",\"name\":"); abs_sb_jstr(&suf, disp);
            abs_sb_printf(&suf, ",\"albums\":%u}", (unsigned)arts[i].album_count);
        }
        abs_sb_puts(&suf, "]}");
        free(genres);
        free(arts);
        if (suf.oom || !suf.b) {
            free(suf.b);
            send_json(fd, 500, "Error", "{\"ok\":false}");
            return;
        }
        free(g_radio_opts_cache.suffix);
        g_radio_opts_cache.suffix = suf.b;
        g_radio_opts_cache.len = suf.len;
        g_radio_opts_cache.idx_ino = ist.st_ino;
        g_radio_opts_cache.idx_mtime = ist.st_mtime;
        g_radio_opts_cache.idx_sz = ist.st_size;
        g_radio_opts_cache.meta_ino = mst.st_ino;
        g_radio_opts_cache.meta_mtime = mst.st_mtime;
        g_radio_opts_cache.meta_sz = mst.st_size;
        g_radio_opts_cache.valid = true;
    }

    web_music_cfg_t mcfg;
    web_music_cfg_load(&mcfg);
    bool has_dc = (mcfg.discogs_token[0] != '\0');
    secure_zero(&mcfg, sizeof(mcfg));
    bool enriching = music_is_enriching();
    bool enrich_pending = (!enriching && music_enrich_want_read(cache_dir, NULL));

    char hdr[192];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "{\"ok\":true,\"enriching\":%s,\"enrich_pending\":%s,\"has_discogs_token\":%s",
                        enriching ? "true" : "false", enrich_pending ? "true" : "false",
                        has_dc ? "true" : "false");
    if (hlen <= 0) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    size_t total_len = (size_t)hlen + g_radio_opts_cache.len;
    char *resp = malloc(total_len + 1);
    if (!resp) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    memcpy(resp, hdr, (size_t)hlen);
    memcpy(resp + hlen, g_radio_opts_cache.suffix, g_radio_opts_cache.len);
    resp[total_len] = '\0';
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, resp, total_len);
    free(resp);
}

static void handle_music_radio(int fd, const char *qs) {
    char mode[24] = "mix", seed[128] = "", lim_s[16] = "50", fy_s[16] = "", ty_s[16] = "";
    (void)query_param(qs, "mode", mode, sizeof(mode));
    (void)query_param(qs, "seed", seed, sizeof(seed));
    (void)query_param(qs, "limit", lim_s, sizeof(lim_s));
    (void)query_param(qs, "fromYear", fy_s, sizeof(fy_s));
    (void)query_param(qs, "toYear", ty_s, sizeof(ty_s));
    long lim = atol(lim_s); if (lim <= 0) lim = 50; if (lim > 200) lim = 200;

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    size_t ntracks = 0;
    const korra_track_t *tracks = korra_music_mmap_tracks(cache_dir, &ntracks);

    size_t *picks = malloc((size_t)lim * sizeof(size_t));
    korra_radio_similar_artist_t sims[16];
    size_t nsims = 0, got = 0;
    if (picks && ntracks > 0) {
        if (strcasecmp(mode, "artist") == 0) {
            got = korra_radio_artist(tracks, ntracks, seed, sub_is_song_starred, sub_scrob_last_played,
                                     picks, (size_t)lim, sims, 16, &nsims);
        } else if (strcasecmp(mode, "mood") == 0) {
            got = korra_radio_mood(tracks, ntracks, seed, sub_is_song_starred, sub_scrob_last_played,
                                   picks, (size_t)lim);
        } else {
            got = korra_radio_style(tracks, ntracks, strcasecmp(mode, "style") == 0 ? seed : "",
                                    atoi(fy_s), atoi(ty_s), sub_is_song_starred, sub_scrob_last_played,
                                    picks, (size_t)lim);
        }
    }

    size_t cap = 16384, len = 0;
    char *buf = malloc(cap);
    if (!buf) { free(picks); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    char em[48], es[270];
    json_escape(mode, em, sizeof(em));
    json_escape(seed, es, sizeof(es));
    len = (size_t)snprintf(buf, cap, "{\"ok\":true,\"mode\":\"%s\",\"seed\":\"%s\",\"tracks\":[", em, es);
    for (size_t i = 0; i < got; i++) append_track_json(&buf, &len, &cap, &tracks[picks[i]], i == 0);
    const char *mid = "],\"similar_artists\":[";
    size_t ml = strlen(mid);
    if (len + ml + 32 >= cap) {
        size_t nc = cap * 2 + 1024;
        char *nb = realloc(buf, nc);
        if (!nb) { free(buf); free(picks); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
        buf = nb; cap = nc;
    }
    memcpy(buf + len, mid, ml); len += ml; buf[len] = '\0';
    for (size_t i = 0; i < nsims; i++) {
        char ea[270], row[512];
        json_escape(sims[i].name, ea, sizeof(ea));
        int n = snprintf(row, sizeof(row), "%s{\"id\":\"%s\",\"name\":\"%s\",\"score\":%.2f,\"albums\":%u}",
                         i ? "," : "", sims[i].artist_id, ea, sims[i].score, (unsigned)sims[i].album_count);
        if (n > 0) {
            if (len + (size_t)n + 16 >= cap) {
                size_t nc = cap * 2 + (size_t)n + 32;
                char *nb = realloc(buf, nc);
                if (!nb) break;
                buf = nb; cap = nc;
            }
            memcpy(buf + len, row, (size_t)n); len += (size_t)n; buf[len] = '\0';
        }
    }
    if (len + 4 >= cap) {
        char *nb = realloc(buf, cap + 16);
        if (!nb) { free(buf); free(picks); send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
        buf = nb; cap += 16;
    }
    memcpy(buf + len, "]}", 3); len += 2;
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, len);
    free(buf);
    free(picks);
}

static void handle_music_star(int fd, const char *body) {
    char id[32] = "";
    bool starred = true;
    if (!json_get_str(body, "id", id, sizeof(id)) || !id[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    char kind = 's';
    if (strncmp(id, "ar-", 3) == 0 && strlen(id) == 19) kind = 'r';
    else if (strncmp(id, "al-", 3) == 0 && strlen(id) == 19) kind = 'a';
    else if (strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    (void)book_json_get_bool(body, "starred", &starred);
    sub_star_set(kind, id, starred);
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"id\":\"%s\",\"starred\":%s}", id, starred ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

/* ---- ListenBrainz Scrobbling (Music folder ONLY — strictly excludes Downloads/Soulseek) ---- */

#define LB_MAX_QUEUE 2000
#define LB_BATCH_MAX 50

typedef struct {
    uint64_t seq;
    int64_t  listened_at;
    uint32_t dur_ms;
    uint16_t track_no;
    char     artist[128];
    char     title[192];
    char     album[160];
} lb_queue_item_t;

typedef struct {
    uint64_t sent;
    int64_t  last_ok;
    char     error[96];
} lb_status_t;

static pid_t    g_lb_flush_pid = -1;
static pid_t    g_lb_now_pid = -1;
static time_t   g_lb_retry_at = 0;
static uint64_t g_lb_seq_counter = 0;

static pid_t    g_lfm_flush_pid = -1;
static pid_t    g_lfm_now_pid = -1;
static time_t   g_lfm_retry_at = 0;
static uint64_t g_lfm_seq_counter = 0;
static char     g_lfm_pending_token[64] = "";
static time_t   g_lfm_pending_exp = 0;

static bool korra_lfm_submit_track(const korra_track_t *tr, int64_t ts,
                                   bool is_submission, const char **reason_out);
static void music_lfm_init(void);
static void music_lfm_poll(void);

static void lb_tsv_clean(const char *in, char *out, size_t osz) {
    if (!osz) return;
    size_t w = 0;
    if (in) {
        for (const unsigned char *p = (const unsigned char *)in; *p && w + 1 < osz; p++) {
            if (*p == '\t' || *p == '\r' || *p == '\n') out[w++] = ' ';
            else if (*p >= 0x20) out[w++] = (char)*p;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
}

static bool lb_token_valid_chars(const char *s) {
    if (!s) return false;
    size_t len = strlen(s);
    if (len < 8 || len > 190) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20 || c >= 0x7F) return false;
    }
    return true;
}

static bool lb_json_get_i64(const char *json, const char *key, int64_t *out) {
    if (!json || !key || !out) return false;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!(*p == '-' || isdigit((unsigned char)*p))) return false;
    char *ep = NULL;
    long long v = strtoll(p, &ep, 10);
    if (ep == p) return false;
    *out = (int64_t)v;
    return true;
}

static int lb_lock_acquire(void) {
    sub_ensure_cache_dir();
    char path[600];
    sub_state_path(".lb-queue.lock", path, sizeof(path));
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    while (flock(fd, LOCK_EX) != 0) {
        if (errno != EINTR) { close(fd); return -1; }
    }
    return fd;
}

static void lb_lock_release(int fd) {
    if (fd < 0) return;
    (void)flock(fd, LOCK_UN);
    close(fd);
}

static void lb_status_read_locked(lb_status_t *st) {
    memset(st, 0, sizeof(*st));
    char path[600];
    sub_state_path("lb-status.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[256] = "";
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';
    char *t1 = strchr(buf, '\t');
    if (!t1) return;
    *t1++ = '\0';
    char *t2 = strchr(t1, '\t');
    if (t2) *t2++ = '\0';
    st->sent = strtoull(buf, NULL, 10);
    st->last_ok = strtoll(t1, NULL, 10);
    if (t2 && t2[0]) lb_tsv_clean(t2, st->error, sizeof(st->error));
}

static void lb_status_write_locked(const lb_status_t *st) {
    sub_ensure_cache_dir();
    char path[600], tmp[624];
    sub_state_path("lb-status.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.590s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    char eclean[96], line[256];
    lb_tsv_clean(st->error, eclean, sizeof(eclean));
    int n = snprintf(line, sizeof(line), "%llu\t%lld\t%s\n",
                     (unsigned long long)st->sent, (long long)st->last_ok, eclean);
    bool ok = (n > 0 && write_all(fd, line, (size_t)n) == n);
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) unlink(tmp);
    else chmod(path, 0600);
}

static size_t lb_queue_load_locked(lb_queue_item_t **out_items) {
    *out_items = NULL;
    char path[600];
    sub_state_path("lb-queue.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    lb_queue_item_t *arr = NULL;
    size_t len = 0, cap = 0;
    char line[768];
    while (len < LB_MAX_QUEUE && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        char *f0 = line;
        char *f1 = strchr(f0, '\t'); if (!f1) continue; *f1++ = '\0';
        char *f2 = strchr(f1, '\t'); if (!f2) continue; *f2++ = '\0';
        char *f3 = strchr(f2, '\t'); if (!f3) continue; *f3++ = '\0';
        char *f4 = strchr(f3, '\t'); if (!f4) continue; *f4++ = '\0';
        char *f5 = strchr(f4, '\t'); if (!f5) continue; *f5++ = '\0';
        char *f6 = strchr(f5, '\t'); if (!f6) continue; *f6++ = '\0';
        if (!f4[0] || !f5[0]) continue;
        if (len >= cap) {
            size_t nc = cap ? cap * 2 : 32;
            if (nc > LB_MAX_QUEUE) nc = LB_MAX_QUEUE;
            lb_queue_item_t *na = realloc(arr, nc * sizeof(lb_queue_item_t));
            if (!na) break;
            arr = na; cap = nc;
        }
        lb_queue_item_t *it = &arr[len++];
        memset(it, 0, sizeof(*it));
        it->seq = strtoull(f0, NULL, 10);
        it->listened_at = strtoll(f1, NULL, 10);
        it->dur_ms = (uint32_t)strtoul(f2, NULL, 10);
        it->track_no = (uint16_t)strtoul(f3, NULL, 10);
        snprintf(it->artist, sizeof(it->artist), "%.127s", f4);
        snprintf(it->title, sizeof(it->title), "%.191s", f5);
        snprintf(it->album, sizeof(it->album), "%.159s", f6);
    }
    fclose(f);
    *out_items = arr;
    return len;
}

static bool lb_queue_save_locked(const lb_queue_item_t *items, size_t len) {
    sub_ensure_cache_dir();
    char path[600], tmp[624];
    sub_state_path("lb-queue.tsv", path, sizeof(path));
    if (len == 0) {
        unlink(path);
        return true;
    }
    snprintf(tmp, sizeof(tmp), "%.590s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t i = 0; i < len && ok; i++) {
        char line[768];
        int n = snprintf(line, sizeof(line), "%llu\t%lld\t%u\t%u\t%s\t%s\t%s\n",
                         (unsigned long long)items[i].seq,
                         (long long)items[i].listened_at,
                         (unsigned)items[i].dur_ms,
                         (unsigned)items[i].track_no,
                         items[i].artist, items[i].title, items[i].album);
        if (n <= 0 || (size_t)n >= sizeof(line) || write_all(fd, line, (size_t)n) != n) ok = false;
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static size_t lb_queue_count_quick(void) {
    char path[600];
    sub_state_path("lb-queue.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    size_t cnt = 0;
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] && line[0] != '\n' && line[0] != '\r') cnt++;
    }
    fclose(f);
    return cnt;
}

static void lb_build_payload(abs_sb_t *sb, const char *listen_type,
                             const lb_queue_item_t *items, size_t count, bool include_ts) {
    memset(sb, 0, sizeof(*sb));
    abs_sb_puts(sb, "{\"listen_type\":");
    abs_sb_jstr(sb, listen_type);
    abs_sb_puts(sb, ",\"payload\":[");
    for (size_t i = 0; i < count; i++) {
        if (i) abs_sb_puts(sb, ",");
        abs_sb_puts(sb, "{");
        if (include_ts) abs_sb_printf(sb, "\"listened_at\":%lld,", (long long)items[i].listened_at);
        abs_sb_puts(sb, "\"track_metadata\":{\"artist_name\":");
        abs_sb_jstr(sb, items[i].artist);
        abs_sb_puts(sb, ",\"track_name\":");
        abs_sb_jstr(sb, items[i].title);
        if (items[i].album[0]) {
            abs_sb_puts(sb, ",\"release_name\":");
            abs_sb_jstr(sb, items[i].album);
        }
        abs_sb_puts(sb, ",\"additional_info\":{\"media_player\":\"KorraOS\",\"submission_client\":\"KorraOS\",\"submission_client_version\":\"" SUB_SERVER_VERSION "\"");
        if (items[i].dur_ms > 0) abs_sb_printf(sb, ",\"duration_ms\":%u", (unsigned)items[i].dur_ms);
        if (items[i].track_no > 0) abs_sb_printf(sb, ",\"tracknumber\":%u", (unsigned)items[i].track_no);
        abs_sb_puts(sb, "}}}");
    }
    abs_sb_puts(sb, "]}");
}

static void lb_queue_remove_seqs_locked(const uint64_t *seqs, size_t nseqs,
                                        uint64_t add_sent, bool set_last_ok, const char *err_msg) {
    lb_queue_item_t *cur = NULL;
    size_t ncur = lb_queue_load_locked(&cur);
    size_t out_n = 0;
    for (size_t i = 0; i < ncur; i++) {
        bool drop = false;
        for (size_t j = 0; j < nseqs; j++) {
            if (cur[i].seq == seqs[j]) { drop = true; break; }
        }
        if (!drop) cur[out_n++] = cur[i];
    }
    (void)lb_queue_save_locked(cur, out_n);
    free(cur);

    lb_status_t st;
    lb_status_read_locked(&st);
    st.sent += add_sent;
    if (set_last_ok) st.last_ok = (int64_t)time(NULL);
    if (err_msg) snprintf(st.error, sizeof(st.error), "%.95s", err_msg);
    lb_status_write_locked(&st);
}

static int lb_flush_worker_main(void) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!cfg.lb_enabled || !cfg.lb_token[0]) {
        secure_zero(&cfg, sizeof(cfg));
        return 0;
    }
    const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
    int exit_rc = 0;

    for (int round = 0; round < 42; round++) {
        int lfd = lb_lock_acquire();
        if (lfd < 0) { exit_rc = 1; break; }
        lb_queue_item_t *all = NULL;
        size_t nall = lb_queue_load_locked(&all);
        if (nall == 0) {
            free(all);
            lb_lock_release(lfd);
            break;
        }
        size_t bn = nall > LB_BATCH_MAX ? LB_BATCH_MAX : nall;
        lb_queue_item_t batch[LB_BATCH_MAX];
        uint64_t seqs[LB_BATCH_MAX];
        for (size_t i = 0; i < bn; i++) {
            batch[i] = all[i];
            seqs[i] = all[i].seq;
        }
        free(all);
        lb_lock_release(lfd);

        abs_sb_t sb;
        lb_build_payload(&sb, bn == 1 ? "single" : "import", batch, bn, true);
        if (sb.oom || !sb.b) { free(sb.b); exit_rc = 1; break; }

        char err[96] = "";
        int code = korra_lb_submit_json(api_base, cfg.lb_token, sb.b, sb.len, err, sizeof(err));
        free(sb.b);

        if (code >= 200 && code < 300) {
            lfd = lb_lock_acquire();
            if (lfd >= 0) {
                lb_queue_remove_seqs_locked(seqs, bn, (uint64_t)bn, true, "");
                lb_lock_release(lfd);
            }
            continue;
        }
        if (code == 400 && bn > 1) {
            /* Isolate poison-pill rows so one malformed listen never stalls the queue */
            bool transient = false;
            for (size_t i = 0; i < bn; i++) {
                abs_sb_t s1;
                lb_build_payload(&s1, "single", &batch[i], 1, true);
                if (s1.oom || !s1.b) { free(s1.b); transient = true; break; }
                char e1[96] = "";
                int c1 = korra_lb_submit_json(api_base, cfg.lb_token, s1.b, s1.len, e1, sizeof(e1));
                free(s1.b);
                if (c1 >= 200 && c1 < 300) {
                    lfd = lb_lock_acquire();
                    if (lfd >= 0) { lb_queue_remove_seqs_locked(&batch[i].seq, 1, 1, true, ""); lb_lock_release(lfd); }
                } else if (c1 == 400) {
                    lfd = lb_lock_acquire();
                    if (lfd >= 0) { lb_queue_remove_seqs_locked(&batch[i].seq, 1, 0, false, "bad_payload_dropped"); lb_lock_release(lfd); }
                } else {
                    lfd = lb_lock_acquire();
                    if (lfd >= 0) {
                        lb_status_t st; lb_status_read_locked(&st);
                        snprintf(st.error, sizeof(st.error), "%.95s", e1[0] ? e1 : "network_error");
                        lb_status_write_locked(&st);
                        lb_lock_release(lfd);
                    }
                    exit_rc = (c1 == 401 || c1 == 403) ? 2 : 1;
                    transient = true;
                    break;
                }
            }
            if (transient) break;
            continue;
        }
        if (code == 400 && bn == 1) {
            lfd = lb_lock_acquire();
            if (lfd >= 0) {
                lb_queue_remove_seqs_locked(seqs, 1, 0, false, "bad_payload_dropped");
                lb_lock_release(lfd);
            }
            continue;
        }
        /* Keep queue intact on auth (401/403) or transient/offline errors */
        lfd = lb_lock_acquire();
        if (lfd >= 0) {
            lb_status_t st;
            lb_status_read_locked(&st);
            snprintf(st.error, sizeof(st.error), "%.95s", err[0] ? err : "network_error");
            lb_status_write_locked(&st);
            lb_lock_release(lfd);
        }
        exit_rc = (code == 401 || code == 403) ? 2 : 1;
        break;
    }

    secure_zero(&cfg, sizeof(cfg));
    return exit_rc;
}

static void music_lb_reap_now(void) {
    if (g_lb_now_pid <= 0) return;
    pid_t r = waitpid(g_lb_now_pid, NULL, WNOHANG);
    if (r == g_lb_now_pid || (r < 0 && errno == ECHILD)) g_lb_now_pid = -1;
}

static bool music_lb_is_flushing(void) {
    if (g_lb_flush_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_lb_flush_pid, &st, WNOHANG);
    if (r == g_lb_flush_pid || (r < 0 && errno == ECHILD)) {
        g_lb_flush_pid = -1;
        int code = (r > 0 && WIFEXITED(st)) ? WEXITSTATUS(st) : 1;
        if (code == 2) {
            g_lb_retry_at = time(NULL) + (g_music_api_base[0] ? 5 : 900);
        } else if (code != 0) {
            g_lb_retry_at = time(NULL) + (g_music_api_base[0] ? 2 : 300);
        } else if (lb_queue_count_quick() > 0) {
            g_lb_retry_at = time(NULL) + (g_music_api_base[0] ? 1 : 10);
        } else {
            g_lb_retry_at = 0;
        }
        return false;
    }
    return true;
}

static bool music_lb_spawn_flush(bool force_now) {
    if (music_lb_is_flushing()) return true;
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool ready = (cfg.lb_enabled && cfg.lb_token[0] != '\0');
    secure_zero(&cfg, sizeof(cfg));
    if (!ready) return false;
    if (lb_queue_count_quick() == 0) return false;
    if (!force_now && !g_music_api_base[0] && !music_enrich_has_route()) {
        g_lb_retry_at = time(NULL) + 120;
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        int rc = lb_flush_worker_main();
        _exit(rc);
    } else if (pid > 0) {
        g_lb_flush_pid = pid;
        g_lb_retry_at = 0;
        return true;
    }
    return false;
}

static void music_lb_init(void) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool ready = (cfg.lb_enabled && cfg.lb_token[0] != '\0');
    secure_zero(&cfg, sizeof(cfg));
    if (ready && lb_queue_count_quick() > 0)
        g_lb_retry_at = time(NULL) + (g_music_api_base[0] ? 1 : 15);
    music_lfm_init();
}

static void music_lb_poll(void) {
    music_lb_reap_now();
    (void)music_lb_is_flushing();
    if (g_lb_retry_at > 0 && time(NULL) >= g_lb_retry_at) {
        g_lb_retry_at = 0;
        (void)music_lb_spawn_flush(false);
    }
    music_lfm_poll();
}

static bool korra_lb_submit_track(const korra_track_t *tr, int64_t ts,
                                  bool is_submission, const char **reason_out) {
    if (reason_out) *reason_out = "";
    /* Strict primary Music folder only — NEVER scrobble Downloads/Soulseek (root_idx == 1) */
    if (!tr || tr->root_idx != 0) {
        if (reason_out) *reason_out = "excluded_root";
        return false;
    }
    const char *raw_artist = tr->artist[0] ? tr->artist : tr->album_artist;
    lb_queue_item_t item;
    memset(&item, 0, sizeof(item));
    lb_tsv_clean(raw_artist, item.artist, sizeof(item.artist));
    lb_tsv_clean(tr->title, item.title, sizeof(item.title));
    lb_tsv_clean(tr->album, item.album, sizeof(item.album));
    item.dur_ms = tr->duration_s > 0 ? tr->duration_s * 1000U : 0;
    item.track_no = tr->track_no;
    if (!item.artist[0] || !item.title[0]) {
        if (reason_out) *reason_out = "missing_meta";
        return false;
    }

    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!cfg.lb_enabled || !cfg.lb_token[0]) {
        secure_zero(&cfg, sizeof(cfg));
        if (reason_out) *reason_out = "disabled";
        return false;
    }

    if (!is_submission) {
        music_lb_reap_now();
        if (g_lb_now_pid > 0) {
            secure_zero(&cfg, sizeof(cfg));
            if (reason_out) *reason_out = "busy";
            return false;
        }
        if (!g_music_api_base[0] && !music_enrich_has_route()) {
            secure_zero(&cfg, sizeof(cfg));
            if (reason_out) *reason_out = "offline";
            return false;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_extra_fds();
            abs_sb_t sb;
            lb_build_payload(&sb, "playing_now", &item, 1, false);
            if (!sb.oom && sb.b) {
                char err[96] = "";
                (void)korra_lb_submit_json(g_music_api_base[0] ? g_music_api_base : NULL,
                                           cfg.lb_token, sb.b, sb.len, err, sizeof(err));
            }
            free(sb.b);
            secure_zero(&cfg, sizeof(cfg));
            _exit(0);
        }
        secure_zero(&cfg, sizeof(cfg));
        if (pid > 0) { g_lb_now_pid = pid; return true; }
        if (reason_out) *reason_out = "fork_failed";
        return false;
    }

    secure_zero(&cfg, sizeof(cfg));
    if (ts <= 0) ts = (int64_t)time(NULL);
    if (ts > 100000000000LL) ts /= 1000;
    item.listened_at = ts;

    int lfd = lb_lock_acquire();
    if (lfd < 0) {
        if (reason_out) *reason_out = "lock_failed";
        return false;
    }
    lb_queue_item_t *all = NULL;
    size_t nall = lb_queue_load_locked(&all);
    uint64_t max_seq = g_lb_seq_counter;
    bool dup = false;
    size_t chk_start = nall > 8 ? nall - 8 : 0;
    for (size_t i = 0; i < nall; i++) {
        if (all[i].seq > max_seq) max_seq = all[i].seq;
        if (i >= chk_start &&
            strcmp(all[i].artist, item.artist) == 0 &&
            strcmp(all[i].title, item.title) == 0 &&
            llabs((long long)(all[i].listened_at - item.listened_at)) <= 5) {
            dup = true;
        }
    }
    if (!dup) {
        g_lb_seq_counter = max_seq + 1;
        item.seq = g_lb_seq_counter;
        if (nall >= LB_MAX_QUEUE) {
            memmove(all, all + 1, (LB_MAX_QUEUE - 1) * sizeof(lb_queue_item_t));
            nall = LB_MAX_QUEUE - 1;
        }
        lb_queue_item_t *na = realloc(all, (nall + 1) * sizeof(lb_queue_item_t));
        if (na) {
            all = na;
            all[nall++] = item;
            (void)lb_queue_save_locked(all, nall);
        }
    }
    free(all);
    lb_lock_release(lfd);

    if (g_lb_retry_at == 0 || time(NULL) >= g_lb_retry_at)
        (void)music_lb_spawn_flush(false);
    return true;
}

/* ---- Last.fm API 2.0 Offline Queue, Worker & Strict Primary-Music Scrobbler ---- */

static bool lfm_cred_valid(const char *s, size_t max_len) {
    if (!s) return false;
    size_t len = strlen(s);
    if (len < 8 || len > max_len) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

static int lfm_lock_acquire(void) {
    sub_ensure_cache_dir();
    char path[600];
    sub_state_path(".lfm-queue.lock", path, sizeof(path));
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    while (flock(fd, LOCK_EX) != 0) {
        if (errno != EINTR) { close(fd); return -1; }
    }
    return fd;
}

static void lfm_lock_release(int fd) {
    if (fd < 0) return;
    (void)flock(fd, LOCK_UN);
    close(fd);
}

static void lfm_status_read_locked(lb_status_t *st) {
    memset(st, 0, sizeof(*st));
    char path[600];
    sub_state_path("lfm-status.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[256] = "";
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';
    char *t1 = strchr(buf, '\t');
    if (!t1) return;
    *t1++ = '\0';
    char *t2 = strchr(t1, '\t');
    if (t2) *t2++ = '\0';
    st->sent = strtoull(buf, NULL, 10);
    st->last_ok = strtoll(t1, NULL, 10);
    if (t2 && t2[0]) lb_tsv_clean(t2, st->error, sizeof(st->error));
}

static void lfm_status_write_locked(const lb_status_t *st) {
    sub_ensure_cache_dir();
    char path[600], tmp[624];
    sub_state_path("lfm-status.tsv", path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.590s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    char eclean[96], line[256];
    lb_tsv_clean(st->error, eclean, sizeof(eclean));
    int n = snprintf(line, sizeof(line), "%llu\t%lld\t%s\n",
                     (unsigned long long)st->sent, (long long)st->last_ok, eclean);
    bool ok = (n > 0 && write_all(fd, line, (size_t)n) == n);
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) unlink(tmp);
    else chmod(path, 0600);
}

static size_t lfm_queue_load_locked(lb_queue_item_t **out_items) {
    *out_items = NULL;
    char path[600];
    sub_state_path("lfm-queue.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    lb_queue_item_t *arr = NULL;
    size_t len = 0, cap = 0;
    char line[768];
    while (len < LB_MAX_QUEUE && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        char *f0 = line;
        char *f1 = strchr(f0, '\t'); if (!f1) continue; *f1++ = '\0';
        char *f2 = strchr(f1, '\t'); if (!f2) continue; *f2++ = '\0';
        char *f3 = strchr(f2, '\t'); if (!f3) continue; *f3++ = '\0';
        char *f4 = strchr(f3, '\t'); if (!f4) continue; *f4++ = '\0';
        char *f5 = strchr(f4, '\t'); if (!f5) continue; *f5++ = '\0';
        char *f6 = strchr(f5, '\t'); if (!f6) continue; *f6++ = '\0';
        if (!f4[0] || !f5[0]) continue;
        if (len >= cap) {
            size_t nc = cap ? cap * 2 : 32;
            if (nc > LB_MAX_QUEUE) nc = LB_MAX_QUEUE;
            lb_queue_item_t *na = realloc(arr, nc * sizeof(lb_queue_item_t));
            if (!na) break;
            arr = na; cap = nc;
        }
        lb_queue_item_t *it = &arr[len++];
        memset(it, 0, sizeof(*it));
        it->seq = strtoull(f0, NULL, 10);
        it->listened_at = strtoll(f1, NULL, 10);
        it->dur_ms = (uint32_t)strtoul(f2, NULL, 10);
        it->track_no = (uint16_t)strtoul(f3, NULL, 10);
        snprintf(it->artist, sizeof(it->artist), "%.127s", f4);
        snprintf(it->title, sizeof(it->title), "%.191s", f5);
        snprintf(it->album, sizeof(it->album), "%.159s", f6);
    }
    fclose(f);
    *out_items = arr;
    return len;
}

static bool lfm_queue_save_locked(const lb_queue_item_t *items, size_t len) {
    sub_ensure_cache_dir();
    char path[600], tmp[624];
    sub_state_path("lfm-queue.tsv", path, sizeof(path));
    if (len == 0) {
        unlink(path);
        return true;
    }
    snprintf(tmp, sizeof(tmp), "%.590s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = true;
    for (size_t i = 0; i < len && ok; i++) {
        char line[768];
        int n = snprintf(line, sizeof(line), "%llu\t%lld\t%u\t%u\t%s\t%s\t%s\n",
                         (unsigned long long)items[i].seq,
                         (long long)items[i].listened_at,
                         (unsigned)items[i].dur_ms,
                         (unsigned)items[i].track_no,
                         items[i].artist, items[i].title, items[i].album);
        if (n <= 0 || (size_t)n >= sizeof(line) || write_all(fd, line, (size_t)n) != n) ok = false;
    }
    (void)fsync(fd);
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return false; }
    chmod(path, 0600);
    return true;
}

static size_t lfm_queue_count_quick(void) {
    char path[600];
    sub_state_path("lfm-queue.tsv", path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    size_t cnt = 0;
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] && line[0] != '\n' && line[0] != '\r') cnt++;
    }
    fclose(f);
    return cnt;
}

static void lfm_queue_remove_seqs_locked(const uint64_t *seqs, size_t nseqs,
                                         uint64_t add_sent, bool set_last_ok, const char *err_msg) {
    lb_queue_item_t *cur = NULL;
    size_t ncur = lfm_queue_load_locked(&cur);
    size_t out_n = 0;
    for (size_t i = 0; i < ncur; i++) {
        bool drop = false;
        for (size_t j = 0; j < nseqs; j++) {
            if (cur[i].seq == seqs[j]) { drop = true; break; }
        }
        if (!drop) cur[out_n++] = cur[i];
    }
    (void)lfm_queue_save_locked(cur, out_n);
    free(cur);

    lb_status_t st;
    lfm_status_read_locked(&st);
    st.sent += add_sent;
    if (set_last_ok) st.last_ok = (int64_t)time(NULL);
    if (err_msg) snprintf(st.error, sizeof(st.error), "%.95s", err_msg);
    lfm_status_write_locked(&st);
}

static void lfm_item_from_queue(const lb_queue_item_t *q, korra_lfm_item_t *out) {
    memset(out, 0, sizeof(*out));
    out->listened_at = q->listened_at;
    out->dur_s = q->dur_ms / 1000U;
    out->track_no = q->track_no;
    snprintf(out->artist, sizeof(out->artist), "%.127s", q->artist);
    snprintf(out->title, sizeof(out->title), "%.191s", q->title);
    snprintf(out->album, sizeof(out->album), "%.159s", q->album);
}

static int lfm_flush_worker_main(void) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!cfg.lfm_enabled || !cfg.lfm_api_key[0] || !cfg.lfm_api_secret[0] || !cfg.lfm_sk[0]) {
        secure_zero(&cfg, sizeof(cfg));
        return 0;
    }
    const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
    int exit_rc = 0;

    for (int round = 0; round < 42; round++) {
        int lfd = lfm_lock_acquire();
        if (lfd < 0) { exit_rc = 1; break; }
        lb_queue_item_t *all = NULL;
        size_t nall = lfm_queue_load_locked(&all);
        if (nall == 0) {
            free(all);
            lfm_lock_release(lfd);
            break;
        }
        size_t bn = nall > LB_BATCH_MAX ? LB_BATCH_MAX : nall;
        korra_lfm_item_t batch[LB_BATCH_MAX];
        uint64_t seqs[LB_BATCH_MAX];
        for (size_t i = 0; i < bn; i++) {
            lfm_item_from_queue(&all[i], &batch[i]);
            seqs[i] = all[i].seq;
        }
        free(all);
        lfm_lock_release(lfd);

        char err[96] = "";
        int code = korra_lfm_scrobble_batch(api_base, cfg.lfm_api_key, cfg.lfm_api_secret,
                                            cfg.lfm_sk, batch, bn, err, sizeof(err));
        if (code >= 200 && code < 300) {
            lfd = lfm_lock_acquire();
            if (lfd >= 0) {
                lfm_queue_remove_seqs_locked(seqs, bn, (uint64_t)bn, true, "");
                lfm_lock_release(lfd);
            }
            continue;
        }
        if (code == 400 && bn > 1) {
            bool transient = false;
            for (size_t i = 0; i < bn; i++) {
                char e1[96] = "";
                int c1 = korra_lfm_scrobble_batch(api_base, cfg.lfm_api_key, cfg.lfm_api_secret,
                                                  cfg.lfm_sk, &batch[i], 1, e1, sizeof(e1));
                if (c1 >= 200 && c1 < 300) {
                    lfd = lfm_lock_acquire();
                    if (lfd >= 0) { lfm_queue_remove_seqs_locked(&seqs[i], 1, 1, true, ""); lfm_lock_release(lfd); }
                } else if (c1 == 400) {
                    lfd = lfm_lock_acquire();
                    if (lfd >= 0) { lfm_queue_remove_seqs_locked(&seqs[i], 1, 0, false, "bad_payload_dropped"); lfm_lock_release(lfd); }
                } else {
                    lfd = lfm_lock_acquire();
                    if (lfd >= 0) {
                        lb_status_t st; lfm_status_read_locked(&st);
                        snprintf(st.error, sizeof(st.error), "%.95s", e1[0] ? e1 : "network_error");
                        lfm_status_write_locked(&st);
                        lfm_lock_release(lfd);
                    }
                    exit_rc = (c1 == 401 || c1 == 403) ? 2 : 1;
                    transient = true;
                    break;
                }
            }
            if (transient) break;
            continue;
        }
        if (code == 400 && bn == 1) {
            lfd = lfm_lock_acquire();
            if (lfd >= 0) {
                lfm_queue_remove_seqs_locked(seqs, 1, 0, false, "bad_payload_dropped");
                lfm_lock_release(lfd);
            }
            continue;
        }
        lfd = lfm_lock_acquire();
        if (lfd >= 0) {
            lb_status_t st;
            lfm_status_read_locked(&st);
            snprintf(st.error, sizeof(st.error), "%.95s", err[0] ? err : "network_error");
            lfm_status_write_locked(&st);
            lfm_lock_release(lfd);
        }
        exit_rc = (code == 401 || code == 403) ? 2 : 1;
        break;
    }

    secure_zero(&cfg, sizeof(cfg));
    return exit_rc;
}

static void music_lfm_reap_now(void) {
    if (g_lfm_now_pid <= 0) return;
    pid_t r = waitpid(g_lfm_now_pid, NULL, WNOHANG);
    if (r == g_lfm_now_pid || (r < 0 && errno == ECHILD)) g_lfm_now_pid = -1;
}

static bool music_lfm_is_flushing(void) {
    if (g_lfm_flush_pid <= 0) return false;
    int st = 0;
    pid_t r = waitpid(g_lfm_flush_pid, &st, WNOHANG);
    if (r == g_lfm_flush_pid || (r < 0 && errno == ECHILD)) {
        g_lfm_flush_pid = -1;
        int code = (r > 0 && WIFEXITED(st)) ? WEXITSTATUS(st) : 1;
        if (code == 2) {
            g_lfm_retry_at = time(NULL) + (g_music_api_base[0] ? 5 : 900);
        } else if (code != 0) {
            g_lfm_retry_at = time(NULL) + (g_music_api_base[0] ? 2 : 300);
        } else if (lfm_queue_count_quick() > 0) {
            g_lfm_retry_at = time(NULL) + (g_music_api_base[0] ? 1 : 10);
        } else {
            g_lfm_retry_at = 0;
        }
        return false;
    }
    return true;
}

static bool music_lfm_spawn_flush(bool force_now) {
    if (music_lfm_is_flushing()) return true;
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool ready = (cfg.lfm_enabled && cfg.lfm_api_key[0] && cfg.lfm_api_secret[0] && cfg.lfm_sk[0]);
    secure_zero(&cfg, sizeof(cfg));
    if (!ready) return false;
    if (lfm_queue_count_quick() == 0) return false;
    if (!force_now && !g_music_api_base[0] && !music_enrich_has_route()) {
        g_lfm_retry_at = time(NULL) + 120;
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close_extra_fds();
        int rc = lfm_flush_worker_main();
        _exit(rc);
    } else if (pid > 0) {
        g_lfm_flush_pid = pid;
        g_lfm_retry_at = 0;
        return true;
    }
    return false;
}

static void music_lfm_init(void) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool ready = (cfg.lfm_enabled && cfg.lfm_api_key[0] && cfg.lfm_api_secret[0] && cfg.lfm_sk[0]);
    secure_zero(&cfg, sizeof(cfg));
    if (ready && lfm_queue_count_quick() > 0)
        g_lfm_retry_at = time(NULL) + (g_music_api_base[0] ? 1 : 15);
}

static void music_lfm_poll(void) {
    music_lfm_reap_now();
    (void)music_lfm_is_flushing();
    if (g_lfm_retry_at > 0 && time(NULL) >= g_lfm_retry_at) {
        g_lfm_retry_at = 0;
        (void)music_lfm_spawn_flush(false);
    }
}

static bool korra_lfm_submit_track(const korra_track_t *tr, int64_t ts,
                                   bool is_submission, const char **reason_out) {
    if (reason_out) *reason_out = "";
    /* Strict primary Music folder only — NEVER scrobble Downloads/Soulseek (root_idx == 1) */
    if (!tr || tr->root_idx != 0) {
        if (reason_out) *reason_out = "excluded_root";
        return false;
    }
    const char *raw_artist = tr->artist[0] ? tr->artist : tr->album_artist;
    lb_queue_item_t item;
    memset(&item, 0, sizeof(item));
    lb_tsv_clean(raw_artist, item.artist, sizeof(item.artist));
    lb_tsv_clean(tr->title, item.title, sizeof(item.title));
    lb_tsv_clean(tr->album, item.album, sizeof(item.album));
    item.dur_ms = tr->duration_s > 0 ? tr->duration_s * 1000U : 0;
    item.track_no = tr->track_no;
    if (!item.artist[0] || !item.title[0]) {
        if (reason_out) *reason_out = "missing_meta";
        return false;
    }

    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!cfg.lfm_enabled || !cfg.lfm_api_key[0] || !cfg.lfm_api_secret[0] || !cfg.lfm_sk[0]) {
        secure_zero(&cfg, sizeof(cfg));
        if (reason_out) *reason_out = "disabled";
        return false;
    }

    if (!is_submission) {
        music_lfm_reap_now();
        if (g_lfm_now_pid > 0) {
            secure_zero(&cfg, sizeof(cfg));
            if (reason_out) *reason_out = "busy";
            return false;
        }
        if (!g_music_api_base[0] && !music_enrich_has_route()) {
            secure_zero(&cfg, sizeof(cfg));
            if (reason_out) *reason_out = "offline";
            return false;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_extra_fds();
            korra_lfm_item_t li;
            lfm_item_from_queue(&item, &li);
            char err[96] = "";
            (void)korra_lfm_update_now_playing(g_music_api_base[0] ? g_music_api_base : NULL,
                                               cfg.lfm_api_key, cfg.lfm_api_secret, cfg.lfm_sk,
                                               &li, err, sizeof(err));
            secure_zero(&cfg, sizeof(cfg));
            _exit(0);
        }
        secure_zero(&cfg, sizeof(cfg));
        if (pid > 0) { g_lfm_now_pid = pid; return true; }
        if (reason_out) *reason_out = "fork_failed";
        return false;
    }

    secure_zero(&cfg, sizeof(cfg));
    if (ts <= 0) ts = (int64_t)time(NULL);
    if (ts > 100000000000LL) ts /= 1000;
    item.listened_at = ts;

    int lfd = lfm_lock_acquire();
    if (lfd < 0) {
        if (reason_out) *reason_out = "lock_failed";
        return false;
    }
    lb_queue_item_t *all = NULL;
    size_t nall = lfm_queue_load_locked(&all);
    uint64_t max_seq = g_lfm_seq_counter;
    bool dup = false;
    size_t chk_start = nall > 8 ? nall - 8 : 0;
    for (size_t i = 0; i < nall; i++) {
        if (all[i].seq > max_seq) max_seq = all[i].seq;
        if (i >= chk_start &&
            strcmp(all[i].artist, item.artist) == 0 &&
            strcmp(all[i].title, item.title) == 0 &&
            llabs((long long)(all[i].listened_at - item.listened_at)) <= 5) {
            dup = true;
        }
    }
    if (!dup) {
        g_lfm_seq_counter = max_seq + 1;
        item.seq = g_lfm_seq_counter;
        if (nall >= LB_MAX_QUEUE) {
            memmove(all, all + 1, (LB_MAX_QUEUE - 1) * sizeof(lb_queue_item_t));
            nall = LB_MAX_QUEUE - 1;
        }
        lb_queue_item_t *na = realloc(all, (nall + 1) * sizeof(lb_queue_item_t));
        if (na) {
            all = na;
            all[nall++] = item;
            (void)lfm_queue_save_locked(all, nall);
        }
    }
    free(all);
    lfm_lock_release(lfd);

    if (g_lfm_retry_at == 0 || time(NULL) >= g_lfm_retry_at)
        (void)music_lfm_spawn_flush(false);
    return true;
}

static void handle_music_scrobble_status(int fd) {
    bool flushing = music_lb_is_flushing();
    bool lfm_flushing = music_lfm_is_flushing();
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool has_tok = (cfg.lb_token[0] != '\0');
    bool enabled = cfg.lb_enabled;
    bool sub_fwd = cfg.lb_subsonic_fwd;
    char user_e[200];
    json_escape(cfg.lb_user, user_e, sizeof(user_e));

    bool lfm_has_key = (cfg.lfm_api_key[0] != '\0');
    bool lfm_has_sec = (cfg.lfm_api_secret[0] != '\0');
    bool lfm_has_sk  = (cfg.lfm_sk[0] != '\0');
    bool lfm_enabled = cfg.lfm_enabled;
    bool lfm_sub_fwd = cfg.lfm_subsonic_fwd;
    char lfm_hint[32] = "";
    size_t kl = strlen(cfg.lfm_api_key);
    if (kl >= 8) snprintf(lfm_hint, sizeof(lfm_hint), "%.4s...%s", cfg.lfm_api_key, cfg.lfm_api_key + kl - 4);
    char lfm_user_e[200];
    json_escape(cfg.lfm_user, lfm_user_e, sizeof(lfm_user_e));
    secure_zero(&cfg, sizeof(cfg));

    lb_status_t st;
    memset(&st, 0, sizeof(st));
    size_t queued = 0;
    int lfd = lb_lock_acquire();
    if (lfd >= 0) {
        lb_status_read_locked(&st);
        lb_queue_item_t *tmp = NULL;
        queued = lb_queue_load_locked(&tmp);
        free(tmp);
        lb_lock_release(lfd);
    }

    lb_status_t lst;
    memset(&lst, 0, sizeof(lst));
    size_t lfm_queued = 0;
    int llfd = lfm_lock_acquire();
    if (llfd >= 0) {
        lfm_status_read_locked(&lst);
        lb_queue_item_t *tmp = NULL;
        lfm_queued = lfm_queue_load_locked(&tmp);
        free(tmp);
        lfm_lock_release(llfd);
    }

    char err_e[200], lfm_err_e[200], out[2048];
    json_escape(st.error, err_e, sizeof(err_e));
    json_escape(lst.error, lfm_err_e, sizeof(lfm_err_e));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"enabled\":%s,\"has_token\":%s,\"user\":\"%s\","
             "\"subsonic_fwd\":%s,\"queued\":%zu,\"sent\":%llu,"
             "\"last_ok\":%lld,\"error\":\"%s\",\"flushing\":%s,"
             "\"lastfm\":{\"enabled\":%s,\"has_api_key\":%s,\"has_secret\":%s,"
             "\"has_session\":%s,\"api_key_hint\":\"%s\",\"user\":\"%s\","
             "\"subsonic_fwd\":%s,\"queued\":%zu,\"sent\":%llu,"
             "\"last_ok\":%lld,\"error\":\"%s\",\"flushing\":%s}}",
             enabled ? "true" : "false", has_tok ? "true" : "false", user_e,
             sub_fwd ? "true" : "false", queued, (unsigned long long)st.sent,
             (long long)st.last_ok, err_e, flushing ? "true" : "false",
             lfm_enabled ? "true" : "false", lfm_has_key ? "true" : "false",
             lfm_has_sec ? "true" : "false", lfm_has_sk ? "true" : "false",
             lfm_hint, lfm_user_e, lfm_sub_fwd ? "true" : "false",
             lfm_queued, (unsigned long long)lst.sent,
             (long long)lst.last_ok, lfm_err_e, lfm_flushing ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_music_lfm_config(int fd, const char *body) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);

    bool clear_all = false, disconnect = false;
    (void)book_json_get_bool(body, "clear", &clear_all);
    (void)book_json_get_bool(body, "disconnect", &disconnect);

    bool has_en = false, val_en = false;
    has_en = book_json_get_bool(body, "enabled", &val_en);
    bool val_fwd = cfg.lfm_subsonic_fwd;
    if (book_json_get_bool(body, "subsonic_fwd", &val_fwd)) cfg.lfm_subsonic_fwd = val_fwd;

    char new_key[64] = "", new_sec[64] = "", new_sk[64] = "", new_usr[96] = "";
    bool got_key = json_get_str(body, "api_key", new_key, sizeof(new_key)) && new_key[0] != '\0';
    bool got_sec = json_get_str(body, "api_secret", new_sec, sizeof(new_sec)) && new_sec[0] != '\0';
    bool got_sk  = json_get_str(body, "session_key", new_sk, sizeof(new_sk)) && new_sk[0] != '\0';
    bool got_usr = json_get_str(body, "user", new_usr, sizeof(new_usr)) && new_usr[0] != '\0';

    if (clear_all) {
        secure_zero(cfg.lfm_api_key, sizeof(cfg.lfm_api_key));
        secure_zero(cfg.lfm_api_secret, sizeof(cfg.lfm_api_secret));
        secure_zero(cfg.lfm_sk, sizeof(cfg.lfm_sk));
        cfg.lfm_user[0] = '\0';
        cfg.lfm_enabled = false;
        g_lfm_pending_token[0] = '\0';
        g_lfm_retry_at = 0;
    } else if (disconnect) {
        secure_zero(cfg.lfm_sk, sizeof(cfg.lfm_sk));
        cfg.lfm_user[0] = '\0';
        cfg.lfm_enabled = false;
        g_lfm_pending_token[0] = '\0';
        g_lfm_retry_at = 0;
    } else {
        if (got_key) {
            if (!lfm_cred_valid(new_key, 63)) {
                secure_zero(new_key, sizeof(new_key)); secure_zero(new_sec, sizeof(new_sec));
                secure_zero(new_sk, sizeof(new_sk)); secure_zero(&cfg, sizeof(cfg));
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_api_key_format\"}");
                return;
            }
            snprintf(cfg.lfm_api_key, sizeof(cfg.lfm_api_key), "%.63s", new_key);
        }
        if (got_sec) {
            if (!lfm_cred_valid(new_sec, 63)) {
                secure_zero(new_key, sizeof(new_key)); secure_zero(new_sec, sizeof(new_sec));
                secure_zero(new_sk, sizeof(new_sk)); secure_zero(&cfg, sizeof(cfg));
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_api_secret_format\"}");
                return;
            }
            snprintf(cfg.lfm_api_secret, sizeof(cfg.lfm_api_secret), "%.63s", new_sec);
        }
        if (got_sk) {
            if (!lfm_cred_valid(new_sk, 63)) {
                secure_zero(new_key, sizeof(new_key)); secure_zero(new_sec, sizeof(new_sec));
                secure_zero(new_sk, sizeof(new_sk)); secure_zero(&cfg, sizeof(cfg));
                send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_session_key_format\"}");
                return;
            }
            snprintf(cfg.lfm_sk, sizeof(cfg.lfm_sk), "%.63s", new_sk);
        }
        if (got_usr) lb_tsv_clean(new_usr, cfg.lfm_user, sizeof(cfg.lfm_user));
        if (has_en) {
            cfg.lfm_enabled = val_en && cfg.lfm_api_key[0] && cfg.lfm_api_secret[0] && cfg.lfm_sk[0];
        }
    }
    secure_zero(new_key, sizeof(new_key));
    secure_zero(new_sec, sizeof(new_sec));
    secure_zero(new_sk, sizeof(new_sk));

    bool saved = web_music_cfg_save(&cfg);
    bool should_flush = (saved && cfg.lfm_enabled && cfg.lfm_api_key[0] && cfg.lfm_api_secret[0] && cfg.lfm_sk[0]);
    secure_zero(&cfg, sizeof(cfg));
    if (!saved) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    if (should_flush) {
        g_lfm_retry_at = 0;
        (void)music_lfm_spawn_flush(false);
    }
    handle_music_scrobble_status(fd);
}

static void handle_music_lfm_auth_start(int fd, const char *body) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);

    char new_key[64] = "", new_sec[64] = "";
    bool changed = false;
    if (json_get_str(body, "api_key", new_key, sizeof(new_key)) && new_key[0]) {
        if (!lfm_cred_valid(new_key, 63)) {
            secure_zero(new_key, sizeof(new_key)); secure_zero(&cfg, sizeof(cfg));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_api_key_format\"}");
            return;
        }
        snprintf(cfg.lfm_api_key, sizeof(cfg.lfm_api_key), "%.63s", new_key);
        changed = true;
    }
    if (json_get_str(body, "api_secret", new_sec, sizeof(new_sec)) && new_sec[0]) {
        if (!lfm_cred_valid(new_sec, 63)) {
            secure_zero(new_key, sizeof(new_key)); secure_zero(new_sec, sizeof(new_sec)); secure_zero(&cfg, sizeof(cfg));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_api_secret_format\"}");
            return;
        }
        snprintf(cfg.lfm_api_secret, sizeof(cfg.lfm_api_secret), "%.63s", new_sec);
        changed = true;
    }
    secure_zero(new_key, sizeof(new_key));
    secure_zero(new_sec, sizeof(new_sec));

    if (!cfg.lfm_api_key[0] || !cfg.lfm_api_secret[0]) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_api_credentials\"}");
        return;
    }
    if (changed && !web_music_cfg_save(&cfg)) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }

    char tok[64] = "", err[96] = "";
    const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
    bool ok = korra_lfm_get_token(api_base, cfg.lfm_api_key, cfg.lfm_api_secret,
                                  tok, sizeof(tok), err, sizeof(err));
    char akey_cp[64];
    snprintf(akey_cp, sizeof(akey_cp), "%.63s", cfg.lfm_api_key);
    secure_zero(&cfg, sizeof(cfg));

    if (!ok) {
        char ee[200], resp[320];
        json_escape(err[0] ? err : "token_failed", ee, sizeof(ee));
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", ee);
        send_json(fd, 400, "Bad Request", resp);
        return;
    }
    snprintf(g_lfm_pending_token, sizeof(g_lfm_pending_token), "%.63s", tok);
    g_lfm_pending_exp = time(NULL) + 1800;

    char etok[140], eurl[420], raw_url[256], out[640];
    snprintf(raw_url, sizeof(raw_url), "https://www.last.fm/api/auth/?api_key=%s&token=%s", akey_cp, tok);
    json_escape(tok, etok, sizeof(etok));
    json_escape(raw_url, eurl, sizeof(eurl));
    snprintf(out, sizeof(out), "{\"ok\":true,\"token\":\"%s\",\"auth_url\":\"%s\"}", etok, eurl);
    send_json(fd, 200, "OK", out);
}

static void handle_music_lfm_auth_poll(int fd, const char *body) {
    char tok[64] = "";
    if (!json_get_str(body, "token", tok, sizeof(tok)) || !tok[0]) {
        if (g_lfm_pending_token[0] && time(NULL) <= g_lfm_pending_exp)
            snprintf(tok, sizeof(tok), "%.63s", g_lfm_pending_token);
    }
    if (!tok[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"status\":\"error\",\"error\":\"missing_token\"}");
        return;
    }
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!cfg.lfm_api_key[0] || !cfg.lfm_api_secret[0]) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"status\":\"error\",\"error\":\"missing_api_credentials\"}");
        return;
    }

    char sk[64] = "", uname[96] = "", err[96] = "";
    const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
    int rc = korra_lfm_get_session(api_base, cfg.lfm_api_key, cfg.lfm_api_secret, tok,
                                   sk, sizeof(sk), uname, sizeof(uname), err, sizeof(err));
    if (rc == 0) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 200, "OK", "{\"ok\":true,\"status\":\"pending\"}");
        return;
    }
    if (rc < 0) {
        secure_zero(&cfg, sizeof(cfg));
        char ee[200], resp[320];
        json_escape(err[0] ? err : "auth_failed", ee, sizeof(ee));
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"status\":\"error\",\"error\":\"%s\"}", ee);
        send_json(fd, 400, "Bad Request", resp);
        return;
    }

    snprintf(cfg.lfm_sk, sizeof(cfg.lfm_sk), "%.63s", sk);
    lb_tsv_clean(uname, cfg.lfm_user, sizeof(cfg.lfm_user));
    cfg.lfm_enabled = true;
    secure_zero(sk, sizeof(sk));
    bool saved = web_music_cfg_save(&cfg);
    secure_zero(&cfg, sizeof(cfg));
    if (!saved) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"status\":\"error\",\"error\":\"save_failed\"}");
        return;
    }
    g_lfm_pending_token[0] = '\0';
    g_lfm_pending_exp = 0;

    int lfd = lfm_lock_acquire();
    if (lfd >= 0) {
        lb_status_t st;
        lfm_status_read_locked(&st);
        st.error[0] = '\0';
        lfm_status_write_locked(&st);
        lfm_lock_release(lfd);
    }
    g_lfm_retry_at = 0;
    (void)music_lfm_spawn_flush(false);

    char eu[200], out[320];
    json_escape(uname, eu, sizeof(eu));
    snprintf(out, sizeof(out), "{\"ok\":true,\"status\":\"authorized\",\"user\":\"%s\"}", eu);
    send_json(fd, 200, "OK", out);
}

static void handle_music_lfm_flush(int fd) {
    g_lfm_retry_at = 0;
    (void)music_lfm_spawn_flush(true);
    handle_music_scrobble_status(fd);
}

static void handle_music_scrobble_config(int fd, const char *body) {
    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);

    bool clear_tok = false, do_test = false;
    (void)book_json_get_bool(body, "clear_token", &clear_tok);
    (void)book_json_get_bool(body, "test", &do_test);

    bool has_en = false, val_en = false;
    has_en = book_json_get_bool(body, "enabled", &val_en);
    bool val_fwd = cfg.lb_subsonic_fwd;
    if (book_json_get_bool(body, "subsonic_fwd", &val_fwd)) cfg.lb_subsonic_fwd = val_fwd;

    char new_tok[192] = "";
    bool got_tok = json_get_str(body, "token", new_tok, sizeof(new_tok)) && new_tok[0] != '\0';

    if (clear_tok) {
        secure_zero(cfg.lb_token, sizeof(cfg.lb_token));
        cfg.lb_user[0] = '\0';
        cfg.lb_enabled = false;
        g_lb_retry_at = 0;
    } else if (got_tok) {
        if (!lb_token_valid_chars(new_tok)) {
            secure_zero(new_tok, sizeof(new_tok));
            secure_zero(&cfg, sizeof(cfg));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_token_format\"}");
            return;
        }
        char uname[96] = "", err[96] = "";
        const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
        if (!korra_lb_validate_token(api_base, new_tok, uname, sizeof(uname), err, sizeof(err))) {
            secure_zero(new_tok, sizeof(new_tok));
            secure_zero(&cfg, sizeof(cfg));
            char ee[200], resp[320];
            json_escape(err[0] ? err : "invalid_token", ee, sizeof(ee));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", ee);
            send_json(fd, 400, "Bad Request", resp);
            return;
        }
        snprintf(cfg.lb_token, sizeof(cfg.lb_token), "%.191s", new_tok);
        snprintf(cfg.lb_user, sizeof(cfg.lb_user), "%.95s", uname);
        cfg.lb_enabled = has_en ? val_en : true;
        int lfd = lb_lock_acquire();
        if (lfd >= 0) {
            lb_status_t st;
            lb_status_read_locked(&st);
            st.error[0] = '\0';
            lb_status_write_locked(&st);
            lb_lock_release(lfd);
        }
        g_lb_retry_at = 0;
    } else {
        if (has_en) cfg.lb_enabled = val_en && cfg.lb_token[0] != '\0';
        if (do_test && cfg.lb_token[0]) {
            char uname[96] = "", err[96] = "";
            const char *api_base = g_music_api_base[0] ? g_music_api_base : NULL;
            if (!korra_lb_validate_token(api_base, cfg.lb_token, uname, sizeof(uname), err, sizeof(err))) {
                secure_zero(&cfg, sizeof(cfg));
                char ee[200], resp[320];
                json_escape(err[0] ? err : "invalid_token", ee, sizeof(ee));
                snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", ee);
                send_json(fd, 400, "Bad Request", resp);
                return;
            }
            snprintf(cfg.lb_user, sizeof(cfg.lb_user), "%.95s", uname);
        }
    }
    secure_zero(new_tok, sizeof(new_tok));

    bool saved = web_music_cfg_save(&cfg);
    bool should_flush = (saved && cfg.lb_enabled && cfg.lb_token[0] != '\0');
    secure_zero(&cfg, sizeof(cfg));
    if (!saved) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    if (should_flush) {
        g_lb_retry_at = 0;
        (void)music_lb_spawn_flush(false);
    }
    handle_music_scrobble_status(fd);
}

static void handle_music_scrobble_flush(int fd) {
    g_lb_retry_at = 0;
    (void)music_lb_spawn_flush(true);
    handle_music_scrobble_status(fd);
}

static void handle_music_scrobble_submit(int fd, const char *body) {
    char id[32] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || strlen(id) != 16) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    bool submission = true;
    (void)book_json_get_bool(body, "submission", &submission);
    int64_t ts = 0;
    (void)lb_json_get_i64(body, "ts", &ts);

    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    korra_track_t tr;
    if (!korra_music_get_by_id(cache_dir, id, &tr)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    /* Strict primary Music folder only: never scrobble Downloads/Soulseek! */
    if (tr.root_idx != 0) {
        send_json(fd, 200, "OK", "{\"ok\":true,\"ignored\":true,\"reason\":\"excluded_root\"}");
        return;
    }
    if (submission) sub_scrob_record(tr.id, ts);
    const char *lb_reason = "", *lfm_reason = "";
    bool lb_ok = korra_lb_submit_track(&tr, ts, submission, &lb_reason);
    bool lfm_ok = korra_lfm_submit_track(&tr, ts, submission, &lfm_reason);
    bool any_ok = lb_ok || lfm_ok;
    const char *reason = any_ok ? "" : (lb_reason[0] ? lb_reason : lfm_reason);
    char out[256];
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"mode\":\"%s\",\"ignored\":%s,\"reason\":\"%s\"}",
             submission ? "scrobble" : "playing_now",
             any_ok ? "false" : "true",
             reason);
    send_json(fd, 200, "OK", out);
}
