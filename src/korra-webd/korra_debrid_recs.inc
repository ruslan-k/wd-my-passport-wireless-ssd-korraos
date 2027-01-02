/* KorraOS Debrid Recommendations v2
 * IMDb-only (Similar + Discovery + Auto Taste Profile) + AI Consensus & Re-Rank
 *
 * Sources:
 *   1. imdb_similar   - IMDb public GraphQL userRatings + batched moreLikeThisTitles
 *   2. imdb_discovery - IMDb advancedTitleSearch on top-lift / pinned interests
 *   3. ai             - LLM recommendations verified via aliased IMDb mainSearch
 *                       (+ optional AI re-ranking of top IMDb candidates)
 *
 * Supported AI providers:
 *   opencode-go, opencode-zen, openai, anthropic, gemini, openrouter,
 *   deepseek, groq, mistral, xai, custom (OpenAI-compatible / LAN Ollama)
 *
 * Config:    0600 <cfg_dir>/debrid/recs.conf
 * Lock:      0600 <cfg_dir>/debrid/.recs.lock
 * Cache:     0600 <data_root>/.korraos/debrid/recs-cache.json
 * Dismissed: 0600 <data_root>/.korraos/debrid/recs-dismissed.txt
 * Refresh:   0600 <data_root>/.korraos/debrid/.recs-refresh.lock
 */

#ifndef KORRA_DEBRID_RECS_INC
#define KORRA_DEBRID_RECS_INC

#define DREC_CACHE_MAX          (3 * 1024 * 1024)
#define DREC_SYNC_INTERVAL_S    (7LL * 86400LL)
#define DREC_MAX_DISMISSED      2048
#define DREC_MAX_RATED          3000
#define DREC_RAT_PAGE_SIZE      250
#define DREC_RAT_MAX_PAGES      12
#define DREC_MAX_MOV_SEEDS_HI   200
#define DREC_MAX_MOV_SEEDS_8    100
#define DREC_MAX_SER_SEEDS      65
#define DREC_POOL_MOV_HI        600
#define DREC_POOL_SER_HI        200
#define DREC_POOL_FAVS          600
#define DREC_MAX_NEG_MOV        35
#define DREC_MAX_NEG_SER        10
#define DREC_MAX_CANDS          3072
#define DREC_HASH_SIZE          8192
#define DREC_MAX_SIM_MOV        120
#define DREC_MAX_SIM_SER        80
#define DREC_MAX_DISC_ITEMS     140
#define DREC_MAX_AI_ITEMS       40
#define DREC_MAX_RERANK         60
#define DREC_MAX_OUTPUT         300
#define DREC_MAX_VID_ENTRIES    4096
#define DREC_MAX_PROF_INT       512
#define DREC_PROF_INT_HT        1024
#define DREC_MAX_PROF_DIR       1536
#define DREC_PROF_DIR_HT        4096
#define DREC_MAX_FAVS           35
#define DREC_MAX_LOW            10
#define DREC_AI_MAX_RESP        (256 * 1024)
#define DREC_AI_CONTENT_MAX     (128 * 1024)
#define DREC_AI_TIMEOUT_S       110

#define DREC_SRC_SIMILAR        1
#define DREC_SRC_DISCOVERY      2
#define DREC_SRC_AI             4

typedef struct {
    int imdb_recs;
    char preset[20];
    int niche_level;          /* 0..100 (neutral default 50) */
    char budget_pref[16];     /* "any" | "low" | "ultralow" */
    double min_rating;        /* 5.0..8.5 (neutral default 6.5) */
    int min_metascore;        /* 0..85 (default 0 = off) */
    char pin_interests[512];
    char block_interests[512];
    char pin_directors[512];
    char block_directors[512];
    char taste_notes[512];
    int ai_enabled;
    int ai_rerank;
    char ai_provider[24];
    char ai_base_url[256];
    char ai_api_key[256];
    char ai_model[128];
} DrecConfig;

typedef struct {
    char id[20];
    char title[256];
    char orig[256];
    char kind[12];
    int year;
    double rating;
    int votes;
    int metascore;
    long long budget;
    int runtime;
    char interests[256];
    char keywords[192];
    char director[96];
    int src_mask;
    int similar_rank;
    int discovery_rank;
    int ai_rank;
    int ai_score;
    char because[280];
    char ai_why[260];
    double sim_score;
    double taste_lift;
    double rrf;
    double total_score;
    bool in_watchlist;
    bool in_videos;
} DrecItem;

typedef struct {
    char tt[20];
    char title[128];
    int year;
    int val;
    bool is_series;
    int prio;
    int order;
    char interests[256];
    char director[96];
} DrecSeed;

typedef struct {
    char id[20];
    char name[96];
    int count;
    double sum_r;
    double lift;
} DrecStat;

typedef struct {
    char name[192];
    int year;
    bool is_stem;
} DrecVidEntry;

typedef struct {
    char (*ids)[20];
    int count;
    int cap;
} DrecTtSet;

typedef struct {
    char (*ids)[28];
    int count;
    int cap;
} DrecDismissed;

typedef struct {
    char title[160];
    int year;
    char kind[12];
    char why[240];
    char matched_tt[20];
} DrecAiProp;

typedef struct {
    char name[64];
    int count;
} DrecFacet;

static char g_drec_ai_active_base[280] = "";

/* ---- Generic Helpers ---- */

static void drec_copy(char *dst, size_t dsz, const char *src) {
    if (!dst || !dsz) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dsz) n = dsz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void drec_sanitize_line(const char *src, char *dst, size_t dsz) {
    if (!dst || !dsz) return;
    size_t w = 0;
    for (const char *p = src ? src : ""; *p && w + 1 < dsz; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n' || c == '\t') {
            if (w > 0 && dst[w - 1] != ' ') dst[w++] = ' ';
        } else if (c >= 32 && c != 127) {
            dst[w++] = (char)c;
        }
    }
    while (w > 0 && dst[w - 1] == ' ') w--;
    dst[w] = '\0';
}

static bool drec_valid_secret(const char *s, size_t max_len) {
    if (!s) return false;
    size_t n = strlen(s);
    if (n == 0 || n >= max_len) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 32 || c >= 127 || c == '"' || c == '\\' || c == '\'') return false;
    }
    return true;
}

static bool drec_valid_in_id(const char *s) {
    if (!s || s[0] != 'i' || s[1] != 'n') return false;
    size_t n = 0;
    for (const char *p = s + 2; *p; p++, n++) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return n >= 4 && n <= 12;
}

static bool drec_csv_has(const char *csv, const char *needle) {
    if (!csv || !csv[0] || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    const char *p = csv;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ',') p++;
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        size_t tlen = (size_t)(end - start);
        if (tlen == nlen && strncasecmp(start, needle, nlen) == 0) return true;
    }
    return false;
}

static bool drec_list_intersects_csv(const char *items_csv, const char *filter_csv) {
    if (!items_csv || !items_csv[0] || !filter_csv || !filter_csv[0]) return false;
    const char *p = items_csv;
    char tok[96];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (tok[0] && drec_csv_has(filter_csv, tok)) return true;
    }
    return false;
}

static int drec_count_csv_hits(const char *items_csv, const char *filter_csv) {
    if (!items_csv || !items_csv[0] || !filter_csv || !filter_csv[0]) return 0;
    int hits = 0;
    const char *p = items_csv;
    char tok[96];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (tok[0] && drec_csv_has(filter_csv, tok)) hits++;
    }
    return hits;
}

static bool drec_is_lang_interest(const char *s) {
    if (!s || !s[0]) return false;
    static const char *const langs[] = {
        "Arabic", "Bengali", "Bulgarian", "Cantonese", "Chinese", "Croatian",
        "Czech", "Danish", "Dutch", "English", "Estonian", "Filipino",
        "Finnish", "French", "Georgian", "German", "Greek", "Hebrew",
        "Hindi", "Hungarian", "Icelandic", "Indonesian", "Irish", "Italian",
        "Japanese", "Kannada", "Korean", "Latvian", "Lithuanian", "Malay",
        "Malayalam", "Mandarin", "Marathi", "Norwegian", "Persian", "Polish",
        "Portuguese", "Punjabi", "Romanian", "Russian", "Serbian", "Slovak",
        "Slovenian", "Spanish", "Swedish", "Tagalog", "Tamil", "Telugu",
        "Thai", "Turkish", "Ukrainian", "Urdu", "Vietnamese"
    };
    for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
        if (strcasecmp(s, langs[i]) == 0) return true;
    }
    return false;
}

static bool drec_ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *h = hay; *h; h++) {
        size_t i = 0;
        while (i < nlen && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static bool drec_is_non_narrative_interest(const char *s) {
    if (!s || !s[0]) return false;
    if (drec_ci_contains(s, "documentary") || drec_ci_contains(s, "docuseries")) return true;
    static const char *const skip[] = {
        "Concert", "Stand-Up", "Musical", "Classic Musical", "Pop Musical",
        "Rock Musical", "Music", "Talk Show", "Game Show", "Reality TV",
        "News", "Short", "Biography"
    };
    for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); i++) {
        if (strcasecmp(s, skip[i]) == 0) return true;
    }
    return false;
}

static bool drec_is_disc_junk_item(const DrecItem *c, const DrecConfig *cfg, const char *watched_langs) {
    static const char *const junk[] = {
        "Concert", "Music Documentary", "Talk Show", "Game Show", "Reality TV", "News"
    };
    const char *p = c->interests;
    char tok[96];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (!tok[0]) continue;
        for (size_t i = 0; i < sizeof(junk) / sizeof(junk[0]); i++) {
            if (strcasecmp(tok, junk[i]) == 0 && !drec_csv_has(cfg->pin_interests, tok)) return true;
        }
        if (watched_langs && watched_langs[0] && drec_is_lang_interest(tok) &&
            strcasecmp(tok, "English") != 0 &&
            !drec_csv_has(watched_langs, tok) &&
            !drec_csv_has(cfg->pin_interests, tok)) {
            return true;
        }
    }
    return false;
}

static uint32_t drec_interest_fam_mask(const char *tok) {
    if (!tok || !tok[0]) return 0u;
    uint32_t m = 0u;
    if (drec_ci_contains(tok, "horror") || drec_ci_contains(tok, "slasher") || drec_ci_contains(tok, "splatter") ||
        drec_ci_contains(tok, "giallo") || drec_ci_contains(tok, "zombie") || drec_ci_contains(tok, "vampire") ||
        drec_ci_contains(tok, "monster") || drec_ci_contains(tok, "occult") || drec_ci_contains(tok, "gore"))
        m |= (1u << 0);
    if (drec_ci_contains(tok, "sci-fi") || drec_ci_contains(tok, "cyberpunk") || drec_ci_contains(tok, "steampunk") ||
        drec_ci_contains(tok, "dystopian") || drec_ci_contains(tok, "alien") || drec_ci_contains(tok, "time travel") ||
        drec_ci_contains(tok, "space") || drec_ci_contains(tok, "mecha") || drec_ci_contains(tok, "post-apocalyptic"))
        m |= (1u << 1);
    if (drec_ci_contains(tok, "comedy") || drec_ci_contains(tok, "parody") || drec_ci_contains(tok, "satire") ||
        drec_ci_contains(tok, "slapstick") || drec_ci_contains(tok, "stand-up") || drec_ci_contains(tok, "sitcom") ||
        drec_ci_contains(tok, "sketch") || drec_ci_contains(tok, "spoof") || drec_ci_contains(tok, "farce"))
        m |= (1u << 2);
    if (drec_ci_contains(tok, "animation") || drec_ci_contains(tok, "anime") || drec_ci_contains(tok, "stop motion") ||
        drec_ci_contains(tok, "seinen") || drec_ci_contains(tok, "shonen") || drec_ci_contains(tok, "shoujo") ||
        drec_ci_contains(tok, "isekai") || drec_ci_contains(tok, "cartoon"))
        m |= (1u << 3);
    if (drec_ci_contains(tok, "documentary") || drec_ci_contains(tok, "docuseries") ||
        drec_ci_contains(tok, "docudrama") || drec_ci_contains(tok, "mockumentary"))
        m |= (1u << 4);
    if (drec_ci_contains(tok, "thriller") || drec_ci_contains(tok, "suspense") || drec_ci_contains(tok, "noir") ||
        drec_ci_contains(tok, "mystery") || drec_ci_contains(tok, "whodunnit") || drec_ci_contains(tok, "conspiracy") ||
        drec_ci_contains(tok, "psychological"))
        m |= (1u << 5);
    if (drec_ci_contains(tok, "action") || drec_ci_contains(tok, "martial arts") || drec_ci_contains(tok, "kung fu") ||
        drec_ci_contains(tok, "superhero") || drec_ci_contains(tok, "gun fu") || drec_ci_contains(tok, "wuxia") ||
        drec_ci_contains(tok, "spy") || drec_ci_contains(tok, "espionage") || drec_ci_contains(tok, "samurai"))
        m |= (1u << 6);
    if (drec_ci_contains(tok, "crime") || drec_ci_contains(tok, "gangster") || drec_ci_contains(tok, "heist") ||
        drec_ci_contains(tok, "caper") || drec_ci_contains(tok, "mafia") || drec_ci_contains(tok, "yakuza") ||
        drec_ci_contains(tok, "drug"))
        m |= (1u << 7);
    if (drec_ci_contains(tok, "fantasy") || drec_ci_contains(tok, "sword & sorcery") || drec_ci_contains(tok, "fairy tale") ||
        drec_ci_contains(tok, "supernatural") || drec_ci_contains(tok, "magic") || drec_ci_contains(tok, "myth"))
        m |= (1u << 8);
    if (drec_ci_contains(tok, "adventure") || drec_ci_contains(tok, "survival") || drec_ci_contains(tok, "quest") ||
        drec_ci_contains(tok, "road trip") || drec_ci_contains(tok, "globetrotting"))
        m |= (1u << 9);
    if (drec_ci_contains(tok, "musical") || drec_ci_contains(tok, "music") || drec_ci_contains(tok, "concert") ||
        drec_ci_contains(tok, "rock") || drec_ci_contains(tok, "opera"))
        m |= (1u << 10);
    if (drec_ci_contains(tok, "romance") || drec_ci_contains(tok, "romantic"))
        m |= (1u << 11);
    if (drec_ci_contains(tok, "war") || drec_ci_contains(tok, "military"))
        m |= (1u << 12);
    if (drec_ci_contains(tok, "western"))
        m |= (1u << 13);
    if (drec_ci_contains(tok, "biography") || drec_ci_contains(tok, "history") || drec_ci_contains(tok, "historical") ||
        drec_ci_contains(tok, "period") || drec_ci_contains(tok, "costume"))
        m |= (1u << 14);
    if (drec_ci_contains(tok, "sport") || drec_ci_contains(tok, "boxing") || drec_ci_contains(tok, "martial"))
        m |= (1u << 15);
    if (drec_ci_contains(tok, "family") || drec_ci_contains(tok, "kids") || drec_ci_contains(tok, "teen") ||
        drec_ci_contains(tok, "coming-of-age"))
        m |= (1u << 16);
    return m;
}

static int drec_primary_fam_idx(const char *tok) {
    uint32_t m = drec_interest_fam_mask(tok);
    if (!m) return -1;
    for (int i = 0; i < 17; i++) {
        if (m & (1u << i)) return i;
    }
    return -1;
}

static double drec_sim_coherence_mult(const DrecSeed *seed, const DrecItem *cand) {
    if (seed->director[0] && cand->director[0] && strcasecmp(seed->director, cand->director) == 0)
        return 1.0;

    int seed_nonlang = 0, seed_specific = 0;
    bool seed_has_drama = false;
    uint32_t seed_fams = 0u;
    const char *p = seed->interests;
    char tok[96];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (!tok[0] || drec_is_lang_interest(tok)) continue;
        seed_nonlang++;
        if (strcasecmp(tok, "Drama") == 0) seed_has_drama = true;
        else seed_specific++;
        seed_fams |= drec_interest_fam_mask(tok);
    }

    int cand_nonlang = 0, cand_specific = 0, specific_hits = 0;
    bool cand_has_drama = false;
    uint32_t cand_fams = 0u;
    p = cand->interests;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (!tok[0] || drec_is_lang_interest(tok)) continue;
        cand_nonlang++;
        if (strcasecmp(tok, "Drama") == 0) {
            cand_has_drama = true;
        } else {
            cand_specific++;
            if (drec_csv_has(seed->interests, tok)) specific_hits++;
        }
        cand_fams |= drec_interest_fam_mask(tok);
    }

    if (seed_nonlang == 0 || cand_nonlang == 0) return 1.0;
    if (specific_hits > 0) return 1.0;
    if ((seed_fams & cand_fams) != 0u) return 0.85;
    if (seed_has_drama && cand_has_drama && (seed_specific == 0 || cand_specific == 0)) return 0.65;
    return 0.0;
}

/* ---- Paths & Locks ---- */

static void drec_cfg_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/debrid", g_cfg_dir);
}

static void drec_cfg_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/debrid/recs.conf", g_cfg_dir);
}

static void drec_lock_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/debrid/.recs.lock", g_cfg_dir);
}

static void drec_cache_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid", g_data_root);
}

static void drec_cache_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid/recs-cache.json", g_data_root);
}

static void drec_dismissed_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid/recs-dismissed.txt", g_data_root);
}

static void drec_refresh_lock_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid/.recs-refresh.lock", g_data_root);
}

static bool drec_is_stale(long long updated_at) {
    if (updated_at <= 0) return true;
    time_t now = time(NULL);
    if ((long long)now < 1700000000LL) return false;
    return ((long long)now - updated_at) >= DREC_SYNC_INTERVAL_S;
}

static int drec_lock_open(const char *path, bool nonblock) {
    char dir[560];
    drec_copy(dir, sizeof(dir), path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = '\0';
        mkdir_p_simple(dir, 0700);
        chmod(dir, 0700);
        chown_to_korra_user(dir);
    }
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    chmod(path, 0600);
    chown_to_korra_user(path);
    int op = LOCK_EX | (nonblock ? LOCK_NB : 0);
    while (flock(fd, op) != 0) {
        if (errno == EINTR) continue;
        close(fd);
        return -1;
    }
    return fd;
}

static void drec_lock_close(int fd) {
    if (fd >= 0) close(fd);
}

static bool drec_write_atomic_0600(const char *dir, const char *path, const char *data, size_t len, bool chown_korra) {
    if (dir && dir[0]) {
        mkdir_p_simple(dir, 0700);
        chmod(dir, 0700);
        if (chown_korra) chown_to_korra_user(dir);
    }
    char tmp[660];
    int tn = snprintf(tmp, sizeof(tmp), "%.600s.tmp.%d", path, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return false;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = (len == 0) || (write_all(fd, data, len) == (ssize_t)len);
    if (fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    chmod(path, 0600);
    if (chown_korra) chown_to_korra_user(path);
    return true;
}

/* ---- AI Provider Table & URL Validation ---- */

static bool drec_valid_provider(const char *p) {
    if (!p || !p[0]) return false;
    static const char *const provs[] = {
        "opencode-go", "opencode-zen", "openai", "anthropic", "gemini",
        "openrouter", "deepseek", "groq", "mistral", "xai", "custom", NULL
    };
    for (int i = 0; provs[i]; i++) {
        if (strcmp(p, provs[i]) == 0) return true;
    }
    return false;
}

static bool drec_host_is_rfc1918_ip(const char *host) {
    struct in_addr a4;
    if (inet_pton(AF_INET, host, &a4) != 1) return false;
    uint32_t h = ntohl(a4.s_addr);
    return (h >> 24) == 10 ||
           (h >> 20) == 0xAC1u ||
           (h >> 16) == 0xC0A8u;
}

static bool drec_valid_custom_url(const char *url) {
    if (!url || !url[0]) return false;
    size_t len = strlen(url);
    if (len >= 250) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 32 || c >= 127 || c == '"' || c == '\\' || c == '\'' ||
            c == '@' || c == '?' || c == '#') return false;
    }
    const char *p = NULL;
    bool is_https = false;
    if (strncmp(url, "https://", 8) == 0) { p = url + 8; is_https = true; }
    else if (strncmp(url, "http://", 7) == 0) { p = url + 7; }
    else return false;

    const char *sl = strchr(p, '/');
    const char *hp_end = sl ? sl : p + strlen(p);
    if (hp_end <= p) return false;
    const char *col = memchr(p, ':', (size_t)(hp_end - p));
    char host[160];
    size_t hl = col ? (size_t)(col - p) : (size_t)(hp_end - p);
    if (hl == 0 || hl >= sizeof(host)) return false;
    memcpy(host, p, hl);
    host[hl] = '\0';
    if (col) {
        const char *pp = col + 1;
        if (pp >= hp_end) return false;
        int port = 0;
        for (; pp < hp_end; pp++) {
            if (!isdigit((unsigned char)*pp)) return false;
            port = port * 10 + (*pp - '0');
            if (port > 65535) return false;
        }
        if (port < 1) return false;
    }
    if (!is_https) {
        if (!drec_host_is_rfc1918_ip(host)) return false;
    }
    return true;
}

static const char *drec_provider_base(const char *prov) {
    if (strcmp(prov, "opencode-go") == 0)  return "https://opencode.ai/zen/go/v1";
    if (strcmp(prov, "opencode-zen") == 0) return "https://opencode.ai/zen/v1";
    if (strcmp(prov, "openai") == 0)       return "https://api.openai.com/v1";
    if (strcmp(prov, "anthropic") == 0)    return "https://api.anthropic.com/v1";
    if (strcmp(prov, "gemini") == 0)       return "https://generativelanguage.googleapis.com/v1beta/openai";
    if (strcmp(prov, "openrouter") == 0)   return "https://openrouter.ai/api/v1";
    if (strcmp(prov, "deepseek") == 0)     return "https://api.deepseek.com/v1";
    if (strcmp(prov, "groq") == 0)         return "https://api.groq.com/openai/v1";
    if (strcmp(prov, "mistral") == 0)      return "https://api.mistral.ai/v1";
    if (strcmp(prov, "xai") == 0)          return "https://api.x.ai/v1";
    return "";
}

static bool drec_ai_resolve_base(const DrecConfig *c, char *out, size_t osz, bool *allow_lan_out) {
    if (allow_lan_out) *allow_lan_out = false;
    const char *ov = getenv("KORRA_AI_API_URL");
    if (ov && (strncmp(ov, "http://127.0.0.1:", 17) == 0 ||
               strncmp(ov, "http://localhost:", 17) == 0)) {
        drec_copy(out, osz, ov);
        size_t n = strlen(out);
        while (n > 0 && out[n - 1] == '/') out[--n] = '\0';
        return n > 0;
    }
    if (strcmp(c->ai_provider, "custom") == 0) {
        if (!drec_valid_custom_url(c->ai_base_url)) return false;
        drec_copy(out, osz, c->ai_base_url);
        size_t n = strlen(out);
        while (n > 0 && out[n - 1] == '/') out[--n] = '\0';
        if (allow_lan_out) *allow_lan_out = true;
        return n > 0;
    }
    const char *b = drec_provider_base(c->ai_provider);
    if (!b || !b[0]) return false;
    drec_copy(out, osz, b);
    return true;
}

static bool drec_ai_url_allowed(const char *url) {
    if (!url || !g_drec_ai_active_base[0]) return false;
    size_t bl = strlen(g_drec_ai_active_base);
    return (strncmp(url, g_drec_ai_active_base, bl) == 0 &&
            (url[bl] == '/' || url[bl] == '\0' || url[bl] == '?'));
}

/* ---- Config Load / Save ---- */

static void drec_cfg_defaults(DrecConfig *c) {
    memset(c, 0, sizeof(*c));
    c->imdb_recs = 0;
    drec_copy(c->preset, sizeof(c->preset), "balanced");
    c->niche_level = 50;
    drec_copy(c->budget_pref, sizeof(c->budget_pref), "any");
    c->min_rating = 6.5;
    c->min_metascore = 0;
    c->ai_enabled = 0;
    c->ai_rerank = 1;
    drec_copy(c->ai_provider, sizeof(c->ai_provider), "opencode-go");
}

static void drec_cfg_load(DrecConfig *c) {
    drec_cfg_defaults(c);
    char path[600];
    drec_cfg_path(path, sizeof(path));
    FILE *f = fopen_nofollow_reg(path);
    if (!f) return;
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "IMDB_RECS=", 10) == 0) c->imdb_recs = atoi(line + 10) ? 1 : 0;
        else if (strncmp(line, "PRESET=", 7) == 0) drec_copy(c->preset, sizeof(c->preset), line + 7);
        else if (strncmp(line, "NICHE_LEVEL=", 12) == 0) {
            int v = atoi(line + 12);
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            c->niche_level = v;
        } else if (strncmp(line, "BUDGET_PREF=", 12) == 0) {
            if (strcmp(line + 12, "low") == 0 || strcmp(line + 12, "ultralow") == 0 || strcmp(line + 12, "any") == 0)
                drec_copy(c->budget_pref, sizeof(c->budget_pref), line + 12);
        } else if (strncmp(line, "MIN_RATING=", 11) == 0) {
            double r = strtod(line + 11, NULL);
            if (r >= 5.0 && r <= 8.5) c->min_rating = r;
        } else if (strncmp(line, "MIN_METASCORE=", 14) == 0) {
            int m = atoi(line + 14);
            if (m < 0) m = 0;
            if (m > 85) m = 85;
            c->min_metascore = m;
        } else if (strncmp(line, "PIN_INTERESTS=", 14) == 0) drec_sanitize_line(line + 14, c->pin_interests, sizeof(c->pin_interests));
        else if (strncmp(line, "BLOCK_INTERESTS=", 16) == 0) drec_sanitize_line(line + 16, c->block_interests, sizeof(c->block_interests));
        else if (strncmp(line, "PIN_DIRECTORS=", 14) == 0) drec_sanitize_line(line + 14, c->pin_directors, sizeof(c->pin_directors));
        else if (strncmp(line, "BLOCK_DIRECTORS=", 16) == 0) drec_sanitize_line(line + 16, c->block_directors, sizeof(c->block_directors));
        else if (strncmp(line, "TASTE_NOTES=", 12) == 0) drec_sanitize_line(line + 12, c->taste_notes, sizeof(c->taste_notes));
        else if (strncmp(line, "AI_ENABLED=", 11) == 0) c->ai_enabled = atoi(line + 11) ? 1 : 0;
        else if (strncmp(line, "AI_RERANK=", 10) == 0) c->ai_rerank = atoi(line + 10) ? 1 : 0;
        else if (strncmp(line, "AI_PROVIDER=", 12) == 0) {
            if (drec_valid_provider(line + 12)) drec_copy(c->ai_provider, sizeof(c->ai_provider), line + 12);
        } else if (strncmp(line, "AI_BASE_URL=", 12) == 0) drec_sanitize_line(line + 12, c->ai_base_url, sizeof(c->ai_base_url));
        else if (strncmp(line, "AI_API_KEY=", 11) == 0) drec_copy(c->ai_api_key, sizeof(c->ai_api_key), line + 11);
        else if (strncmp(line, "AI_MODEL=", 9) == 0) drec_sanitize_line(line + 9, c->ai_model, sizeof(c->ai_model));
    }
    secure_zero(line, sizeof(line));
    fclose(f);
}

static bool drec_cfg_save(const DrecConfig *c) {
    char dir[544], path[600];
    drec_cfg_dir(dir, sizeof(dir));
    drec_cfg_path(path, sizeof(path));
    char buf[4096];
    int bl = snprintf(buf, sizeof(buf),
        "IMDB_RECS=%d\n"
        "PRESET=%.19s\n"
        "NICHE_LEVEL=%d\n"
        "BUDGET_PREF=%.15s\n"
        "MIN_RATING=%.1f\n"
        "MIN_METASCORE=%d\n"
        "PIN_INTERESTS=%.511s\n"
        "BLOCK_INTERESTS=%.511s\n"
        "PIN_DIRECTORS=%.511s\n"
        "BLOCK_DIRECTORS=%.511s\n"
        "TASTE_NOTES=%.511s\n"
        "AI_ENABLED=%d\n"
        "AI_RERANK=%d\n"
        "AI_PROVIDER=%.23s\n"
        "AI_BASE_URL=%.255s\n"
        "AI_API_KEY=%.255s\n"
        "AI_MODEL=%.127s\n",
        c->imdb_recs ? 1 : 0,
        c->preset,
        c->niche_level,
        c->budget_pref,
        c->min_rating,
        c->min_metascore,
        c->pin_interests,
        c->block_interests,
        c->pin_directors,
        c->block_directors,
        c->taste_notes,
        c->ai_enabled ? 1 : 0,
        c->ai_rerank ? 1 : 0,
        c->ai_provider,
        c->ai_base_url,
        c->ai_api_key,
        c->ai_model);
    bool ok = false;
    if (bl > 0 && (size_t)bl < sizeof(buf)) {
        ok = drec_write_atomic_0600(dir, path, buf, (size_t)bl, true);
    }
    secure_zero(buf, sizeof(buf));
    return ok;
}

static bool drec_ai_is_ready(const DrecConfig *c) {
    if (!drec_valid_provider(c->ai_provider) || !c->ai_model[0]) return false;
    if (strcmp(c->ai_provider, "custom") == 0) {
        const char *ov = getenv("KORRA_AI_API_URL");
        bool test_ov = (ov && (strncmp(ov, "http://127.0.0.1:", 17) == 0 || strncmp(ov, "http://localhost:", 17) == 0));
        return test_ov || drec_valid_custom_url(c->ai_base_url);
    }
    if (strcmp(c->ai_provider, "opencode-zen") == 0) return true;
    return c->ai_api_key[0] != '\0';
}

static bool drec_cfg_is_configured(const DrecConfig *c, const char *imdb_id, bool *imdb_can_out, bool *ai_ready_out) {
    bool ic = (imdb_id && imdb_id[0] == 'u' && imdb_id[1] == 'r');
    bool ar = drec_ai_is_ready(c);
    if (imdb_can_out) *imdb_can_out = ic;
    if (ai_ready_out) *ai_ready_out = ar;
    return (c->imdb_recs && ic) || (c->ai_enabled && ar);
}

/* ---- Sorted Sets ---- */

static int drec_cmp_tt(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static bool drec_ttset_add(DrecTtSet *s, const char *tt) {
    if (!imdb_wl_valid_tt(tt)) return false;
    if (s->count >= s->cap) {
        int nc = s->cap ? s->cap * 2 : 512;
        if (nc > 8192) return false;
        char (*nb)[20] = realloc(s->ids, (size_t)nc * sizeof(*nb));
        if (!nb) return false;
        s->ids = nb;
        s->cap = nc;
    }
    drec_copy(s->ids[s->count], sizeof(s->ids[0]), tt);
    s->count++;
    return true;
}

static void drec_ttset_sort(DrecTtSet *s) {
    if (s->count > 1) {
        qsort(s->ids, (size_t)s->count, sizeof(s->ids[0]), drec_cmp_tt);
        int w = 1;
        for (int i = 1; i < s->count; i++) {
            if (strcmp(s->ids[i], s->ids[w - 1]) != 0) {
                if (w != i) memcpy(s->ids[w], s->ids[i], sizeof(s->ids[0]));
                w++;
            }
        }
        s->count = w;
    }
}

static bool drec_ttset_has(const DrecTtSet *s, const char *tt) {
    if (!s || !s->count || !tt || !tt[0]) return false;
    return bsearch(tt, s->ids, (size_t)s->count, sizeof(s->ids[0]), drec_cmp_tt) != NULL;
}

static void drec_ttset_free(DrecTtSet *s) {
    free(s->ids);
    s->ids = NULL;
    s->count = 0;
    s->cap = 0;
}

static int drec_cmp_did(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void drec_dis_load(DrecDismissed *d) {
    memset(d, 0, sizeof(*d));
    char path[600];
    drec_dismissed_path(path, sizeof(path));
    FILE *f = fopen_nofollow_reg(path);
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f) && d->count < DREC_MAX_DISMISSED) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = '\0';
        if (!imdb_wl_valid_tt(line)) continue;
        if (d->count >= d->cap) {
            int nc = d->cap ? d->cap * 2 : 64;
            if (nc > DREC_MAX_DISMISSED) nc = DREC_MAX_DISMISSED;
            char (*nb)[28] = realloc(d->ids, (size_t)nc * sizeof(*nb));
            if (!nb) break;
            d->ids = nb;
            d->cap = nc;
        }
        drec_copy(d->ids[d->count], sizeof(d->ids[0]), line);
        d->count++;
    }
    fclose(f);
    if (d->count > 1) {
        qsort(d->ids, (size_t)d->count, sizeof(d->ids[0]), drec_cmp_did);
        int w = 1;
        for (int i = 1; i < d->count; i++) {
            if (strcmp(d->ids[i], d->ids[w - 1]) != 0) {
                if (w != i) memcpy(d->ids[w], d->ids[i], sizeof(d->ids[0]));
                w++;
            }
        }
        d->count = w;
    }
}

static bool drec_dis_has(const DrecDismissed *d, const char *id) {
    if (!d || !d->count || !id || !id[0]) return false;
    return bsearch(id, d->ids, (size_t)d->count, sizeof(d->ids[0]), drec_cmp_did) != NULL;
}

static bool drec_dis_add_save(DrecDismissed *d, const char *id) {
    if (!imdb_wl_valid_tt(id)) return false;
    if (!drec_dis_has(d, id)) {
        if (d->count >= DREC_MAX_DISMISSED) {
            memmove(d->ids[0], d->ids[1], (size_t)(d->count - 1) * sizeof(d->ids[0]));
            d->count--;
        } else if (d->count >= d->cap) {
            int nc = d->cap ? d->cap * 2 : 64;
            if (nc > DREC_MAX_DISMISSED) nc = DREC_MAX_DISMISSED;
            char (*nb)[28] = realloc(d->ids, (size_t)nc * sizeof(*nb));
            if (!nb) return false;
            d->ids = nb;
            d->cap = nc;
        }
        drec_copy(d->ids[d->count], sizeof(d->ids[0]), id);
        d->count++;
        qsort(d->ids, (size_t)d->count, sizeof(d->ids[0]), drec_cmp_did);
    }
    char dir[544], path[600];
    drec_cache_dir(dir, sizeof(dir));
    drec_dismissed_path(path, sizeof(path));
    size_t cap = (size_t)d->count * 30 + 1;
    char *buf = malloc(cap);
    if (!buf) return false;
    size_t pos = 0;
    for (int i = 0; i < d->count; i++) {
        size_t l = strlen(d->ids[i]);
        memcpy(buf + pos, d->ids[i], l);
        pos += l;
        buf[pos++] = '\n';
    }
    buf[pos] = '\0';
    bool ok = drec_write_atomic_0600(dir, path, buf, pos, false);
    free(buf);
    return ok;
}

static void drec_dis_free(DrecDismissed *d) {
    free(d->ids);
    d->ids = NULL;
    d->count = 0;
    d->cap = 0;
}

/* ---- Watchlist & ~/Videos Scanners ---- */

static void drec_load_watchlist_ids(DrecTtSet *wl) {
    memset(wl, 0, sizeof(*wl));
    char path[600];
    imdb_wl_cache_path(path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 4 || st.st_size > IMDB_WL_CACHE_MAX) return;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char *buf = malloc((size_t)st.st_size + 1);
    if (!buf) { close(fd); return; }
    ssize_t nr = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (nr > 0) {
        buf[nr] = '\0';
        const char *end = buf + nr;
        const char *ie = NULL;
        const char *items = srec_j_find_val(buf, end, "items", &ie);
        if (items && *items == '[') {
            const char *it_e = NULL;
            for (const char *it = vj_arr_first(items, ie, &it_e); it; it = vj_arr_next(it_e, ie, &it_e)) {
                char tt[20] = "";
                if (srec_j_str(it, it_e, "id", tt, sizeof(tt))) (void)drec_ttset_add(wl, tt);
            }
        }
        drec_ttset_sort(wl);
    }
    free(buf);
}

static int drec_norm_vid_text(const char *src, bool strip_ext, char *out, size_t osz, int *year_out) {
    if (osz < 4) return 0;
    out[0] = ' ';
    size_t w = 1;
    char tmp[256];
    drec_copy(tmp, sizeof(tmp), src);
    if (strip_ext) {
        char *dot = strrchr(tmp, '.');
        if (dot && dot != tmp && strlen(dot) <= 5) {
            if (strcasecmp(dot, ".mkv") == 0 || strcasecmp(dot, ".mp4") == 0 ||
                strcasecmp(dot, ".avi") == 0 || strcasecmp(dot, ".mov") == 0 ||
                strcasecmp(dot, ".webm") == 0 || strcasecmp(dot, ".m4v") == 0 ||
                strcasecmp(dot, ".ts") == 0 || strcasecmp(dot, ".wmv") == 0 ||
                strcasecmp(dot, ".iso") == 0) {
                *dot = '\0';
            }
        }
    }
    bool prev_sp = true;
    int yr = 0;
    for (const char *p = tmp; *p && w + 2 < osz; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[w++] = (char)c;
            prev_sp = false;
        } else if (c >= 'A' && c <= 'Z') {
            out[w++] = (char)(c + 32);
            prev_sp = false;
        } else if (c >= 0x80) {
            out[w++] = (char)c;
            prev_sp = false;
        } else if (!prev_sp) {
            out[w++] = ' ';
            prev_sp = true;
        }
    }
    if (w > 1 && out[w - 1] != ' ') out[w++] = ' ';
    out[w] = '\0';
    for (const char *p = out + 1; *p; p++) {
        if (p[-1] == ' ' && isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && p[4] == ' ') {
            int y = (p[0] - '0') * 1000 + (p[1] - '0') * 100 + (p[2] - '0') * 10 + (p[3] - '0');
            if (y >= 1920 && y <= 2039) { yr = y; break; }
        }
    }
    if (year_out) *year_out = yr;
    return (int)w;
}

static void drec_scan_videos_dir(const char *dir_path, int depth, DrecVidEntry **arr, int *cnt, int *cap) {
    if (depth > 4 || *cnt >= DREC_MAX_VID_ENTRIES) return;
    DIR *dp = opendir(dir_path);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL && *cnt < DREC_MAX_VID_ENTRIES) {
        if (de->d_name[0] == '.') continue;
        char full[1024];
        int fn = snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        bool is_dir = S_ISDIR(st.st_mode);
        bool is_vid = false;
        if (!is_dir && S_ISREG(st.st_mode)) {
            const char *dot = strrchr(de->d_name, '.');
            if (dot && (strcasecmp(dot, ".mkv") == 0 || strcasecmp(dot, ".mp4") == 0 ||
                        strcasecmp(dot, ".avi") == 0 || strcasecmp(dot, ".mov") == 0 ||
                        strcasecmp(dot, ".webm") == 0 || strcasecmp(dot, ".m4v") == 0 ||
                        strcasecmp(dot, ".ts") == 0 || strcasecmp(dot, ".wmv") == 0 ||
                        strcasecmp(dot, ".iso") == 0)) is_vid = true;
        }
        if (is_dir || is_vid) {
            if (*cnt >= *cap) {
                int nc = *cap ? *cap * 2 : 128;
                if (nc > DREC_MAX_VID_ENTRIES) nc = DREC_MAX_VID_ENTRIES;
                DrecVidEntry *nb = realloc(*arr, (size_t)nc * sizeof(*nb));
                if (!nb) break;
                *arr = nb;
                *cap = nc;
            }
            DrecVidEntry *e = &(*arr)[*cnt];
            e->is_stem = is_vid;
            int nlen = drec_norm_vid_text(de->d_name, is_vid, e->name, sizeof(e->name), &e->year);
            if (nlen >= 3) (*cnt)++;
            if (is_dir) drec_scan_videos_dir(full, depth + 1, arr, cnt, cap);
        }
    }
    closedir(dp);
}

static bool drec_title_matches_vid(const DrecVidEntry *e, const char *raw_title, int year) {
    if (!raw_title || !raw_title[0]) return false;
    char nt[192];
    int dummy_yr = 0;
    int nlen = drec_norm_vid_text(raw_title, false, nt, sizeof(nt), &dummy_yr);
    int content_len = nlen > 2 ? nlen - 2 : 0;
    if (content_len <= 0) return false;
    if (content_len < 4) {
        if (year > 0 && e->year > 0 && abs(e->year - year) <= 1 && strstr(e->name, nt) != NULL) return true;
        return e->is_stem && strcmp(e->name, nt) == 0;
    }
    if (strstr(e->name, nt) == NULL) return false;
    if (year > 0 && e->year > 0) return abs(e->year - year) <= 1;
    if (e->is_stem && strcmp(e->name, nt) == 0) return true;
    return content_len >= 6 && strncmp(e->name, nt, (size_t)nlen) == 0;
}

static bool drec_in_videos(const DrecVidEntry *arr, int cnt, const char *title, const char *orig, int year) {
    for (int i = 0; i < cnt; i++) {
        if (drec_title_matches_vid(&arr[i], title, year)) return true;
        if (orig && orig[0] && drec_title_matches_vid(&arr[i], orig, year)) return true;
    }
    return false;
}

/* ---- Hashing & Rich IMDb Field Parsing ---- */

static uint32_t drec_fnv1a(const char *s) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint32_t)(*p);
        h *= 16777619u;
    }
    return h;
}

static int drec_ht_find(const int *ht, int ht_sz, const DrecItem *arr, const char *tt) {
    uint32_t idx = drec_fnv1a(tt) & (uint32_t)(ht_sz - 1);
    for (int step = 0; step < ht_sz; step++) {
        int slot = ht[idx];
        if (slot < 0) return -1;
        if (strcmp(arr[slot].id, tt) == 0) return slot;
        idx = (idx + 1) & (uint32_t)(ht_sz - 1);
    }
    return -1;
}

static void drec_ht_insert(int *ht, int ht_sz, const char *tt, int slot) {
    uint32_t idx = drec_fnv1a(tt) & (uint32_t)(ht_sz - 1);
    for (int step = 0; step < ht_sz; step++) {
        if (ht[idx] < 0) { ht[idx] = slot; return; }
        idx = (idx + 1) & (uint32_t)(ht_sz - 1);
    }
}

static void drec_stat_add(DrecStat *arr, int *cnt, int max_cnt, int *ht, int ht_sz,
                          const char *id, const char *name, int rating_val) {
    if (!id || !id[0] || !name || !name[0]) return;
    uint32_t idx = drec_fnv1a(id) & (uint32_t)(ht_sz - 1);
    for (int step = 0; step < ht_sz; step++) {
        int slot = ht[idx];
        if (slot < 0) {
            if (*cnt >= max_cnt) return;
            slot = (*cnt)++;
            drec_copy(arr[slot].id, sizeof(arr[slot].id), id);
            drec_copy(arr[slot].name, sizeof(arr[slot].name), name);
            arr[slot].count = 1;
            arr[slot].sum_r = (double)rating_val;
            arr[slot].lift = 0.0;
            ht[idx] = slot;
            return;
        }
        if (strcmp(arr[slot].id, id) == 0) {
            arr[slot].count++;
            arr[slot].sum_r += (double)rating_val;
            return;
        }
        idx = (idx + 1) & (uint32_t)(ht_sz - 1);
    }
}

static void drec_append_csv(char *dst, size_t dsz, const char *tok, int max_items) {
    if (!tok || !tok[0] || drec_csv_has(dst, tok)) return;
    int cnt = 0;
    if (dst[0]) {
        cnt = 1;
        for (const char *p = dst; *p; p++) if (*p == ',') cnt++;
    }
    if (cnt >= max_items) return;
    size_t cur = strlen(dst);
    size_t tl = strlen(tok);
    if (cur == 0) {
        if (tl + 1 < dsz) { memcpy(dst, tok, tl + 1); }
    } else if (cur + 2 + tl + 1 < dsz) {
        dst[cur++] = ',';
        dst[cur++] = ' ';
        memcpy(dst + cur, tok, tl + 1);
    }
}

static void drec_parse_interests(const char *nd, const char *nde, char *out, size_t osz, int max_n) {
    out[0] = '\0';
    const char *ie = NULL, *io = srec_j_find_val(nd, nde, "interests", &ie);
    if (!io || *io != '{') return;
    const char *ee = NULL, *edges = srec_j_find_val(io, ie, "edges", &ee);
    if (!edges || *edges != '[') return;
    const char *edge_e = NULL;
    for (const char *edge = vj_arr_first(edges, ee, &edge_e); edge; edge = vj_arr_next(edge_e, ee, &edge_e)) {
        const char *ne = NULL, *n = srec_j_find_val(edge, edge_e, "node", &ne);
        if (!n || *n != '{') continue;
        const char *pe = NULL, *pt = srec_j_find_val(n, ne, "primaryText", &pe);
        char txt[64] = "";
        if (pt && *pt == '{' && srec_j_str(pt, pe, "text", txt, sizeof(txt)) && txt[0]) {
            drec_append_csv(out, osz, txt, max_n);
        }
    }
}

static void drec_parse_keywords(const char *nd, const char *nde, char *out, size_t osz, int max_n) {
    out[0] = '\0';
    const char *ke = NULL, *ko = srec_j_find_val(nd, nde, "keywords", &ke);
    if (!ko || *ko != '{') return;
    const char *ee = NULL, *edges = srec_j_find_val(ko, ke, "edges", &ee);
    if (!edges || *edges != '[') return;
    const char *edge_e = NULL;
    for (const char *edge = vj_arr_first(edges, ee, &edge_e); edge; edge = vj_arr_next(edge_e, ee, &edge_e)) {
        const char *ne = NULL, *n = srec_j_find_val(edge, edge_e, "node", &ne);
        char txt[64] = "";
        if (n && *n == '{' && srec_j_str(n, ne, "text", txt, sizeof(txt)) && txt[0]) {
            drec_append_csv(out, osz, txt, max_n);
        }
    }
}

static void drec_parse_director(const char *nd, const char *nde, char *name_out, size_t nsz, char *id_out, size_t isz) {
    if (nsz) name_out[0] = '\0';
    if (isz) id_out[0] = '\0';
    const char *pe = NULL, *pc = srec_j_find_val(nd, nde, "principalCredits", &pe);
    if (!pc || *pc != '[') return;
    const char *g_e = NULL;
    const char *grp = vj_arr_first(pc, pe, &g_e);
    if (!grp || *grp != '{') return;
    const char *ce = NULL, *cr = srec_j_find_val(grp, g_e, "credits", &ce);
    if (!cr || *cr != '[') return;
    const char *c_e = NULL;
    const char *c0 = vj_arr_first(cr, ce, &c_e);
    if (!c0 || *c0 != '{') return;
    const char *ne = NULL, *nm = srec_j_find_val(c0, c_e, "name", &ne);
    if (!nm || *nm != '{') return;
    if (isz) (void)srec_j_str(nm, ne, "id", id_out, isz);
    if (nsz) {
        const char *te = NULL, *nt = srec_j_find_val(nm, ne, "nameText", &te);
        if (nt && *nt == '{') (void)srec_j_str(nt, te, "text", name_out, nsz);
    }
}

static bool drec_fill_rich_title(DrecItem *c, const char *nd, const char *nde) {
    char cid[20] = "", ttype[40] = "";
    if (!srec_j_str(nd, nde, "id", cid, sizeof(cid)) || !imdb_wl_valid_tt(cid)) return false;
    const char *tpe = NULL, *tpo = srec_j_find_val(nd, nde, "titleType", &tpe);
    if (tpo && *tpo == '{') (void)srec_j_str(tpo, tpe, "id", ttype, sizeof(ttype));
    bool is_mov = (strcmp(ttype, "movie") == 0);
    bool is_ser = (strcmp(ttype, "tvSeries") == 0 || strcmp(ttype, "tvMiniSeries") == 0);
    if (!is_mov && !is_ser) return false;

    memset(c, 0, sizeof(*c));
    drec_copy(c->id, sizeof(c->id), cid);
    drec_copy(c->kind, sizeof(c->kind), is_ser ? "series" : "movie");

    const char *tte = NULL, *tto = srec_j_find_val(nd, nde, "titleText", &tte);
    if (tto && *tto == '{') (void)srec_j_str(tto, tte, "text", c->title, sizeof(c->title));
    if (!c->title[0]) return false;

    const char *ote = NULL, *oto = srec_j_find_val(nd, nde, "originalTitleText", &ote);
    if (oto && *oto == '{') {
        (void)srec_j_str(oto, ote, "text", c->orig, sizeof(c->orig));
        if (c->orig[0] && strcasecmp(c->orig, c->title) == 0) c->orig[0] = '\0';
    }
    const char *ye = NULL, *yo = srec_j_find_val(nd, nde, "releaseYear", &ye);
    if (yo && *yo == '{') { double d = 0; if (srec_j_num(yo, ye, "year", &d) && d > 1800 && d < 2200) c->year = (int)d; }
    const char *rte = NULL, *rto = srec_j_find_val(nd, nde, "runtime", &rte);
    if (rto && *rto == '{') { double d = 0; if (srec_j_num(rto, rte, "seconds", &d) && d > 0) c->runtime = (int)d; }
    const char *rae = NULL, *rao = srec_j_find_val(nd, nde, "ratingsSummary", &rae);
    if (rao && *rao == '{') {
        double d = 0;
        if (srec_j_num(rao, rae, "aggregateRating", &d)) c->rating = d;
        if (srec_j_num(rao, rae, "voteCount", &d)) c->votes = (int)d;
    }
    const char *mce = NULL, *mco = srec_j_find_val(nd, nde, "metacritic", &mce);
    if (mco && *mco == '{') {
        const char *mse = NULL, *mso = srec_j_find_val(mco, mce, "metascore", &mse);
        if (mso && *mso == '{') {
            double d = 0;
            if (srec_j_num(mso, mse, "score", &d) && d > 0 && d <= 100) c->metascore = (int)d;
        }
    }
    const char *pbe = NULL, *pbo = srec_j_find_val(nd, nde, "productionBudget", &pbe);
    if (pbo && *pbo == '{') {
        const char *bge = NULL, *bgo = srec_j_find_val(pbo, pbe, "budget", &bge);
        if (bgo && *bgo == '{') {
            double d = 0;
            if (srec_j_num(bgo, bge, "amount", &d) && d > 0) c->budget = (long long)d;
        }
    }
    drec_parse_interests(nd, nde, c->interests, sizeof(c->interests), 8);
    drec_parse_keywords(nd, nde, c->keywords, sizeof(c->keywords), 6);
    drec_parse_director(nd, nde, c->director, sizeof(c->director), NULL, 0);
    return true;
}

static bool drec_item_blocked(const DrecItem *c, const DrecConfig *cfg) {
    if (cfg->block_interests[0] && drec_list_intersects_csv(c->interests, cfg->block_interests)) return true;
    if (cfg->block_interests[0] && drec_list_intersects_csv(c->keywords, cfg->block_interests)) return true;
    if (cfg->block_directors[0] && c->director[0] && drec_csv_has(cfg->block_directors, c->director)) return true;
    return false;
}

static int drec_min_votes_for_niche(int niche_level, bool is_series) {
    if (niche_level >= 75) return 500;
    if (is_series) return (niche_level >= 70) ? 800 : 1200;
    if (niche_level >= 70) return 1200;
    if (niche_level >= 35) return 2000;
    return 15000;
}

static bool drec_passes_quality(const DrecItem *c, const DrecConfig *cfg, bool allow_meta_grace) {
    bool is_ser = (strcmp(c->kind, "series") == 0);
    if (!is_ser && c->runtime > 0 && c->runtime < 2700) return false;
    double floor_r = cfg->min_rating;
    if (allow_meta_grace && c->metascore >= 70) floor_r -= 0.2;
    if (c->rating < floor_r) return false;
    if (c->votes < drec_min_votes_for_niche(cfg->niche_level, is_ser)) return false;
    if (cfg->min_metascore > 0 && c->metascore > 0 && c->metascore < cfg->min_metascore) return false;
    return true;
}

static int drec_cmp_stat_desc(const void *a, const void *b) {
    const DrecStat *x = (const DrecStat *)a, *y = (const DrecStat *)b;
    if (x->lift > y->lift + 1e-6) return -1;
    if (x->lift < y->lift - 1e-6) return 1;
    return y->count - x->count;
}

static int drec_cmp_stat_asc(const void *a, const void *b) {
    const DrecStat *x = (const DrecStat *)a, *y = (const DrecStat *)b;
    if (x->lift < y->lift - 1e-6) return -1;
    if (x->lift > y->lift + 1e-6) return 1;
    return y->count - x->count;
}

static double drec_stat_lift_for_name(const DrecStat *arr, int cnt, const char *name) {
    if (!arr || !cnt || !name || !name[0]) return 0.0;
    for (int i = 0; i < cnt; i++) {
        if (strcasecmp(arr[i].name, name) == 0) return arr[i].lift;
    }
    return 0.0;
}

static double drec_compute_taste_lift(const DrecItem *c, const DrecConfig *cfg,
                                      const DrecStat *prof_int, int n_pi,
                                      const DrecStat *prof_dir, int n_pd) {
    double lift = 0.0;
    const char *p = c->interests;
    char tok[96];
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        size_t w = 0;
        while (*p && *p != ',' && w + 1 < sizeof(tok)) tok[w++] = *p++;
        while (*p && *p != ',') p++;
        while (w > 0 && (tok[w - 1] == ' ' || tok[w - 1] == '\t')) w--;
        tok[w] = '\0';
        if (tok[0]) lift += drec_stat_lift_for_name(prof_int, n_pi, tok);
    }
    if (lift > 3.0) lift = 3.0;
    if (lift < -2.0) lift = -2.0;

    if (c->director[0]) {
        lift += drec_stat_lift_for_name(prof_dir, n_pd, c->director);
        if (cfg->pin_directors[0] && drec_csv_has(cfg->pin_directors, c->director)) lift += 1.5;
    }
    if (cfg->pin_interests[0]) {
        int hits = drec_count_csv_hits(c->interests, cfg->pin_interests) +
                   drec_count_csv_hits(c->keywords, cfg->pin_interests);
        if (hits > 3) hits = 3;
        lift += 1.5 * (double)hits;
    }
    return lift;
}

/* ---- AI Provider Client (OpenAI-compat + Anthropic) ---- */

static void drec_strip_json_fences(const char *raw, const char **start_out, const char **end_out) {
    size_t len = strlen(raw);
    const char *s = raw;
    const char *e = raw + len;
    while (s < e && isspace((unsigned char)*s)) s++;
    while (e > s && isspace((unsigned char)e[-1])) e--;
    const char *lb = memchr(s, '{', (size_t)(e - s));
    const char *rb = NULL;
    if (lb) {
        for (const char *p = e; p > lb; p--) {
            if (p[-1] == '}') { rb = p; break; }
        }
    }
    if (lb && rb && rb > lb) {
        *start_out = lb;
        *end_out = rb;
    } else {
        *start_out = s;
        *end_out = e;
    }
}

static void drec_ai_headers(const DrecConfig *cfg, const char *base, char *out, size_t osz) {
    bool is_anth = (strcmp(cfg->ai_provider, "anthropic") == 0);
    bool is_oc = (strcmp(cfg->ai_provider, "opencode-go") == 0 ||
                  strcmp(cfg->ai_provider, "opencode-zen") == 0 ||
                  strstr(base, "opencode.ai") != NULL);
    bool is_or = (strcmp(cfg->ai_provider, "openrouter") == 0);
    size_t w = 0;
    w += (size_t)snprintf(out + w, osz - w, "Content-Type: application/json\r\nUser-Agent: KorraOS/1.10\r\n");
    if (is_anth) {
        w += (size_t)snprintf(out + w, osz - w, "x-api-key: %.255s\r\nanthropic-version: 2023-06-01\r\n", cfg->ai_api_key);
    } else if (cfg->ai_api_key[0]) {
        w += (size_t)snprintf(out + w, osz - w, "Authorization: Bearer %.255s\r\n", cfg->ai_api_key);
    } else if (strcmp(cfg->ai_provider, "opencode-zen") == 0) {
        w += (size_t)snprintf(out + w, osz - w, "Authorization: Bearer public\r\n");
    }
    if (is_oc && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "x-opencode-session: korraos-debrid-recs\r\n");
    }
    if (is_or && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "HTTP-Referer: https://korraos.local\r\nX-Title: KorraOS\r\n");
    }
}

static bool drec_ai_chat(const DrecConfig *cfg, const char *sys_prompt, const char *user_prompt,
                         int max_tokens, char *out_text, size_t out_cap, char *err_out, size_t esz) {
    if (out_cap) out_text[0] = '\0';
    if (esz) err_out[0] = '\0';
    char base[280];
    bool allow_lan = false;
    if (!drec_ai_resolve_base(cfg, base, sizeof(base), &allow_lan)) {
        snprintf(err_out, esz, "ai_invalid_url");
        return false;
    }
    bool is_anth = (strcmp(cfg->ai_provider, "anthropic") == 0);
    char url[340];
    snprintf(url, sizeof(url), "%s%s", base, is_anth ? "/messages" : "/chat/completions");

    size_t sl = strlen(sys_prompt), ul = strlen(user_prompt);
    char *esys = malloc(sl * 2 + 16);
    char *eusr = malloc(ul * 2 + 16);
    char emod[280];
    size_t bcap = sl * 2 + ul * 2 + 1024;
    char *body = malloc(bcap);
    if (!esys || !eusr || !body) {
        free(esys); free(eusr); free(body);
        snprintf(err_out, esz, "oom");
        return false;
    }
    json_escape(sys_prompt, esys, sl * 2 + 16);
    json_escape(user_prompt, eusr, ul * 2 + 16);
    json_escape(cfg->ai_model, emod, sizeof(emod));

    int bn;
    if (is_anth) {
        bn = snprintf(body, bcap,
            "{\"model\":\"%s\",\"max_tokens\":%d,\"system\":\"%s\","
            "\"messages\":[{\"role\":\"user\",\"content\":\"%s\"}]}",
            emod, max_tokens, esys, eusr);
    } else {
        bool is_oc = (strcmp(cfg->ai_provider, "opencode-go") == 0 ||
                      strcmp(cfg->ai_provider, "opencode-zen") == 0 ||
                      strstr(base, "opencode.ai") != NULL);
        bn = snprintf(body, bcap,
            "{\"model\":\"%s\",\"temperature\":0.4,\"max_tokens\":%d,%s"
            "\"messages\":[{\"role\":\"system\",\"content\":\"%s\"},{\"role\":\"user\",\"content\":\"%s\"}]}",
            emod, max_tokens,
            is_oc ? "\"reasoning_effort\":\"low\"," : "",
            esys, eusr);
    }
    free(esys);
    free(eusr);
    if (bn <= 0 || (size_t)bn >= bcap) {
        free(body);
        snprintf(err_out, esz, "ai_prompt_too_large");
        return false;
    }

    char hdr[1024];
    drec_ai_headers(cfg, base, hdr, sizeof(hdr));
    drec_copy(g_drec_ai_active_base, sizeof(g_drec_ai_active_base), base);
    size_t rlen = 0;
    int code = 0;
    char req_err[128] = "";
    uint8_t *resp = korra_http_req_ex("POST", url, hdr, (const uint8_t *)body, (size_t)bn,
                                      DREC_AI_MAX_RESP, &rlen, &code, NULL, 0, true,
                                      drec_ai_url_allowed, DREC_AI_TIMEOUT_S, allow_lan,
                                      req_err, sizeof(req_err));
    g_drec_ai_active_base[0] = '\0';
    secure_zero(hdr, sizeof(hdr));
    free(body);

    if (!resp) {
        snprintf(err_out, esz, "%s", req_err[0] ? req_err : "ai_fetch_failed");
        return false;
    }
    if (code < 200 || code >= 300) {
        free(resp);
        snprintf(err_out, esz, "ai_http_%d", code);
        return false;
    }

    const char *rs = (const char *)resp, *rend = rs + rlen;
    bool ok = false;
    if (is_anth) {
        const char *ce = NULL, *carr = srec_j_find_val(rs, rend, "content", &ce);
        if (carr && *carr == '[') {
            const char *it_e = NULL;
            for (const char *it = vj_arr_first(carr, ce, &it_e); it; it = vj_arr_next(it_e, ce, &it_e)) {
                char tp[24] = "";
                if (srec_j_str(it, it_e, "type", tp, sizeof(tp)) && strcmp(tp, "text") == 0) {
                    if (srec_j_str(it, it_e, "text", out_text, out_cap) && out_text[0]) { ok = true; break; }
                }
            }
        }
    } else {
        const char *ce = NULL, *ch = srec_j_find_val(rs, rend, "choices", &ce);
        if (ch && *ch == '[') {
            const char *c0_e = NULL;
            const char *c0 = vj_arr_first(ch, ce, &c0_e);
            if (c0 && *c0 == '{') {
                const char *me = NULL, *msg = srec_j_find_val(c0, c0_e, "message", &me);
                if (msg && *msg == '{') {
                    if (srec_j_str(msg, me, "content", out_text, out_cap) && out_text[0]) ok = true;
                }
            }
        }
    }
    free(resp);
    if (!ok) {
        snprintf(err_out, esz, "ai_empty_response");
        return false;
    }
    return true;
}

static void drec_clean_gql_term(const char *src, char *out, size_t osz) {
    size_t w = 0;
    for (const char *p = src ? src : ""; *p && w + 1 < osz; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\' || c < 32 || c == 127) {
            if (w > 0 && out[w - 1] != ' ') out[w++] = ' ';
        } else {
            out[w++] = (char)c;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
}

static bool drec_norm_cmp_title(const char *a, const char *b) {
    char na[192], nb[192];
    int ya = 0, yb = 0;
    drec_norm_vid_text(a, false, na, sizeof(na), &ya);
    drec_norm_vid_text(b, false, nb, sizeof(nb), &yb);
    return strcmp(na, nb) == 0;
}

/* ---- IMDb Queries: Stage 1 (Ratings + Taste Profile) ---- */

static int drec_find_seed(const DrecSeed *seeds, int cnt, const char *tt) {
    for (int i = 0; i < cnt; i++) {
        if (strcmp(seeds[i].tt, tt) == 0) return i;
    }
    return -1;
}

static int drec_cmp_seed_prio(const void *a, const void *b) {
    const DrecSeed *x = (const DrecSeed *)a, *y = (const DrecSeed *)b;
    if (x->prio != y->prio) return y->prio - x->prio;
    return x->order - y->order;
}

static void drec_select_seeds(DrecSeed *pool, int n_pool, DrecSeed *out, int *n_out, int max_out) {
    *n_out = 0;
    if (!pool || n_pool <= 0 || max_out <= 0) return;
    if (n_pool > 1) qsort(pool, (size_t)n_pool, sizeof(*pool), drec_cmp_seed_prio);
    int i = 0;
    while (i < n_pool && *n_out < max_out) {
        int tier_start = i;
        int tp = pool[i].prio;
        while (i < n_pool && pool[i].prio == tp) i++;
        int tier_len = i - tier_start;
        int rem = max_out - *n_out;
        if (tier_len <= rem) {
            for (int k = 0; k < tier_len; k++) out[(*n_out)++] = pool[tier_start + k];
        } else {
            for (int k = 0; k < rem; k++) {
                int idx = tier_start + (int)(((long long)k * (long long)tier_len) / (long long)rem);
                out[(*n_out)++] = pool[idx];
            }
            break;
        }
    }
}

static void drec_imdb_fetch_ratings_profile(
    const char *imdb_id, const DrecConfig *cfg,
    DrecTtSet *rated_out,
    DrecSeed *mov_hi, int *n_mhi,
    DrecSeed *mov_8, int *n_m8,
    DrecSeed *ser_hi, int *n_shi,
    DrecSeed *neg_mov, int *n_nmov,
    DrecSeed *neg_ser, int *n_nser,
    DrecSeed *favs_out, int *n_favs,
    DrecSeed *low_out, int *n_low,
    DrecStat *prof_int, int *n_pi,
    DrecStat *prof_dir, int *n_pd,
    double *mu_out,
    char *watched_langs, size_t wlsz,
    char *warn_out, size_t wsz)
{
    if (watched_langs && wlsz) watched_langs[0] = '\0';
    const char *ep = imdb_wl_endpoint();
    const char *hdr =
        "Content-Type: application/json\r\n"
        "x-imdb-client-name: imdb-next-desktop\r\n"
        "User-Agent: Mozilla/5.0\r\n";

    static const char q_rat[] =
        "query UserRatingsPage($id: ID!, $first: Int!, $after: String) {"
        " userRatings(userId: $id, first: $first, after: $after, sort: { by: MOST_RECENT, order: DESC }) {"
        "  total pageInfo { hasNextPage endCursor }"
        "  edges { node {"
        "   userRating { value }"
        "   title {"
        "    id titleText { text } releaseYear { year } titleType { id } runtime { seconds }"
        "    interests(first: 8) { edges { node { id primaryText { text } } } }"
        "    principalCredits(filter: { categories: [\\\"director\\\"] }) { credits { name { id nameText { text } } } }"
        "   }"
        "  } }"
        " }"
        "}";

    int *ht_int = malloc(DREC_PROF_INT_HT * sizeof(int));
    int *ht_dir = malloc(DREC_PROF_DIR_HT * sizeof(int));
    DrecSeed *mov_hi_pool = calloc(DREC_POOL_MOV_HI, sizeof(*mov_hi_pool));
    DrecSeed *ser_hi_pool = calloc(DREC_POOL_SER_HI, sizeof(*ser_hi_pool));
    DrecSeed *favs_pool = calloc(DREC_POOL_FAVS, sizeof(*favs_pool));
    if (!ht_int || !ht_dir || !mov_hi_pool || !ser_hi_pool || !favs_pool) {
        free(ht_int); free(ht_dir); free(mov_hi_pool); free(ser_hi_pool); free(favs_pool);
        return;
    }
    for (int i = 0; i < DREC_PROF_INT_HT; i++) ht_int[i] = -1;
    for (int i = 0; i < DREC_PROF_DIR_HT; i++) ht_dir[i] = -1;
    int n_mhi_pool = 0, n_shi_pool = 0, n_favs_pool = 0, seq = 0;

    double sum_all = 0.0;
    int cnt_all = 0;
    char cursor[1024] = "";

    for (int page = 0; page < DREC_RAT_MAX_PAGES && rated_out->count < DREC_MAX_RATED; page++) {
        char req_body[4096];
        int rbn;
        if (page == 0 || !cursor[0]) {
            rbn = snprintf(req_body, sizeof(req_body),
                "{\"operationName\":\"UserRatingsPage\",\"query\":\"%s\",\"variables\":{\"id\":\"%.31s\",\"first\":%d}}",
                q_rat, imdb_id, DREC_RAT_PAGE_SIZE);
        } else {
            char ec[2048];
            json_escape(cursor, ec, sizeof(ec));
            rbn = snprintf(req_body, sizeof(req_body),
                "{\"operationName\":\"UserRatingsPage\",\"query\":\"%s\",\"variables\":{\"id\":\"%.31s\",\"first\":%d,\"after\":\"%s\"}}",
                q_rat, imdb_id, DREC_RAT_PAGE_SIZE, ec);
        }
        if (rbn <= 0 || (size_t)rbn >= sizeof(req_body)) break;

        size_t rlen = 0;
        int code = 0;
        char req_err[128] = "";
        uint8_t *resp = korra_http_req_ex("POST", ep, hdr, (const uint8_t *)req_body, (size_t)rbn,
                                          IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0, true,
                                          imdb_wl_url_allowed, 25, false, req_err, sizeof(req_err));
        if (!resp) {
            if (page == 0 && warn_out && wsz && !warn_out[0])
                snprintf(warn_out, wsz, "%s", req_err[0] ? req_err : "imdb_fetch_failed");
            break;
        }
        if (code != 200) {
            free(resp);
            if (page == 0 && warn_out && wsz && !warn_out[0]) snprintf(warn_out, wsz, "imdb_http_%d", code);
            break;
        }

        const char *rs = (const char *)resp, *rend = rs + rlen;
        const char *de = NULL, *data_v = srec_j_find_val(rs, rend, "data", &de);
        const char *ue = NULL, *ur = (data_v && *data_v == '{') ? srec_j_find_val(data_v, de, "userRatings", &ue) : NULL;
        if (!ur || *ur != '{') {
            free(resp);
            if (page == 0 && warn_out && wsz && !warn_out[0]) snprintf(warn_out, wsz, "imdb_ratings_unavailable");
            break;
        }

        const char *ege = NULL, *edges = srec_j_find_val(ur, ue, "edges", &ege);
        if (edges && *edges == '[') {
            const char *edge_e = NULL;
            for (const char *edge = vj_arr_first(edges, ege, &edge_e); edge; edge = vj_arr_next(edge_e, ege, &edge_e)) {
                const char *nde = NULL, *nd = srec_j_find_val(edge, edge_e, "node", &nde);
                if (!nd || *nd != '{') continue;
                const char *re = NULL, *uro = srec_j_find_val(nd, nde, "userRating", &re);
                const char *te = NULL, *to = srec_j_find_val(nd, nde, "title", &te);
                if (!uro || *uro != '{' || !to || *to != '{') continue;
                double val_d = 0;
                if (!srec_j_num(uro, re, "value", &val_d)) continue;
                int val = (int)(val_d + 0.5);
                if (val < 1 || val > 10) continue;

                char tt[20] = "", title[128] = "", ttype[40] = "";
                if (!srec_j_str(to, te, "id", tt, sizeof(tt)) || !imdb_wl_valid_tt(tt)) continue;
                (void)drec_ttset_add(rated_out, tt);
                sum_all += (double)val;
                cnt_all++;

                const char *tte = NULL, *tto = srec_j_find_val(to, te, "titleText", &tte);
                if (tto && *tto == '{') (void)srec_j_str(tto, tte, "text", title, sizeof(title));
                const char *tpe = NULL, *tpo = srec_j_find_val(to, te, "titleType", &tpe);
                if (tpo && *tpo == '{') (void)srec_j_str(tpo, tpe, "id", ttype, sizeof(ttype));
                int yr = 0, rt = 0;
                const char *ye = NULL, *yo = srec_j_find_val(to, te, "releaseYear", &ye);
                if (yo && *yo == '{') { double d = 0; if (srec_j_num(yo, ye, "year", &d) && d > 1800 && d < 2200) yr = (int)d; }
                const char *rte = NULL, *rto = srec_j_find_val(to, te, "runtime", &rte);
                if (rto && *rto == '{') { double d = 0; if (srec_j_num(rto, rte, "seconds", &d) && d > 0) rt = (int)d; }

                bool is_movie = (strcmp(ttype, "movie") == 0);
                bool is_series = (strcmp(ttype, "tvSeries") == 0 || strcmp(ttype, "tvMiniSeries") == 0);

                /* Accumulate taste profile stats from interests */
                bool is_doc = false;
                char ints_csv[256] = "";
                const char *ie = NULL, *io = srec_j_find_val(to, te, "interests", &ie);
                if (io && *io == '{') {
                    const char *iee = NULL, *ied = srec_j_find_val(io, ie, "edges", &iee);
                    if (ied && *ied == '[') {
                        const char *e2 = NULL;
                        for (const char *it = vj_arr_first(ied, iee, &e2); it; it = vj_arr_next(e2, iee, &e2)) {
                            const char *n2e = NULL, *n2 = srec_j_find_val(it, e2, "node", &n2e);
                            if (!n2 || *n2 != '{') continue;
                            char iid[20] = "", iname[96] = "";
                            (void)srec_j_str(n2, n2e, "id", iid, sizeof(iid));
                            const char *pte = NULL, *pto = srec_j_find_val(n2, n2e, "primaryText", &pte);
                            if (pto && *pto == '{') (void)srec_j_str(pto, pte, "text", iname, sizeof(iname));
                            if (strcasecmp(iname, "Documentary") == 0) is_doc = true;
                            if (iname[0]) {
                                drec_append_csv(ints_csv, sizeof(ints_csv), iname, 8);
                                if (val >= 7 && watched_langs && wlsz && drec_is_lang_interest(iname))
                                    drec_append_csv(watched_langs, wlsz, iname, 32);
                                if (drec_valid_in_id(iid) && !drec_is_lang_interest(iname))
                                    drec_stat_add(prof_int, n_pi, DREC_MAX_PROF_INT, ht_int, DREC_PROF_INT_HT, iid, iname, val);
                            }
                        }
                    }
                }
                char dname[96] = "", did[20] = "";
                drec_parse_director(to, te, dname, sizeof(dname), did, sizeof(did));
                if (did[0] && dname[0]) {
                    drec_stat_add(prof_dir, n_pd, DREC_MAX_PROF_DIR, ht_dir, DREC_PROF_DIR_HT, did, dname, val);
                }

                if (!is_movie && !is_series) continue;
                bool pinned_hit = (cfg->pin_directors[0] && dname[0] && drec_csv_has(cfg->pin_directors, dname)) ||
                                  (cfg->pin_interests[0] && drec_list_intersects_csv(ints_csv, cfg->pin_interests));
                int my_order = seq++;

                if (val >= 9 && n_favs_pool < DREC_POOL_FAVS && (!is_doc || pinned_hit)) {
                    DrecSeed *f = &favs_pool[n_favs_pool++];
                    drec_copy(f->tt, sizeof(f->tt), tt);
                    drec_copy(f->title, sizeof(f->title), title);
                    f->year = yr; f->val = val; f->is_series = is_series;
                    f->prio = (val >= 10 ? 40 : 20) + (pinned_hit ? 10 : 0);
                    f->order = my_order;
                } else if (val <= 3 && *n_low < DREC_MAX_LOW) {
                    DrecSeed *l = &low_out[(*n_low)++];
                    drec_copy(l->tt, sizeof(l->tt), tt);
                    drec_copy(l->title, sizeof(l->title), title);
                    l->year = yr; l->val = val; l->is_series = is_series;
                }

                if (is_movie && is_doc && !pinned_hit && !drec_csv_has(cfg->pin_interests, "Documentary")) continue;
                if (is_movie && rt > 0 && rt < 2700) continue;

                if (is_movie && (val >= 9 || (val == 8 && pinned_hit)) && n_mhi_pool < DREC_POOL_MOV_HI) {
                    DrecSeed *s = &mov_hi_pool[n_mhi_pool++];
                    drec_copy(s->tt, sizeof(s->tt), tt);
                    drec_copy(s->title, sizeof(s->title), title);
                    s->year = yr; s->val = val; s->is_series = false;
                    s->prio = (val >= 10 ? 40 : (val == 9 ? 20 : 15)) + (pinned_hit ? 10 : 0);
                    s->order = my_order;
                    drec_copy(s->interests, sizeof(s->interests), ints_csv);
                    drec_copy(s->director, sizeof(s->director), dname);
                } else if (is_movie && val == 8 && !pinned_hit && *n_m8 < DREC_MAX_MOV_SEEDS_8) {
                    DrecSeed *s = &mov_8[(*n_m8)++];
                    drec_copy(s->tt, sizeof(s->tt), tt);
                    drec_copy(s->title, sizeof(s->title), title);
                    s->year = yr; s->val = val; s->is_series = false;
                    s->order = my_order;
                    drec_copy(s->interests, sizeof(s->interests), ints_csv);
                    drec_copy(s->director, sizeof(s->director), dname);
                } else if (is_series && val >= 8 && n_shi_pool < DREC_POOL_SER_HI) {
                    DrecSeed *s = &ser_hi_pool[n_shi_pool++];
                    drec_copy(s->tt, sizeof(s->tt), tt);
                    drec_copy(s->title, sizeof(s->title), title);
                    s->year = yr; s->val = val; s->is_series = true;
                    s->prio = (val >= 10 ? 40 : (val == 9 ? 20 : 10)) + (pinned_hit ? 10 : 0);
                    s->order = my_order;
                    drec_copy(s->interests, sizeof(s->interests), ints_csv);
                    drec_copy(s->director, sizeof(s->director), dname);
                } else if (is_movie && val <= 3 && *n_nmov < DREC_MAX_NEG_MOV) {
                    DrecSeed *s = &neg_mov[(*n_nmov)++];
                    drec_copy(s->tt, sizeof(s->tt), tt);
                    s->val = val; s->is_series = false;
                } else if (is_series && val <= 3 && *n_nser < DREC_MAX_NEG_SER) {
                    DrecSeed *s = &neg_ser[(*n_nser)++];
                    drec_copy(s->tt, sizeof(s->tt), tt);
                    s->val = val; s->is_series = true;
                }
            }
        }

        char hn[16] = "", ncur[1024] = "";
        const char *pie = NULL, *pi = srec_j_find_val(ur, ue, "pageInfo", &pie);
        if (pi && *pi == '{') {
            (void)srec_j_str(pi, pie, "hasNextPage", hn, sizeof(hn));
            (void)srec_j_str(pi, pie, "endCursor", ncur, sizeof(ncur));
        }
        bool has_next = (strcmp(hn, "true") == 0 && ncur[0] != '\0');
        free(resp);
        if (!has_next) break;
        drec_copy(cursor, sizeof(cursor), ncur);
    }

    drec_select_seeds(mov_hi_pool, n_mhi_pool, mov_hi, n_mhi, DREC_MAX_MOV_SEEDS_HI);
    drec_select_seeds(ser_hi_pool, n_shi_pool, ser_hi, n_shi, DREC_MAX_SER_SEEDS);
    drec_select_seeds(favs_pool, n_favs_pool, favs_out, n_favs, DREC_MAX_FAVS);
    free(mov_hi_pool);
    free(ser_hi_pool);
    free(favs_pool);

    free(ht_int);
    free(ht_dir);
    drec_ttset_sort(rated_out);

    double mu = cnt_all > 0 ? (sum_all / (double)cnt_all) : 7.0;
    *mu_out = mu;
    /* Compute empirical-Bayes lift */
    for (int i = 0; i < *n_pi; i++) {
        if (prof_int[i].count >= 3)
            prof_int[i].lift = (prof_int[i].sum_r - (double)prof_int[i].count * mu) / ((double)prof_int[i].count + 5.0);
        else
            prof_int[i].lift = 0.0;
    }
    for (int i = 0; i < *n_pd; i++) {
        if (prof_dir[i].count >= 2)
            prof_dir[i].lift = (prof_dir[i].sum_r - (double)prof_dir[i].count * mu) / ((double)prof_dir[i].count + 2.0);
        else
            prof_dir[i].lift = 0.0;
    }
}

/* ---- Stage 2: IMDb Similar (batched moreLikeThisTitles) ---- */

static int drec_cmp_sim_cand(const void *a, const void *b) {
    const DrecItem *x = (const DrecItem *)a, *y = (const DrecItem *)b;
    if (x->sim_score > y->sim_score + 1e-6) return -1;
    if (x->sim_score < y->sim_score - 1e-6) return 1;
    if (x->rating > y->rating + 1e-6) return -1;
    if (x->rating < y->rating - 1e-6) return 1;
    return strcmp(x->title, y->title);
}

static void drec_imdb_fetch_similar(
    const DrecConfig *cfg, const DrecTtSet *rated, const DrecDismissed *dis,
    const DrecSeed *pos_seeds, int n_pos, const DrecSeed *neg_seeds, int n_neg,
    DrecItem *out_mov, int *n_out_mov, DrecItem *out_ser, int *n_out_ser)
{
    *n_out_mov = 0;
    *n_out_ser = 0;
    if (n_pos <= 0) return;

    int max_all = n_pos + n_neg;
    char (*batch_ids)[20] = calloc((size_t)max_all, sizeof(*batch_ids));
    DrecItem *cand_mov = calloc(DREC_MAX_CANDS, sizeof(*cand_mov));
    DrecItem *cand_ser = calloc(DREC_MAX_CANDS, sizeof(*cand_ser));
    int *ht_mov = malloc(DREC_HASH_SIZE * sizeof(int));
    int *ht_ser = malloc(DREC_HASH_SIZE * sizeof(int));
    if (!batch_ids || !cand_mov || !cand_ser || !ht_mov || !ht_ser) {
        free(batch_ids); free(cand_mov); free(cand_ser); free(ht_mov); free(ht_ser);
        return;
    }
    for (int i = 0; i < DREC_HASH_SIZE; i++) { ht_mov[i] = -1; ht_ser[i] = -1; }

    int n_uniq = 0;
    for (int i = 0; i < n_pos; i++) {
        bool dup = false;
        for (int j = 0; j < n_uniq; j++) if (strcmp(batch_ids[j], pos_seeds[i].tt) == 0) { dup = true; break; }
        if (!dup) drec_copy(batch_ids[n_uniq++], 20, pos_seeds[i].tt);
    }
    for (int i = 0; i < n_neg; i++) {
        bool dup = false;
        for (int j = 0; j < n_uniq; j++) if (strcmp(batch_ids[j], neg_seeds[i].tt) == 0) { dup = true; break; }
        if (!dup) drec_copy(batch_ids[n_uniq++], 20, neg_seeds[i].tt);
    }

    static const char q_mlt[] =
        "query MoreLikeThisBatch($ids: [ID!]!) {"
        " titles(ids: $ids) {"
        "  id"
        "  moreLikeThisTitles(first: 10) {"
        "   edges { node {"
        "    id titleText { text } originalTitleText { text } releaseYear { year }"
        "    titleType { id } runtime { seconds }"
        "    ratingsSummary { aggregateRating voteCount }"
        "    metacritic { metascore { score } }"
        "    productionBudget { budget { amount } }"
        "    interests(first: 8) { edges { node { id primaryText { text } } } }"
        "    keywords(first: 6) { edges { node { text } } }"
        "    principalCredits(filter: { categories: [\\\"director\\\"] }) { credits { name { nameText { text } } } }"
        "   } }"
        "  }"
        " }"
        "}";

    const char *ep = imdb_wl_endpoint();
    const char *hdr =
        "Content-Type: application/json\r\n"
        "x-imdb-client-name: imdb-next-desktop\r\n"
        "User-Agent: Mozilla/5.0\r\n";

    typedef struct { char tt[20]; double pen; } DrecPen;
    DrecPen *pens = NULL;
    int n_pens = 0, cap_pens = 0;
    int n_cmov = 0, n_cser = 0;

    for (int off = 0; off < n_uniq; off += 35) {
        int end_i = off + 35;
        if (end_i > n_uniq) end_i = n_uniq;
        char idlist[1024];
        size_t iw = 0;
        idlist[0] = '\0';
        for (int i = off; i < end_i; i++) {
            int n = snprintf(idlist + iw, sizeof(idlist) - iw, "%s\"%s\"", (i > off ? "," : ""), batch_ids[i]);
            if (n <= 0 || (size_t)n >= sizeof(idlist) - iw) break;
            iw += (size_t)n;
        }
        char req_body[4096];
        int rbn = snprintf(req_body, sizeof(req_body),
            "{\"operationName\":\"MoreLikeThisBatch\",\"query\":\"%s\",\"variables\":{\"ids\":[%s]}}",
            q_mlt, idlist);
        if (rbn <= 0 || (size_t)rbn >= sizeof(req_body)) continue;

        size_t rlen = 0;
        int code = 0;
        char err[64] = "";
        uint8_t *resp = korra_http_req_ex("POST", ep, hdr, (const uint8_t *)req_body, (size_t)rbn,
                                          IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0, true,
                                          imdb_wl_url_allowed, 25, false, err, sizeof(err));
        if (!resp) continue;
        if (code != 200) { free(resp); continue; }

        const char *rs = (const char *)resp, *rend = rs + rlen;
        const char *de = NULL, *data_v = srec_j_find_val(rs, rend, "data", &de);
        const char *te = NULL, *titles = (data_v && *data_v == '{') ? srec_j_find_val(data_v, de, "titles", &te) : NULL;
        if (titles && *titles == '[') {
            const char *ti_e = NULL;
            for (const char *ti = vj_arr_first(titles, te, &ti_e); ti; ti = vj_arr_next(ti_e, te, &ti_e)) {
                if (*ti != '{') continue;
                char sid[20] = "";
                if (!srec_j_str(ti, ti_e, "id", sid, sizeof(sid)) || !imdb_wl_valid_tt(sid)) continue;
                int pidx = drec_find_seed(pos_seeds, n_pos, sid);
                int nidx = (pidx < 0) ? drec_find_seed(neg_seeds, n_neg, sid) : -1;
                if (pidx < 0 && nidx < 0) continue;

                const char *me = NULL, *mlt = srec_j_find_val(ti, ti_e, "moreLikeThisTitles", &me);
                const char *ege = NULL, *edges = (mlt && *mlt == '{') ? srec_j_find_val(mlt, me, "edges", &ege) : NULL;
                if (!edges || *edges != '[') continue;

                int pos_idx = 0;
                const char *edge_e = NULL;
                for (const char *edge = vj_arr_first(edges, ege, &edge_e); edge; edge = vj_arr_next(edge_e, ege, &edge_e), pos_idx++) {
                    const char *nde = NULL, *nd = srec_j_find_val(edge, edge_e, "node", &nde);
                    if (!nd || *nd != '{') continue;
                    char cid[20] = "";
                    if (!srec_j_str(nd, nde, "id", cid, sizeof(cid)) || !imdb_wl_valid_tt(cid)) continue;
                    if (drec_ttset_has(rated, cid) || drec_dis_has(dis, cid)) continue;

                    if (nidx >= 0) {
                        int lv = neg_seeds[nidx].val;
                        double pen = (lv == 1) ? 1.5 : ((lv == 2) ? 1.0 : 0.5);
                        if (n_pens >= cap_pens) {
                            int nc = cap_pens ? cap_pens * 2 : 128;
                            if (nc <= 4096) {
                                DrecPen *np = realloc(pens, (size_t)nc * sizeof(*np));
                                if (np) { pens = np; cap_pens = nc; }
                            }
                        }
                        if (n_pens < cap_pens) {
                            drec_copy(pens[n_pens].tt, 20, cid);
                            pens[n_pens].pen = pen;
                            n_pens++;
                        }
                        continue;
                    }

                    DrecItem tmp;
                    if (!drec_fill_rich_title(&tmp, nd, nde)) continue;
                    if (drec_item_blocked(&tmp, cfg)) continue;
                    if (!drec_passes_quality(&tmp, cfg, false)) continue;
                    double coh = drec_sim_coherence_mult(&pos_seeds[pidx], &tmp);
                    if (coh <= 0.0) continue;

                    bool is_ser = (strcmp(tmp.kind, "series") == 0);
                    DrecItem *bucket = is_ser ? cand_ser : cand_mov;
                    int *ht = is_ser ? ht_ser : ht_mov;
                    int *cnt_p = is_ser ? &n_cser : &n_cmov;

                    int slot = drec_ht_find(ht, DREC_HASH_SIZE, bucket, tmp.id);
                    if (slot < 0) {
                        if (*cnt_p >= DREC_MAX_CANDS) continue;
                        slot = (*cnt_p)++;
                        bucket[slot] = tmp;
                        bucket[slot].src_mask = DREC_SRC_SIMILAR;
                        drec_ht_insert(ht, DREC_HASH_SIZE, bucket[slot].id, slot);
                    }
                    int sv = pos_seeds[pidx].val;
                    double w = (sv >= 10) ? 2.5 : ((sv == 9) ? 1.5 : 1.0);
                    double decay = 1.0 - (double)pos_idx * 0.04;
                    if (decay < 0.2) decay = 0.2;
                    bucket[slot].sim_score += w * decay * coh;
                    drec_append_csv(bucket[slot].because, sizeof(bucket[slot].because), pos_seeds[pidx].title, 3);
                }
            }
        }
        free(resp);
    }

    for (int i = 0; i < n_pens; i++) {
        int sm = drec_ht_find(ht_mov, DREC_HASH_SIZE, cand_mov, pens[i].tt);
        if (sm >= 0) cand_mov[sm].sim_score -= pens[i].pen;
        int ss = drec_ht_find(ht_ser, DREC_HASH_SIZE, cand_ser, pens[i].tt);
        if (ss >= 0) cand_ser[ss].sim_score -= pens[i].pen;
    }
    free(pens); free(ht_mov); free(ht_ser); free(batch_ids);

    int wm = 0;
    for (int i = 0; i < n_cmov; i++) if (cand_mov[i].sim_score > 0.0) cand_mov[wm++] = cand_mov[i];
    if (wm > 1) qsort(cand_mov, (size_t)wm, sizeof(*cand_mov), drec_cmp_sim_cand);
    if (wm > DREC_MAX_SIM_MOV) wm = DREC_MAX_SIM_MOV;
    for (int i = 0; i < wm; i++) { cand_mov[i].similar_rank = i + 1; out_mov[i] = cand_mov[i]; }
    *n_out_mov = wm;

    int ws = 0;
    for (int i = 0; i < n_cser; i++) if (cand_ser[i].sim_score > 0.0) cand_ser[ws++] = cand_ser[i];
    if (ws > 1) qsort(cand_ser, (size_t)ws, sizeof(*cand_ser), drec_cmp_sim_cand);
    if (ws > DREC_MAX_SIM_SER) ws = DREC_MAX_SIM_SER;
    for (int i = 0; i < ws; i++) { cand_ser[i].similar_rank = i + 1; out_ser[i] = cand_ser[i]; }
    *n_out_ser = ws;

    free(cand_mov);
    free(cand_ser);
}

/* ---- Stage 3: IMDb Discovery (advancedTitleSearch on top/pinned interests) ---- */

static void drec_imdb_fetch_discovery(
    const DrecConfig *cfg, const DrecTtSet *rated, const DrecDismissed *dis,
    const DrecStat *prof_int, int n_pi,
    const char *watched_langs,
    DrecItem *out_arr, int *out_cnt)
{
    *out_cnt = 0;
    char target_ids[7][20];
    char target_names[7][96];
    int n_targets = 0;

    /* Pass 1: up to 4 pinned interests present anywhere in user's full IMDb stats */
    if (cfg->pin_interests[0]) {
        for (int i = 0; i < n_pi && n_targets < 4; i++) {
            if (!drec_valid_in_id(prof_int[i].id)) continue;
            if (!drec_csv_has(cfg->pin_interests, prof_int[i].name)) continue;
            if (drec_csv_has(cfg->block_interests, prof_int[i].name)) continue;
            bool dup = false;
            for (int j = 0; j < n_targets; j++) if (strcmp(target_ids[j], prof_int[i].id) == 0) { dup = true; break; }
            if (dup) continue;
            drec_copy(target_ids[n_targets], 20, prof_int[i].id);
            drec_copy(target_names[n_targets], 96, prof_int[i].name);
            n_targets++;
        }
    }
    /* Pass 2: fill remaining slots up to 7 with diverse highest-lift non-generic interests (max 1 per family) */
    uint32_t auto_fams = 0u;
    for (int i = 0; i < n_pi && n_targets < 7; i++) {
        if (!drec_valid_in_id(prof_int[i].id) || prof_int[i].lift <= 0.05) continue;
        if (drec_csv_has(cfg->block_interests, prof_int[i].name)) continue;
        if (strcasecmp(prof_int[i].name, "Drama") == 0 ||
            strcasecmp(prof_int[i].name, "Comedy") == 0 ||
            strcasecmp(prof_int[i].name, "Action") == 0 ||
            strcasecmp(prof_int[i].name, "Short") == 0 ||
            drec_is_non_narrative_interest(prof_int[i].name)) continue;
        bool dup = false;
        for (int j = 0; j < n_targets; j++) if (strcmp(target_ids[j], prof_int[i].id) == 0) { dup = true; break; }
        if (dup) continue;
        uint32_t fm = drec_interest_fam_mask(prof_int[i].name);
        if (fm && (auto_fams & fm) != 0u) continue;
        auto_fams |= fm;
        drec_copy(target_ids[n_targets], 20, prof_int[i].id);
        drec_copy(target_names[n_targets], 96, prof_int[i].name);
        n_targets++;
    }
    if (n_targets == 0) return;

    char votes_range[64];
    if (cfg->niche_level >= 70)
        snprintf(votes_range, sizeof(votes_range), "{ min: 1500, max: 90000 }");
    else if (cfg->niche_level >= 35)
        snprintf(votes_range, sizeof(votes_range), "{ min: 2500, max: 300000 }");
    else
        snprintf(votes_range, sizeof(votes_range), "{ min: 25000 }");

    const char *ep = imdb_wl_endpoint();
    const char *hdr =
        "Content-Type: application/json\r\n"
        "x-imdb-client-name: imdb-next-desktop\r\n"
        "User-Agent: Mozilla/5.0\r\n";

    int rank = 0;
    for (int t = 0; t < n_targets && *out_cnt < DREC_MAX_DISC_ITEMS; t++) {
        char req_body[4096];
        int rbn = snprintf(req_body, sizeof(req_body),
            "{\"operationName\":\"DiscoverInterest\",\"query\":\"query DiscoverInterest {"
            " advancedTitleSearch(first: 25, constraints: {"
            "  interestConstraint: { allInterestIds: [\\\"%s\\\"] },"
            "  titleTypeConstraint: { anyTitleTypeIds: [\\\"movie\\\", \\\"tvSeries\\\", \\\"tvMiniSeries\\\"] },"
            "  userRatingsConstraint: { ratingsCountRange: %s, aggregateRatingRange: { min: %.1f } }"
            " }, sort: { sortBy: USER_RATING, sortOrder: DESC }) {"
            "  edges { node { title {"
            "   id titleText { text } originalTitleText { text } releaseYear { year }"
            "   titleType { id } runtime { seconds }"
            "   ratingsSummary { aggregateRating voteCount }"
            "   metacritic { metascore { score } }"
            "   productionBudget { budget { amount } }"
            "   interests(first: 8) { edges { node { id primaryText { text } } } }"
            "   keywords(first: 6) { edges { node { text } } }"
            "   principalCredits(filter: { categories: [\\\"director\\\"] }) { credits { name { nameText { text } } } }"
            "  } } }"
            " }"
            "}\"}",
            target_ids[t], votes_range, cfg->min_rating);
        if (rbn <= 0 || (size_t)rbn >= sizeof(req_body)) continue;

        size_t rlen = 0;
        int code = 0;
        char err[64] = "";
        uint8_t *resp = korra_http_req_ex("POST", ep, hdr, (const uint8_t *)req_body, (size_t)rbn,
                                          IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0, true,
                                          imdb_wl_url_allowed, 25, false, err, sizeof(err));
        if (!resp) continue;
        if (code != 200) { free(resp); continue; }

        const char *rs = (const char *)resp, *rend = rs + rlen;
        const char *de = NULL, *data_v = srec_j_find_val(rs, rend, "data", &de);
        const char *ae = NULL, *adv = (data_v && *data_v == '{') ? srec_j_find_val(data_v, de, "advancedTitleSearch", &ae) : NULL;
        const char *ege = NULL, *edges = (adv && *adv == '{') ? srec_j_find_val(adv, ae, "edges", &ege) : NULL;
        if (edges && *edges == '[') {
            const char *edge_e = NULL;
            for (const char *edge = vj_arr_first(edges, ege, &edge_e); edge && *out_cnt < DREC_MAX_DISC_ITEMS; edge = vj_arr_next(edge_e, ege, &edge_e)) {
                const char *nde = NULL, *nd = srec_j_find_val(edge, edge_e, "node", &nde);
                const char *te = NULL, *to = (nd && *nd == '{') ? srec_j_find_val(nd, nde, "title", &te) : NULL;
                if (!to || *to != '{') continue;
                DrecItem tmp;
                if (!drec_fill_rich_title(&tmp, to, te)) continue;
                if (drec_ttset_has(rated, tmp.id) || drec_dis_has(dis, tmp.id)) continue;
                if (drec_item_blocked(&tmp, cfg)) continue;
                if (!drec_passes_quality(&tmp, cfg, false)) continue;
                if (drec_is_disc_junk_item(&tmp, cfg, watched_langs)) continue;

                bool dup = false;
                for (int j = 0; j < *out_cnt; j++) if (strcmp(out_arr[j].id, tmp.id) == 0) { dup = true; break; }
                if (dup) continue;
                rank++;
                tmp.src_mask = DREC_SRC_DISCOVERY;
                tmp.discovery_rank = rank;
                drec_append_csv(tmp.because, sizeof(tmp.because), target_names[t], 2);
                out_arr[(*out_cnt)++] = tmp;
            }
        }
        free(resp);
    }
}

/* ---- Stage 4: AI Propose + Aliased IMDb Anti-Hallucination Verification ---- */

static void drec_build_taste_prompt(
    const DrecConfig *cfg,
    const DrecSeed *favs, int n_favs,
    const DrecSeed *low, int n_low,
    const DrecStat *liked_i, int n_li,
    const DrecStat *dis_i, int n_di,
    const DrecStat *liked_d, int n_ld,
    char *out, size_t osz)
{
    size_t w = 0;
    const char *niche_desc = (cfg->niche_level >= 70) ? "high (strongly prefer cult/indie/niche 2k-80k votes over mainstream blockbusters)"
                           : (cfg->niche_level <= 30) ? "low (popular/mainstream titles welcome)"
                                                      : "balanced (mix of acclaimed & lesser-known titles)";
    w += (size_t)snprintf(out + w, osz - w,
        "USER PREFERENCES:\n"
        "- Niche level: %d/100 (%s)\n"
        "- Budget preference: %s\n"
        "- Minimum IMDb rating: %.1f%s\n",
        cfg->niche_level, niche_desc, cfg->budget_pref, cfg->min_rating,
        cfg->min_metascore > 0 ? " (metascore floor enabled)" : "");
    if (cfg->taste_notes[0] && w < osz)
        w += (size_t)snprintf(out + w, osz - w, "- User taste notes: %s\n", cfg->taste_notes);
    if (cfg->pin_interests[0] && w < osz)
        w += (size_t)snprintf(out + w, osz - w, "- Pinned genres/subgenres: %s\n", cfg->pin_interests);
    if (cfg->block_interests[0] && w < osz)
        w += (size_t)snprintf(out + w, osz - w, "- Blocked genres/subgenres: %s\n", cfg->block_interests);
    if (cfg->pin_directors[0] && w < osz)
        w += (size_t)snprintf(out + w, osz - w, "- Favorite directors: %s\n", cfg->pin_directors);

    if (n_li > 0 && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "\nTOP LIKED IMDB SUBGENRES (rating lift):\n");
        for (int i = 0; i < n_li && i < 12 && w + 80 < osz; i++)
            w += (size_t)snprintf(out + w, osz - w, "%s%s (+%.2f, %d)", i ? ", " : "", liked_i[i].name, liked_i[i].lift, liked_i[i].count);
        if (w + 2 < osz) { out[w++] = '\n'; out[w] = '\0'; }
    }
    if (n_ld > 0 && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "TOP LIKED DIRECTORS:\n");
        for (int i = 0; i < n_ld && i < 10 && w + 80 < osz; i++)
            w += (size_t)snprintf(out + w, osz - w, "%s%s (+%.2f, %d)", i ? ", " : "", liked_d[i].name, liked_d[i].lift, liked_d[i].count);
        if (w + 2 < osz) { out[w++] = '\n'; out[w] = '\0'; }
    }
    if (n_di > 0 && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "DISLIKED SUBGENRES:\n");
        for (int i = 0; i < n_di && i < 8 && w + 80 < osz; i++)
            w += (size_t)snprintf(out + w, osz - w, "%s%s (%.2f)", i ? ", " : "", dis_i[i].name, dis_i[i].lift);
        if (w + 2 < osz) { out[w++] = '\n'; out[w] = '\0'; }
    }
    if (n_favs > 0 && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "\nFAVORITE RATED TITLES (9-10*):\n");
        for (int i = 0; i < n_favs && i < 35 && w + 160 < osz; i++)
            w += (size_t)snprintf(out + w, osz - w, "- %s (%d, %s, %d*)\n",
                favs[i].title, favs[i].year, favs[i].is_series ? "series" : "movie", favs[i].val);
    }
    if (n_low > 0 && w < osz) {
        w += (size_t)snprintf(out + w, osz - w, "\nDISLIKED TITLES (1-3*):\n");
        for (int i = 0; i < n_low && i < 10 && w + 160 < osz; i++)
            w += (size_t)snprintf(out + w, osz - w, "- %s (%d, %d*)\n", low[i].title, low[i].year, low[i].val);
    }
}

static void drec_ai_propose_and_verify(
    const DrecConfig *cfg,
    const DrecTtSet *rated, const DrecDismissed *dis,
    const char *taste_prompt,
    DrecItem *out_arr, int *out_cnt,
    char *warn_out, size_t wsz)
{
    *out_cnt = 0;
    static const char sys[] =
        "You are a knowledgeable film & TV curator. Suggest genuinely great titles matching the user's exact taste profile, "
        "avoiding titles they already rated. Respond with STRICT valid JSON only (no markdown fences, no commentary): "
        "{\"items\":[{\"title\":\"Exact English Title\",\"year\":2018,\"kind\":\"movie\",\"why\":\"1 short sentence\"}]}. "
        "kind must be \"movie\" or \"series\". Return 25 real, verified titles.";

    char *user = malloc(strlen(taste_prompt) + 512);
    char *reply = malloc(DREC_AI_CONTENT_MAX);
    if (!user || !reply) { free(user); free(reply); return; }
    snprintf(user, strlen(taste_prompt) + 512,
        "%s\nSuggest 25 real movies and series (mostly movies unless profile strongly favors series) "
        "that are NOT in the favorite or disliked lists above. Prioritize quality + exact taste fit.",
        taste_prompt);

    char err[128] = "";
    bool ok = drec_ai_chat(cfg, sys, user, 12288, reply, DREC_AI_CONTENT_MAX, err, sizeof(err));
    free(user);
    if (!ok) {
        free(reply);
        if (warn_out && wsz && !warn_out[0]) snprintf(warn_out, wsz, "%s", err[0] ? err : "ai_propose_failed");
        return;
    }

    const char *js = NULL, *je = NULL;
    drec_strip_json_fences(reply, &js, &je);
    DrecAiProp *props = calloc(DREC_MAX_AI_ITEMS, sizeof(*props));
    if (!props) { free(reply); return; }
    int n_props = 0;

    const char *ie = NULL, *items = srec_j_find_val(js, je, "items", &ie);
    if (items && *items == '[') {
        const char *it_e = NULL;
        for (const char *it = vj_arr_first(items, ie, &it_e); it && n_props < DREC_MAX_AI_ITEMS; it = vj_arr_next(it_e, ie, &it_e)) {
            if (*it != '{') continue;
            DrecAiProp *p = &props[n_props];
            if (!srec_j_str(it, it_e, "title", p->title, sizeof(p->title)) || !p->title[0]) continue;
            double yd = 0;
            if (srec_j_num(it, it_e, "year", &yd) && yd > 1900 && yd < 2100) p->year = (int)yd;
            if (!srec_j_str(it, it_e, "kind", p->kind, sizeof(p->kind))) drec_copy(p->kind, sizeof(p->kind), "movie");
            if (strcasecmp(p->kind, "series") == 0 || strcasecmp(p->kind, "tv") == 0)
                drec_copy(p->kind, sizeof(p->kind), "series");
            else
                drec_copy(p->kind, sizeof(p->kind), "movie");
            (void)srec_j_str(it, it_e, "why", p->why, sizeof(p->why));
            n_props++;
        }
    }
    free(reply);
    if (n_props == 0) {
        free(props);
        if (warn_out && wsz && !warn_out[0]) snprintf(warn_out, wsz, "ai_bad_json");
        return;
    }

    const char *ep = imdb_wl_endpoint();
    const char *hdr =
        "Content-Type: application/json\r\n"
        "x-imdb-client-name: imdb-next-desktop\r\n"
        "User-Agent: Mozilla/5.0\r\n";

    /* Anti-hallucination: verify each AI proposal via aliased IMDb mainSearch batches of 12 */
    char matched_ids[DREC_MAX_AI_ITEMS][20];
    int n_matched = 0;
    for (int off = 0; off < n_props; off += 12) {
        int end_i = off + 12;
        if (end_i > n_props) end_i = n_props;
        char qbuf[8192];
        size_t qw = 0;
        qw += (size_t)snprintf(qbuf + qw, sizeof(qbuf) - qw, "query {");
        for (int i = off; i < end_i; i++) {
            char term[200], clean[160];
            drec_clean_gql_term(props[i].title, clean, sizeof(clean));
            if (props[i].year > 0) snprintf(term, sizeof(term), "%s %d", clean, props[i].year);
            else drec_copy(term, sizeof(term), clean);
            qw += (size_t)snprintf(qbuf + qw, sizeof(qbuf) - qw,
                " q%d: mainSearch(first: 4, options: { searchTerm: \\\"%s\\\", type: TITLE }) {"
                "  edges { node { entity { ... on Title { id titleText { text } releaseYear { year } titleType { id } } } } }"
                " }", i - off, term);
        }
        qw += (size_t)snprintf(qbuf + qw, sizeof(qbuf) - qw, " }");
        char req_body[9000];
        int rbn = snprintf(req_body, sizeof(req_body), "{\"query\":\"%s\"}", qbuf);
        if (rbn <= 0 || (size_t)rbn >= sizeof(req_body)) continue;

        size_t rlen = 0;
        int code = 0;
        char gerr[64] = "";
        uint8_t *resp = korra_http_req_ex("POST", ep, hdr, (const uint8_t *)req_body, (size_t)rbn,
                                          IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0, true,
                                          imdb_wl_url_allowed, 25, false, gerr, sizeof(gerr));
        if (!resp) continue;
        if (code != 200) { free(resp); continue; }

        const char *rs = (const char *)resp, *rend = rs + rlen;
        const char *de = NULL, *data_v = srec_j_find_val(rs, rend, "data", &de);
        if (data_v && *data_v == '{') {
            for (int i = off; i < end_i; i++) {
                char alias[16];
                snprintf(alias, sizeof(alias), "q%d", i - off);
                const char *qe = NULL, *qv = srec_j_find_val(data_v, de, alias, &qe);
                const char *ege = NULL, *edges = (qv && *qv == '{') ? srec_j_find_val(qv, qe, "edges", &ege) : NULL;
                if (!edges || *edges != '[') continue;
                bool want_ser = (strcmp(props[i].kind, "series") == 0);
                const char *edge_e = NULL;
                for (const char *edge = vj_arr_first(edges, ege, &edge_e); edge; edge = vj_arr_next(edge_e, ege, &edge_e)) {
                    const char *nde = NULL, *nd = srec_j_find_val(edge, edge_e, "node", &nde);
                    const char *ee = NULL, *ent = (nd && *nd == '{') ? srec_j_find_val(nd, nde, "entity", &ee) : NULL;
                    if (!ent || *ent != '{') continue;
                    char tt[20] = "", ttype[40] = "", title[160] = "";
                    if (!srec_j_str(ent, ee, "id", tt, sizeof(tt)) || !imdb_wl_valid_tt(tt)) continue;
                    const char *tpe = NULL, *tpo = srec_j_find_val(ent, ee, "titleType", &tpe);
                    if (tpo && *tpo == '{') (void)srec_j_str(tpo, tpe, "id", ttype, sizeof(ttype));
                    bool is_mov = (strcmp(ttype, "movie") == 0);
                    bool is_ser = (strcmp(ttype, "tvSeries") == 0 || strcmp(ttype, "tvMiniSeries") == 0);
                    if (!is_mov && !is_ser) continue;
                    if (want_ser != is_ser) continue;
                    int yr = 0;
                    const char *ye = NULL, *yo = srec_j_find_val(ent, ee, "releaseYear", &ye);
                    if (yo && *yo == '{') { double d = 0; if (srec_j_num(yo, ye, "year", &d)) yr = (int)d; }
                    const char *tte = NULL, *tto = srec_j_find_val(ent, ee, "titleText", &tte);
                    if (tto && *tto == '{') (void)srec_j_str(tto, tte, "text", title, sizeof(title));
                    bool yr_ok = (props[i].year == 0 || yr == 0 || abs(yr - props[i].year) <= 1);
                    bool ti_ok = drec_norm_cmp_title(title, props[i].title);
                    if (yr_ok && (ti_ok || (props[i].year > 0 && abs(yr - props[i].year) <= 1))) {
                        drec_copy(props[i].matched_tt, 20, tt);
                        break;
                    }
                }
                if (props[i].matched_tt[0] &&
                    !drec_ttset_has(rated, props[i].matched_tt) &&
                    !drec_dis_has(dis, props[i].matched_tt)) {
                    bool dup = false;
                    for (int j = 0; j < n_matched; j++) if (strcmp(matched_ids[j], props[i].matched_tt) == 0) { dup = true; break; }
                    if (!dup && n_matched < DREC_MAX_AI_ITEMS)
                        drec_copy(matched_ids[n_matched++], 20, props[i].matched_tt);
                }
            }
        }
        free(resp);
    }

    if (n_matched == 0) { free(props); return; }

    /* Enrich all verified AI IDs with real IMDb data in one batch */
    char idlist[1200];
    size_t iw = 0;
    idlist[0] = '\0';
    for (int i = 0; i < n_matched; i++) {
        int n = snprintf(idlist + iw, sizeof(idlist) - iw, "%s\"%s\"", (i > 0 ? "," : ""), matched_ids[i]);
        if (n <= 0 || (size_t)n >= sizeof(idlist) - iw) break;
        iw += (size_t)n;
    }
    char req_body[4096];
    int rbn = snprintf(req_body, sizeof(req_body),
        "{\"operationName\":\"EnrichAI\",\"query\":\"query EnrichAI($ids: [ID!]!) {"
        " titles(ids: $ids) {"
        "  id titleText { text } originalTitleText { text } releaseYear { year }"
        "  titleType { id } runtime { seconds }"
        "  ratingsSummary { aggregateRating voteCount }"
        "  metacritic { metascore { score } }"
        "  productionBudget { budget { amount } }"
        "  interests(first: 8) { edges { node { id primaryText { text } } } }"
        "  keywords(first: 6) { edges { node { text } } }"
        "  principalCredits(filter: { categories: [\\\"director\\\"] }) { credits { name { nameText { text } } } }"
        " }"
        "}\",\"variables\":{\"ids\":[%s]}}", idlist);
    size_t rlen = 0;
    int code = 0;
    char gerr[64] = "";
    uint8_t *resp = (rbn > 0 && (size_t)rbn < sizeof(req_body))
        ? korra_http_req_ex("POST", ep, hdr, (const uint8_t *)req_body, (size_t)rbn,
                            IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0, true,
                            imdb_wl_url_allowed, 25, false, gerr, sizeof(gerr))
        : NULL;
    if (resp && code == 200) {
        const char *rs = (const char *)resp, *rend = rs + rlen;
        const char *de = NULL, *data_v = srec_j_find_val(rs, rend, "data", &de);
        const char *te = NULL, *titles = (data_v && *data_v == '{') ? srec_j_find_val(data_v, de, "titles", &te) : NULL;
        int rank = 0;
        if (titles && *titles == '[') {
            const char *ti_e = NULL;
            for (const char *ti = vj_arr_first(titles, te, &ti_e); ti && *out_cnt < DREC_MAX_AI_ITEMS; ti = vj_arr_next(ti_e, te, &ti_e)) {
                if (*ti != '{') continue;
                DrecItem tmp;
                if (!drec_fill_rich_title(&tmp, ti, ti_e)) continue;
                if (drec_ttset_has(rated, tmp.id) || drec_dis_has(dis, tmp.id)) continue;
                if (drec_item_blocked(&tmp, cfg)) continue;
                if (!drec_passes_quality(&tmp, cfg, true)) continue;
                for (int i = 0; i < n_props; i++) {
                    if (strcmp(props[i].matched_tt, tmp.id) == 0) {
                        drec_copy(tmp.ai_why, sizeof(tmp.ai_why), props[i].why);
                        break;
                    }
                }
                rank++;
                tmp.src_mask = DREC_SRC_AI;
                tmp.ai_rank = rank;
                out_arr[(*out_cnt)++] = tmp;
            }
        }
    }
    free(resp);
    free(props);
}

/* ---- Stage 5: AI Re-Rank of Top IMDb Candidates ---- */

static void drec_ai_rerank(const DrecConfig *cfg, const char *taste_prompt,
                           DrecItem *items, int count, char *warn_out, size_t wsz) {
    int limit = count < DREC_MAX_RERANK ? count : DREC_MAX_RERANK;
    if (limit <= 0) return;

    static const char sys[] =
        "You are a film & TV curator scoring candidate recommendations against a user's exact taste profile. "
        "Rate every candidate 0..10 (10=exact dream match, 0=poor fit). "
        "Respond with STRICT valid JSON only: {\"scores\":[{\"id\":\"tt1234567\",\"score\":9,\"why\":\"short reason\"}]}. "
        "Include \"why\" only for scores >= 7.";

    size_t ucap = strlen(taste_prompt) + (size_t)limit * 360 + 512;
    char *user = malloc(ucap);
    char *reply = malloc(DREC_AI_CONTENT_MAX);
    if (!user || !reply) { free(user); free(reply); return; }

    size_t w = (size_t)snprintf(user, ucap, "%s\nCANDIDATES TO SCORE (id|title|year|kind|rating|votes|interests|director):\n", taste_prompt);
    for (int i = 0; i < limit && w + 320 < ucap; i++) {
        w += (size_t)snprintf(user + w, ucap - w, "%s|%s|%d|%s|%.1f|%d|%s|%s\n",
            items[i].id, items[i].title, items[i].year, items[i].kind,
            items[i].rating, items[i].votes, items[i].interests, items[i].director);
    }

    char err[128] = "";
    bool ok = drec_ai_chat(cfg, sys, user, 12288, reply, DREC_AI_CONTENT_MAX, err, sizeof(err));
    free(user);
    if (!ok) {
        free(reply);
        if (warn_out && wsz) {
            if (warn_out[0]) {
                size_t l = strlen(warn_out);
                if (l + 20 < wsz) snprintf(warn_out + l, wsz - l, ",%s", "ai_rerank_failed");
            } else {
                snprintf(warn_out, wsz, "ai_rerank_failed");
            }
        }
        return;
    }

    const char *js = NULL, *je = NULL;
    drec_strip_json_fences(reply, &js, &je);
    const char *se = NULL, *scores = srec_j_find_val(js, je, "scores", &se);
    if (scores && *scores == '[') {
        const char *it_e = NULL;
        for (const char *it = vj_arr_first(scores, se, &it_e); it; it = vj_arr_next(it_e, se, &it_e)) {
            if (*it != '{') continue;
            char id[20] = "", why[260] = "";
            double sd = -1;
            if (!srec_j_str(it, it_e, "id", id, sizeof(id)) || !imdb_wl_valid_tt(id)) continue;
            if (!srec_j_num(it, it_e, "score", &sd) || sd < 0.0 || sd > 10.0) continue;
            (void)srec_j_str(it, it_e, "why", why, sizeof(why));
            for (int i = 0; i < limit; i++) {
                if (strcmp(items[i].id, id) == 0) {
                    items[i].ai_score = (int)(sd + 0.5);
                    if (why[0] && !items[i].ai_why[0]) drec_copy(items[i].ai_why, sizeof(items[i].ai_why), why);
                    break;
                }
            }
        }
    }
    free(reply);
}

/* ---- Stage 6: Merge, Score, Facets & Serialize ---- */

static int drec_src_count(int mask) {
    return ((mask & DREC_SRC_SIMILAR) ? 1 : 0) +
           ((mask & DREC_SRC_DISCOVERY) ? 1 : 0) +
           ((mask & DREC_SRC_AI) ? 1 : 0);
}

static void drec_merge_item(DrecItem *merged, int *cnt, int max_cnt, const DrecItem *src) {
    for (int i = 0; i < *cnt; i++) {
        if (strcmp(merged[i].id, src->id) == 0) {
            DrecItem *d = &merged[i];
            d->src_mask |= src->src_mask;
            if (src->similar_rank > 0 && (d->similar_rank == 0 || src->similar_rank < d->similar_rank))
                d->similar_rank = src->similar_rank;
            if (src->discovery_rank > 0 && (d->discovery_rank == 0 || src->discovery_rank < d->discovery_rank))
                d->discovery_rank = src->discovery_rank;
            if (src->ai_rank > 0 && (d->ai_rank == 0 || src->ai_rank < d->ai_rank))
                d->ai_rank = src->ai_rank;
            if (src->ai_score > d->ai_score) d->ai_score = src->ai_score;
            if (src->ai_why[0] && ((src->src_mask & DREC_SRC_AI) || !d->ai_why[0]))
                drec_copy(d->ai_why, sizeof(d->ai_why), src->ai_why);
            if (src->because[0]) drec_append_csv(d->because, sizeof(d->because), src->because, 3);
            if (!d->orig[0] && src->orig[0]) drec_copy(d->orig, sizeof(d->orig), src->orig);
            if (!d->interests[0] && src->interests[0]) drec_copy(d->interests, sizeof(d->interests), src->interests);
            if (!d->keywords[0] && src->keywords[0]) drec_copy(d->keywords, sizeof(d->keywords), src->keywords);
            if (!d->director[0] && src->director[0]) drec_copy(d->director, sizeof(d->director), src->director);
            if (d->budget == 0 && src->budget > 0) d->budget = src->budget;
            if (d->metascore == 0 && src->metascore > 0) d->metascore = src->metascore;
            if (d->votes == 0 && src->votes > 0) d->votes = src->votes;
            return;
        }
    }
    if (*cnt < max_cnt) merged[(*cnt)++] = *src;
}

static void drec_score_item(DrecItem *d, const DrecConfig *cfg,
                            const DrecStat *prof_int, int n_pi,
                            const DrecStat *prof_dir, int n_pd) {
    d->rrf = (d->similar_rank > 0 ? 1.0 / (20.0 + (double)d->similar_rank) : 0.0) +
             (d->discovery_rank > 0 ? 1.0 / (20.0 + (double)d->discovery_rank) : 0.0) +
             (d->ai_rank > 0 ? 1.0 / (20.0 + (double)d->ai_rank) : 0.0);
    d->taste_lift = drec_compute_taste_lift(d, cfg, prof_int, n_pi, prof_dir, n_pd);
    double nf = ((double)cfg->niche_level - 50.0) / 50.0;
    double niche_adj = 0.0;
    if (d->votes > 0) {
        if (d->votes >= 500 && d->votes <= 80000) niche_adj = 0.8 * nf;
        else if (d->votes > 300000) niche_adj = -1.0 * nf;
    }
    double budget_adj = 0.0;
    if (d->budget > 0) {
        if (strcmp(cfg->budget_pref, "low") == 0 && d->budget <= 15000000LL) budget_adj = 0.6;
        else if (strcmp(cfg->budget_pref, "ultralow") == 0 && d->budget <= 5000000LL) budget_adj = 0.9;
    }
    double wl_adj = d->in_watchlist ? 0.35 : 0.0;
    double ai_adj = d->ai_score > 0 ? ((double)d->ai_score - 5.0) * 0.3 : 0.0;
    d->total_score = d->rrf * 20.0 + d->taste_lift + niche_adj + budget_adj + wl_adj + ai_adj;
}

static int drec_cmp_merged(const void *a, const void *b) {
    const DrecItem *x = (const DrecItem *)a, *y = (const DrecItem *)b;
    int cx = drec_src_count(x->src_mask), cy = drec_src_count(y->src_mask);
    if (cx != cy) return cy - cx;
    if (x->total_score > y->total_score + 1e-6) return -1;
    if (x->total_score < y->total_score - 1e-6) return 1;
    if (x->rating > y->rating + 1e-6) return -1;
    if (x->rating < y->rating - 1e-6) return 1;
    return strcmp(x->title, y->title);
}

static int drec_cmp_pre_rerank(const void *a, const void *b) {
    const DrecItem *x = (const DrecItem *)a, *y = (const DrecItem *)b;
    if (x->total_score > y->total_score + 1e-6) return -1;
    if (x->total_score < y->total_score - 1e-6) return 1;
    return strcmp(x->title, y->title);
}

static int drec_cmp_facet(const void *a, const void *b) {
    const DrecFacet *x = (const DrecFacet *)a, *y = (const DrecFacet *)b;
    if (x->count != y->count) return y->count - x->count;
    return strcasecmp(x->name, y->name);
}

static bool drec_buf_grow(char **buf, size_t *cap, size_t used, size_t need) {
    if (used + need <= *cap) return true;
    size_t nc = *cap ? *cap : 16384;
    while (nc < used + need) {
        if (nc >= DREC_CACHE_MAX) return false;
        nc *= 2;
        if (nc > DREC_CACHE_MAX) nc = DREC_CACHE_MAX;
    }
    if (used + need > nc) return false;
    char *nb = realloc(*buf, nc);
    if (!nb) return false;
    *buf = nb;
    *cap = nc;
    return true;
}

static void drec_build_status_fields(const DrecConfig *cfg, const char *imdb_id, char *out, size_t osz) {
    bool ic = false, ar = false;
    bool conf = drec_cfg_is_configured(cfg, imdb_id, &ic, &ar);
    char eiid[64], epreset[48], ebud[40], epi[1040], ebi[1040], epd[1040], ebd[1040], enotes[1040];
    char eprov[64], eurl[530], emod[270];
    json_escape(imdb_id ? imdb_id : "", eiid, sizeof(eiid));
    json_escape(cfg->preset, epreset, sizeof(epreset));
    json_escape(cfg->budget_pref, ebud, sizeof(ebud));
    json_escape(cfg->pin_interests, epi, sizeof(epi));
    json_escape(cfg->block_interests, ebi, sizeof(ebi));
    json_escape(cfg->pin_directors, epd, sizeof(epd));
    json_escape(cfg->block_directors, ebd, sizeof(ebd));
    json_escape(cfg->taste_notes, enotes, sizeof(enotes));
    json_escape(cfg->ai_provider, eprov, sizeof(eprov));
    json_escape(cfg->ai_base_url, eurl, sizeof(eurl));
    json_escape(cfg->ai_model, emod, sizeof(emod));

    snprintf(out, osz,
        "\"configured\":%s,"
        "\"imdb_recs\":%s,"
        "\"imdb_id\":\"%s\","
        "\"imdb_can_recs\":%s,"
        "\"preset\":\"%s\","
        "\"niche_level\":%d,"
        "\"budget_pref\":\"%s\","
        "\"min_rating\":%.1f,"
        "\"min_metascore\":%d,"
        "\"pin_interests\":\"%s\","
        "\"block_interests\":\"%s\","
        "\"pin_directors\":\"%s\","
        "\"block_directors\":\"%s\","
        "\"taste_notes\":\"%s\","
        "\"ai_enabled\":%s,"
        "\"ai_rerank\":%s,"
        "\"ai_provider\":\"%s\","
        "\"ai_base_url\":\"%s\","
        "\"ai_has_key\":%s,"
        "\"ai_ready\":%s,"
        "\"ai_model\":\"%s\"",
        conf ? "true" : "false",
        cfg->imdb_recs ? "true" : "false",
        eiid,
        ic ? "true" : "false",
        epreset,
        cfg->niche_level,
        ebud,
        cfg->min_rating,
        cfg->min_metascore,
        epi, ebi, epd, ebd, enotes,
        cfg->ai_enabled ? "true" : "false",
        cfg->ai_rerank ? "true" : "false",
        eprov, eurl,
        cfg->ai_api_key[0] ? "true" : "false",
        ar ? "true" : "false",
        emod);
}

static void drec_build_sources_json(int mask, char *out, size_t osz) {
    size_t w = 0;
    out[w++] = '[';
    bool first = true;
    if (mask & DREC_SRC_SIMILAR)   { w += (size_t)snprintf(out + w, osz - w, "%s\"imdb_similar\"", first ? "" : ","); first = false; }
    if (mask & DREC_SRC_DISCOVERY) { w += (size_t)snprintf(out + w, osz - w, "%s\"imdb_discovery\"", first ? "" : ","); first = false; }
    if (mask & DREC_SRC_AI)        { w += (size_t)snprintf(out + w, osz - w, "%s\"ai\"", first ? "" : ","); }
    snprintf(out + w, osz - w, "]");
}

static bool drec_refresh_all(char **json_out, size_t *json_len_out, char *err_out, size_t esz) {
    *json_out = NULL;
    *json_len_out = 0;
    if (esz) err_out[0] = '\0';

    DrecConfig cfg;
    drec_cfg_load(&cfg);
    char imdb_id[32] = "";
    imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));

    bool imdb_can = false, ai_ready = false;
    if (!drec_cfg_is_configured(&cfg, imdb_id, &imdb_can, &ai_ready)) {
        secure_zero(&cfg, sizeof(cfg));
        snprintf(err_out, esz, "not_configured");
        return false;
    }

    DrecDismissed dis;
    drec_dis_load(&dis);
    DrecTtSet rated;
    memset(&rated, 0, sizeof(rated));
    DrecTtSet wl;
    drec_load_watchlist_ids(&wl);

    DrecVidEntry *vids = NULL;
    int n_vids = 0, cap_vids = 0;
    char vpath[600];
    snprintf(vpath, sizeof(vpath), "%.500s/Videos", g_data_root);
    drec_scan_videos_dir(vpath, 0, &vids, &n_vids, &cap_vids);

    DrecSeed *mov_hi = calloc(DREC_MAX_MOV_SEEDS_HI, sizeof(*mov_hi));
    DrecSeed *mov_8 = calloc(DREC_MAX_MOV_SEEDS_8, sizeof(*mov_8));
    DrecSeed *ser_hi = calloc(DREC_MAX_SER_SEEDS, sizeof(*ser_hi));
    DrecSeed *neg_mov = calloc(DREC_MAX_NEG_MOV, sizeof(*neg_mov));
    DrecSeed *neg_ser = calloc(DREC_MAX_NEG_SER, sizeof(*neg_ser));
    DrecSeed *favs = calloc(DREC_MAX_FAVS, sizeof(*favs));
    DrecSeed *low = calloc(DREC_MAX_LOW, sizeof(*low));
    DrecStat *prof_int = calloc(DREC_MAX_PROF_INT, sizeof(*prof_int));
    DrecStat *prof_dir = calloc(DREC_MAX_PROF_DIR, sizeof(*prof_dir));
    DrecStat *liked_i = calloc(20, sizeof(*liked_i));
    DrecStat *dis_i = calloc(12, sizeof(*dis_i));
    DrecStat *liked_d = calloc(14, sizeof(*liked_d));
    DrecStat *dis_d = calloc(8, sizeof(*dis_d));
    if (!mov_hi || !mov_8 || !ser_hi || !neg_mov || !neg_ser || !favs || !low ||
        !prof_int || !prof_dir || !liked_i || !dis_i || !liked_d || !dis_d) {
        free(mov_hi); free(mov_8); free(ser_hi); free(neg_mov); free(neg_ser);
        free(favs); free(low); free(prof_int); free(prof_dir);
        free(liked_i); free(dis_i); free(liked_d); free(dis_d);
        free(vids); drec_ttset_free(&wl); drec_dis_free(&dis); secure_zero(&cfg, sizeof(cfg));
        snprintf(err_out, esz, "oom");
        return false;
    }

    int n_mhi = 0, n_m8 = 0, n_shi = 0, n_nmov = 0, n_nser = 0, n_favs = 0, n_low = 0;
    int n_pi = 0, n_pd = 0;
    int n_li = 0, n_di = 0, n_ld = 0, n_dd = 0;
    double mu = 7.0;
    char warn_imdb[128] = "", warn_ai[128] = "";

    /* Stage 1: Fetch ratings + compute taste profile whenever IMDb ur... is present */
    DrecStat *sorted_pi = NULL;
    char watched_langs[512] = "";
    if (imdb_can) {
        drec_imdb_fetch_ratings_profile(
            imdb_id, &cfg, &rated,
            mov_hi, &n_mhi, mov_8, &n_m8, ser_hi, &n_shi,
            neg_mov, &n_nmov, neg_ser, &n_nser,
            favs, &n_favs, low, &n_low,
            prof_int, &n_pi, prof_dir, &n_pd, &mu,
            watched_langs, sizeof(watched_langs),
            warn_imdb, sizeof(warn_imdb));

        /* Sort and extract diverse liked / disliked chips while keeping full sorted list for Discovery */
        sorted_pi = calloc((size_t)(n_pi > 0 ? n_pi : 1), sizeof(*sorted_pi));
        DrecStat *tmp_i = calloc((size_t)(n_pi > 0 ? n_pi : 1), sizeof(*tmp_i));
        if (tmp_i && n_pi > 0) {
            memcpy(tmp_i, prof_int, (size_t)n_pi * sizeof(*tmp_i));
            qsort(tmp_i, (size_t)n_pi, sizeof(*tmp_i), drec_cmp_stat_desc);
            if (sorted_pi) memcpy(sorted_pi, tmp_i, (size_t)n_pi * sizeof(*tmp_i));
            int fam_cnt[17] = {0};
            for (int i = 0; i < n_pi && n_li < 18; i++) {
                if (tmp_i[i].count < 3 || tmp_i[i].lift <= 0.15) continue;
                if (strcasecmp(tmp_i[i].name, "Short") == 0) continue;
                int f = drec_primary_fam_idx(tmp_i[i].name);
                if (f >= 0 && fam_cnt[f] >= 2) continue;
                if (f >= 0) fam_cnt[f]++;
                liked_i[n_li++] = tmp_i[i];
            }
            qsort(tmp_i, (size_t)n_pi, sizeof(*tmp_i), drec_cmp_stat_asc);
            for (int i = 0; i < n_pi && n_di < 10; i++)
                if (tmp_i[i].count >= 3 && tmp_i[i].lift < -0.15) dis_i[n_di++] = tmp_i[i];
        }
        free(tmp_i);

        DrecStat *tmp_d = calloc((size_t)(n_pd > 0 ? n_pd : 1), sizeof(*tmp_d));
        if (tmp_d && n_pd > 0) {
            memcpy(tmp_d, prof_dir, (size_t)n_pd * sizeof(*tmp_d));
            qsort(tmp_d, (size_t)n_pd, sizeof(*tmp_d), drec_cmp_stat_desc);
            for (int i = 0; i < n_pd && n_ld < 12; i++)
                if (tmp_d[i].count >= 2 && tmp_d[i].lift > 0.2) liked_d[n_ld++] = tmp_d[i];
            qsort(tmp_d, (size_t)n_pd, sizeof(*tmp_d), drec_cmp_stat_asc);
            for (int i = 0; i < n_pd && n_dd < 6; i++)
                if (tmp_d[i].count >= 2 && tmp_d[i].lift < -0.2) dis_d[n_dd++] = tmp_d[i];
        }
        free(tmp_d);
    }

    int use_m8 = (n_mhi < 40) ? n_m8 : 0;
    int max_pos = n_mhi + use_m8 + n_shi;
    int max_neg = n_nmov + n_nser;
    DrecSeed *pos_seeds = max_pos ? calloc((size_t)max_pos, sizeof(*pos_seeds)) : NULL;
    DrecSeed *neg_seeds = max_neg ? calloc((size_t)max_neg, sizeof(*neg_seeds)) : NULL;
    int n_pos = 0, n_neg = 0;
    if (pos_seeds) {
        for (int i = 0; i < n_mhi; i++) pos_seeds[n_pos++] = mov_hi[i];
        for (int i = 0; i < use_m8; i++) pos_seeds[n_pos++] = mov_8[i];
        for (int i = 0; i < n_shi; i++) pos_seeds[n_pos++] = ser_hi[i];
    }
    if (neg_seeds) {
        for (int i = 0; i < n_nmov; i++) neg_seeds[n_neg++] = neg_mov[i];
        for (int i = 0; i < n_nser; i++) neg_seeds[n_neg++] = neg_ser[i];
    }
    free(mov_hi); free(mov_8); free(ser_hi); free(neg_mov); free(neg_ser);

    DrecItem *sim_mov = calloc(DREC_MAX_SIM_MOV, sizeof(*sim_mov));
    DrecItem *sim_ser = calloc(DREC_MAX_SIM_SER, sizeof(*sim_ser));
    DrecItem *disc = calloc(DREC_MAX_DISC_ITEMS, sizeof(*disc));
    DrecItem *ai_items = calloc(DREC_MAX_AI_ITEMS, sizeof(*ai_items));
    int max_merged = DREC_MAX_SIM_MOV + DREC_MAX_SIM_SER + DREC_MAX_DISC_ITEMS + DREC_MAX_AI_ITEMS;
    DrecItem *merged = calloc((size_t)max_merged, sizeof(*merged));
    if (!sim_mov || !sim_ser || !disc || !ai_items || !merged) {
        free(sim_mov); free(sim_ser); free(disc); free(ai_items); free(merged);
        free(sorted_pi);
        free(pos_seeds); free(neg_seeds); free(favs); free(low);
        free(prof_int); free(prof_dir); free(liked_i); free(dis_i); free(liked_d); free(dis_d);
        free(vids); drec_ttset_free(&rated); drec_ttset_free(&wl); drec_dis_free(&dis);
        secure_zero(&cfg, sizeof(cfg));
        snprintf(err_out, esz, "oom");
        return false;
    }

    int n_smov = 0, n_sser = 0, n_disc = 0, n_ai = 0;
    if (cfg.imdb_recs && imdb_can) {
        /* Stage 2: IMDb Similar */
        drec_imdb_fetch_similar(&cfg, &rated, &dis, pos_seeds, n_pos, neg_seeds, n_neg,
                                sim_mov, &n_smov, sim_ser, &n_sser);
        /* Stage 3: IMDb Discovery on full sorted interests (pinned + diverse auto-lift) */
        if (sorted_pi) drec_imdb_fetch_discovery(&cfg, &rated, &dis, sorted_pi, n_pi, watched_langs, disc, &n_disc);
        else drec_imdb_fetch_discovery(&cfg, &rated, &dis, liked_i, n_li, watched_langs, disc, &n_disc);
    }
    free(sorted_pi);
    free(pos_seeds);
    free(neg_seeds);

    /* Merge IMDb candidates first (for pre-rerank ranking) */
    int n_merged = 0;
    for (int i = 0; i < n_smov; i++) drec_merge_item(merged, &n_merged, max_merged, &sim_mov[i]);
    for (int i = 0; i < n_sser; i++) drec_merge_item(merged, &n_merged, max_merged, &sim_ser[i]);
    for (int i = 0; i < n_disc; i++) drec_merge_item(merged, &n_merged, max_merged, &disc[i]);
    free(sim_mov); free(sim_ser); free(disc);

    /* Stage 4 & 5: AI Propose + Re-Rank */
    if (cfg.ai_enabled && ai_ready) {
        char *taste_prompt = malloc(12288);
        if (taste_prompt) {
            drec_build_taste_prompt(&cfg, favs, n_favs, low, n_low, liked_i, n_li, dis_i, n_di, liked_d, n_ld,
                                    taste_prompt, 12288);
            drec_ai_propose_and_verify(&cfg, &rated, &dis, taste_prompt, ai_items, &n_ai, warn_ai, sizeof(warn_ai));

            if (cfg.ai_rerank && n_merged > 0) {
                for (int i = 0; i < n_merged; i++) {
                    if (drec_ttset_has(&wl, merged[i].id)) merged[i].in_watchlist = true;
                    drec_score_item(&merged[i], &cfg, prof_int, n_pi, prof_dir, n_pd);
                }
                qsort(merged, (size_t)n_merged, sizeof(*merged), drec_cmp_pre_rerank);
                drec_ai_rerank(&cfg, taste_prompt, merged, n_merged, warn_ai, sizeof(warn_ai));
            }
            free(taste_prompt);
        }
    }
    free(favs); free(low);

    for (int i = 0; i < n_ai; i++) drec_merge_item(merged, &n_merged, max_merged, &ai_items[i]);
    free(ai_items);

    /* Final scoring, local tagging & consensus sort */
    for (int i = 0; i < n_merged; i++) {
        DrecItem *d = &merged[i];
        if (drec_ttset_has(&wl, d->id)) d->in_watchlist = true;
        if (n_vids > 0 && drec_in_videos(vids, n_vids, d->title, d->orig, d->year)) d->in_videos = true;
        drec_score_item(d, &cfg, prof_int, n_pi, prof_dir, n_pd);
    }
    free(vids);
    drec_ttset_free(&wl);
    free(prof_int);
    free(prof_dir);

    if (n_merged > 1) qsort(merged, (size_t)n_merged, sizeof(*merged), drec_cmp_merged);
    if (n_merged > DREC_MAX_OUTPUT) n_merged = DREC_MAX_OUTPUT;

    /* Compute top 50 IMDb interest facets across final kept items */
    DrecFacet *facets = calloc(512, sizeof(*facets));
    int n_facets = 0;
    if (facets) {
        for (int i = 0; i < n_merged; i++) {
            const char *p = merged[i].interests;
            char tok[64];
            while (*p) {
                while (*p == ' ' || *p == '\t' || *p == ',') p++;
                if (!*p) break;
                size_t tw = 0;
                while (*p && *p != ',' && tw + 1 < sizeof(tok)) tok[tw++] = *p++;
                while (*p && *p != ',') p++;
                while (tw > 0 && (tok[tw - 1] == ' ' || tok[tw - 1] == '\t')) tw--;
                tok[tw] = '\0';
                if (!tok[0]) continue;
                int found = -1;
                for (int j = 0; j < n_facets; j++) if (strcasecmp(facets[j].name, tok) == 0) { found = j; break; }
                if (found >= 0) facets[found].count++;
                else if (n_facets < 512) {
                    drec_copy(facets[n_facets].name, sizeof(facets[0].name), tok);
                    facets[n_facets].count = 1;
                    n_facets++;
                }
            }
        }
        if (n_facets > 1) qsort(facets, (size_t)n_facets, sizeof(*facets), drec_cmp_facet);
        if (n_facets > 50) n_facets = 50;
    }

    /* Serialize items JSON */
    char *items_j = malloc(32768);
    if (!items_j) {
        free(facets); free(merged); free(liked_i); free(dis_i); free(liked_d); free(dis_d);
        drec_ttset_free(&rated); drec_dis_free(&dis); secure_zero(&cfg, sizeof(cfg));
        snprintf(err_out, esz, "oom");
        return false;
    }
    size_t icap = 32768, ilen = 0;
    items_j[0] = '\0';
    int n_out = 0, consensus_cnt = 0;
    for (int i = 0; i < n_merged; i++) {
        const DrecItem *d = &merged[i];
        int sc = drec_src_count(d->src_mask);
        if (sc >= 2) consensus_cnt++;
        char et[520], eo[520], ei[520], ek[400], ed[200], eb[580], eaw[540], srcs_j[80];
        json_escape(d->title, et, sizeof(et));
        json_escape(d->orig, eo, sizeof(eo));
        json_escape(d->interests, ei, sizeof(ei));
        json_escape(d->keywords, ek, sizeof(ek));
        json_escape(d->director, ed, sizeof(ed));
        json_escape(d->because, eb, sizeof(eb));
        json_escape(d->ai_why, eaw, sizeof(eaw));
        drec_build_sources_json(d->src_mask, srcs_j, sizeof(srcs_j));

        char row[4096];
        int rn = snprintf(row, sizeof(row),
            "%s{\"id\":\"%s\",\"title\":\"%s\",\"orig\":\"%s\",\"kind\":\"%s\","
            "\"year\":%d,\"rating\":%.1f,\"votes\":%d,\"metascore\":%d,\"budget\":%lld,\"runtime\":%d,"
            "\"interests\":\"%s\",\"keywords\":\"%s\",\"director\":\"%s\","
            "\"sources\":%s,\"source_count\":%d,\"similar_rank\":%d,\"discovery_rank\":%d,\"ai_rank\":%d,"
            "\"ai_score\":%d,\"score\":%.3f,\"because\":\"%s\",\"ai_why\":\"%s\","
            "\"in_watchlist\":%s,\"in_videos\":%s}",
            n_out ? "," : "", d->id, et, eo, d->kind,
            d->year, d->rating, d->votes, d->metascore, d->budget, d->runtime,
            ei, ek, ed, srcs_j, sc, d->similar_rank, d->discovery_rank, d->ai_rank,
            d->ai_score, d->total_score, eb, eaw,
            d->in_watchlist ? "true" : "false",
            d->in_videos ? "true" : "false");
        if (rn <= 0 || (size_t)rn >= sizeof(row)) continue;
        if (!drec_buf_grow(&items_j, &icap, ilen, (size_t)rn + 1)) break;
        memcpy(items_j + ilen, row, (size_t)rn);
        ilen += (size_t)rn;
        items_j[ilen] = '\0';
        n_out++;
    }
    free(merged);

    /* Serialize facets JSON */
    char facets_j[6144];
    size_t fw = 0;
    facets_j[fw++] = '[';
    if (facets) {
        for (int i = 0; i < n_facets && fw + 160 < sizeof(facets_j); i++) {
            char en[140];
            json_escape(facets[i].name, en, sizeof(en));
            fw += (size_t)snprintf(facets_j + fw, sizeof(facets_j) - fw,
                "%s{\"name\":\"%s\",\"count\":%d}", i ? "," : "", en, facets[i].count);
        }
        free(facets);
    }
    snprintf(facets_j + fw, sizeof(facets_j) - fw, "]");

    /* Serialize profile JSON */
    char prof_j[8192];
    size_t pw = 0;
    pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "{\"mean_rating\":%.2f,\"liked_interests\":[", mu);
    for (int i = 0; i < n_li && pw + 220 < sizeof(prof_j); i++) {
        char en[200]; json_escape(liked_i[i].name, en, sizeof(en));
        pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "%s{\"id\":\"%s\",\"name\":\"%s\",\"count\":%d,\"lift\":%.2f}",
            i ? "," : "", liked_i[i].id, en, liked_i[i].count, liked_i[i].lift);
    }
    pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "],\"disliked_interests\":[");
    for (int i = 0; i < n_di && pw + 220 < sizeof(prof_j); i++) {
        char en[200]; json_escape(dis_i[i].name, en, sizeof(en));
        pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "%s{\"id\":\"%s\",\"name\":\"%s\",\"count\":%d,\"lift\":%.2f}",
            i ? "," : "", dis_i[i].id, en, dis_i[i].count, dis_i[i].lift);
    }
    pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "],\"liked_directors\":[");
    for (int i = 0; i < n_ld && pw + 220 < sizeof(prof_j); i++) {
        char en[200]; json_escape(liked_d[i].name, en, sizeof(en));
        pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "%s{\"id\":\"%s\",\"name\":\"%s\",\"count\":%d,\"lift\":%.2f}",
            i ? "," : "", liked_d[i].id, en, liked_d[i].count, liked_d[i].lift);
    }
    pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "],\"disliked_directors\":[");
    for (int i = 0; i < n_dd && pw + 220 < sizeof(prof_j); i++) {
        char en[200]; json_escape(dis_d[i].name, en, sizeof(en));
        pw += (size_t)snprintf(prof_j + pw, sizeof(prof_j) - pw, "%s{\"id\":\"%s\",\"name\":\"%s\",\"count\":%d,\"lift\":%.2f}",
            i ? "," : "", dis_d[i].id, en, dis_d[i].count, dis_d[i].lift);
    }
    snprintf(prof_j + pw, sizeof(prof_j) - pw, "]}");
    free(liked_i); free(dis_i); free(liked_d); free(dis_d);

    /* Warnings */
    char warn_j[512] = "[";
    size_t ww = 1;
    bool wfirst = true;
    char *all_warns[2] = { warn_imdb, warn_ai };
    for (int wi = 0; wi < 2; wi++) {
        if (!all_warns[wi][0]) continue;
        char *p = all_warns[wi];
        while (*p) {
            char *comma = strchr(p, ',');
            if (comma) *comma = '\0';
            if (*p) {
                char ew[200];
                json_escape(p, ew, sizeof(ew));
                ww += (size_t)snprintf(warn_j + ww, sizeof(warn_j) - ww, "%s\"%s\"", wfirst ? "" : ",", ew);
                wfirst = false;
            }
            if (!comma) break;
            p = comma + 1;
        }
    }
    snprintf(warn_j + ww, sizeof(warn_j) - ww, "]");

    char st_fields[8192];
    drec_build_status_fields(&cfg, imdb_id, st_fields, sizeof(st_fields));
    int rated_n = rated.count, dis_n = dis.count;
    drec_ttset_free(&rated);
    drec_dis_free(&dis);
    secure_zero(&cfg, sizeof(cfg));

    long long now = (long long)time(NULL);
    size_t out_cap = ilen + strlen(st_fields) + strlen(facets_j) + strlen(prof_j) + 1024;
    char *cache_json = malloc(out_cap);
    if (!cache_json) {
        free(items_j);
        snprintf(err_out, esz, "oom");
        return false;
    }
    int cl = snprintf(cache_json, out_cap,
        "{\"ok\":true,\"cached\":true,\"stale\":false,\"updated_at\":%lld,"
        "\"count\":%d,\"consensus_count\":%d,\"rated_excluded\":%d,\"dismissed_count\":%d,"
        "\"warnings\":%s,%s,\"profile\":%s,\"interests_facets\":%s,\"items\":[%s]}",
        now, n_out, consensus_cnt, rated_n, dis_n,
        warn_j, st_fields, prof_j, facets_j, items_j);
    free(items_j);
    if (cl <= 0 || (size_t)cl >= out_cap) {
        free(cache_json);
        snprintf(err_out, esz, "oom");
        return false;
    }

    char cdir[544], cpath[600];
    drec_cache_dir(cdir, sizeof(cdir));
    drec_cache_path(cpath, sizeof(cpath));
    (void)drec_write_atomic_0600(cdir, cpath, cache_json, (size_t)cl, false);

    *json_out = cache_json;
    *json_len_out = (size_t)cl;
    return true;
}

/* ---- HTTP Handlers ---- */

static void handle_debrid_recs_get(int fd, const char *qs) {
    char sum_s[8] = "";
    bool summary = (qs && query_param(qs, "summary", sum_s, sizeof(sum_s)) && strcmp(sum_s, "1") == 0);

    DrecConfig cfg;
    drec_cfg_load(&cfg);
    char imdb_id[32] = "";
    imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));
    char st_fields[8192];
    drec_build_status_fields(&cfg, imdb_id, st_fields, sizeof(st_fields));
    bool ic = false, ar = false;
    bool conf = drec_cfg_is_configured(&cfg, imdb_id, &ic, &ar);
    secure_zero(&cfg, sizeof(cfg));

    DrecDismissed dis;
    drec_dis_load(&dis);

    char cpath[600];
    drec_cache_path(cpath, sizeof(cpath));
    struct stat st;
    if (stat(cpath, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 2 && st.st_size <= DREC_CACHE_MAX) {
        int cfd = open(cpath, O_RDONLY | O_NOFOLLOW);
        if (cfd >= 0) {
            char *buf = malloc((size_t)st.st_size + 1);
            if (buf) {
                ssize_t nr = read(cfd, buf, (size_t)st.st_size);
                close(cfd);
                if (nr > 0) {
                    buf[nr] = '\0';
                    const char *end = buf + nr;
                    double upd_d = 0, rated_d = 0;
                    (void)srec_j_num(buf, end, "updated_at", &upd_d);
                    (void)srec_j_num(buf, end, "rated_excluded", &rated_d);
                    bool stale = drec_is_stale((long long)upd_d);

                    char warn_raw[512] = "[]";
                    const char *we = NULL, *wv = srec_j_find_val(buf, end, "warnings", &we);
                    if (wv && *wv == '[' && (size_t)(we - wv) < sizeof(warn_raw)) {
                        memcpy(warn_raw, wv, (size_t)(we - wv));
                        warn_raw[we - wv] = '\0';
                    }
                    char prof_raw[8192] = "{}";
                    const char *pe = NULL, *pv = srec_j_find_val(buf, end, "profile", &pe);
                    if (pv && *pv == '{' && (size_t)(pe - pv) < sizeof(prof_raw)) {
                        memcpy(prof_raw, pv, (size_t)(pe - pv));
                        prof_raw[pe - pv] = '\0';
                    }
                    char facets_raw[4096] = "[]";
                    const char *fe = NULL, *fv = srec_j_find_val(buf, end, "interests_facets", &fe);
                    if (fv && *fv == '[' && (size_t)(fe - fv) < sizeof(facets_raw)) {
                        memcpy(facets_raw, fv, (size_t)(fe - fv));
                        facets_raw[fe - fv] = '\0';
                    }

                    const char *ie = NULL, *items_v = srec_j_find_val(buf, end, "items", &ie);
                    char *filtered = summary ? NULL : malloc((size_t)nr + 1);
                    size_t flen = 0;
                    int cnt = 0, cons = 0;
                    if (conf && items_v && *items_v == '[') {
                        const char *it_e = NULL;
                        for (const char *it = vj_arr_first(items_v, ie, &it_e); it; it = vj_arr_next(it_e, ie, &it_e)) {
                            if (*it != '{') continue;
                            char iid[28] = "";
                            if (!srec_j_str(it, it_e, "id", iid, sizeof(iid))) continue;
                            if (drec_dis_has(&dis, iid)) continue;
                            double sc_d = 1;
                            (void)srec_j_num(it, it_e, "source_count", &sc_d);
                            cnt++;
                            if ((int)sc_d >= 2) cons++;
                            if (filtered) {
                                size_t il = (size_t)(it_e - it);
                                if (cnt > 1) filtered[flen++] = ',';
                                memcpy(filtered + flen, it, il);
                                flen += il;
                            }
                        }
                    }
                    if (filtered) filtered[flen] = '\0';

                    size_t out_cap = (filtered ? flen : 0) + strlen(st_fields) + strlen(prof_raw) + strlen(facets_raw) + 1024;
                    char *out = malloc(out_cap);
                    if (out) {
                        int ol = summary
                            ? snprintf(out, out_cap,
                                "{\"ok\":true,\"cached\":%s,\"stale\":%s,\"updated_at\":%lld,"
                                "\"count\":%d,\"consensus_count\":%d,\"rated_excluded\":%d,\"dismissed_count\":%d,"
                                "\"warnings\":%s,%s,\"profile\":%s}",
                                conf ? "true" : "false", stale ? "true" : "false", (long long)upd_d,
                                cnt, cons, (int)rated_d, dis.count, warn_raw, st_fields, prof_raw)
                            : snprintf(out, out_cap,
                                "{\"ok\":true,\"cached\":%s,\"stale\":%s,\"updated_at\":%lld,"
                                "\"count\":%d,\"consensus_count\":%d,\"rated_excluded\":%d,\"dismissed_count\":%d,"
                                "\"warnings\":%s,%s,\"profile\":%s,\"interests_facets\":%s,\"items\":[%s]}",
                                conf ? "true" : "false", stale ? "true" : "false", (long long)upd_d,
                                cnt, cons, (int)rated_d, dis.count, warn_raw, st_fields, prof_raw, facets_raw,
                                filtered ? filtered : "");
                        free(filtered); free(buf); drec_dis_free(&dis);
                        if (ol > 0 && (size_t)ol < out_cap) {
                            send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, (size_t)ol);
                            free(out);
                            return;
                        }
                        free(out);
                    } else { free(filtered); free(buf); }
                } else free(buf);
            } else close(cfd);
        }
    }

    char out[9216];
    snprintf(out, sizeof(out), summary
        ? "{\"ok\":true,\"cached\":false,\"stale\":%s,\"count\":0,\"consensus_count\":0,\"rated_excluded\":0,\"dismissed_count\":%d,\"updated_at\":0,\"warnings\":[],%s,\"profile\":{}}"
        : "{\"ok\":true,\"cached\":false,\"stale\":%s,\"count\":0,\"consensus_count\":0,\"rated_excluded\":0,\"dismissed_count\":%d,\"updated_at\":0,\"warnings\":[],%s,\"profile\":{},\"interests_facets\":[],\"items\":[]}",
        conf ? "true" : "false", dis.count, st_fields);
    drec_dis_free(&dis);
    send_json(fd, 200, "OK", out);
}

static bool drec_apply_bool_field(const char *body, const char *bend, const char *key, int *dst) {
    const char *v = srec_j_find_val(body, bend, key, NULL);
    if (!v) return false;
    long iv = 0;
    if (json_get_int(body, key, &iv)) { *dst = iv ? 1 : 0; return true; }
    if (strncmp(v, "true", 4) == 0) { *dst = 1; return true; }
    if (strncmp(v, "false", 5) == 0) { *dst = 0; return true; }
    return false;
}

static bool drec_apply_ai_overrides(DrecConfig *cfg, const char *body, char *err_out, size_t esz) {
    if (!body) return true;
    const char *bend = body + strlen(body);
    char tmp[300];
    if (srec_j_find_val(body, bend, "ai_provider", NULL) && json_get_str(body, "ai_provider", tmp, sizeof(tmp)) && tmp[0]) {
        if (!drec_valid_provider(tmp)) { snprintf(err_out, esz, "invalid_ai_provider"); return false; }
        drec_copy(cfg->ai_provider, sizeof(cfg->ai_provider), tmp);
    }
    if (srec_j_find_val(body, bend, "ai_base_url", NULL) && json_get_str(body, "ai_base_url", tmp, sizeof(tmp))) {
        if (tmp[0] && !drec_valid_custom_url(tmp)) { snprintf(err_out, esz, "invalid_ai_base_url"); return false; }
        drec_copy(cfg->ai_base_url, sizeof(cfg->ai_base_url), tmp);
    }
    int clear_k = 0;
    if (drec_apply_bool_field(body, bend, "clear_ai_key", &clear_k) && clear_k) {
        secure_zero(cfg->ai_api_key, sizeof(cfg->ai_api_key));
    } else if (json_get_str(body, "ai_api_key", tmp, sizeof(tmp)) && tmp[0]) {
        if (!drec_valid_secret(tmp, sizeof(cfg->ai_api_key))) {
            secure_zero(tmp, sizeof(tmp));
            snprintf(err_out, esz, "invalid_ai_api_key");
            return false;
        }
        drec_copy(cfg->ai_api_key, sizeof(cfg->ai_api_key), tmp);
    }
    secure_zero(tmp, sizeof(tmp));
    if (srec_j_find_val(body, bend, "ai_model", NULL) && json_get_str(body, "ai_model", tmp, sizeof(tmp))) {
        drec_sanitize_line(tmp, cfg->ai_model, sizeof(cfg->ai_model));
    }
    return true;
}

static void handle_debrid_recs_config(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }

    char lpath[600];
    drec_lock_path(lpath, sizeof(lpath));
    int lfd = drec_lock_open(lpath, false);
    if (lfd < 0) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"lock_failed\"}"); return; }

    DrecConfig cfg;
    drec_cfg_load(&cfg);
    const char *bend = body + strlen(body);
    char tmp[600];
    long lv = 0;
    double dv = 0;

    (void)drec_apply_bool_field(body, bend, "imdb_recs", &cfg.imdb_recs);
    (void)drec_apply_bool_field(body, bend, "ai_enabled", &cfg.ai_enabled);
    (void)drec_apply_bool_field(body, bend, "ai_rerank", &cfg.ai_rerank);

    if (srec_j_find_val(body, bend, "preset", NULL) && json_get_str(body, "preset", tmp, sizeof(tmp))) {
        if (strcmp(tmp, "balanced") == 0 || strcmp(tmp, "niche") == 0 ||
            strcmp(tmp, "acclaimed") == 0 || strcmp(tmp, "mainstream") == 0 || strcmp(tmp, "custom") == 0)
            drec_copy(cfg.preset, sizeof(cfg.preset), tmp);
    }
    if (json_get_int(body, "niche_level", &lv)) {
        if (lv < 0) lv = 0;
        if (lv > 100) lv = 100;
        cfg.niche_level = (int)lv;
    }
    if (srec_j_find_val(body, bend, "budget_pref", NULL) && json_get_str(body, "budget_pref", tmp, sizeof(tmp))) {
        if (strcmp(tmp, "any") == 0 || strcmp(tmp, "low") == 0 || strcmp(tmp, "ultralow") == 0)
            drec_copy(cfg.budget_pref, sizeof(cfg.budget_pref), tmp);
    }
    if (srec_j_num(body, bend, "min_rating", &dv) && dv >= 5.0 && dv <= 8.5) cfg.min_rating = dv;
    if (json_get_int(body, "min_metascore", &lv)) {
        if (lv < 0) lv = 0;
        if (lv > 85) lv = 85;
        cfg.min_metascore = (int)lv;
    }
    if (srec_j_find_val(body, bend, "pin_interests", NULL) && json_get_str(body, "pin_interests", tmp, sizeof(tmp)))
        drec_sanitize_line(tmp, cfg.pin_interests, sizeof(cfg.pin_interests));
    if (srec_j_find_val(body, bend, "block_interests", NULL) && json_get_str(body, "block_interests", tmp, sizeof(tmp)))
        drec_sanitize_line(tmp, cfg.block_interests, sizeof(cfg.block_interests));
    if (srec_j_find_val(body, bend, "pin_directors", NULL) && json_get_str(body, "pin_directors", tmp, sizeof(tmp)))
        drec_sanitize_line(tmp, cfg.pin_directors, sizeof(cfg.pin_directors));
    if (srec_j_find_val(body, bend, "block_directors", NULL) && json_get_str(body, "block_directors", tmp, sizeof(tmp)))
        drec_sanitize_line(tmp, cfg.block_directors, sizeof(cfg.block_directors));
    if (srec_j_find_val(body, bend, "taste_notes", NULL) && json_get_str(body, "taste_notes", tmp, sizeof(tmp)))
        drec_sanitize_line(tmp, cfg.taste_notes, sizeof(cfg.taste_notes));

    char err[64] = "";
    if (!drec_apply_ai_overrides(&cfg, body, err, sizeof(err))) {
        secure_zero(&cfg, sizeof(cfg));
        drec_lock_close(lfd);
        char out[128];
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", err);
        send_json(fd, 400, "Bad Request", out);
        return;
    }
    if (!drec_cfg_save(&cfg)) {
        secure_zero(&cfg, sizeof(cfg));
        drec_lock_close(lfd);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    drec_lock_close(lfd);

    char imdb_id[32] = "";
    imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));
    char st_fields[8192], out[8400];
    drec_build_status_fields(&cfg, imdb_id, st_fields, sizeof(st_fields));
    secure_zero(&cfg, sizeof(cfg));
    snprintf(out, sizeof(out), "{\"ok\":true,%s}", st_fields);
    send_json(fd, 200, "OK", out);
}

static void handle_debrid_recs_ai_models(int fd, const char *body) {
    DrecConfig cfg;
    drec_cfg_load(&cfg);
    char err[128] = "";
    if (!drec_apply_ai_overrides(&cfg, body, err, sizeof(err))) {
        secure_zero(&cfg, sizeof(cfg));
        char out[160];
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", err);
        send_json(fd, 400, "Bad Request", out);
        return;
    }
    char base[280];
    bool allow_lan = false;
    if (!drec_ai_resolve_base(&cfg, base, sizeof(base), &allow_lan)) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_ai_base_url\"}");
        return;
    }
    char url[340], hdr[1024];
    snprintf(url, sizeof(url), "%s/models", base);
    drec_ai_headers(&cfg, base, hdr, sizeof(hdr));
    secure_zero(&cfg, sizeof(cfg));

    drec_copy(g_drec_ai_active_base, sizeof(g_drec_ai_active_base), base);
    size_t rlen = 0;
    int code = 0;
    uint8_t *resp = korra_http_req_ex("GET", url, hdr, NULL, 0, DREC_AI_MAX_RESP, &rlen, &code,
                                      NULL, 0, true, drec_ai_url_allowed, 20, allow_lan, err, sizeof(err));
    g_drec_ai_active_base[0] = '\0';
    secure_zero(hdr, sizeof(hdr));

    if (!resp) {
        char eerr[200], out[280];
        json_escape(err[0] ? err : "fetch_failed", eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", eerr);
        send_json(fd, 502, "Bad Gateway", out);
        return;
    }
    if (code < 200 || code >= 300) {
        free(resp);
        char out[96];
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"ai_http_%d\"}", code);
        send_json(fd, 502, "Bad Gateway", out);
        return;
    }

    char *models_j = malloc(32768);
    if (!models_j) { free(resp); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t mw = 0;
    mw += (size_t)snprintf(models_j + mw, 32768 - mw, "{\"ok\":true,\"models\":[");
    int cnt = 0;
    const char *rs = (const char *)resp, *rend = rs + rlen;
    const char *de = NULL, *data = srec_j_find_val(rs, rend, "data", &de);
    if (data && *data == '[') {
        const char *it_e = NULL;
        for (const char *it = vj_arr_first(data, de, &it_e); it && cnt < 200 && mw + 280 < 32768; it = vj_arr_next(it_e, de, &it_e)) {
            char mid[128] = "", emid[260];
            if (srec_j_str(it, it_e, "id", mid, sizeof(mid)) && mid[0]) {
                json_escape(mid, emid, sizeof(emid));
                mw += (size_t)snprintf(models_j + mw, 32768 - mw, "%s\"%s\"", cnt ? "," : "", emid);
                cnt++;
            }
        }
    }
    snprintf(models_j + mw, 32768 - mw, "]}");
    free(resp);
    send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, models_j, strlen(models_j));
    free(models_j);
}

static void handle_debrid_recs_ai_test(int fd, const char *body) {
    DrecConfig cfg;
    drec_cfg_load(&cfg);
    char err[128] = "";
    if (!drec_apply_ai_overrides(&cfg, body, err, sizeof(err))) {
        secure_zero(&cfg, sizeof(cfg));
        char out[160];
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", err);
        send_json(fd, 400, "Bad Request", out);
        return;
    }
    if (!drec_ai_is_ready(&cfg)) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"ai_not_configured\"}");
        return;
    }
    struct timespec t0, t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    char reply[2048];
    bool ok = drec_ai_chat(&cfg, "Return strict JSON only.", "Reply with {\"ok\":true}",
                           512, reply, sizeof(reply), err, sizeof(err));
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    long long ms = (long long)(t1.tv_sec - t0.tv_sec) * 1000LL + (long long)(t1.tv_nsec - t0.tv_nsec) / 1000000LL;
    char emod[270], out[512];
    json_escape(cfg.ai_model, emod, sizeof(emod));
    secure_zero(&cfg, sizeof(cfg));
    if (ok) {
        snprintf(out, sizeof(out), "{\"ok\":true,\"model\":\"%s\",\"latency_ms\":%lld}", emod, ms);
        send_json(fd, 200, "OK", out);
    } else {
        char eerr[200];
        json_escape(err[0] ? err : "ai_test_failed", eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\",\"latency_ms\":%lld}", eerr, ms);
        send_json(fd, 502, "Bad Gateway", out);
    }
}

static void handle_debrid_recs_refresh(int fd) {
    DrecConfig cfg;
    drec_cfg_load(&cfg);
    char imdb_id[32] = "";
    imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));
    bool ic = false, ar = false;
    bool conf = drec_cfg_is_configured(&cfg, imdb_id, &ic, &ar);
    secure_zero(&cfg, sizeof(cfg));
    if (!conf) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"not_configured\"}");
        return;
    }

    char rlpath[600];
    drec_refresh_lock_path(rlpath, sizeof(rlpath));
    int rlfd = drec_lock_open(rlpath, true);
    if (rlfd < 0) {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"refresh_in_progress\"}");
        return;
    }

    bool in_worker = false;
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            drec_lock_close(rlfd);
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            drec_lock_close(rlfd);
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
            drec_lock_close(rlfd);
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        g_client_conn.keep_alive = false;
        in_worker = true;
    }

    char *json = NULL;
    size_t jlen = 0;
    char err[128] = "";
    if (drec_refresh_all(&json, &jlen, err, sizeof(err))) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, json, jlen);
        free(json);
    } else {
        char eerr[260], out[384];
        json_escape(err[0] ? err : "refresh_failed", eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\"}", eerr);
        send_json(fd, 502, "Bad Gateway", out);
    }
    drec_lock_close(rlfd);

    if (in_worker) {
#ifdef KORRA_TLS
        if (g_client_conn.is_tls && g_client_conn.tls) {
            (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
            gnutls_deinit(g_client_conn.tls);
        }
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
}

static void handle_debrid_recs_dismiss(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    long reset = 0;
    if (json_get_int(body, "reset", &reset) && reset == 1) {
        char dpath[600];
        drec_dismissed_path(dpath, sizeof(dpath));
        (void)unlink(dpath);
        send_json(fd, 200, "OK", "{\"ok\":true,\"dismissed_count\":0}");
        return;
    }
    char id[28] = "";
    if (!json_get_str(body, "id", id, sizeof(id)) || !imdb_wl_valid_tt(id)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_id\"}");
        return;
    }
    DrecDismissed dis;
    drec_dis_load(&dis);
    if (!drec_dis_add_save(&dis, id)) {
        drec_dis_free(&dis);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    int dcnt = dis.count;
    drec_dis_free(&dis);
    char out[96];
    snprintf(out, sizeof(out), "{\"ok\":true,\"dismissed_count\":%d}", dcnt);
    send_json(fd, 200, "OK", out);
}

#endif /* KORRA_DEBRID_RECS_INC */
