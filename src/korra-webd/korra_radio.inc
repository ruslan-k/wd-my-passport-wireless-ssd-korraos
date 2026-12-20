/* korra_radio.inc — Plex-style offline Artist Radio, Style Radio & Mood Radio engine.
 *
 * Included into korra-webd.c (shared by OpenSubsonic /rest/ and Web UI /api/music/radio).
 * Operates directly over korra_music_mmap_tracks() with zero permanent RAM overhead:
 * temporary per-request working structures are freed before returning.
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
} korra_mood_def_t;

static const korra_mood_def_t k_korra_moods[] = {
    { "chill", "Chill",
      "chill|ambient|downtempo|lo-fi|lofi|trip-hop|triphop|chillout|lounge|bossa|dream pop|dreampop|shoegaze|new age|dub|balearic|chillwave|easy listening|relax|calm|mellow",
      55, 105, 0, 0 },
    { "energetic", "Energetic",
      "energetic|rock|punk|metal|drum and bass|drum & bass|dnb|techno|house|edm|electro|dance|hardcore|ska|funk|disco|power|up-tempo|breakbeat|big beat|trance|rave",
      122, 220, 0, 0 },
    { "focus", "Focus",
      "focus|study|instrumental|classical|piano|ambient|soundtrack|score|minimal|post-rock|post rock|neoclassical|idm|baroque|chamber|modern classical|drone|meditative",
      0, 0, 0, 0 },
    { "melancholic", "Melancholic",
      "melanchol|sad|shoegaze|slowcore|emo|goth|darkwave|blues|post-punk|post punk|grunge|doom|folk|singer-songwriter|ballad|dream pop|chamber pop|wistful|somber|bittersweet",
      0, 0, 0, 0 },
    { "dark", "Dark",
      "dark|industrial|ebm|witch house|black metal|doom|sludge|goth|darkwave|noise|dark ambient|trip-hop|synthwave|coldwave|minimal wave|post-metal|brooding|ominous|intense",
      0, 0, 0, 0 },
    { "upbeat", "Upbeat",
      "upbeat|happy|joy|summer|pop|funk|disco|soul|reggae|ska|indie pop|synthpop|nu-disco|motown|swing|tropical|afrobeat|groove|party|feel-good|bright|sunny",
      105, 145, 0, 0 },
    { "late-night", "Late Night",
      "late night|nocturn|jazz|trip-hop|downtempo|deep house|r&b|rnb|neo-soul|lo-fi|lofi|ambient|synthwave|chillwave|acid jazz|smooth|velvet|midnight|vaporwave|dub techno",
      65, 118, 0, 0 },
    { "acoustic", "Acoustic",
      "acoustic|folk|unplugged|americana|country|bluegrass|singer-songwriter|bossa|classical guitar|chamber|indie folk|roots|celtic|flamenco",
      0, 0, 0, 0 },
    { "workout", "Workout",
      "workout|gym|hip-hop|hip hop|rap|trap|metal|hard rock|punk|techno|house|dnb|drum and bass|big beat|breakbeat|industrial|aggressive|hype|driving|pump",
      125, 220, 0, 0 },
    { "retro", "Retro",
      "retro|classic rock|oldies|70s|80s|90s|synthpop|new wave|post-punk|disco|motown|soul|funk|grunge|britpop|glam|psychedelic|vintage|boogie",
      0, 0, 1950, 1999 },
};
#define KORRA_BUILTIN_MOODS (sizeof(k_korra_moods) / sizeof(k_korra_moods[0]))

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

static bool korra_radio_matches_pipe_keywords(const char *text, const char *pipe_kw) {
    if (!text || !text[0] || !pipe_kw || !pipe_kw[0]) return false;
    const char *p = pipe_kw;
    while (*p) {
        const char *bar = strchr(p, '|');
        size_t kl = bar ? (size_t)(bar - p) : strlen(p);
        if (kl > 0 && kl < 48) {
            char kw[48];
            memcpy(kw, p, kl);
            kw[kl] = '\0';
            if (korra_radio_str_icontains(text, kw)) return true;
        }
        if (!bar) break;
        p = bar + 1;
    }
    return false;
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

static double korra_radio_mood_score_def(const korra_track_t *t, const korra_mood_def_t *md) {
    double sc = 0.0;
    if (t->mood[0] && (korra_radio_str_icontains(t->mood, md->label) ||
                       korra_radio_str_icontains(t->mood, md->slug) ||
                       korra_radio_matches_pipe_keywords(t->mood, md->keywords))) {
        sc = 1.0;
    }
    if (t->genre[0] && korra_radio_matches_pipe_keywords(t->genre, md->keywords)) {
        if (sc < 0.78) sc = 0.78;
        else sc += 0.15;
    }
    if (md->year_min > 0 && t->year[0]) {
        int yr = atoi(t->year);
        if (yr >= (int)md->year_min && yr <= (int)md->year_max) {
            if (sc < 0.65) sc = 0.65;
            else sc += 0.15;
        }
    }
    if (md->bpm_min > 0 && t->bpm > 0) {
        if (t->bpm >= md->bpm_min && t->bpm <= md->bpm_max) {
            sc += (sc > 0.0) ? 0.22 : 0.45;
        } else if (sc > 0.0) {
            /* Gentle penalty if BPM strongly contradicts mood (e.g. 170 BPM in Chill) */
            if (t->bpm > md->bpm_max + 35 || (md->bpm_min > 35 && t->bpm < md->bpm_min - 35))
                sc *= 0.45;
        }
    }
    return sc > 1.25 ? 1.25 : sc;
}

static uint16_t korra_radio_mood_mask(const korra_track_t *t) {
    uint16_t mask = 0;
    for (size_t m = 0; m < KORRA_BUILTIN_MOODS; m++) {
        if (korra_radio_mood_score_def(t, &k_korra_moods[m]) >= 0.45)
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

/* ---- Genre & Mood listing ---- */

static int cmp_radio_genre_desc(const void *a, const void *b) {
    const korra_radio_genre_info_t *ga = (const korra_radio_genre_info_t *)a;
    const korra_radio_genre_info_t *gb = (const korra_radio_genre_info_t *)b;
    if (gb->song_count != ga->song_count) return (gb->song_count > ga->song_count) ? 1 : -1;
    return strcasecmp(ga->name, gb->name);
}

static size_t korra_radio_list_genres(const korra_track_t *tracks, size_t n,
                                      korra_radio_genre_info_t *out, size_t max_out) {
    if (!tracks || !n || !out || !max_out) return 0;
    size_t cap = 128, cnt = 0;
    typedef struct {
        korra_radio_genre_info_t info;
        uint64_t                 last_folder_h;
    } gslot_t;
    gslot_t *slots = calloc(cap, sizeof(gslot_t));
    if (!slots) return 0;

    for (size_t i = 0; i < n; i++) {
        if (!tracks[i].genre[0]) continue;
        char toks[6][48];
        size_t nt = korra_radio_split_tokens(tracks[i].genre, toks, 6);
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        for (size_t k = 0; k < nt; k++) {
            size_t found = cnt;
            for (size_t j = 0; j < cnt; j++) {
                if (strcasecmp(slots[j].info.name, toks[k]) == 0) { found = j; break; }
            }
            if (found == cnt) {
                if (cnt >= cap) {
                    if (cap >= 2048) continue;
                    size_t ncap = cap * 2;
                    gslot_t *ns = realloc(slots, ncap * sizeof(gslot_t));
                    if (!ns) break;
                    slots = ns; cap = ncap;
                }
                memset(&slots[cnt], 0, sizeof(gslot_t));
                snprintf(slots[cnt].info.name, sizeof(slots[cnt].info.name), "%.63s", toks[k]);
                slots[cnt].info.song_count = 1;
                slots[cnt].info.album_count = 1;
                slots[cnt].last_folder_h = fh;
                cnt++;
            } else {
                slots[found].info.song_count++;
                if (slots[found].last_folder_h != fh) {
                    slots[found].info.album_count++;
                    slots[found].last_folder_h = fh;
                }
            }
        }
    }

    size_t out_n = cnt < max_out ? cnt : max_out;
    korra_radio_genre_info_t *tmp = malloc(cnt * sizeof(korra_radio_genre_info_t));
    if (tmp) {
        for (size_t i = 0; i < cnt; i++) tmp[i] = slots[i].info;
        if (cnt > 1) qsort(tmp, cnt, sizeof(korra_radio_genre_info_t), cmp_radio_genre_desc);
        memcpy(out, tmp, out_n * sizeof(korra_radio_genre_info_t));
        free(tmp);
    } else {
        out_n = 0;
    }
    free(slots);
    return out_n;
}

static size_t korra_radio_list_moods(const korra_track_t *tracks, size_t n,
                                     korra_radio_mood_info_t *out, size_t max_out) {
    if (!out || !max_out) return 0;
    uint32_t counts[KORRA_BUILTIN_MOODS];
    memset(counts, 0, sizeof(counts));

    typedef struct { char name[48]; uint32_t cnt; } custom_mood_t;
    custom_mood_t custom[64];
    size_t ncustom = 0;

    for (size_t i = 0; i < n; i++) {
        for (size_t m = 0; m < KORRA_BUILTIN_MOODS; m++) {
            if (korra_radio_mood_score_def(&tracks[i], &k_korra_moods[m]) >= 0.45)
                counts[m]++;
        }
        if (tracks[i].mood[0]) {
            char toks[4][48];
            size_t nt = korra_radio_split_tokens(tracks[i].mood, toks, 4);
            for (size_t k = 0; k < nt; k++) {
                if (korra_radio_find_mood(toks[k])) continue;
                size_t hit = ncustom;
                for (size_t j = 0; j < ncustom; j++) {
                    if (strcasecmp(custom[j].name, toks[k]) == 0) { hit = j; break; }
                }
                if (hit < ncustom) custom[hit].cnt++;
                else if (ncustom < 64) {
                    snprintf(custom[ncustom].name, sizeof(custom[ncustom].name), "%.47s", toks[k]);
                    custom[ncustom].cnt = 1;
                    ncustom++;
                }
            }
        }
    }

    size_t w = 0;
    for (size_t m = 0; m < KORRA_BUILTIN_MOODS && w < max_out; m++) {
        if (counts[m] == 0) continue;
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

/* Pick up to max_out tracks from cands[0..ncands) using weighted random draw
 * while enforcing artist and album separation (Plexamp-style non-repetitive pacing). */
static size_t korra_radio_sequence(radio_cand_t *cands, size_t ncands,
                                   size_t *out_indices, size_t max_out, uint64_t *rng) {
    if (!cands || !ncands || !out_indices || !max_out) return 0;
    size_t out_n = 0;
    uint64_t recent_art[4] = {0, 0, 0, 0};
    uint64_t recent_alb[2] = {0, 0};

    while (out_n < max_out) {
        double total_w = 0.0;
        /* Pass 1: strict artist cooldown (gap >= 3) and album cooldown (gap >= 2).
         * Pass 2: relaxed (gap >= 1). Pass 3: any remaining candidate. */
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

/* ---- Plex-Style Artist Radio (TF-IDF Style + Mood + Era + BPM + Collab graph) ---- */

#define RADIO_ART_MAX_TOKS 8

typedef struct {
    uint64_t artist_h;
    char     artist_id[20];
    char     name[128];
    char     cover_id[17];
    uint32_t track_count;
    uint32_t album_count;
    uint64_t last_folder_h;
    uint16_t mood_mask;
    uint64_t tok_h[RADIO_ART_MAX_TOKS];
    uint16_t tok_cnt[RADIO_ART_MAX_TOKS];
    uint8_t  ntoks;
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

static size_t korra_radio_artist(const korra_track_t *tracks, size_t n,
                                 const char *seed,
                                 korra_radio_bool_fn is_starred,
                                 korra_radio_time_fn last_played,
                                 size_t *out_indices, size_t max_out,
                                 korra_radio_similar_artist_t *out_similar,
                                 size_t max_similar, size_t *similar_cnt_out) {
    if (similar_cnt_out) *similar_cnt_out = 0;
    if (!tracks || !n || !seed || !seed[0]) return 0;

    /* Resolve seed: could be artist_id ("ar-..."), track_id (16 hex), album_id ("al-..."), or artist name */
    char seed_artist[128] = "";
    char seed_aid[20] = "";
    if (strncmp(seed, "ar-", 3) == 0 && strlen(seed) == 19) {
        snprintf(seed_aid, sizeof(seed_aid), "%s", seed);
    } else if (strncmp(seed, "al-", 3) == 0 && strlen(seed) == 19) {
        const char *fid = seed + 3;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(tracks[i].folder_id, fid) == 0) {
                snprintf(seed_artist, sizeof(seed_artist), "%s", korra_radio_track_artist(&tracks[i]));
                korra_radio_artist_id(seed_artist, seed_aid);
                break;
            }
        }
    } else if (strlen(seed) == 16) {
        for (size_t i = 0; i < n; i++) {
            if (strcmp(tracks[i].id, seed) == 0) {
                snprintf(seed_artist, sizeof(seed_artist), "%s", korra_radio_track_artist(&tracks[i]));
                korra_radio_artist_id(seed_artist, seed_aid);
                break;
            }
        }
    }
    if (!seed_aid[0]) {
        snprintf(seed_artist, sizeof(seed_artist), "%s", seed);
        korra_radio_artist_id(seed_artist, seed_aid);
    }

    /* Pass 1: build compact per-artist profiles using open-addressing hash table */
    size_t prof_cap = 256, prof_n = 0;
    radio_artist_prof_t *profs = calloc(prof_cap, sizeof(radio_artist_prof_t));
    if (!profs) return 0;

    /* Global genre DF table (open-addressed) for TF-IDF weighting */
    size_t df_cap = 1024;
    uint64_t *df_key = calloc(df_cap, sizeof(uint64_t));
    uint32_t *df_val = calloc(df_cap, sizeof(uint32_t));
    if (!df_key || !df_val) { free(profs); free(df_key); free(df_val); return 0; }

    /* Track-to-artist-index map so Pass 2 doesn't re-hash strings */
    uint32_t *track_aidx = malloc(n * sizeof(uint32_t));
    if (!track_aidx) { free(profs); free(df_key); free(df_val); return 0; }

    size_t hcap = 1024;
    int32_t *htab = malloc(hcap * sizeof(int32_t));
    if (!htab) { free(profs); free(df_key); free(df_val); free(track_aidx); return 0; }
    memset(htab, 0xFF, hcap * sizeof(int32_t)); /* -1 = empty */

    size_t seed_idx = (size_t)-1;
    uint64_t seed_folder_hashes[32];
    size_t n_seed_folders = 0;

    for (size_t i = 0; i < n; i++) {
        const char *aname = korra_radio_track_artist(&tracks[i]);
        char norm[140];
        korra_radio_norm_lower(aname, norm, sizeof(norm));
        uint64_t ah = korra_music_fnv1a(norm, strlen(norm));
        if (!ah) ah = 1;

        /* Rehash if load > 60% */
        if ((prof_n + 1) * 10 > hcap * 6) {
            size_t nhcap = hcap * 2;
            int32_t *nht = malloc(nhcap * sizeof(int32_t));
            if (nht) {
                memset(nht, 0xFF, nhcap * sizeof(int32_t));
                for (size_t p = 0; p < prof_n; p++) {
                    size_t slot = (size_t)(profs[p].artist_h & (nhcap - 1));
                    while (nht[slot] >= 0) slot = (slot + 1) & (nhcap - 1);
                    nht[slot] = (int32_t)p;
                }
                free(htab); htab = nht; hcap = nhcap;
            }
        }

        size_t slot = (size_t)(ah & (hcap - 1));
        int32_t pidx = -1;
        while (htab[slot] >= 0) {
            if (profs[htab[slot]].artist_h == ah) { pidx = htab[slot]; break; }
            slot = (slot + 1) & (hcap - 1);
        }
        if (pidx < 0) {
            if (prof_n >= prof_cap) {
                size_t ncap = prof_cap * 2;
                radio_artist_prof_t *np = realloc(profs, ncap * sizeof(radio_artist_prof_t));
                if (!np) { track_aidx[i] = 0; continue; }
                profs = np; prof_cap = ncap;
            }
            pidx = (int32_t)prof_n++;
            memset(&profs[pidx], 0, sizeof(radio_artist_prof_t));
            profs[pidx].artist_h = ah;
            snprintf(profs[pidx].artist_id, sizeof(profs[pidx].artist_id), "ar-%016llx", (unsigned long long)ah);
            snprintf(profs[pidx].name, sizeof(profs[pidx].name), "%s", aname);
            htab[slot] = pidx;
            if (strcmp(profs[pidx].artist_id, seed_aid) == 0) {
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
        }
        if (!ap->cover_id[0] && tracks[i].cover_ext[0])
            snprintf(ap->cover_id, sizeof(ap->cover_id), "%s", tracks[i].cover_id);

        ap->mood_mask |= korra_radio_mood_mask(&tracks[i]);
        if (tracks[i].year[0]) {
            int yr = atoi(tracks[i].year);
            if (yr >= 1900 && yr <= 2100) { ap->year_sum += (uint64_t)yr; ap->year_cnt++; }
        }
        if (tracks[i].bpm >= 30 && tracks[i].bpm <= 300) {
            ap->bpm_sum += tracks[i].bpm; ap->bpm_cnt++;
        }

        /* Add genre + mood tokens to artist profile */
        char toks[8][48];
        size_t nt = korra_radio_split_tokens(tracks[i].genre, toks, 6);
        if (tracks[i].mood[0] && nt < 8)
            nt += korra_radio_split_tokens(tracks[i].mood, toks + nt, 8 - nt);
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
                /* Increment artist document frequency for IDF */
                size_t dslot = (size_t)(th & (df_cap - 1));
                for (size_t probe = 0; probe < df_cap; probe++) {
                    size_t idx_s = (dslot + probe) & (df_cap - 1);
                    if (df_key[idx_s] == 0) { df_key[idx_s] = th; df_val[idx_s] = 1; break; }
                    if (df_key[idx_s] == th) { df_val[idx_s]++; break; }
                }
            }
        }
    }

    /* Fuzzy fallback if seed artist wasn't exact match (e.g. partial name) */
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
        free(profs); free(df_key); free(df_val); free(track_aidx); free(htab);
        return 0;
    }

    /* Detect collaborations (feat. / shared album folder with seed artist) */
    for (size_t i = 0; i < n; i++) {
        uint32_t ai = track_aidx[i];
        if (ai == seed_idx || ai >= prof_n) continue;
        if (profs[ai].collab_with_seed) continue;
        if (tracks[i].artist[0] && korra_radio_str_icontains(tracks[i].artist, seed_artist)) {
            profs[ai].collab_with_seed = true;
            continue;
        }
        uint64_t fh = korra_music_fnv1a(tracks[i].folder_id, strlen(tracks[i].folder_id));
        for (size_t sf = 0; sf < n_seed_folders; sf++) {
            if (seed_folder_hashes[sf] == fh) { profs[ai].collab_with_seed = true; break; }
        }
    }

    /* Helper lambda-style lookup for IDF */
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

    /* Pass 2: score similarity for every artist B != seed */
    korra_radio_similar_artist_t *sims = calloc(prof_n, sizeof(korra_radio_similar_artist_t));
    size_t nsims = 0;
    for (size_t p = 0; p < prof_n; p++) {
        if (p == seed_idx) { profs[p].sim = 1.0; continue; }
        radio_artist_prof_t *bp = &profs[p];

        /* 1. TF-IDF cosine similarity of style/genre tokens */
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
        if (bp->collab_with_seed) score += 0.25;
        if (score > 1.0) score = 1.0;
        bp->sim = score;

        if (sims && score > 0.05) {
            snprintf(sims[nsims].artist_id, sizeof(sims[nsims].artist_id), "%s", bp->artist_id);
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

    /* Build Plexamp-style track candidate pool if caller wants a radio track queue */
    size_t out_n = 0;
    if (out_indices && max_out > 0) {
        radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
        if (cands) {
            size_t ncands = 0;
            int64_t now_ts = (int64_t)time(NULL);
            /* Compute seed artist per-track weight so seed occupies ~25-30% of mix,
             * top similar artists ~55%, extended discovery ~15-20%. */
            double neighbor_mass = 0.0;
            for (size_t i = 0; i < n; i++) {
                uint32_t ai = track_aidx[i];
                if (ai == seed_idx || ai >= prof_n) continue;
                double sim = profs[ai].sim;
                if (sim >= 0.18) neighbor_mass += (sim * sim) / (1.0 + 0.12 * (double)profs[ai].track_count);
            }
            double seed_per_track = (sp->track_count > 0 && neighbor_mass > 0.0)
                ? (0.35 * neighbor_mass / (double)sp->track_count)
                : 1.0;
            if (seed_per_track < 0.05) seed_per_track = 0.05;

            for (size_t i = 0; i < n; i++) {
                uint32_t ai = track_aidx[i];
                if (ai >= prof_n) continue;
                double w = 0.0;
                if (ai == seed_idx) {
                    w = seed_per_track;
                } else {
                    double sim = profs[ai].sim;
                    if (sim >= 0.18) {
                        /* Normalize slightly by artist catalog size so huge discographies don't drown peers */
                        w = (sim * sim) / (1.0 + 0.12 * (double)profs[ai].track_count);
                    } else if (neighbor_mass < 0.5) {
                        /* Small/untagged library fallback so radio always returns tracks */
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
                cands[ncands].artist_h = profs[ai].artist_h;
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

    free(sims);
    free(profs);
    free(df_key);
    free(df_val);
    free(track_aidx);
    free(htab);
    return out_n;
}

/* ---- Plex-Style Style/Genre Radio & Mood Radio ---- */

static size_t korra_radio_mood(const korra_track_t *tracks, size_t n,
                               const char *mood_seed,
                               korra_radio_bool_fn is_starred,
                               korra_radio_time_fn last_played,
                               size_t *out_indices, size_t max_out) {
    if (!tracks || !n || !mood_seed || !mood_seed[0] || !out_indices || !max_out) return 0;
    const korra_mood_def_t *md = korra_radio_find_mood(mood_seed);
    const char *raw = mood_seed;
    if (strncasecmp(raw, "mood:", 5) == 0) raw += 5;
    while (*raw == ' ') raw++;

    radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
    if (!cands) return 0;
    size_t ncands = 0;
    int64_t now_ts = (int64_t)time(NULL);

    for (size_t i = 0; i < n; i++) {
        double sc = md ? korra_radio_mood_score_def(&tracks[i], md) : 0.0;
        if (!md) {
            if (tracks[i].mood[0] && korra_radio_str_icontains(tracks[i].mood, raw)) sc = 1.0;
            else if (tracks[i].genre[0] && korra_radio_str_icontains(tracks[i].genre, raw)) sc = 0.75;
        }
        if (sc < 0.35) continue;
        double w = sc * sc;
        if (is_starred && is_starred(tracks[i].id)) w *= 1.35;
        if (last_played) {
            int64_t lp = last_played(tracks[i].id);
            if (lp > 0 && now_ts - lp < 7200) w *= 0.25;
        }
        char anorm[140];
        korra_radio_norm_lower(korra_radio_track_artist(&tracks[i]), anorm, sizeof(anorm));
        cands[ncands].track_idx = i;
        cands[ncands].artist_h = korra_music_fnv1a(anorm, strlen(anorm));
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

    radio_cand_t *cands = calloc(n, sizeof(radio_cand_t));
    if (!cands) return 0;
    size_t ncands = 0;
    int64_t now_ts = (int64_t)time(NULL);
    bool has_genre = (genre_seed && genre_seed[0]);

    for (size_t i = 0; i < n; i++) {
        if (from_year > 0 || to_year > 0) {
            int yr = tracks[i].year[0] ? atoi(tracks[i].year) : 0;
            if (from_year > 0 && (yr == 0 || yr < from_year)) continue;
            if (to_year > 0 && (yr == 0 || yr > to_year)) continue;
        }
        double sc = 1.0;
        if (has_genre) {
            sc = 0.0;
            char toks[6][48];
            size_t nt = korra_radio_split_tokens(tracks[i].genre, toks, 6);
            for (size_t k = 0; k < nt; k++) {
                if (strcasecmp(toks[k], genre_seed) == 0) { sc = 1.0; break; }
            }
            if (sc == 0.0 && tracks[i].genre[0] && korra_radio_str_icontains(tracks[i].genre, genre_seed))
                sc = 0.80;
            if (sc == 0.0 && tracks[i].mood[0] && korra_radio_str_icontains(tracks[i].mood, genre_seed))
                sc = 0.70;
            if (sc <= 0.0) continue;
        }
        double w = sc;
        if (is_starred && is_starred(tracks[i].id)) w *= 1.30;
        if (last_played) {
            int64_t lp = last_played(tracks[i].id);
            if (lp > 0 && now_ts - lp < 7200) w *= 0.25;
        }
        char anorm[140];
        korra_radio_norm_lower(korra_radio_track_artist(&tracks[i]), anorm, sizeof(anorm));
        cands[ncands].track_idx = i;
        cands[ncands].artist_h = korra_music_fnv1a(anorm, strlen(anorm));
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
