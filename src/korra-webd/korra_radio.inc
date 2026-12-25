/* korra_radio.inc — Offline Artist Radio, Style Radio & Mood Radio engine.
 *
 * Included into korra-webd.c (shared by OpenSubsonic /rest/ and Web UI /api/music/radio).
 * Operates directly over korra_music_mmap_tracks() + optional album-first radio-meta.tsv
 * (stat-cached, zero permanent RAM when absent).
 *
 * Homonym-safe by design:
 *  - Album-level styles, moods, BPM, disambiguated artist_key (mb:<uuid>/dz:<id>), and
 *    similar_artists are anchored strictly to folder_id.
 *  - Homonymous artists (e.g. Celeste [Black Metal/Sludge] vs Celeste [Soul/Pop],
 *    Whitehorse [Sludge/Doom] vs Whitehorse [Indie Folk/Country]) form separate sonic
 *    profiles and pass through a Tag-Coherence Gate before any external similarity edge
 *    is accepted.
 */

#include <math.h>

typedef bool (*korra_radio_bool_fn)(const char *track_id);
typedef int64_t (*korra_radio_time_fn)(const char *track_id);

typedef struct {
    char     slug[32];
    char     label[48];
    uint32_t track_count;
    bool     custom;
} korra_radio_mood_info_t;

typedef struct {
    char     name[64];
    uint32_t song_count;
    uint32_t album_count;
} korra_radio_genre_info_t;

typedef struct {
    char     artist_id[20];
    char     name[128];
    uint32_t album_count;
    char     cover_id[17];
    double   score;
} korra_radio_similar_artist_t;

typedef struct {
    const char *slug;
    const char *label;
    const char *keywords; /* pipe-delimited lowercase substrings */
    uint16_t    bpm_min;
    uint16_t    bpm_max;
    uint16_t    year_min;
    uint16_t    year_max;
    bool        in_mood_list; /* true for mood stations; false for legacy style/era aliases */
} korra_mood_def_t;

static const korra_mood_def_t k_korra_moods[] = {
    { "chill", "Chill",
      "chill|ambient|downtempo|lo-fi|lofi|trip-hop|triphop|chillout|lounge|bossa|dream pop|dreampop|shoegaze|new age|dub|balearic|chillwave|easy listening|relax|calm|mellow|soothing|peaceful|laid-back|tranquil|trippy",
      55, 105, 0, 0, true },
    { "energetic", "Energetic",
      "energetic|rock|punk|metal|drum and bass|drum & bass|dnb|techno|house|edm|electro|dance|hardcore|ska|funk|disco|power|up-tempo|breakbeat|big beat|trance|rave|fierce|driving|aggressive|brutal|intense|explosive|fiery|cathartic",
      122, 220, 0, 0, true },
    { "focus", "Focus",
      "focus|study|instrumental|classical|piano|ambient|soundtrack|score|minimal|post-rock|post rock|neoclassical|idm|baroque|chamber|modern classical|drone|meditative|hypnotic|atmospheric",
      0, 0, 0, 0, true },
    { "melancholic", "Melancholic",
      "melanchol|sad|shoegaze|slowcore|emo|goth|darkwave|blues|post-punk|post punk|grunge|doom|folk|singer-songwriter|ballad|dream pop|chamber pop|wistful|somber|bittersweet|depressive|gloomy|bleak|poignant|reflective|yearning",
      0, 0, 0, 0, true },
    { "dark", "Dark",
      "dark|industrial|ebm|witch house|black metal|sludge|doom|post-metal|blackened|goth|darkwave|noise|dark ambient|trip-hop|synthwave|coldwave|minimal wave|brooding|ominous|intense|sinister|haunting|eerie|bleak|creepy|confrontational|grim|menacing",
      0, 0, 0, 0, true },
    { "upbeat", "Upbeat",
      "upbeat|happy|joy|summer|pop|funk|disco|soul|reggae|ska|indie pop|synthpop|nu-disco|motown|swing|tropical|afrobeat|groove|party|feel-good|bright|sunny|uplifting|good natured|cheerful|playful|lively",
      105, 145, 0, 0, true },
    { "late-night", "Late Night",
      "late night|nocturn|jazz|trip-hop|downtempo|deep house|r&b|rnb|neo-soul|lo-fi|lofi|ambient|synthwave|chillwave|acid jazz|smooth|velvet|midnight|vaporwave|dub techno|intimate|sensual|lush",
      65, 118, 0, 0, true },
    { "acoustic", "Acoustic",
      "acoustic|folk|unplugged|americana|country|bluegrass|singer-songwriter|bossa|classical guitar|chamber|indie folk|roots|celtic|flamenco",
      0, 0, 0, 0, false },
    { "workout", "Workout",
      "workout|gym|hip-hop|hip hop|rap|trap|metal|hard rock|punk|hardcore|sludge|techno|house|dnb|drum and bass|big beat|breakbeat|industrial|aggressive|hype|driving|pump|furious",
      125, 220, 0, 0, true },
    { "retro", "Retro",
      "retro|classic rock|oldies|70s|80s|90s|synthpop|new wave|post-punk|disco|motown|soul|funk|grunge|britpop|glam|psychedelic|vintage|boogie|nostalgic",
      0, 0, 1950, 1999, false },
};
#define KORRA_BUILTIN_MOODS (sizeof(k_korra_moods) / sizeof(k_korra_moods[0]))

/* Macro style families for Tag-Coherence Gate (blocks cross-homonym links e.g. Metal vs Soul/Country) */
static const char *const k_korra_macro_kw[10] = {
    "metal|sludge|doom|blackened|hardcore|grind|crust|punk|thrash|death|screamo|mathcore|metalcore|post-metal|stoner|heavy",
    "rock|indie rock|alternative rock|shoegaze|post-rock|post-punk|grunge|britpop|psychedelic|prog|garage|emo|slowcore|new wave|noise rock",
    "electronic|ambient|downtempo|idm|techno|house|dnb|drum and bass|trance|synthwave|trip-hop|lo-fi|lofi|dubstep|electro|psybient|chillwave|vaporwave|edm|drone",
    "pop|soul|r&b|rnb|neo-soul|disco|funk|motown|synthpop|dream pop|chamber pop|dance|adult contemporary|singer-songwriter",
    "jazz|blues|swing|bebop|bossa|fusion|acid jazz|smooth jazz|avant-garde jazz",
    "folk|country|americana|bluegrass|acoustic|roots|celtic|alt-country|indie folk|western|honky",
    "hip-hop|hip hop|rap|trap|boom bap|grime|phonk",
    "classical|baroque|orchestral|chamber|opera|neoclassical|soundtrack|score|piano|choral|symphony",
    "reggae|dub|ska|rocksteady|dancehall|afrobeat|latin|salsa|flamenco|world",
    "industrial|goth|darkwave|ebm|coldwave|noise|dark ambient|witch house|post-industrial|power electronics"
};

/* ---- Stat-cached album-level radio-meta.tsv store ---- */

#define RADIO_META_MAX 8192

typedef struct {
    char        folder_id[17];
    uint16_t    bpm_avg;
    uint64_t    folder_h;
    const char *artist_key;
    const char *artist_label;
    const char *styles;
    const char *moods;
    const char *similar;
    const char *sources;
} radio_meta_rec_t;

typedef struct {
    radio_meta_rec_t *items;
    size_t            len;
    size_t            cap;
    char             *arena;
    size_t            arena_sz;
    int32_t          *htab;
    size_t            hcap;
    ino_t             ino;
    time_t            mtime;
    off_t             sz;
    int64_t           last_used_ms;
    bool              loaded;
} radio_meta_store_t;

static radio_meta_store_t g_radio_meta = {0};

static void korra_radio_meta_free(void) {
    free(g_radio_meta.items); g_radio_meta.items = NULL;
    free(g_radio_meta.arena); g_radio_meta.arena = NULL;
    free(g_radio_meta.htab);  g_radio_meta.htab = NULL;
    g_radio_meta.len = g_radio_meta.cap = g_radio_meta.arena_sz = g_radio_meta.hcap = 0;
    g_radio_meta.ino = 0; g_radio_meta.mtime = 0; g_radio_meta.sz = 0;
    g_radio_meta.loaded = false;
}

static bool korra_radio_meta_reap_idle(int64_t max_idle_sec) {
    if (!g_radio_meta.items && !g_radio_meta.arena) return false;
    int64_t now_ms = mono_now_ms();
    if (g_radio_meta.last_used_ms > 0 && now_ms - g_radio_meta.last_used_ms < max_idle_sec * 1000LL)
        return false;
    korra_radio_meta_free();
    return true;
}

static const char *radio_cap_col(char *s, size_t max_len, const char *empty) {
    if (!s || !s[0]) return empty;
    size_t n = strlen(s);
    if (n > max_len) s[max_len] = '\0';
    return s;
}

static void korra_radio_meta_load(void) {
    g_radio_meta.last_used_ms = mono_now_ms();
    char cdir[540], path[600];
    web_music_cache_dir(cdir, sizeof(cdir));
    snprintf(path, sizeof(path), "%.540s/radio-meta.tsv", cdir);
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0 || st.st_size > 16 * 1024 * 1024) {
        korra_radio_meta_free();
        g_radio_meta.loaded = true;
        return;
    }
    if (g_radio_meta.loaded && g_radio_meta.ino == st.st_ino &&
        g_radio_meta.mtime == st.st_mtime && g_radio_meta.sz == st.st_size) return;

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) { g_radio_meta.loaded = true; return; }
    size_t fsz = (size_t)st.st_size;
    /* arena[0] == '\0' serves as the shared empty string for all missing columns */
    char *arena = malloc(fsz + 2);
    if (!arena) { close(fd); return; }
    arena[0] = '\0';
    size_t got = 0;
    while (got < fsz) {
        ssize_t n = read(fd, arena + 1 + got, fsz - got);
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        got += (size_t)n;
    }
    close(fd);
    arena[1 + got] = '\0';

    korra_radio_meta_free();
    g_radio_meta.arena = arena;
    g_radio_meta.arena_sz = fsz + 2;
    const char *empty = &arena[0];

    char *cur = arena + 1;
    char *end = arena + 1 + got;
    while (cur < end && g_radio_meta.len < RADIO_META_MAX) {
        char *nl = memchr(cur, '\n', (size_t)(end - cur));
        char *line = cur;
        if (nl) {
            *nl = '\0';
            if (nl > line && nl[-1] == '\r') nl[-1] = '\0';
            cur = nl + 1;
        } else {
            size_t rl = (size_t)(end - line);
            if (rl > 0 && line[rl - 1] == '\r') line[rl - 1] = '\0';
            cur = end;
        }
        if (!line[0] || line[0] == '#') continue;
        char *cols[9] = {0};
        char *p = line;
        for (int c = 0; c < 9; c++) {
            cols[c] = p;
            char *t = strchr(p, '\t');
            if (!t) break;
            *t = '\0';
            p = t + 1;
        }
        if (!cols[0] || strlen(cols[0]) != 16) continue;
        if (g_radio_meta.len >= g_radio_meta.cap) {
            size_t nc = g_radio_meta.cap ? g_radio_meta.cap * 2 : 64;
            if (nc > RADIO_META_MAX) nc = RADIO_META_MAX;
            radio_meta_rec_t *ni = realloc(g_radio_meta.items, nc * sizeof(radio_meta_rec_t));
            if (!ni) break;
            g_radio_meta.items = ni; g_radio_meta.cap = nc;
        }
        radio_meta_rec_t *r = &g_radio_meta.items[g_radio_meta.len++];
        memset(r, 0, sizeof(*r));
        memcpy(r->folder_id, cols[0], 16);
        r->folder_id[16] = '\0';
        r->folder_h = korra_music_fnv1a(r->folder_id, 16);
        r->artist_key   = radio_cap_col(cols[1], 47, empty);
        r->artist_label = radio_cap_col(cols[2], 47, empty);
        r->styles       = radio_cap_col(cols[3], 255, empty);
        r->moods        = radio_cap_col(cols[4], 159, empty);
        r->similar     = radio_cap_col(cols[5], 511, empty);
        r->bpm_avg      = cols[6] ? (uint16_t)atoi(cols[6]) : 0;
        r->sources      = radio_cap_col(cols[7], 31, empty);
    }
    if (g_radio_meta.len > 0 && g_radio_meta.len < g_radio_meta.cap) {
        radio_meta_rec_t *sh = realloc(g_radio_meta.items, g_radio_meta.len * sizeof(radio_meta_rec_t));
        if (sh) { g_radio_meta.items = sh; g_radio_meta.cap = g_radio_meta.len; }
    }

    /* Rebuild open-addressing hash index by folder_id */
    size_t hc = 128;
    while (hc < g_radio_meta.len * 2 + 16) hc *= 2;
    int32_t *nh = malloc(hc * sizeof(int32_t));
    if (nh) {
        memset(nh, 0xFF, hc * sizeof(int32_t));
        for (size_t i = 0; i < g_radio_meta.len; i++) {
            size_t slot = (size_t)(g_radio_meta.items[i].folder_h & (hc - 1));
            while (nh[slot] >= 0) slot = (slot + 1) & (hc - 1);
            nh[slot] = (int32_t)i;
        }
        free(g_radio_meta.htab);
        g_radio_meta.htab = nh;
        g_radio_meta.hcap = hc;
    }
    g_radio_meta.ino = st.st_ino;
    g_radio_meta.mtime = st.st_mtime;
    g_radio_meta.sz = st.st_size;
    g_radio_meta.last_used_ms = mono_now_ms();
    g_radio_meta.loaded = true;
}

static const radio_meta_rec_t *korra_radio_meta_get(const char *folder_id) {
    if (!folder_id || !folder_id[0] || !g_radio_meta.htab || g_radio_meta.len == 0) return NULL;
    g_radio_meta.last_used_ms = mono_now_ms();
    uint64_t fh = korra_music_fnv1a(folder_id, strlen(folder_id));
    size_t mask = g_radio_meta.hcap - 1;
    size_t slot = (size_t)(fh & mask);
    while (g_radio_meta.htab[slot] >= 0) {
        const radio_meta_rec_t *r = &g_radio_meta.items[g_radio_meta.htab[slot]];
        if (r->folder_h == fh && strcmp(r->folder_id, folder_id) == 0) return r;
        slot = (slot + 1) & mask;
    }
    return NULL;
}

/* ---- Deterministic IDs & string helpers ---- */

static const char *korra_radio_track_artist(const korra_track_t *t) {
    if (t->album_artist[0]) return t->album_artist;
    if (t->artist[0]) return t->artist;
    return "Unknown Artist";
}

static void korra_radio_norm_lower(const char *src, char *out, size_t osz) {
    if (!osz) return;
    if (!src) { out[0] = '\0'; return; }
    while (*src && (unsigned char)*src <= ' ') src++;
    size_t w = 0;
    for (; *src && w + 1 < osz; src++) {
        unsigned char c = (unsigned char)*src;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        out[w++] = (char)c;
    }
    while (w > 0 && (unsigned char)out[w - 1] <= ' ') w--;
    out[w] = '\0';
}

static void korra_radio_artist_id(const char *artist_name, char out[20]) {
    char norm[140];
    korra_radio_norm_lower(artist_name && artist_name[0] ? artist_name : "Unknown Artist", norm, sizeof(norm));
    uint64_t h = korra_music_fnv1a(norm, strlen(norm));
    snprintf(out, 20, "ar-%016llx", (unsigned long long)h);
}

static void korra_radio_album_id(const korra_track_t *t, char out[20]) {
    snprintf(out, 20, "al-%s", t->folder_id);
}

static bool korra_radio_str_icontains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static bool korra_radio_matches_pipe_lower(const char *low_text, const char *pipe_kw) {
    if (!low_text || !low_text[0] || !pipe_kw || !pipe_kw[0]) return false;
    const char *p = pipe_kw;
    while (*p) {
        const char *bar = strchr(p, '|');
        size_t kl = bar ? (size_t)(bar - p) : strlen(p);
        if (kl > 0 && kl < 48) {
            char kw[48];
            memcpy(kw, p, kl);
            kw[kl] = '\0';
            if (strstr(low_text, kw) != NULL) return true;
        }
        if (!bar) break;
        p = bar + 1;
    }
    return false;
}

static bool korra_radio_matches_pipe_keywords(const char *text, const char *pipe_kw) {
    if (!text || !text[0] || !pipe_kw || !pipe_kw[0]) return false;
    char low[512];
    korra_radio_norm_lower(text, low, sizeof(low));
    return korra_radio_matches_pipe_lower(low, pipe_kw);
}

static uint16_t korra_radio_macro_mask_str(const char *text) {
    if (!text || !text[0]) return 0;
    uint16_t m = 0;
    for (size_t i = 0; i < 10; i++) {
        if (korra_radio_matches_pipe_keywords(text, k_korra_macro_kw[i]))
            m |= (uint16_t)(1U << i);
    }
    return m;
}

static uint64_t korra_radio_rng_next(uint64_t *state) {
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static uint64_t korra_radio_rng_seed(void) {
    uint64_t s = 0;
    if (!read_urandom((uint8_t *)&s, sizeof(s)) || s == 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        s = ((uint64_t)ts.tv_sec * 1000000007ULL) ^ ((uint64_t)ts.tv_nsec * 2654435761ULL) ^ (uint64_t)getpid();
        if (!s) s = 0x9e3779b97f4a7c15ULL;
    }
    return s;
}

/* Split multi-valued tag field ("Post-Rock; Ambient / Shoegaze") into up to max_tok normalized tokens */
static size_t korra_radio_split_tokens(const char *raw, char toks[][48], size_t max_tok) {
    if (!raw || !raw[0] || !max_tok) return 0;
    size_t cnt = 0;
    const char *p = raw;
    while (*p && cnt < max_tok) {
        while (*p && (*p == ' ' || *p == '\t' || *p == ';' || *p == ',' || *p == '/' || *p == '|')) p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ';' && *e != ',' && *e != '/' && *e != '|') e++;
        size_t len = (size_t)(e - p);
        while (len > 0 && (unsigned char)p[len - 1] <= ' ') len--;
        if (len > 0) {
            if (len >= 48) len = 47;
            memcpy(toks[cnt], p, len);
            toks[cnt][len] = '\0';
            cnt++;
        }
        p = e;
    }
    return cnt;
}

/* Strict mood whitelist so styles, dates, countries & catalog labels NEVER pollute Mood Radio */
static bool korra_radio_is_valid_mood_tag(const char *tag) {
    if (!tag || !tag[0]) return false;
    static const char *const k_valid_moods[] = {
        "chill", "chillout", "relax", "relaxed", "calm", "mellow", "peaceful", "soothing",
        "laid-back", "tranquil", "warm", "lush", "smooth", "velvet",
        "energetic", "aggressive", "angry", "furious", "fierce", "brutal", "heavy", "driving",
        "intense", "hype", "raw", "chaotic", "visceral", "explosive", "fiery", "cathartic",
        "confrontational", "workout",
        "focus", "study", "meditative", "hypnotic", "atmospheric", "ethereal", "dreamy",
        "spacey", "trippy",
        "melancholic", "melancholy", "sad", "depressive", "somber", "wistful", "bittersweet",
        "gloomy", "bleak", "poignant", "reflective", "yearning", "nostalgic",
        "dark", "ominous", "brooding", "eerie", "haunting", "sinister", "creepy", "grim",
        "menacing", "apocalyptic", "nihilistic", "cold",
        "upbeat", "happy", "joyful", "sunny", "bright", "cheerful", "playful", "good natured",
        "feel-good", "groovy", "party", "fun", "uplifting", "lively", "epic",
        "late night", "nocturnal", "midnight", "sensual", "intimate", "romantic"
    };
    for (size_t i = 0; i < sizeof(k_valid_moods) / sizeof(k_valid_moods[0]); i++) {
        if (strcasecmp(tag, k_valid_moods[i]) == 0) return true;
    }
    return false;
}

/* Normalize a genre/style token: decode ID3v1/Winamp numeric codes like "(138)" or "9",
 * drop placeholder noise ("Other", "Unknown", bare undecodable numbers). */
static bool korra_radio_norm_style_tok(const char *raw, char *out, size_t osz) {
    if (!raw || !raw[0] || !osz) return false;
    const char *p = raw;
    while (*p && (unsigned char)*p <= ' ') p++;
    size_t len = strlen(p);
    while (len > 0 && (unsigned char)p[len - 1] <= ' ') len--;
    if (len == 0 || len >= osz) return false;

    char tmp[64];
    size_t cl = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    memcpy(tmp, p, cl); tmp[cl] = '\0';

    if (tmp[0] == '(' && isdigit((unsigned char)tmp[1])) {
        const char *rp = strchr(tmp, ')');
        if (rp) {
            const char *after = rp + 1;
            while (*after && (unsigned char)*after <= ' ') after++;
            if (*after) {
                memmove(tmp, after, strlen(after) + 1);
            } else {
                const char *nm = korra_music_id3v1_genre(atoi(tmp + 1));
                if (!nm[0]) return false;
                snprintf(tmp, sizeof(tmp), "%.63s", nm);
            }
        }
    } else if (isdigit((unsigned char)tmp[0])) {
        bool all_d = true;
        for (const char *q = tmp; *q; q++) {
            if (!isdigit((unsigned char)*q)) { all_d = false; break; }
        }
        if (all_d) {
            const char *nm = korra_music_id3v1_genre(atoi(tmp));
            if (!nm[0]) return false;
            snprintf(tmp, sizeof(tmp), "%.63s", nm);
        }
    }

    if (!tmp[0] || strcasecmp(tmp, "other") == 0 || strcasecmp(tmp, "unknown") == 0 ||
        strcasecmp(tmp, "none") == 0 || strcasecmp(tmp, "misc") == 0 ||
        strcasecmp(tmp, "genre") == 0 || strcasecmp(tmp, "music") == 0 ||
        strcasecmp(tmp, "unknown genre") == 0) {
        return false;
    }
    if (tmp[0] >= 'a' && tmp[0] <= 'z') tmp[0] = (char)(tmp[0] - ('a' - 'A'));
    snprintf(out, osz, "%.*s", (int)(osz - 1), tmp);
    return true;
}

static void korra_radio_append_tok(char *dst, size_t dsz, const char *tok) {
    if (!dst || !dsz || !tok || !tok[0]) return;
    if (dst[0]) {
        /* Case-insensitive dedup against already appended semicolon tokens */
        const char *p = dst;
        while (*p) {
            while (*p == ' ' || *p == ';') p++;
            const char *e = p;
            while (*e && *e != ';') e++;
            size_t l = (size_t)(e - p);
            while (l > 0 && (unsigned char)p[l - 1] <= ' ') l--;
            if (l == strlen(tok) && strncasecmp(p, tok, l) == 0) return;
            if (!*e) break;
            p = e + 1;
        }
        size_t dl = strlen(dst), tl = strlen(tok);
        if (dl + 2 + tl + 1 >= dsz) return;
        dst[dl++] = ';'; dst[dl++] = ' ';
        memcpy(dst + dl, tok, tl + 1);
    } else {
        snprintf(dst, dsz, "%s", tok);
    }
}

/* Merge local track tags + album-first enriched metadata (decoded & cleaned) */
static void korra_radio_eff_styles(const korra_track_t *t, const radio_meta_rec_t *rm, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    const char *srcs[2] = { t->genre, rm ? rm->styles : NULL };
    for (int s = 0; s < 2; s++) {
        if (!srcs[s] || !srcs[s][0]) continue;
        char toks[12][48];
        size_t nt = korra_radio_split_tokens(srcs[s], toks, 12);
        for (size_t k = 0; k < nt; k++) {
            char norm[64];
            if (korra_radio_norm_style_tok(toks[k], norm, sizeof(norm)))
                korra_radio_append_tok(out, osz, norm);
        }
    }
}

static void korra_radio_eff_moods(const korra_track_t *t, const radio_meta_rec_t *rm, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    const char *srcs[2] = { t->mood, rm ? rm->moods : NULL };
    for (int s = 0; s < 2; s++) {
        if (!srcs[s] || !srcs[s][0]) continue;
        char toks[10][48];
        size_t nt = korra_radio_split_tokens(srcs[s], toks, 10);
        for (size_t k = 0; k < nt; k++) {
            if (!korra_radio_is_valid_mood_tag(toks[k])) continue;
            if (toks[k][0] >= 'a' && toks[k][0] <= 'z') toks[k][0] = (char)(toks[k][0] - ('a' - 'A'));
            korra_radio_append_tok(out, osz, toks[k]);
        }
    }
}

static uint16_t korra_radio_eff_bpm(const korra_track_t *t, const radio_meta_rec_t *rm) {
    if (t->bpm > 0) return t->bpm;
    return rm ? rm->bpm_avg : 0;
}

static double korra_radio_mood_score_pre(const char *eff_s_low, const char *eff_m_low,
                                         int year, uint16_t bpm, const korra_mood_def_t *md) {
    double sc = 0.0;
    if (eff_m_low[0] && (strstr(eff_m_low, md->slug) != NULL ||
                         korra_radio_matches_pipe_lower(eff_m_low, md->keywords))) {
        sc = 1.0;
    }
    if (eff_s_low[0] && korra_radio_matches_pipe_lower(eff_s_low, md->keywords)) {
        if (sc < 0.78) sc = 0.78;
        else sc += 0.15;
    }
    if (md->year_min > 0 && year > 0) {
        if (year >= (int)md->year_min && year <= (int)md->year_max) {
            if (sc < 0.65) sc = 0.65;
            else sc += 0.15;
        }
    }
    if (md->bpm_min > 0 && bpm > 0) {
        if (bpm >= md->bpm_min && bpm <= md->bpm_max) {
            sc += (sc > 0.0) ? 0.22 : 0.45;
        } else if (sc > 0.0) {
            if (bpm > md->bpm_max + 35 || (md->bpm_min > 35 && bpm < md->bpm_min - 35))
                sc *= 0.45;
        }
    }
    return sc > 1.25 ? 1.25 : sc;
}

static double korra_radio_mood_score_def(const korra_track_t *t, const radio_meta_rec_t *rm, const korra_mood_def_t *md) {
    char eff_s[340], eff_m[240], eff_s_low[340], eff_m_low[240];
    korra_radio_eff_styles(t, rm, eff_s, sizeof(eff_s));
    korra_radio_eff_moods(t, rm, eff_m, sizeof(eff_m));
    korra_radio_norm_lower(eff_s, eff_s_low, sizeof(eff_s_low));
    korra_radio_norm_lower(eff_m, eff_m_low, sizeof(eff_m_low));
    int yr = t->year[0] ? atoi(t->year) : 0;
    uint16_t bpm = korra_radio_eff_bpm(t, rm);
    return korra_radio_mood_score_pre(eff_s_low, eff_m_low, yr, bpm, md);
}

static uint16_t korra_radio_mood_mask(const korra_track_t *t, const radio_meta_rec_t *rm) {
    char eff_s[340], eff_m[240], eff_s_low[340], eff_m_low[240];
    korra_radio_eff_styles(t, rm, eff_s, sizeof(eff_s));
    korra_radio_eff_moods(t, rm, eff_m, sizeof(eff_m));
    korra_radio_norm_lower(eff_s, eff_s_low, sizeof(eff_s_low));
    korra_radio_norm_lower(eff_m, eff_m_low, sizeof(eff_m_low));
    int yr = t->year[0] ? atoi(t->year) : 0;
    uint16_t bpm = korra_radio_eff_bpm(t, rm);
    uint16_t mask = 0;
    for (size_t m = 0; m < KORRA_BUILTIN_MOODS; m++) {
        if (korra_radio_mood_score_pre(eff_s_low, eff_m_low, yr, bpm, &k_korra_moods[m]) >= 0.45)
            mask |= (uint16_t)(1U << m);
    }
    return mask;
}

static const korra_mood_def_t *korra_radio_find_mood(const char *seed) {
    if (!seed || !seed[0]) return NULL;
    const char *s = seed;
    if (strncasecmp(s, "mood:", 5) == 0) s += 5;
    while (*s == ' ') s++;
    for (size_t i = 0; i < KORRA_BUILTIN_MOODS; i++) {
        if (strcasecmp(s, k_korra_moods[i].slug) == 0 ||
            strcasecmp(s, k_korra_moods[i].label) == 0) {
            return &k_korra_moods[i];
        }
    }
    return NULL;
}

/* ---- Genre & Mood listing (alphabetical styles, strictly validated moods) ---- */

static int cmp_radio_genre_alpha(const void *a, const void *b) {
    const korra_radio_genre_info_t *ga = (const korra_radio_genre_info_t *)a;
    const korra_radio_genre_info_t *gb = (const korra_radio_genre_info_t *)b;
    return strcasecmp(ga->name, gb->name);
}

static int cmp_radio_genre_pop(const void *a, const void *b) {
    const korra_radio_genre_info_t *ga = (const korra_radio_genre_info_t *)a;
    const korra_radio_genre_info_t *gb = (const korra_radio_genre_info_t *)b;
    if (gb->album_count != ga->album_count) return (gb->album_count > ga->album_count) ? 1 : -1;
    if (gb->song_count != ga->song_count) return (gb->song_count > ga->song_count) ? 1 : -1;
    return strcasecmp(ga->name, gb->name);
}

static bool korra_radio_is_label_noise_genre(const char *s) {
    if (!s || !s[0]) return true;
    /* Drop record labels / catalog-code tags (e.g. "Relapse records", "Raub-039", "Altare Productions") */
    if (korra_radio_str_icontains(s, "records") ||
        korra_radio_str_icontains(s, "recordings") ||
        korra_radio_str_icontains(s, "productions") ||
        korra_radio_str_icontains(s, "discography"))
        return true;
    /* Reject catalog numbers like "Raub-039", "Lp002" (contains a hyphen/letters + >=2 digits, excluding eras like 80s/90s/2000s) */
    int digits = 0;
    bool has_alpha = false;
    for (const char *p = s; *p; p++) {
        if (*p >= '0' && *p <= '9') digits++;
        else if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) has_alpha = true;
    }
    if (digits >= 2 && has_alpha) {
        size_t sl = strlen(s);
        bool era = (sl <= 6 && (s[sl - 1] == 's' || s[sl - 1] == 'S') && s[0] >= '1' && s[0] <= '9');
        if (!era) return true;
    }
    return false;
}

static size_t korra_radio_list_genres(const korra_track_t *tracks, size_t n,
                                      korra_radio_genre_info_t *out, size_t max_out) {
    if (!tracks || !n || !out || !max_out) return 0;
    korra_radio_meta_load();
    size_t cap = 256, cnt = 0, total_albums = 0;
    uint64_t last_global_fh = 0;
    typedef struct {
        korra_radio_genre_info_t info;
        uint64_t                 name_h;
        uint64_t                 last_folder_h;
        uint64_t                 last_artist_h;
        uint32_t                 artist_count;
    } gslot_t;
    gslot_t *slots = calloc(cap, sizeof(gslot_t));
    /* Open-addressing hash table (8192 slots for <=4096 unique genres) -> O(1) lookup */
    const size_t hcap = 8192, hmask = 8191;
    int32_t *htab = malloc(hcap * sizeof(int32_t));
    if (!slots || !htab) { free(slots); free(htab); return 0; }
    memset(htab, 0xFF, hcap * sizeof(int32_t));

    /* Per-album style cache: contiguous tracks in same folder+genre skip re-tokenization */
    char prev_fid[17] = "", prev_genre[64] = "";
    char prev_toks[12][48];
    uint64_t prev_th[12];
    size_t prev_nt = 0;
    uint64_t prev_fh = 0;
    const radio_meta_rec_t *prev_rm = NULL;

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        bool same_fld = (prev_fid[0] && strcmp(tracks[i].folder_id, prev_fid) == 0);
        uint64_t fh = same_fld ? prev_fh : korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        if (fh != last_global_fh) { last_global_fh = fh; total_albums++; }
        const radio_meta_rec_t *rm = same_fld ? prev_rm : korra_radio_meta_get(tracks[i].folder_id);

        if (!same_fld || strcmp(tracks[i].genre, prev_genre) != 0) {
            snprintf(prev_fid, sizeof(prev_fid), "%.16s", tracks[i].folder_id);
            snprintf(prev_genre, sizeof(prev_genre), "%.63s", tracks[i].genre);
            prev_fh = fh;
            prev_rm = rm;
            prev_nt = 0;
            char eff_s[340];
            korra_radio_eff_styles(&tracks[i], rm, eff_s, sizeof(eff_s));
            if (eff_s[0]) {
                char toks[12][48];
                size_t nt = korra_radio_split_tokens(eff_s, toks, 12);
                for (size_t k = 0; k < nt; k++) {
                    if (korra_radio_is_label_noise_genre(toks[k])) continue;
                    bool dup_self = false;
                    for (size_t prev = 0; prev < prev_nt; prev++) {
                        if (strcasecmp(prev_toks[prev], toks[k]) == 0) { dup_self = true; break; }
                    }
                    if (dup_self) continue;
                    char low[48];
                    korra_radio_norm_lower(toks[k], low, sizeof(low));
                    snprintf(prev_toks[prev_nt], sizeof(prev_toks[prev_nt]), "%.47s", toks[k]);
                    prev_th[prev_nt] = korra_music_fnv1a(low, strlen(low));
                    prev_nt++;
                }
            }
        }
        if (prev_nt == 0) continue;

        char anorm[140];
        korra_radio_norm_lower(korra_radio_track_artist(&tracks[i]), anorm, sizeof(anorm));
        uint64_t ah = korra_music_fnv1a(anorm, strlen(anorm));
        for (size_t k = 0; k < prev_nt; k++) {
            uint64_t th = prev_th[k];
            size_t slot = (size_t)(th & hmask);
            int32_t found = -1;
            while (htab[slot] >= 0) {
                int32_t idx = htab[slot];
                if (slots[idx].name_h == th && strcasecmp(slots[idx].info.name, prev_toks[k]) == 0) {
                    found = idx;
                    break;
                }
                slot = (slot + 1) & hmask;
            }
            if (found < 0) {
                if (cnt >= 4096) continue;
                if (cnt >= cap) {
                    size_t ncap = cap * 2;
                    if (ncap > 4096) ncap = 4096;
                    gslot_t *ns = realloc(slots, ncap * sizeof(gslot_t));
                    if (!ns) break;
                    slots = ns; cap = ncap;
                }
                memset(&slots[cnt], 0, sizeof(gslot_t));
                snprintf(slots[cnt].info.name, sizeof(slots[cnt].info.name), "%.63s", prev_toks[k]);
                slots[cnt].name_h = th;
                slots[cnt].info.song_count = 1;
                slots[cnt].info.album_count = 1;
                slots[cnt].artist_count = 1;
                slots[cnt].last_folder_h = fh;
                slots[cnt].last_artist_h = ah;
                htab[slot] = (int32_t)cnt;
                cnt++;
            } else {
                slots[found].info.song_count++;
                if (slots[found].last_folder_h != fh) {
                    slots[found].info.album_count++;
                    slots[found].last_folder_h = fh;
                }
                if (slots[found].last_artist_h != ah) {
                    slots[found].artist_count++;
                    slots[found].last_artist_h = ah;
                }
            }
        }
    }
    free(htab);

    /* Filter out rare single-artist / single-album noise on real libraries (>=30 albums),
     * keep the top `max_out` genres by popularity (album_count, song_count),
     * then present those top genres in alphabetical order A-Z. */
    bool filter_rare = (total_albums >= 30);
    korra_radio_genre_info_t *tmp = malloc((cnt ? cnt : 1) * sizeof(korra_radio_genre_info_t));
    size_t kept = 0, out_n = 0;
    if (tmp) {
        for (size_t i = 0; i < cnt; i++) {
            if (filter_rare && (slots[i].info.album_count < 3 || slots[i].artist_count < 2)) continue;
            tmp[kept++] = slots[i].info;
        }
        if (kept == 0 && cnt > 0) {
            for (size_t i = 0; i < cnt; i++) tmp[kept++] = slots[i].info;
        }
        if (kept > 1) qsort(tmp, kept, sizeof(korra_radio_genre_info_t), cmp_radio_genre_pop);
        out_n = kept < max_out ? kept : max_out;
        if (out_n > 1) qsort(tmp, out_n, sizeof(korra_radio_genre_info_t), cmp_radio_genre_alpha);
        memcpy(out, tmp, out_n * sizeof(korra_radio_genre_info_t));
        free(tmp);
    }
    free(slots);
    return out_n;
}

static size_t korra_radio_list_moods(const korra_track_t *tracks, size_t n,
                                     korra_radio_mood_info_t *out, size_t max_out) {
    if (!out || !max_out) return 0;
    korra_radio_meta_load();
    uint32_t counts[KORRA_BUILTIN_MOODS];
    memset(counts, 0, sizeof(counts));

    typedef struct { char name[48]; uint32_t cnt; } custom_mood_t;
    custom_mood_t custom[64];
    size_t ncustom = 0;

    char prev_fid[17] = "", prev_genre[64] = "", prev_mood[64] = "";
    char eff_s_low[340] = "", eff_m[240] = "", eff_m_low[240] = "";
    char custom_toks[8][48];
    size_t n_ctoks = 0;
    const radio_meta_rec_t *prev_rm = NULL;

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        bool same_fld = (prev_fid[0] && strcmp(tracks[i].folder_id, prev_fid) == 0);
        const radio_meta_rec_t *rm = same_fld ? prev_rm : korra_radio_meta_get(tracks[i].folder_id);
        if (!same_fld || strcmp(tracks[i].genre, prev_genre) != 0 || strcmp(tracks[i].mood, prev_mood) != 0) {
            snprintf(prev_fid, sizeof(prev_fid), "%.16s", tracks[i].folder_id);
            snprintf(prev_genre, sizeof(prev_genre), "%.63s", tracks[i].genre);
            snprintf(prev_mood, sizeof(prev_mood), "%.63s", tracks[i].mood);
            prev_rm = rm;
            char eff_s[340];
            korra_radio_eff_styles(&tracks[i], rm, eff_s, sizeof(eff_s));
            korra_radio_eff_moods(&tracks[i], rm, eff_m, sizeof(eff_m));
            korra_radio_norm_lower(eff_s, eff_s_low, sizeof(eff_s_low));
            korra_radio_norm_lower(eff_m, eff_m_low, sizeof(eff_m_low));
            n_ctoks = 0;
            if (eff_m[0]) {
                char toks[8][48];
                size_t nt = korra_radio_split_tokens(eff_m, toks, 8);
                for (size_t k = 0; k < nt; k++) {
                    bool dup_self = false;
                    for (size_t prev = 0; prev < n_ctoks; prev++)
                        if (strcasecmp(custom_toks[prev], toks[k]) == 0) { dup_self = true; break; }
                    if (dup_self || korra_radio_find_mood(toks[k]) || !korra_radio_is_valid_mood_tag(toks[k])) continue;
                    snprintf(custom_toks[n_ctoks++], 48, "%.47s", toks[k]);
                }
            }
        }
        int yr = tracks[i].year[0] ? atoi(tracks[i].year) : 0;
        uint16_t bpm = korra_radio_eff_bpm(&tracks[i], rm);
        for (size_t m = 0; m < KORRA_BUILTIN_MOODS; m++) {
            if (!k_korra_moods[m].in_mood_list) continue;
            if (korra_radio_mood_score_pre(eff_s_low, eff_m_low, yr, bpm, &k_korra_moods[m]) >= 0.45)
                counts[m]++;
        }
        for (size_t k = 0; k < n_ctoks; k++) {
            size_t hit = ncustom;
            for (size_t j = 0; j < ncustom; j++) {
                if (strcasecmp(custom[j].name, custom_toks[k]) == 0) { hit = j; break; }
            }
            if (hit < ncustom) custom[hit].cnt++;
            else if (ncustom < 64) {
                snprintf(custom[ncustom].name, sizeof(custom[ncustom].name), "%.47s", custom_toks[k]);
                custom[ncustom].cnt = 1;
                ncustom++;
            }
        }
    }

    size_t w = 0;
    for (size_t m = 0; m < KORRA_BUILTIN_MOODS && w < max_out; m++) {
        if (!k_korra_moods[m].in_mood_list || counts[m] == 0) continue;
        memset(&out[w], 0, sizeof(out[w]));
        snprintf(out[w].slug, sizeof(out[w].slug), "%s", k_korra_moods[m].slug);
        snprintf(out[w].label, sizeof(out[w].label), "%s", k_korra_moods[m].label);
        out[w].track_count = counts[m];
        out[w].custom = false;
        w++;
    }
    for (size_t j = 0; j < ncustom && w < max_out; j++) {
        if (custom[j].cnt < 2) continue;
        memset(&out[w], 0, sizeof(out[w]));
        korra_radio_norm_lower(custom[j].name, out[w].slug, sizeof(out[w].slug));
        for (char *p = out[w].slug; *p; p++) if (*p == ' ') *p = '-';
        snprintf(out[w].label, sizeof(out[w].label), "%.47s", custom[j].name);
        out[w].track_count = custom[j].cnt;
        out[w].custom = true;
        w++;
    }
    return w;
}

/* ---- Weighted diversity-preserving radio sequencer ---- */

typedef struct {
    size_t   track_idx;
    uint64_t artist_h;
    uint64_t folder_h;
    double   weight;
    bool     picked;
} radio_cand_t;

static size_t korra_radio_sequence(radio_cand_t *cands, size_t ncands,
                                   size_t *out_indices, size_t max_out, uint64_t *rng) {
    if (!cands || !ncands || !out_indices || !max_out) return 0;
    size_t out_n = 0;
    uint64_t recent_art[4] = {0, 0, 0, 0};
    uint64_t recent_alb[2] = {0, 0};

    while (out_n < max_out) {
        double total_w = 0.0;
        int pass_used = 3;
        for (int pass = 0; pass < 3; pass++) {
            total_w = 0.0;
            for (size_t i = 0; i < ncands; i++) {
                if (cands[i].picked || cands[i].weight <= 0.0) continue;
                bool ok = true;
                if (pass == 0) {
                    for (int r = 0; r < 3; r++)
                        if (recent_art[r] && cands[i].artist_h == recent_art[r]) { ok = false; break; }
                    if (ok && recent_alb[0] && cands[i].folder_h == recent_alb[0]) ok = false;
                } else if (pass == 1) {
                    if (recent_art[0] && cands[i].artist_h == recent_art[0]) ok = false;
                }
                if (ok) total_w += cands[i].weight;
            }
            if (total_w > 0.0) { pass_used = pass; break; }
        }
        if (total_w <= 0.0) break;

        double target = ((double)(korra_radio_rng_next(rng) >> 11) * (1.0 / 9007199254740992.0)) * total_w;
        double acc = 0.0;
        size_t chosen = ncands;
        for (size_t i = 0; i < ncands; i++) {
            if (cands[i].picked || cands[i].weight <= 0.0) continue;
            bool ok = true;
            if (pass_used == 0) {
                for (int r = 0; r < 3; r++)
                    if (recent_art[r] && cands[i].artist_h == recent_art[r]) { ok = false; break; }
                if (ok && recent_alb[0] && cands[i].folder_h == recent_alb[0]) ok = false;
            } else if (pass_used == 1) {
                if (recent_art[0] && cands[i].artist_h == recent_art[0]) ok = false;
            }
            if (!ok) continue;
            acc += cands[i].weight;
            chosen = i;
            if (acc >= target) break;
        }
        if (chosen >= ncands) break;
        cands[chosen].picked = true;
        out_indices[out_n++] = cands[chosen].track_idx;
        recent_art[3] = recent_art[2]; recent_art[2] = recent_art[1]; recent_art[1] = recent_art[0];
        recent_art[0] = cands[chosen].artist_h;
        recent_alb[1] = recent_alb[0];
        recent_alb[0] = cands[chosen].folder_h;
    }
    return out_n;
}

/* ---- Homonym-Safe Artist Radio (Album-First + Coherence Gate) ---- */

#define RADIO_ART_MAX_TOKS 14
#define RADIO_ART_MAX_EXT  24

typedef struct {
    uint64_t prof_h;              /* Hash of disambiguated key (artist_key if enriched, else lower(name)) */
    uint64_t name_h;              /* Hash of lower(name) for matching external similar_artists */
    char     radio_id[20];        /* "rk-<16hex>" when disambiguated by artist_key, else "ar-<16hex>" */
    char     artist_id[20];       /* Standard OpenSubsonic "ar-<16hex>" */
    char     name[128];
    char     label[48];           /* Disambiguation label e.g. "Black Metal", "Soul" */
    char     cover_id[17];
    uint32_t track_count;
    uint32_t album_count;
    uint64_t last_folder_h;
    uint16_t mood_mask;
    uint16_t macro_mask;
    uint64_t tok_h[RADIO_ART_MAX_TOKS];
    uint16_t tok_cnt[RADIO_ART_MAX_TOKS];
    uint8_t  ntoks;
    uint64_t ext_sim_h[RADIO_ART_MAX_EXT];
    uint8_t  next_sim;
    uint64_t year_sum;
    uint32_t year_cnt;
    uint64_t bpm_sum;
    uint32_t bpm_cnt;
    bool     collab_with_seed;
    double   sim;
} radio_artist_prof_t;

static int cmp_radio_sim_idx_desc(const void *a, const void *b) {
    const korra_radio_similar_artist_t *sa = (const korra_radio_similar_artist_t *)a;
    const korra_radio_similar_artist_t *sb = (const korra_radio_similar_artist_t *)b;
    if (sb->score != sa->score) return (sb->score > sa->score) ? 1 : -1;
    return strcasecmp(sa->name, sb->name);
}

typedef struct {
    uint64_t name_h;
    uint64_t first_mb_h;
    bool     is_homonym;
} radio_homonym_slot_t;

typedef struct {
    radio_homonym_slot_t *slots;
    size_t                cap;
} radio_homonym_set_t;

static void korra_radio_homonyms_free(radio_homonym_set_t *hs) {
    if (!hs) return;
    free(hs->slots);
    hs->slots = NULL;
    hs->cap = 0;
}

static bool korra_radio_homonyms_has(const radio_homonym_set_t *hs, uint64_t name_h) {
    if (!hs || !hs->slots || !hs->cap || !name_h) return false;
    size_t mask = hs->cap - 1;
    size_t idx = (size_t)(name_h & mask);
    while (hs->slots[idx].name_h) {
        if (hs->slots[idx].name_h == name_h) return hs->slots[idx].is_homonym;
        idx = (idx + 1) & mask;
    }
    return false;
}

/* Only split an artist name into separate disambiguated profiles when >=2 distinct
 * MusicBrainz artist UUIDs exist for that normalized name (e.g., Celeste Metal vs Soul,
 * Whitehorse Sludge vs Folk). Prevents one artist with mixed mb:/dz:/bc:/unenriched
 * albums from appearing multiple times in Artist Radio. */
static void korra_radio_homonyms_build(const korra_track_t *tracks, size_t n, radio_homonym_set_t *out) {
    memset(out, 0, sizeof(*out));
    size_t cap = 512, used = 0;
    radio_homonym_slot_t *slots = calloc(cap, sizeof(*slots));
    if (!slots) return;
    uint64_t last_fh = 0;
    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        if (fh == last_fh) continue;
        last_fh = fh;
        const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
        if (!rm || strncmp(rm->artist_key, "mb:", 3) != 0 || !rm->artist_key[3]) continue;
        char anorm[140];
        korra_radio_norm_lower(korra_radio_track_artist(&tracks[i]), anorm, sizeof(anorm));
        uint64_t nh = korra_music_fnv1a(anorm, strlen(anorm));
        if (!nh) nh = 1;
        uint64_t mh = korra_music_fnv1a(rm->artist_key, strlen(rm->artist_key));
        if (!mh) mh = 1;

        if ((used + 1) * 10 > cap * 6) {
            size_t ncap = cap * 2;
            radio_homonym_slot_t *ns = calloc(ncap, sizeof(*ns));
            if (ns) {
                for (size_t k = 0; k < cap; k++) {
                    if (!slots[k].name_h) continue;
                    size_t s = (size_t)(slots[k].name_h & (ncap - 1));
                    while (ns[s].name_h) s = (s + 1) & (ncap - 1);
                    ns[s] = slots[k];
                }
                free(slots); slots = ns; cap = ncap;
            }
        }
        size_t s = (size_t)(nh & (cap - 1));
        while (slots[s].name_h && slots[s].name_h != nh) s = (s + 1) & (cap - 1);
        if (!slots[s].name_h) {
            slots[s].name_h = nh;
            slots[s].first_mb_h = mh;
            slots[s].is_homonym = false;
            used++;
        } else if (slots[s].first_mb_h != mh) {
            slots[s].is_homonym = true;
        }
    }
    out->slots = slots;
    out->cap = cap;
}

static uint64_t korra_radio_track_prof_key_h(const korra_track_t *t, const radio_meta_rec_t *rm,
                                             const radio_homonym_set_t *hs,
                                             bool *is_disambig, char radio_id_out[20]) {
    char norm[140];
    korra_radio_norm_lower(korra_radio_track_artist(t), norm, sizeof(norm));
    uint64_t nh = korra_music_fnv1a(norm, strlen(norm));
    if (!nh) nh = 1;
    if (hs && korra_radio_homonyms_has(hs, nh) && rm && rm->artist_key[0]) {
        uint64_t h = korra_music_fnv1a(rm->artist_key, strlen(rm->artist_key));
        if (!h) h = 1;
        if (is_disambig) *is_disambig = true;
        if (radio_id_out) snprintf(radio_id_out, 20, "rk-%016llx", (unsigned long long)h);
        return h;
    }
    if (is_disambig) *is_disambig = false;
    if (radio_id_out) snprintf(radio_id_out, 20, "ar-%016llx", (unsigned long long)nh);
    return nh;
}

static uint64_t korra_radio_track_prof_key(const korra_track_t *t, const radio_meta_rec_t *rm,
                                           bool *is_disambig, char radio_id_out[20]) {
    return korra_radio_track_prof_key_h(t, rm, NULL, is_disambig, radio_id_out);
}

static bool korra_radio_has_ext_sim(const radio_artist_prof_t *p, uint64_t target_name_h) {
    for (uint8_t i = 0; i < p->next_sim; i++)
        if (p->ext_sim_h[i] == target_name_h) return true;
    return false;
}

static size_t korra_radio_artist(const korra_track_t *tracks, size_t n,
                                 const char *seed,
                                 korra_radio_bool_fn is_starred,
                                 korra_radio_time_fn last_played,
                                 size_t *out_indices, size_t max_out,
                                 korra_radio_similar_artist_t *out_similar,
                                 size_t max_similar, size_t *similar_cnt_out) {
    if (similar_cnt_out) *similar_cnt_out = 0;
    if (!tracks || !n || !seed || !seed[0]) return 0;
    korra_radio_meta_load();
    radio_homonym_set_t hset;
    korra_radio_homonyms_build(tracks, n, &hset);

    /* Resolve seed:
     *  - "rk-<16hex>": exact disambiguated artist profile (from homonym-split UI / similar artist click)
     *  - "al-<16hex>": exact album folder -> anchors strictly to THAT album's disambiguated profile!
     *  - "<16hex>":    exact track id -> anchors strictly to THAT track's album's disambiguated profile!
     *  - "ar-<16hex>" or name: standard artist lookup */
    char seed_artist[128] = "";
    char seed_aid[20] = "";
    char seed_rk[20] = "";
    if (strncmp(seed, "rk-", 3) == 0 && strlen(seed) == 19) {
        snprintf(seed_rk, sizeof(seed_rk), "%s", seed);
    } else if (strncmp(seed, "ar-", 3) == 0 && strlen(seed) == 19) {
        snprintf(seed_aid, sizeof(seed_aid), "%s", seed);
    } else if (strncmp(seed, "al-", 3) == 0 && strlen(seed) == 19) {
        const char *fid = seed + 3;
        for (size_t i = 0; i < n; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (strcmp(tracks[i].folder_id, fid) == 0) {
                const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
                korra_radio_track_prof_key_h(&tracks[i], rm, &hset, NULL, seed_rk);
                snprintf(seed_artist, sizeof(seed_artist), "%s", korra_radio_track_artist(&tracks[i]));
                korra_radio_artist_id(seed_artist, seed_aid);
                break;
            }
        }
    } else if (strlen(seed) == 16) {
        for (size_t i = 0; i < n; i++) {
            if (tracks[i].root_idx != 0) continue;
            if (strcmp(tracks[i].id, seed) == 0) {
                const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
                korra_radio_track_prof_key_h(&tracks[i], rm, &hset, NULL, seed_rk);
                snprintf(seed_artist, sizeof(seed_artist), "%s", korra_radio_track_artist(&tracks[i]));
                korra_radio_artist_id(seed_artist, seed_aid);
                break;
            }
        }
    }
    if (!seed_rk[0] && !seed_aid[0]) {
        snprintf(seed_artist, sizeof(seed_artist), "%s", seed);
        korra_radio_artist_id(seed_artist, seed_aid);
    }

    /* Pass 1: build disambiguated per-artist sonic profiles */
    size_t prof_cap = 256, prof_n = 0;
    radio_artist_prof_t *profs = calloc(prof_cap, sizeof(radio_artist_prof_t));
    if (!profs) { korra_radio_homonyms_free(&hset); return 0; }

    size_t df_cap = 1024;
    uint64_t *df_key = calloc(df_cap, sizeof(uint64_t));
    uint32_t *df_val = calloc(df_cap, sizeof(uint32_t));
    if (!df_key || !df_val) { korra_radio_homonyms_free(&hset); free(profs); free(df_key); free(df_val); return 0; }

    uint32_t *track_aidx = malloc(n * sizeof(uint32_t));
    if (!track_aidx) { korra_radio_homonyms_free(&hset); free(profs); free(df_key); free(df_val); return 0; }

    size_t hcap = 1024;
    int32_t *htab = malloc(hcap * sizeof(int32_t));
    if (!htab) { korra_radio_homonyms_free(&hset); free(profs); free(df_key); free(df_val); free(track_aidx); return 0; }
    memset(htab, 0xFF, hcap * sizeof(int32_t));

    size_t seed_idx = (size_t)-1;
    uint64_t seed_folder_hashes[32];
    size_t n_seed_folders = 0;

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) { track_aidx[i] = UINT32_MAX; continue; }
        const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
        const char *aname = korra_radio_track_artist(&tracks[i]);
        char anorm[140], rid[20];
        korra_radio_norm_lower(aname, anorm, sizeof(anorm));
        uint64_t nh = korra_music_fnv1a(anorm, strlen(anorm));
        if (!nh) nh = 1;
        bool is_dis = false;
        uint64_t ph = korra_radio_track_prof_key_h(&tracks[i], rm, &hset, &is_dis, rid);

        if ((prof_n + 1) * 10 > hcap * 6) {
            size_t nhcap = hcap * 2;
            int32_t *nht = malloc(nhcap * sizeof(int32_t));
            if (nht) {
                memset(nht, 0xFF, nhcap * sizeof(int32_t));
                for (size_t p = 0; p < prof_n; p++) {
                    size_t slot = (size_t)(profs[p].prof_h & (nhcap - 1));
                    while (nht[slot] >= 0) slot = (slot + 1) & (nhcap - 1);
                    nht[slot] = (int32_t)p;
                }
                free(htab); htab = nht; hcap = nhcap;
            }
        }

        size_t slot = (size_t)(ph & (hcap - 1));
        int32_t pidx = -1;
        while (htab[slot] >= 0) {
            if (profs[htab[slot]].prof_h == ph) { pidx = htab[slot]; break; }
            slot = (slot + 1) & (hcap - 1);
        }
        if (pidx < 0) {
            if (prof_n >= prof_cap) {
                size_t ncap = prof_cap * 2;
                radio_artist_prof_t *np = realloc(profs, ncap * sizeof(radio_artist_prof_t));
                if (!np) { track_aidx[i] = UINT32_MAX; continue; }
                profs = np; prof_cap = ncap;
            }
            pidx = (int32_t)prof_n++;
            memset(&profs[pidx], 0, sizeof(radio_artist_prof_t));
            profs[pidx].prof_h = ph;
            profs[pidx].name_h = nh;
            snprintf(profs[pidx].radio_id, sizeof(profs[pidx].radio_id), "%s", rid);
            snprintf(profs[pidx].artist_id, sizeof(profs[pidx].artist_id), "ar-%016llx", (unsigned long long)nh);
            snprintf(profs[pidx].name, sizeof(profs[pidx].name), "%s", aname);
            if (rm && rm->artist_label[0])
                snprintf(profs[pidx].label, sizeof(profs[pidx].label), "%.47s", rm->artist_label);
            htab[slot] = pidx;

            bool is_seed = false;
            if (seed_rk[0] && strcmp(profs[pidx].radio_id, seed_rk) == 0) is_seed = true;
            else if (!seed_rk[0] && seed_aid[0] && strcmp(profs[pidx].artist_id, seed_aid) == 0 && seed_idx == (size_t)-1) is_seed = true;
            if (is_seed) {
                seed_idx = (size_t)pidx;
                if (!seed_artist[0]) snprintf(seed_artist, sizeof(seed_artist), "%s", aname);
            }
        }
        track_aidx[i] = (uint32_t)pidx;

        radio_artist_prof_t *ap = &profs[pidx];
        ap->track_count++;
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        if (ap->last_folder_h != fh) {
            ap->album_count++;
            ap->last_folder_h = fh;
            if ((size_t)pidx == seed_idx && n_seed_folders < 32)
                seed_folder_hashes[n_seed_folders++] = fh;
            /* Absorb album-level external similar_artists once per folder */
            if (rm && rm->similar[0]) {
                char stoks[24][48];
                size_t ns = korra_radio_split_tokens(rm->similar, stoks, 24);
                for (size_t k = 0; k < ns && ap->next_sim < RADIO_ART_MAX_EXT; k++) {
                    char snorm[48];
                    korra_radio_norm_lower(stoks[k], snorm, sizeof(snorm));
                    if (!snorm[0]) continue;
                    uint64_t sh = korra_music_fnv1a(snorm, strlen(snorm));
                    if (!sh) sh = 1;
                    if (!korra_radio_has_ext_sim(ap, sh)) ap->ext_sim_h[ap->next_sim++] = sh;
                }
            }
        }
        if (!ap->cover_id[0] && tracks[i].cover_ext[0])
            snprintf(ap->cover_id, sizeof(ap->cover_id), "%s", tracks[i].cover_id);

        char eff_s[340], eff_m[240];
        korra_radio_eff_styles(&tracks[i], rm, eff_s, sizeof(eff_s));
        korra_radio_eff_moods(&tracks[i], rm, eff_m, sizeof(eff_m));
        uint16_t bpm = korra_radio_eff_bpm(&tracks[i], rm);

        ap->mood_mask |= korra_radio_mood_mask(&tracks[i], rm);
        ap->macro_mask |= korra_radio_macro_mask_str(eff_s);
        if (tracks[i].year[0]) {
            int yr = atoi(tracks[i].year);
            if (yr >= 1900 && yr <= 2100) { ap->year_sum += (uint64_t)yr; ap->year_cnt++; }
        }
        if (bpm >= 30 && bpm <= 300) {
            ap->bpm_sum += bpm; ap->bpm_cnt++;
        }

        /* Add merged styles + moods tokens to profile */
        char toks[14][48];
        size_t nt = korra_radio_split_tokens(eff_s, toks, 10);
        if (eff_m[0] && nt < 14)
            nt += korra_radio_split_tokens(eff_m, toks + nt, 14 - nt);
        for (size_t k = 0; k < nt; k++) {
            char tnorm[48];
            korra_radio_norm_lower(toks[k], tnorm, sizeof(tnorm));
            if (!tnorm[0]) continue;
            uint64_t th = korra_music_fnv1a(tnorm, strlen(tnorm));
            if (!th) th = 1;
            bool found_t = false;
            for (uint8_t j = 0; j < ap->ntoks; j++) {
                if (ap->tok_h[j] == th) {
                    if (ap->tok_cnt[j] < 65000) ap->tok_cnt[j]++;
                    found_t = true; break;
                }
            }
            if (!found_t && ap->ntoks < RADIO_ART_MAX_TOKS) {
                ap->tok_h[ap->ntoks] = th;
                ap->tok_cnt[ap->ntoks] = 1;
                ap->ntoks++;
                size_t dslot = (size_t)(th & (df_cap - 1));
                for (size_t probe = 0; probe < df_cap; probe++) {
                    size_t idx_s = (dslot + probe) & (df_cap - 1);
                    if (df_key[idx_s] == 0) { df_key[idx_s] = th; df_val[idx_s] = 1; break; }
                    if (df_key[idx_s] == th) { df_val[idx_s]++; break; }
                }
            }
        }
    }

    if (seed_idx == (size_t)-1 && seed_artist[0]) {
        for (size_t p = 0; p < prof_n; p++) {
            if (korra_radio_str_icontains(profs[p].name, seed_artist)) {
                seed_idx = p;
                snprintf(seed_artist, sizeof(seed_artist), "%s", profs[p].name);
                break;
            }
        }
    }
    if (seed_idx == (size_t)-1) {
        korra_radio_homonyms_free(&hset);
        free(profs); free(df_key); free(df_val); free(track_aidx); free(htab);
        return 0;
    }

    /* Detect shared-folder collaborations ONLY (not substring artist match, which would link homonyms!) */
    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        uint32_t ai = track_aidx[i];
        if (ai == seed_idx || ai >= prof_n) continue;
        if (profs[ai].collab_with_seed) continue;
        /* Never treat a homonymous artist (same name_h, different prof_h!) as a collaborator! */
        if (profs[ai].name_h == profs[seed_idx].name_h) continue;
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        for (size_t sf = 0; sf < n_seed_folders; sf++) {
            if (seed_folder_hashes[sf] == fh) { profs[ai].collab_with_seed = true; break; }
        }
    }

    const radio_artist_prof_t *sp = &profs[seed_idx];
    double s_year = sp->year_cnt ? (double)sp->year_sum / (double)sp->year_cnt : 0.0;
    double s_bpm  = sp->bpm_cnt  ? (double)sp->bpm_sum  / (double)sp->bpm_cnt  : 0.0;
    double s_norm2 = 0.0;
    double s_w[RADIO_ART_MAX_TOKS];
    for (uint8_t j = 0; j < sp->ntoks; j++) {
        uint32_t df = 1;
        size_t dslot = (size_t)(sp->tok_h[j] & (df_cap - 1));
        for (size_t probe = 0; probe < df_cap; probe++) {
            size_t idx_s = (dslot + probe) & (df_cap - 1);
            if (df_key[idx_s] == 0) break;
            if (df_key[idx_s] == sp->tok_h[j]) { df = df_val[idx_s]; break; }
        }
        double idf = log(1.0 + (double)prof_n / (1.0 + (double)df));
        s_w[j] = (1.0 + log((double)sp->tok_cnt[j])) * idf;
        s_norm2 += s_w[j] * s_w[j];
    }
    double s_norm = sqrt(s_norm2);

    /* Count how many distinct profiles share each artist name (to show disambiguation labels when needed) */
    korra_radio_similar_artist_t *sims = calloc(prof_n, sizeof(korra_radio_similar_artist_t));
    size_t nsims = 0;
    for (size_t p = 0; p < prof_n; p++) {
        if (p == seed_idx) { profs[p].sim = 1.0; continue; }
        radio_artist_prof_t *bp = &profs[p];

        /* 0. Homonym barrier: if bp has the EXACT same artist name as seed (e.g. Celeste [Pop] vs
         *    Celeste [Black Metal]) but a DIFFERENT disambiguated artist_key, NEVER treat them as
         *    the same artist or auto-link via name! Let pure sonic similarity judge (usually ~0). */
        bool is_homonym_other = (bp->name_h == sp->name_h && bp->prof_h != sp->prof_h);

        /* 1. TF-IDF cosine similarity of merged local + album-enriched style/mood tokens */
        double dot = 0.0, b_norm2 = 0.0;
        for (uint8_t j = 0; j < bp->ntoks; j++) {
            uint32_t df = 1;
            size_t dslot = (size_t)(bp->tok_h[j] & (df_cap - 1));
            for (size_t probe = 0; probe < df_cap; probe++) {
                size_t idx_s = (dslot + probe) & (df_cap - 1);
                if (df_key[idx_s] == 0) break;
                if (df_key[idx_s] == bp->tok_h[j]) { df = df_val[idx_s]; break; }
            }
            double idf = log(1.0 + (double)prof_n / (1.0 + (double)df));
            double bw = (1.0 + log((double)bp->tok_cnt[j])) * idf;
            b_norm2 += bw * bw;
            for (uint8_t sj = 0; sj < sp->ntoks; sj++) {
                if (sp->tok_h[sj] == bp->tok_h[j]) { dot += s_w[sj] * bw; break; }
            }
        }
        double style_sim = (s_norm > 0.0 && b_norm2 > 0.0) ? (dot / (s_norm * sqrt(b_norm2))) : 0.0;

        /* 2. Mood Jaccard */
        uint16_t mand = sp->mood_mask & bp->mood_mask;
        uint16_t mor  = sp->mood_mask | bp->mood_mask;
        double mood_sim = mor ? ((double)__builtin_popcount((unsigned)mand) / (double)__builtin_popcount((unsigned)mor)) : 0.0;

        /* 3. Era & BPM proximity */
        double b_year = bp->year_cnt ? (double)bp->year_sum / (double)bp->year_cnt : 0.0;
        double b_bpm  = bp->bpm_cnt  ? (double)bp->bpm_sum  / (double)bp->bpm_cnt  : 0.0;
        bool have_year = (s_year > 0.0 && b_year > 0.0);
        bool have_bpm  = (s_bpm  > 0.0 && b_bpm  > 0.0);
        double year_sim = have_year ? exp(-fabs(s_year - b_year) / 12.0) : 0.0;
        double bpm_sim  = have_bpm  ? exp(-fabs(s_bpm  - b_bpm)  / 25.0) : 0.0;

        /* Weighted blend normalized over active features */
        double wsum = 0.0, score = 0.0;
        if (s_norm > 0.0 && b_norm2 > 0.0) { score += 0.52 * style_sim; wsum += 0.52; }
        if (mor != 0)                      { score += 0.22 * mood_sim;  wsum += 0.22; }
        if (have_year)                     { score += 0.16 * year_sim;  wsum += 0.16; }
        if (have_bpm)                      { score += 0.10 * bpm_sim;   wsum += 0.10; }
        if (wsum > 0.0) score /= wsum;

        /* 4. External similarity graph (ListenBrainz MBID + Deezer Related)
         *    guarded by the TAG-COHERENCE GATE! */
        bool ext_fwd = !is_homonym_other && korra_radio_has_ext_sim(sp, bp->name_h);
        bool ext_rev = !is_homonym_other && korra_radio_has_ext_sim(bp, sp->name_h);
        if (ext_fwd || ext_rev) {
            bool both_tagged = (sp->ntoks > 0 && bp->ntoks > 0);
            bool macro_ok = ((sp->macro_mask & bp->macro_mask) != 0);
            bool coherent = !both_tagged || (style_sim >= 0.08) || (mood_sim >= 0.30) || macro_ok;
            if (coherent) {
                double boost = (ext_fwd && ext_rev) ? 0.55 : 0.42;
                if (!both_tagged) boost *= 0.80;
                score += boost;
            }
            /* Else: TAG-COHERENCE GATE blocked cross-homonym edge (e.g. Metal Celeste -> Country Whitehorse)! */
        }

        /* If BOTH artists have rich macro families and ZERO overlap + zero style similarity,
         * damp pure year/BPM coincidence so e.g. 2022 Black Metal and 2022 Soul Pop stay separated! */
        if (sp->macro_mask != 0 && bp->macro_mask != 0 &&
            (sp->macro_mask & bp->macro_mask) == 0 && style_sim < 0.05) {
            score *= 0.20;
        }

        if (bp->collab_with_seed) score += 0.25;
        if (score > 1.0) score = 1.0;
        bp->sim = score;

        if (sims && score > 0.10) {
            /* Check if another profile shares bp->name_h so we append disambiguation label */
            bool dup_name = false;
            for (size_t q = 0; q < prof_n; q++) {
                if (q != p && profs[q].name_h == bp->name_h) { dup_name = true; break; }
            }
            snprintf(sims[nsims].artist_id, sizeof(sims[nsims].artist_id), "%s",
                     dup_name ? bp->radio_id : bp->artist_id);
            if (dup_name && bp->label[0])
                snprintf(sims[nsims].name, sizeof(sims[nsims].name), "%.80s (%.40s)", bp->name, bp->label);
            else
                snprintf(sims[nsims].name, sizeof(sims[nsims].name), "%s", bp->name);
            sims[nsims].album_count = bp->album_count;
            snprintf(sims[nsims].cover_id, sizeof(sims[nsims].cover_id), "%s", bp->cover_id);
            sims[nsims].score = score;
            nsims++;
        }
    }

    if (sims && nsims > 1) qsort(sims, nsims, sizeof(korra_radio_similar_artist_t), cmp_radio_sim_idx_desc);
    if (out_similar && max_similar > 0 && sims) {
        size_t copy_n = nsims < max_similar ? nsims : max_similar;
        memcpy(out_similar, sims, copy_n * sizeof(korra_radio_similar_artist_t));
        if (similar_cnt_out) *similar_cnt_out = copy_n;
    }

    size_t out_n = 0;
    if (out_indices && max_out > 0) {
        radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
        if (cands) {
            size_t ncands = 0;
            int64_t now_ts = (int64_t)time(NULL);
            double neighbor_mass = 0.0;
            for (size_t i = 0; i < n; i++) {
                if (tracks[i].root_idx != 0) continue;
                uint32_t ai = track_aidx[i];
                if (ai == seed_idx || ai >= prof_n) continue;
                double sim = profs[ai].sim;
                if (sim >= 0.22) neighbor_mass += (sim * sim) / (1.0 + 0.12 * (double)profs[ai].track_count);
            }
            double seed_per_track = (sp->track_count > 0 && neighbor_mass > 0.0)
                ? (0.35 * neighbor_mass / (double)sp->track_count)
                : 1.0;
            if (seed_per_track < 0.05) seed_per_track = 0.05;

            for (size_t i = 0; i < n; i++) {
                if (tracks[i].root_idx != 0) continue;
                uint32_t ai = track_aidx[i];
                if (ai >= prof_n) continue;
                double w = 0.0;
                if (ai == seed_idx) {
                    w = seed_per_track;
                } else {
                    double sim = profs[ai].sim;
                    if (sim >= 0.22) {
                        w = (sim * sim) / (1.0 + 0.12 * (double)profs[ai].track_count);
                    } else if (neighbor_mass < 0.05 && sim >= 0.12) {
                        w = 0.05 / (1.0 + 0.1 * (double)profs[ai].track_count);
                    }
                }
                if (w <= 0.0) continue;
                if (is_starred && is_starred(tracks[i].id)) w *= 1.35;
                if (last_played) {
                    int64_t lp = last_played(tracks[i].id);
                    if (lp > 0 && now_ts - lp < 7200) w *= 0.25;
                }
                cands[ncands].track_idx = i;
                cands[ncands].artist_h = profs[ai].prof_h;
                cands[ncands].folder_h = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
                cands[ncands].weight = w;
                cands[ncands].picked = false;
                ncands++;
            }
            uint64_t rng = korra_radio_rng_seed();
            out_n = korra_radio_sequence(cands, ncands, out_indices, max_out, &rng);
            free(cands);
        }
    }

    korra_radio_homonyms_free(&hset);
    free(sims);
    free(profs);
    free(df_key);
    free(df_val);
    free(track_aidx);
    free(htab);
    return out_n;
}

/* ---- Style/Genre Radio & Mood Radio (Album-First!) ---- */

static size_t korra_radio_mood(const korra_track_t *tracks, size_t n,
                               const char *mood_seed,
                               korra_radio_bool_fn is_starred,
                               korra_radio_time_fn last_played,
                               size_t *out_indices, size_t max_out) {
    if (!tracks || !n || !mood_seed || !mood_seed[0] || !out_indices || !max_out) return 0;
    korra_radio_meta_load();
    const korra_mood_def_t *md = korra_radio_find_mood(mood_seed);
    const char *raw = mood_seed;
    if (strncasecmp(raw, "mood:", 5) == 0) raw += 5;
    while (*raw == ' ') raw++;

    radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
    if (!cands) return 0;
    size_t ncands = 0;
    int64_t now_ts = (int64_t)time(NULL);

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
        double sc = md ? korra_radio_mood_score_def(&tracks[i], rm, md) : 0.0;
        if (!md) {
            char eff_s[340], eff_m[240], raw_sp[64];
            snprintf(raw_sp, sizeof(raw_sp), "%.63s", raw);
            for (char *p = raw_sp; *p; p++) if (*p == '-') *p = ' ';
            korra_radio_eff_styles(&tracks[i], rm, eff_s, sizeof(eff_s));
            korra_radio_eff_moods(&tracks[i], rm, eff_m, sizeof(eff_m));
            if (eff_m[0] && (korra_radio_str_icontains(eff_m, raw) || korra_radio_str_icontains(eff_m, raw_sp))) sc = 1.0;
            else if (eff_s[0] && (korra_radio_str_icontains(eff_s, raw) || korra_radio_str_icontains(eff_s, raw_sp))) sc = 0.75;
        }
        if (sc < 0.35) continue;
        double w = sc * sc;
        if (is_starred && is_starred(tracks[i].id)) w *= 1.35;
        if (last_played) {
            int64_t lp = last_played(tracks[i].id);
            if (lp > 0 && now_ts - lp < 7200) w *= 0.25;
        }
        cands[ncands].track_idx = i;
        cands[ncands].artist_h = korra_radio_track_prof_key(&tracks[i], rm, NULL, NULL);
        cands[ncands].folder_h = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        cands[ncands].weight = w;
        cands[ncands].picked = false;
        ncands++;
    }
    uint64_t rng = korra_radio_rng_seed();
    size_t out_n = korra_radio_sequence(cands, ncands, out_indices, max_out, &rng);
    free(cands);
    return out_n;
}

static size_t korra_radio_style(const korra_track_t *tracks, size_t n,
                                const char *genre_seed, int from_year, int to_year,
                                korra_radio_bool_fn is_starred,
                                korra_radio_time_fn last_played,
                                size_t *out_indices, size_t max_out) {
    if (!tracks || !n || !out_indices || !max_out) return 0;
    if (genre_seed && strncasecmp(genre_seed, "mood:", 5) == 0) {
        return korra_radio_mood(tracks, n, genre_seed, is_starred, last_played, out_indices, max_out);
    }
    korra_radio_meta_load();

    radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
    if (!cands) return 0;
    size_t ncands = 0;
    int64_t now_ts = (int64_t)time(NULL);
    bool has_genre = (genre_seed && genre_seed[0]);

    for (size_t i = 0; i < n; i++) {
        if (tracks[i].root_idx != 0) continue;
        if (from_year > 0 || to_year > 0) {
            int yr = tracks[i].year[0] ? atoi(tracks[i].year) : 0;
            if (from_year > 0 && (yr == 0 || yr < from_year)) continue;
            if (to_year > 0 && (yr == 0 || yr > to_year)) continue;
        }
        const radio_meta_rec_t *rm = korra_radio_meta_get(tracks[i].folder_id);
        double sc = 1.0;
        if (has_genre) {
            char eff_s[340], eff_m[240];
            korra_radio_eff_styles(&tracks[i], rm, eff_s, sizeof(eff_s));
            korra_radio_eff_moods(&tracks[i], rm, eff_m, sizeof(eff_m));
            sc = 0.0;
            char toks[12][48];
            size_t nt = korra_radio_split_tokens(eff_s, toks, 12);
            for (size_t k = 0; k < nt; k++) {
                if (strcasecmp(toks[k], genre_seed) == 0) { sc = 1.0; break; }
            }
            if (sc == 0.0 && eff_s[0] && korra_radio_str_icontains(eff_s, genre_seed))
                sc = 0.80;
            if (sc == 0.0 && eff_m[0] && korra_radio_str_icontains(eff_m, genre_seed))
                sc = 0.70;
            if (sc <= 0.0) continue;
        }
        double w = sc;
        if (is_starred && is_starred(tracks[i].id)) w *= 1.30;
        if (last_played) {
            int64_t lp = last_played(tracks[i].id);
            if (lp > 0 && now_ts - lp < 7200) w *= 0.25;
        }
        cands[ncands].track_idx = i;
        cands[ncands].artist_h = korra_radio_track_prof_key(&tracks[i], rm, NULL, NULL);
        cands[ncands].folder_h = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        cands[ncands].weight = w;
        cands[ncands].picked = false;
        ncands++;
    }
    uint64_t rng = korra_radio_rng_seed();
    size_t out_n = korra_radio_sequence(cands, ncands, out_indices, max_out, &rng);
    free(cands);
    return out_n;
}
