/* korra_music_enrich.inc — Album-First Disambiguated Radio Metadata Enricher.
 *
 * Included at the end of korra_music.c (reuses http_get_raw, url_enc, j_str_in,
 * j_int_in, find_matching_brace, korra_music_mmap_tracks).
 *
 * Strictly anchors every lookup to (Artist + Album + Year + Sample Tracklist)
 * across 100% free keyless sources (Deezer, MusicBrainz, ListenBrainz, Bandcamp,
 * TheAudioDB) plus optional Discogs (free token) / Last.fm (Pro/legacy key).
 * Scoped strictly to Music root (root_idx == 0), never Downloads/Soulseek.
 * Persists results keyed by `folder_id` in cache_dir/radio-meta.tsv so
 * homonymous artists (e.g. Celeste [Black Metal/Sludge] vs Celeste [Soul/Pop],
 * Whitehorse [Sludge/Doom] vs Whitehorse [Indie Folk/Country]) NEVER cross-contaminate.
 * Never modifies audio files. Runs inside a short-lived forked child process.
 */

#define ENRICH_MAX_ALBUMS   8192
#define ENRICH_MAX_CACHE    512

typedef struct {
    char     folder_id[17];
    char     artist_key[48];      /* "mb:<uuid>" or "dz:<id>" */
    char     artist_label[48];    /* disambiguation label e.g. "Sludge Metal", "Soul" */
    char     styles[256];         /* semicolon-separated styles/subgenres */
    char     moods[160];          /* semicolon-separated moods */
    char     similar[512];        /* semicolon-separated similar artist names */
    uint16_t bpm_avg;
    char     sources[32];         /* e.g. "dz,mb,lb,lfm,dc" */
    int64_t  updated_at;
} enrich_row_t;

typedef struct {
    char     folder_id[17];
    char     artist[128];
    char     album[160];
    char     year[8];
    uint16_t local_bpm;
    uint16_t track_count;
    char     tracks[3][128];
    size_t   ntrack_samples;
} enrich_album_t;

typedef struct {
    char key[48];
    char styles[256];
    char moods[160];
    char similar[512];
} enrich_artist_cache_t;

/* ---- Normalization, token overlap & tag classification ---- */

static void enr_clean_field(char *s) {
    if (!s) return;
    for (char *p = s; *p; p++) {
        if (*p == '\t' || *p == '\r' || *p == '\n') *p = ' ';
    }
    trim_inplace(s);
}

static void enr_norm_alnum(const char *src, char *out, size_t osz) {
    if (!osz) return;
    size_t w = 0;
    bool prev_sp = true;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && w + 1 < osz; p++) {
        if (*p >= 'A' && *p <= 'Z') { out[w++] = (char)(*p + ('a' - 'A')); prev_sp = false; }
        else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p >= 0x80) {
            out[w++] = (char)*p; prev_sp = false;
        } else if (!prev_sp) {
            out[w++] = ' '; prev_sp = true;
        }
    }
    if (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
}

static size_t enr_split_words(const char *norm, char words[][32], size_t max_w) {
    size_t cnt = 0;
    const char *p = norm;
    while (*p && cnt < max_w) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ' ') e++;
        size_t l = (size_t)(e - p);
        if (l > 0) {
            if (l >= 32) l = 31;
            memcpy(words[cnt], p, l);
            words[cnt][l] = '\0';
            cnt++;
        }
        p = e;
    }
    return cnt;
}

/* Strip trailing edition suffixes like "(Deluxe)", "[Remastered]" for comparison */
static void enr_strip_edition(const char *src, char *out, size_t osz) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%.255s", src ? src : "");
    char *par = strchr(tmp, '(');
    if (par && par > tmp + 2) {
        if (strcasestr(par, "deluxe") || strcasestr(par, "remaster") ||
            strcasestr(par, "edition") || strcasestr(par, "bonus") ||
            strcasestr(par, "expanded") || strcasestr(par, "explicit")) {
            *par = '\0';
        }
    }
    char *brk = strchr(tmp, '[');
    if (brk && brk > tmp + 2) *brk = '\0';
    enr_norm_alnum(tmp, out, osz);
}

/* Symmetric word-overlap similarity in [0.0, 1.0] (also handles substring containment for single-word titles) */
static double enr_title_sim(const char *a, const char *b) {
    char na[200], nb[200];
    enr_strip_edition(a, na, sizeof(na));
    enr_strip_edition(b, nb, sizeof(nb));
    if (!na[0] || !nb[0]) return 0.0;
    if (strcmp(na, nb) == 0) return 1.0;

    char wa[16][32], wb[16][32];
    size_t ca = enr_split_words(na, wa, 16);
    size_t cb = enr_split_words(nb, wb, 16);
    if (!ca || !cb) return 0.0;

    size_t hit = 0;
    for (size_t i = 0; i < ca; i++) {
        for (size_t j = 0; j < cb; j++) {
            if (strcmp(wa[i], wb[j]) == 0) { hit++; break; }
        }
    }
    size_t denom = ca < cb ? ca : cb;
    double cov = (double)hit / (double)denom;
    double jac = (double)hit / (double)(ca + cb - hit);
    return 0.55 * cov + 0.45 * jac;
}

static bool enr_artist_matches(const char *local_ar, const char *cand_ar) {
    char na[160], nb[160];
    enr_norm_alnum(local_ar, na, sizeof(na));
    enr_norm_alnum(cand_ar, nb, sizeof(nb));
    if (!na[0] || !nb[0]) return false;
    if (strcmp(na, nb) == 0) return true;
    /* Handle leading "the " */
    const char *pa = strncmp(na, "the ", 4) == 0 ? na + 4 : na;
    const char *pb = strncmp(nb, "the ", 4) == 0 ? nb + 4 : nb;
    if (strcmp(pa, pb) == 0) return true;
    return enr_title_sim(pa, pb) >= 0.85;
}

static bool enr_is_noise_tag(const char *tag, const char *artist_name) {
    if (!tag || !tag[0]) return true;
    size_t len = strlen(tag);
    if (len < 2 || len > 42) return true;
    /* Reject pure numbers / years (e.g. "2022", "1994", "10") */
    bool all_num = true;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)tag[i]) && tag[i] != 's') { all_num = false; break; }
    }
    if (all_num && (len != 3 || tag[2] != 's')) return true; /* allow "80s"/"90s", reject "2022" */

    /* Reject artist name echoed as tag */
    if (artist_name && artist_name[0] && strcasecmp(tag, artist_name) == 0) return true;

    static const char *const k_noise[] = {
        "seen live", "favorites", "favourite", "favorite", "albums i own", "owned",
        "my music", "spotify", "bandcamp", "itunes", "youtube", "check out",
        "under 2000 listeners", "awesome", "best", "good", "love", "amazing",
        "great", "cool", "beautiful", "epic", "masterpiece", "genius", "classic",
        "male vocalists", "female vocalists", "all", "misc", "other", "music",
        "album", "albums", "vinyl", "cd", "flac", "mp3", "download", "wishlist",
        "cassette", "lp", "ep", "demo", "single", "digital", "self-released", "diy",
        "records", "tapes", "shitpost", "meme",
        "to listen", "listen", "heard", "recommended", "top", "1001 albums",
        "grammy", "mercury prize", "soundtrack to my life", "guilty pleasure",
        "british", "american", "french", "german", "swedish", "norwegian", "finnish",
        "canadian", "australian", "japanese", "russian", "uk", "usa", "england",
        "london", "france", "canada", "australia", "germany", "sweden", "norway",
        "finland", "japan", "poland", "iceland", "scotland", "ireland", "italy",
        "spain", "netherlands", "belgium", "brazil", "mexico", "new york", "paris",
        "lyon", "melbourne", "toronto", "berlin", "tokyo"
    };
    for (size_t i = 0; i < sizeof(k_noise) / sizeof(k_noise[0]); i++) {
        if (strcasecmp(tag, k_noise[i]) == 0) return true;
    }
    if (strcasestr(tag, "seen live") || strcasestr(tag, "albums i own") ||
        strcasestr(tag, "under 2000") || strcasestr(tag, "favorite") ||
        strcasestr(tag, "favourite") || strcasestr(tag, "best of")) return true;
    return false;
}

static bool enr_is_mood_tag(const char *tag) {
    static const char *const k_mood_kw[] = {
        "chill", "chillout", "relax", "calm", "mellow", "peaceful", "soothing",
        "energetic", "aggressive", "intense", "fierce", "brutal", "heavy", "driving", "hype",
        "focus", "study", "meditative", "hypnotic", "atmospheric", "ethereal", "dreamy", "spacey",
        "melancholic", "melancholy", "sad", "depressive", "somber", "wistful", "bittersweet", "gloomy", "bleak",
        "dark", "ominous", "brooding", "eerie", "haunting", "sinister", "apocalyptic", "nihilistic", "cold",
        "upbeat", "happy", "joyful", "sunny", "bright", "feel-good", "party", "groovy", "fun", "uplifting",
        "late night", "nocturnal", "midnight", "sensual", "intimate", "smooth", "romantic", "warm", "lush",
        "workout", "angry", "furious", "raw", "chaotic", "epic", "nostalgic", "retro", "vintage"
    };
    for (size_t i = 0; i < sizeof(k_mood_kw) / sizeof(k_mood_kw[0]); i++) {
        if (strcasecmp(tag, k_mood_kw[i]) == 0) return true;
    }
    return false;
}

static void enr_append_csv_src(char *dst, size_t dsz, const char *tok) {
    if (!tok || !tok[0]) return;
    if (strstr(dst, tok)) return;
    size_t l = strlen(dst), tl = strlen(tok);
    if (l + tl + 2 >= dsz) return;
    if (l > 0) dst[l++] = ',';
    memcpy(dst + l, tok, tl + 1);
}

static void enr_add_tag(enrich_row_t *row, const char *raw_tag, const char *artist_name) {
    char clean[64];
    snprintf(clean, sizeof(clean), "%.63s", raw_tag ? raw_tag : "");
    enr_clean_field(clean);
    if (enr_is_noise_tag(clean, artist_name)) return;
    /* Title-case first letter for neat UI display */
    if (clean[0] >= 'a' && clean[0] <= 'z') clean[0] = (char)(clean[0] - ('a' - 'A'));
    if (enr_is_mood_tag(clean)) {
        append_tag_token(row->moods, sizeof(row->moods), clean);
    } else {
        append_tag_token(row->styles, sizeof(row->styles), clean);
    }
}

static void enr_add_mood(enrich_row_t *row, const char *raw_mood, const char *artist_name) {
    char clean[64];
    snprintf(clean, sizeof(clean), "%.63s", raw_mood ? raw_mood : "");
    enr_clean_field(clean);
    if (enr_is_noise_tag(clean, artist_name)) return;
    if (clean[0] >= 'a' && clean[0] <= 'z') clean[0] = (char)(clean[0] - ('a' - 'A'));
    append_tag_token(row->moods, sizeof(row->moods), clean);
}

static void enr_add_similar(char *dst, size_t dsz, const char *cand_name, const char *self_artist) {
    char clean[96];
    snprintf(clean, sizeof(clean), "%.95s", cand_name ? cand_name : "");
    enr_clean_field(clean);
    if (!clean[0] || strlen(clean) < 2) return;
    if (self_artist && enr_artist_matches(self_artist, clean)) return;
    append_tag_token(dst, dsz, clean);
}

/* ---- Persistent radio-meta.tsv load/save + status JSON ---- */

static size_t enr_load_tsv(const char *path, enrich_row_t *rows, size_t max_rows) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "r");
    if (!f) { close(fd); return 0; }
    size_t cnt = 0;
    char line[2048];
    while (cnt < max_rows && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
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
        enrich_row_t *r = &rows[cnt++];
        memset(r, 0, sizeof(*r));
        snprintf(r->folder_id, sizeof(r->folder_id), "%.16s", cols[0]);
        if (cols[1]) snprintf(r->artist_key, sizeof(r->artist_key), "%.47s", cols[1]);
        if (cols[2]) snprintf(r->artist_label, sizeof(r->artist_label), "%.47s", cols[2]);
        if (cols[3]) snprintf(r->styles, sizeof(r->styles), "%.255s", cols[3]);
        if (cols[4]) snprintf(r->moods, sizeof(r->moods), "%.159s", cols[4]);
        if (cols[5]) snprintf(r->similar, sizeof(r->similar), "%.511s", cols[5]);
        if (cols[6]) r->bpm_avg = (uint16_t)atoi(cols[6]);
        if (cols[7]) snprintf(r->sources, sizeof(r->sources), "%.31s", cols[7]);
        if (cols[8]) r->updated_at = strtoll(cols[8], NULL, 10);
    }
    fclose(f);
    return cnt;
}

static bool enr_save_tsv(const char *path, const enrich_row_t *rows, size_t cnt) {
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%.620s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return false; }
    fprintf(f, "#v1\tfolder_id\tartist_key\tartist_label\tstyles\tmoods\tsimilar_artists\tbpm_avg\tsources\tupdated_at\n");
    for (size_t i = 0; i < cnt; i++) {
        const enrich_row_t *r = &rows[i];
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%u\t%s\t%lld\n",
                r->folder_id, r->artist_key, r->artist_label,
                r->styles, r->moods, r->similar, (unsigned)r->bpm_avg,
                r->sources, (long long)r->updated_at);
    }
    fflush(f);
    (void)fsync(fileno(f));
    fclose(f);
    if (rename(tmp, path) != 0) { unlink(tmp); return false; }
    return true;
}

static void enr_json_esc_simple(const char *src, char *out, size_t osz) {
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && w + 2 < osz; p++) {
        if (*p == '"' || *p == '\\') { out[w++] = '\\'; out[w++] = (char)*p; }
        else if (*p < 0x20) out[w++] = ' ';
        else out[w++] = (char)*p;
    }
    if (osz) out[w] = '\0';
}

static void enr_write_status(const char *cache_dir, bool running, size_t done, size_t total,
                             size_t enriched, size_t skipped, size_t errors,
                             const char *current, const char *reason) {
    char path[620], tmp[640];
    snprintf(path, sizeof(path), "%.560s/radio-enrich.status", cache_dir);
    snprintf(tmp, sizeof(tmp), "%.620s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    char ec[256], er[64], buf[768];
    enr_json_esc_simple(current ? current : "", ec, sizeof(ec));
    enr_json_esc_simple(reason ? reason : "", er, sizeof(er));
    int n = snprintf(buf, sizeof(buf),
        "{\"running\":%s,\"done\":%zu,\"total\":%zu,\"enriched\":%zu,\"skipped\":%zu,"
        "\"errors\":%zu,\"current\":\"%s\",\"reason\":\"%s\",\"updated_at\":%lld}\n",
        running ? "true" : "false", done, total, enriched, skipped, errors,
        ec, er, (long long)time(NULL));
    if (n > 0) { ssize_t wr = write(fd, buf, (size_t)n); (void)wr; }
    close(fd);
    (void)rename(tmp, path);
}

static const char *enr_find_array_end(const char *arr_start) {
    if (!arr_start || *arr_start != '[') return NULL;
    int depth = 0;
    bool in_s = false, esc = false;
    for (const char *p = arr_start; *p; p++) {
        if (in_s) {
            if (esc) esc = false;
            else if (*p == '\\') esc = true;
            else if (*p == '"') in_s = false;
        } else {
            if (*p == '"') in_s = true;
            else if (*p == '[') depth++;
            else if (*p == ']') { depth--; if (depth == 0) return p; }
        }
    }
    return NULL;
}

static enrich_artist_cache_t *enr_acache_find(enrich_artist_cache_t *arr, size_t cnt, const char *key) {
    for (size_t i = 0; i < cnt; i++)
        if (strcmp(arr[i].key, key) == 0) return &arr[i];
    return NULL;
}

/* ---- Source 1: Deezer Album Search + Disambiguated Artist Related + Track BPM ---- */

static void enr_fetch_deezer(const enrich_album_t *al, enrich_row_t *row,
                             const char *api_base,
                             enrich_artist_cache_t *acache, size_t *ac_cnt) {
    const char *base = (api_base && api_base[0]) ? api_base : "https://api.deezer.com";
    char q_raw[320], q_enc[640], url[1024], err[128] = "";
    snprintf(q_raw, sizeof(q_raw), "%s %s", al->artist, al->album);
    url_encode_s(q_raw, q_enc, sizeof(q_enc));
    if (api_base && api_base[0])
        snprintf(url, sizeof(url), "%s/deezer/search/album?q=%s&limit=6", base, q_enc);
    else
        snprintf(url, sizeof(url), "%s/search/album?q=%s&limit=6", base, q_enc);

    size_t rlen = 0;
    uint8_t *raw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!raw) return;

    long best_al_id = 0, best_ar_id = 0;
    double best_score = 0.0;
    const char *dp = strstr((const char *)raw, "\"data\"");
    if (dp) dp = strchr(dp, '[');
    const char *dend = dp ? enr_find_array_end(dp) : NULL;
    if (dp && dend) {
        const char *p = dp + 1;
        while (p < dend) {
            while (p < dend && *p != '{') p++;
            if (p >= dend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > dend) break;

            char cand_title[160] = "", cand_ar[128] = "";
            int al_id = 0, ar_id = 0, nb_tr = 0;
            j_str_in(p, end, "title", cand_title, sizeof(cand_title));
            j_int_in(p, end, "id", &al_id);
            j_int_in(p, end, "nb_tracks", &nb_tr);
            const char *ap = strstr(p, "\"artist\"");
            if (ap && ap < end) {
                const char *ab = strchr(ap, '{');
                const char *ae = ab ? find_matching_brace(ab) : NULL;
                if (ab && ae && ae < end) {
                    j_str_in(ab, ae, "name", cand_ar, sizeof(cand_ar));
                    j_int_in(ab, ae, "id", &ar_id);
                }
            }
            if (al_id > 0 && ar_id > 0 && enr_artist_matches(al->artist, cand_ar)) {
                double sc = enr_title_sim(al->album, cand_title);
                if (al->track_count > 0 && nb_tr > 0 && abs((int)al->track_count - nb_tr) <= 2) sc += 0.10;
                if (sc >= 0.62 && sc > best_score) {
                    best_score = sc;
                    best_al_id = al_id;
                    best_ar_id = ar_id;
                }
            }
            p = end + 1;
        }
    }
    free(raw);
    if (best_al_id <= 0 || best_ar_id <= 0) return;

    /* Fetch full album details: verify year & tracklist + extract genres & sample track ID */
    if (api_base && api_base[0])
        snprintf(url, sizeof(url), "%s/deezer/album/%ld", base, best_al_id);
    else
        snprintf(url, sizeof(url), "%s/album/%ld", base, best_al_id);
    uint8_t *araw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!araw) return;
    const char *as = (const char *)araw;
    const char *aend = as + rlen;

    char rdate[24] = "";
    j_str_in(as, aend, "release_date", rdate, sizeof(rdate));
    int dz_yr = atoi(rdate), loc_yr = atoi(al->year);

    /* Tracklist verification against sample tracks */
    size_t track_hits = 0;
    int first_tid = 0;
    const char *tp = strstr(as, "\"tracks\"");
    if (tp) tp = strstr(tp, "\"data\"");
    if (tp) tp = strchr(tp, '[');
    const char *tend = tp ? enr_find_array_end(tp) : NULL;
    if (tp && tend) {
        const char *p = tp + 1;
        while (p < tend) {
            while (p < tend && *p != '{') p++;
            if (p >= tend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > tend) break;
            int tid = 0; char tname[128] = "";
            j_int_in(p, end, "id", &tid);
            j_str_in(p, end, "title", tname, sizeof(tname));
            if (!first_tid && tid > 0) first_tid = tid;
            for (size_t k = 0; k < al->ntrack_samples; k++) {
                if (enr_title_sim(al->tracks[k], tname) >= 0.70) { track_hits++; break; }
            }
            p = end + 1;
        }
    }

    /* Reject mismatched album if year is far off AND zero tracks matched */
    bool verified = (track_hits > 0) || (best_score >= 0.85 && (loc_yr <= 0 || dz_yr <= 0 || abs(loc_yr - dz_yr) <= 3));
    if (!verified) { free(araw); return; }

    /* Harvest Deezer album genres */
    const char *gp = strstr(as, "\"genres\"");
    if (gp) gp = strstr(gp, "\"data\"");
    if (gp) gp = strchr(gp, '[');
    const char *gend = gp ? enr_find_array_end(gp) : NULL;
    if (gp && gend) {
        const char *p = gp + 1;
        while (p < gend) {
            while (p < gend && *p != '{') p++;
            if (p >= gend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > gend) break;
            char gname[64] = "";
            if (j_str_in(p, end, "name", gname, sizeof(gname)) && gname[0])
                enr_add_tag(row, gname, al->artist);
            p = end + 1;
        }
    }
    free(araw);

    char dz_key[48];
    snprintf(dz_key, sizeof(dz_key), "dz:%ld", best_ar_id);
    if (!row->artist_key[0]) snprintf(row->artist_key, sizeof(row->artist_key), "%s", dz_key);
    enr_append_csv_src(row->sources, sizeof(row->sources), "dz");

    /* Optional BPM probe from 1 track if local album has no BPM */
    if (row->bpm_avg == 0 && al->local_bpm == 0 && first_tid > 0) {
        if (api_base && api_base[0])
            snprintf(url, sizeof(url), "%s/deezer/track/%d", base, first_tid);
        else
            snprintf(url, sizeof(url), "%s/track/%d", base, first_tid);
        uint8_t *traw = http_get_raw(url, NULL, 64 * 1024, &rlen, NULL, 0, err, sizeof(err));
        if (traw) {
            int bpm = 0;
            if (j_int_in((const char *)traw, (const char *)traw + rlen, "bpm", &bpm) && bpm >= 40 && bpm <= 240)
                row->bpm_avg = (uint16_t)bpm;
            free(traw);
        }
    }

    /* Disambiguated /artist/<dz_artist_id>/related (cached per dz_key!) */
    enrich_artist_cache_t *hit = enr_acache_find(acache, *ac_cnt, dz_key);
    if (hit) {
        if (hit->similar[0]) {
            char copy[512]; snprintf(copy, sizeof(copy), "%s", hit->similar);
            char *p = copy;
            while (*p) {
                char *sc = strchr(p, ';');
                if (sc) *sc = '\0';
                enr_add_similar(row->similar, sizeof(row->similar), p, al->artist);
                if (!sc) break;
                p = sc + 1;
            }
        }
        return;
    }

    if (api_base && api_base[0])
        snprintf(url, sizeof(url), "%s/deezer/artist/%ld/related?limit=16", base, best_ar_id);
    else
        snprintf(url, sizeof(url), "%s/artist/%ld/related?limit=16", base, best_ar_id);
    uint8_t *rel = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!rel) return;

    enrich_artist_cache_t *slot = (*ac_cnt < ENRICH_MAX_CACHE) ? &acache[(*ac_cnt)++] : NULL;
    if (slot) { memset(slot, 0, sizeof(*slot)); snprintf(slot->key, sizeof(slot->key), "%s", dz_key); }

    const char *rp = strstr((const char *)rel, "\"data\"");
    if (rp) rp = strchr(rp, '[');
    const char *rend = rp ? enr_find_array_end(rp) : NULL;
    if (rp && rend) {
        const char *p = rp + 1;
        while (p < rend) {
            while (p < rend && *p != '{') p++;
            if (p >= rend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > rend) break;
            char rname[96] = "";
            if (j_str_in(p, end, "name", rname, sizeof(rname)) && rname[0]) {
                enr_add_similar(row->similar, sizeof(row->similar), rname, al->artist);
                if (slot) enr_add_similar(slot->similar, sizeof(slot->similar), rname, al->artist);
            }
            p = end + 1;
        }
    }
    free(rel);
}

/* ---- Source 2: MusicBrainz release-group (MBID disambiguation) + ListenBrainz Similar Artists ---- */

static uint8_t *enr_mb_get(const char *url, bool is_mock, size_t *out_len) {
    char err[128] = "";
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!is_mock) {
            struct timespec ts = { 1, 100000000L }; /* Respect MB 1 req/s rate limit */
            nanosleep(&ts, NULL);
        }
        uint8_t *raw = http_get_raw(url, NULL, 256 * 1024, out_len, NULL, 0, err, sizeof(err));
        if (raw) return raw;
        if (is_mock || (strcmp(err, "http_503") != 0 && strcmp(err, "http_429") != 0)) break;
        struct timespec ts2 = { 2, 0 };
        nanosleep(&ts2, NULL);
    }
    return NULL;
}

static size_t enr_harvest_mb_tags(const char *obj_s, const char *obj_e, const char *field_name,
                                  enrich_row_t *row, enrich_artist_cache_t *slot, const char *artist_name) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", field_name);
    const char *tp = strstr(obj_s, pat);
    if (!tp || tp >= obj_e) return 0;
    const char *arr = strchr(tp + strlen(pat), '[');
    if (!arr || arr >= obj_e) return 0;
    const char *aend = enr_find_array_end(arr);
    if (!aend || aend > obj_e) return 0;
    size_t got = 0;
    const char *p = arr + 1;
    while (p < aend) {
        while (p < aend && *p != '{') p++;
        if (p >= aend) break;
        const char *end = find_matching_brace(p);
        if (!end || end > aend) break;
        char tname[64] = "";
        int cnt = 1;
        j_int_in(p, end, "count", &cnt);
        if (cnt >= 1 && j_str_in(p, end, "name", tname, sizeof(tname)) && tname[0]) {
            enr_add_tag(row, tname, artist_name);
            got++;
            if (slot) {
                char clean[64];
                snprintf(clean, sizeof(clean), "%.63s", tname);
                enr_clean_field(clean);
                if (!enr_is_noise_tag(clean, artist_name)) {
                    if (clean[0] >= 'a' && clean[0] <= 'z') clean[0] = (char)(clean[0] - ('a' - 'A'));
                    if (enr_is_mood_tag(clean)) append_tag_token(slot->moods, sizeof(slot->moods), clean);
                    else append_tag_token(slot->styles, sizeof(slot->styles), clean);
                }
            }
        }
        p = end + 1;
    }
    return got;
}

static void enr_apply_acache_to_row(const enrich_artist_cache_t *hit, enrich_row_t *row,
                                    const char *artist_name) {
    char copy[512];
    if (hit->styles[0]) {
        snprintf(copy, sizeof(copy), "%s", hit->styles);
        for (char *p = copy; *p; ) {
            char *sc = strchr(p, ';'); if (sc) *sc = '\0';
            append_tag_token(row->styles, sizeof(row->styles), p);
            if (!sc) break;
            p = sc + 1;
        }
    }
    if (hit->moods[0]) {
        snprintf(copy, sizeof(copy), "%s", hit->moods);
        for (char *p = copy; *p; ) {
            char *sc = strchr(p, ';'); if (sc) *sc = '\0';
            append_tag_token(row->moods, sizeof(row->moods), p);
            if (!sc) break;
            p = sc + 1;
        }
    }
    if (hit->similar[0]) {
        snprintf(copy, sizeof(copy), "%s", hit->similar);
        for (char *p = copy; *p; ) {
            char *sc = strchr(p, ';'); if (sc) *sc = '\0';
            enr_add_similar(row->similar, sizeof(row->similar), p, artist_name);
            if (!sc) break;
            p = sc + 1;
        }
        enr_append_csv_src(row->sources, sizeof(row->sources), "lb");
    }
}

/* Keyless ListenBrainz metadata (MBID artist tags fallback + MBID Similar Artists) */
static void enr_fetch_lb_for_mbid(const char *mbid, const char *artist_name,
                                  enrich_row_t *row, enrich_artist_cache_t *slot,
                                  const char *api_base, bool need_tags) {
    bool is_mock = (api_base && api_base[0]);
    char url[1200], err[128] = "";
    size_t rlen = 0;

    if (need_tags) {
        const char *lba_base = is_mock ? api_base : "https://api.listenbrainz.org";
        snprintf(url, sizeof(url), "%s%s/1/metadata/artist/?artist_mbids=%.39s&inc=tag",
                 lba_base, is_mock ? "/lb-api" : "", mbid);
        uint8_t *traw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
        if (traw) {
            const char *s = (const char *)traw, *se = s + rlen;
            const char *tp = strstr(s, "\"tag\"");
            const char *ap = (tp && tp < se) ? strstr(tp + 5, "\"artist\"") : strstr(s, "\"artist\"");
            const char *arr = NULL;
            if (ap && ap < se) {
                const char *col = strchr(ap + 8, ':');
                if (col && col < se) {
                    col++;
                    while (col < se && (*col == ' ' || *col == '\t' || *col == '\r' || *col == '\n')) col++;
                    if (col < se && *col == '[') arr = col;
                }
            }
            const char *aend = (arr && arr < se) ? enr_find_array_end(arr) : NULL;
            size_t got = 0;
            if (arr && aend && aend <= se) {
                const char *p = arr + 1;
                while (p < aend && got < 14) {
                    while (p < aend && *p != '{') p++;
                    if (p >= aend) break;
                    const char *end = find_matching_brace(p);
                    if (!end || end > aend) break;
                    char tname[64] = "";
                    int cnt = 1;
                    j_int_in(p, end, "count", &cnt);
                    if (cnt >= 1 && j_str_in(p, end, "tag", tname, sizeof(tname)) && tname[0]) {
                        enr_add_tag(row, tname, artist_name);
                        got++;
                        if (slot) {
                            char clean[64];
                            snprintf(clean, sizeof(clean), "%.63s", tname);
                            enr_clean_field(clean);
                            if (!enr_is_noise_tag(clean, artist_name)) {
                                if (clean[0] >= 'a' && clean[0] <= 'z') clean[0] = (char)(clean[0] - ('a' - 'A'));
                                if (enr_is_mood_tag(clean)) append_tag_token(slot->moods, sizeof(slot->moods), clean);
                                else append_tag_token(slot->styles, sizeof(slot->styles), clean);
                            }
                        }
                    }
                    p = end + 1;
                }
            }
            if (got > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "lb");
            free(traw);
        }
    }

    const char *lb_base = is_mock ? api_base : "https://labs.api.listenbrainz.org";
    snprintf(url, sizeof(url),
             "%s%s/similar-artists/json?artist_mbids=%.39s&algorithm=session_based_days_9000_session_300_contribution_5_threshold_15_limit_50_skip_30",
             lb_base, is_mock ? "/lb" : "", mbid);
    uint8_t *lraw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (lraw) {
        const char *p = strchr((const char *)lraw, '[');
        const char *lend = p ? enr_find_array_end(p) : NULL;
        size_t added = 0;
        if (p && lend) {
            p++;
            while (p < lend && added < 16) {
                while (p < lend && *p != '{') p++;
                if (p >= lend) break;
                const char *end = find_matching_brace(p);
                if (!end || end > lend) break;
                char sname[96] = "";
                if (j_str_in(p, end, "name", sname, sizeof(sname)) && sname[0]) {
                    enr_add_similar(row->similar, sizeof(row->similar), sname, artist_name);
                    if (slot) enr_add_similar(slot->similar, sizeof(slot->similar), sname, artist_name);
                    added++;
                }
                p = end + 1;
            }
        }
        if (added > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "lb");
        free(lraw);
    }
}

static void enr_fetch_mb_and_lb(const enrich_album_t *al, enrich_row_t *row,
                                const char *api_base,
                                enrich_artist_cache_t *acache, size_t *ac_cnt) {
    bool is_mock = (api_base && api_base[0]);
    const char *mb_base = is_mock ? api_base : "https://musicbrainz.org";
    char q_raw[384], q_enc[768], url[1200];
    snprintf(q_raw, sizeof(q_raw), "artist:\"%s\" AND releasegroup:\"%s\"", al->artist, al->album);
    url_encode_s(q_raw, q_enc, sizeof(q_enc));
    snprintf(url, sizeof(url), "%s%s/ws/2/release-group/?query=%s&fmt=json&limit=5",
             mb_base, is_mock ? "/mb" : "", q_enc);

    size_t rlen = 0;
    uint8_t *raw = enr_mb_get(url, is_mock, &rlen);
    if (!raw) return;

    char best_ar_mbid[40] = "", best_disambig[64] = "";
    const char *best_p = NULL, *best_e = NULL;
    double best_score = 0.0;
    int loc_yr = atoi(al->year);

    const char *ap = strstr((const char *)raw, "\"release-groups\"");
    if (ap) ap = strchr(ap, '[');
    const char *aend = ap ? enr_find_array_end(ap) : NULL;
    if (ap && aend) {
        const char *p = ap + 1;
        while (p < aend) {
            while (p < aend && *p != '{') p++;
            if (p >= aend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > aend) break;

            char rg_title[160] = "", fdate[24] = "", ar_name[128] = "", ar_id[48] = "", dis[64] = "";
            j_str_in(p, end, "title", rg_title, sizeof(rg_title));
            j_str_in(p, end, "first-release-date", fdate, sizeof(fdate));

            const char *ac = strstr(p, "\"artist-credit\"");
            if (ac && ac < end) {
                const char *ao = strstr(ac, "\"artist\"");
                const char *ab = (ao && ao < end) ? strchr(ao, '{') : NULL;
                const char *ae = (ab && ab < end) ? find_matching_brace(ab) : NULL;
                if (ab && ae && ae < end) {
                    j_str_in(ab, ae, "id", ar_id, sizeof(ar_id));
                    j_str_in(ab, ae, "name", ar_name, sizeof(ar_name));
                    j_str_in(ab, ae, "disambiguation", dis, sizeof(dis));
                }
            }

            if (ar_id[0] && enr_artist_matches(al->artist, ar_name)) {
                double sc = enr_title_sim(al->album, rg_title);
                int ryr = atoi(fdate);
                if (loc_yr > 0 && ryr > 0) {
                    int diff = abs(loc_yr - ryr);
                    if (diff <= 1) sc += 0.15;
                    else if (diff <= 3) sc += 0.05;
                    else if (diff > 6) sc -= 0.25;
                }
                if (sc >= 0.65 && sc > best_score) {
                    best_score = sc;
                    best_p = p; best_e = end;
                    snprintf(best_ar_mbid, sizeof(best_ar_mbid), "%.39s", ar_id);
                    snprintf(best_disambig, sizeof(best_disambig), "%.63s", dis);
                }
            }
            p = end + 1;
        }
    }

    if (!best_ar_mbid[0]) { free(raw); return; }

    /* Harvest release-group tags directly */
    if (best_p && best_e) enr_harvest_mb_tags(best_p, best_e, "tags", row, NULL, al->artist);
    free(raw);

    /* MBID always overrides dz:<id> as the canonical disambiguated artist key! */
    char mb_key[48];
    snprintf(mb_key, sizeof(mb_key), "mb:%.39s", best_ar_mbid);
    snprintf(row->artist_key, sizeof(row->artist_key), "%s", mb_key);
    if (!row->artist_label[0] && best_disambig[0]) {
        enr_clean_field(best_disambig);
        snprintf(row->artist_label, sizeof(row->artist_label), "%.47s", best_disambig);
    }
    enr_append_csv_src(row->sources, sizeof(row->sources), "mb");

    /* Check artist MBID cache before querying MB artist tags + ListenBrainz */
    enrich_artist_cache_t *hit = enr_acache_find(acache, *ac_cnt, mb_key);
    if (hit) {
        enr_apply_acache_to_row(hit, row, al->artist);
        return;
    }

    enrich_artist_cache_t *slot = (*ac_cnt < ENRICH_MAX_CACHE) ? &acache[(*ac_cnt)++] : NULL;
    if (slot) { memset(slot, 0, sizeof(*slot)); snprintf(slot->key, sizeof(slot->key), "%s", mb_key); }

    /* MBID-anchored artist tags & genres (100% homonym-safe) */
    size_t mb_tags_got = 0;
    snprintf(url, sizeof(url), "%s%s/ws/2/artist/%s?inc=tags+genres&fmt=json",
             mb_base, is_mock ? "/mb" : "", best_ar_mbid);
    uint8_t *araw = enr_mb_get(url, is_mock, &rlen);
    if (araw) {
        mb_tags_got += enr_harvest_mb_tags((const char *)araw, (const char *)araw + rlen, "genres", row, slot, al->artist);
        mb_tags_got += enr_harvest_mb_tags((const char *)araw, (const char *)araw + rlen, "tags", row, slot, al->artist);
        free(araw);
    }

    /* ListenBrainz MBID Similar Artists + keyless MBID tag fallback if MB returned 0 tags / 503 */
    enr_fetch_lb_for_mbid(best_ar_mbid, al->artist, row, slot, api_base, mb_tags_got == 0);
}

/* ---- Source 3: Bandcamp Album Tags (100% free, keyless, album + tracklist verified!) ---- */

static void enr_fetch_bandcamp(const enrich_album_t *al, enrich_row_t *row, const char *api_base) {
    bool is_mock = (api_base && api_base[0]);
    const char *base = is_mock ? api_base : "https://bandcamp.com";
    char q_raw[320], q_enc[640], url[1024], err[128] = "";
    snprintf(q_raw, sizeof(q_raw), "%s %s", al->artist, al->album);
    url_encode_s(q_raw, q_enc, sizeof(q_enc));
    snprintf(url, sizeof(url), "%s%s/api/fuzzysearch/2/app_autocomplete?q=%.600s",
             base, is_mock ? "/bandcamp" : "", q_enc);

    size_t rlen = 0;
    uint8_t *raw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!raw) return;

    long long best_bid = 0, best_aid = 0;
    double best_score = 0.0;
    const char *rp = strstr((const char *)raw, "\"results\"");
    if (rp) rp = strchr(rp, '[');
    const char *rend = rp ? enr_find_array_end(rp) : NULL;
    if (rp && rend) {
        const char *p = rp + 1;
        while (p < rend) {
            while (p < rend && *p != '{') p++;
            if (p >= rend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > rend) break;

            char rtype[8] = "", bname[128] = "", aname[160] = "";
            j_str_in(p, end, "type", rtype, sizeof(rtype));
            if (rtype[0] == 'a') {
                j_str_in(p, end, "band_name", bname, sizeof(bname));
                j_str_in(p, end, "name", aname, sizeof(aname));
                long long bid = 0, aid = 0;
                const char *kp;
                if ((kp = strstr(p, "\"band_id\"")) && kp < end && (kp = strchr(kp, ':'))) bid = strtoll(kp + 1, NULL, 10);
                if ((kp = strstr(p, "\"id\"")) && kp < end && (kp = strchr(kp, ':'))) aid = strtoll(kp + 1, NULL, 10);
                if (bid > 0 && aid > 0 && enr_artist_matches(al->artist, bname)) {
                    double sc = enr_title_sim(al->album, aname);
                    if (sc >= 0.65 && sc > best_score) {
                        best_score = sc;
                        best_bid = bid;
                        best_aid = aid;
                    }
                }
            }
            p = end + 1;
        }
    }
    free(raw);
    if (best_bid <= 0 || best_aid <= 0) return;

    snprintf(url, sizeof(url), "%s%s/api/mobile/24/tralbum_details?band_id=%lld&tralbum_type=a&tralbum_id=%lld",
             base, is_mock ? "/bandcamp" : "", best_bid, best_aid);
    uint8_t *draw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!draw) return;

    const char *ds = (const char *)draw, *dend = ds + rlen;
    int bc_yr = 0, loc_yr = atoi(al->year);
    const char *rdp = strstr(ds, "\"release_date\"");
    if (rdp && rdp < dend) {
        const char *col = strchr(rdp, ':');
        if (col) {
            long long ts = strtoll(col + 1, NULL, 10);
            if (ts > 0 && ts < 4102444800LL) {
                time_t tt = (time_t)ts;
                struct tm gtm;
                if (gmtime_r(&tt, &gtm)) bc_yr = gtm.tm_year + 1900;
            }
        }
    }

    size_t track_hits = 0;
    const char *trp = strstr(ds, "\"tracks\"");
    const char *tra = (trp && trp < dend) ? strchr(trp + 8, '[') : NULL;
    const char *tre = (tra && tra < dend) ? enr_find_array_end(tra) : NULL;
    if (tra && tre && tre <= dend) {
        const char *p = tra + 1;
        while (p < tre) {
            while (p < tre && *p != '{') p++;
            if (p >= tre) break;
            const char *end = find_matching_brace(p);
            if (!end || end > tre) break;
            char tname[160] = "";
            if (j_str_in(p, end, "title", tname, sizeof(tname)) && tname[0]) {
                for (size_t k = 0; k < al->ntrack_samples; k++) {
                    if (enr_title_sim(al->tracks[k], tname) >= 0.70) { track_hits++; break; }
                }
            }
            p = end + 1;
        }
    }

    /* Require tracklist hit OR strong title + year match (blocks homonyms & troll uploads) */
    bool verified = (track_hits > 0) || (best_score >= 0.85 && (loc_yr <= 0 || bc_yr <= 0 || abs(loc_yr - bc_yr) <= 3));
    if (!verified) { free(draw); return; }

    size_t added = 0;
    const char *tgp = strstr(ds, "\"tags\"");
    const char *tga = (tgp && tgp < dend) ? strchr(tgp + 6, '[') : NULL;
    const char *tge = (tga && tga < dend) ? enr_find_array_end(tga) : NULL;
    if (tga && tge && tge <= dend) {
        const char *p = tga + 1;
        while (p < tge && added < 14) {
            while (p < tge && *p != '{') p++;
            if (p >= tge) break;
            const char *end = find_matching_brace(p);
            if (!end || end > tge) break;
            bool is_loc = false;
            const char *lp = strstr(p, "\"isloc\"");
            if (lp && lp < end) {
                lp += 7;
                while (lp < end && (*lp == ' ' || *lp == '\t' || *lp == ':')) lp++;
                if (lp + 4 <= end && strncmp(lp, "true", 4) == 0) is_loc = true;
            }
            if (!is_loc) {
                char tname[64] = "";
                if (j_str_in(p, end, "name", tname, sizeof(tname)) && tname[0]) {
                    if (!enr_is_noise_tag(tname, al->artist)) {
                        enr_add_tag(row, tname, al->artist);
                        added++;
                    }
                }
            }
            p = end + 1;
        }
    }
    free(draw);

    if (!row->artist_key[0]) snprintf(row->artist_key, sizeof(row->artist_key), "bc:%lld", best_bid);
    if (added > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "bc");
}

/* ---- Source 4: TheAudioDB Album Genre, Style, Mood & MBID Fallback (100% free public key 123) ---- */

static void enr_fetch_theaudiodb(const enrich_album_t *al, enrich_row_t *row,
                                 const char *api_base,
                                 enrich_artist_cache_t *acache, size_t *ac_cnt) {
    bool is_mock = (api_base && api_base[0]);
    if (!is_mock) {
        struct timespec ts = { 0, 350000000L }; /* Polite pacing under TheAudioDB 2 req/s free limit */
        nanosleep(&ts, NULL);
    }
    const char *base = is_mock ? api_base : "https://www.theaudiodb.com";
    char ear[256], eal[320], url[1200], err[128] = "";
    url_encode_s(al->artist, ear, sizeof(ear));
    url_encode_s(al->album, eal, sizeof(eal));
    snprintf(url, sizeof(url), "%s%s/searchalbum.php?s=%.240s&a=%.300s",
             base, is_mock ? "/tadb" : "/api/v1/json/123", ear, eal);

    size_t rlen = 0;
    uint8_t *raw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!raw) return;

    const char *s = (const char *)raw, *se = s + rlen;
    const char *ap = strstr(s, "\"album\"");
    const char *arr = NULL;
    if (ap && ap < se) {
        const char *col = strchr(ap + 7, ':');
        if (col && col < se) {
            col++;
            while (col < se && (*col == ' ' || *col == '\t' || *col == '\r' || *col == '\n')) col++;
            if (col < se && *col == '[') arr = col;
        }
    }
    const char *aend = (arr && arr < se) ? enr_find_array_end(arr) : NULL;
    int loc_yr = atoi(al->year);
    char discovered_mbid[40] = "";
    size_t added = 0;

    if (arr && aend && aend <= se) {
        const char *p = arr + 1;
        while (p < aend) {
            while (p < aend && *p != '{') p++;
            if (p >= aend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > aend) break;

            char car[128] = "", cal[160] = "", cyr[16] = "";
            char cgen[64] = "", csty[64] = "", cmood[64] = "", cmbid[48] = "";
            j_str_in(p, end, "strArtist", car, sizeof(car));
            j_str_in(p, end, "strAlbum", cal, sizeof(cal));
            j_str_in(p, end, "intYearReleased", cyr, sizeof(cyr));
            j_str_in(p, end, "strGenre", cgen, sizeof(cgen));
            j_str_in(p, end, "strStyle", csty, sizeof(csty));
            j_str_in(p, end, "strMood", cmood, sizeof(cmood));
            j_str_in(p, end, "strMusicBrainzArtistID", cmbid, sizeof(cmbid));

            double sim = enr_title_sim(al->album, cal);
            bool ok = enr_artist_matches(al->artist, car) && sim >= 0.72;
            /* Strict MBID homonym guard if MB already resolved this album's artist */
            if (ok && strncmp(row->artist_key, "mb:", 3) == 0 && cmbid[0] &&
                strcasecmp(row->artist_key + 3, cmbid) != 0) {
                ok = false;
            }
            int tyr = atoi(cyr);
            if (ok && sim < 0.90 && loc_yr > 0 && tyr > 0 && abs(loc_yr - tyr) > 4) ok = false;

            if (ok) {
                if (cgen[0]) { enr_add_tag(row, cgen, al->artist); added++; }
                if (csty[0] && !(cgen[0] && strcasecmp(csty, "Rock/Pop") == 0)) {
                    enr_add_tag(row, csty, al->artist);
                    added++;
                }
                if (cmood[0]) { enr_add_mood(row, cmood, al->artist); added++; }
                if (strlen(cmbid) == 36 && strncmp(row->artist_key, "mb:", 3) != 0)
                    snprintf(discovered_mbid, sizeof(discovered_mbid), "%.36s", cmbid);
                break;
            }
            p = end + 1;
        }
    }
    free(raw);

    if (added > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "tadb");

    /* If MusicBrainz missed (e.g. 503) but TheAudioDB supplied the exact artist MBID,
     * upgrade artist_key to mb:<uuid> and unlock ListenBrainz MBID tags + similar artists! */
    if (discovered_mbid[0]) {
        char mb_key[48];
        snprintf(mb_key, sizeof(mb_key), "mb:%.36s", discovered_mbid);
        snprintf(row->artist_key, sizeof(row->artist_key), "%s", mb_key);
        enr_append_csv_src(row->sources, sizeof(row->sources), "tadb");
        enrich_artist_cache_t *hit = enr_acache_find(acache, *ac_cnt, mb_key);
        if (hit) {
            enr_apply_acache_to_row(hit, row, al->artist);
        } else {
            enrich_artist_cache_t *slot = (*ac_cnt < ENRICH_MAX_CACHE) ? &acache[(*ac_cnt)++] : NULL;
            if (slot) { memset(slot, 0, sizeof(*slot)); snprintf(slot->key, sizeof(slot->key), "%s", mb_key); }
            enr_fetch_lb_for_mbid(discovered_mbid, al->artist, row, slot, api_base, true);
        }
    }
}

/* ---- Source 3: Last.fm Album/Track Tags & Track-Anchored Similar Artists (optional API key) ---- */

static size_t enr_harvest_lfm_tags(const char *raw, size_t rlen, enrich_row_t *row, const char *artist_name) {
    const char *tp = strstr(raw, "\"tag\"");
    if (!tp || tp >= raw + rlen) return 0;
    const char *arr = strchr(tp + 5, '[');
    const char *aend = arr ? enr_find_array_end(arr) : NULL;
    if (!arr || !aend) return 0;
    size_t got = 0;
    const char *p = arr + 1;
    while (p < aend && got < 14) {
        while (p < aend && *p != '{') p++;
        if (p >= aend) break;
        const char *end = find_matching_brace(p);
        if (!end || end > aend) break;
        char tname[64] = "";
        int cnt = 100;
        j_int_in(p, end, "count", &cnt);
        if (cnt >= 15 && j_str_in(p, end, "name", tname, sizeof(tname)) && tname[0]) {
            if (!enr_is_noise_tag(tname, artist_name)) {
                enr_add_tag(row, tname, artist_name);
                got++;
            }
        }
        p = end + 1;
    }
    return got;
}

static void enr_fetch_lastfm(const enrich_album_t *al, enrich_row_t *row,
                             const char *lfm_key, const char *api_base) {
    if (!lfm_key || !lfm_key[0]) return;
    bool is_mock = (api_base && api_base[0]);
    const char *base = is_mock ? api_base : "https://ws.audioscrobbler.com";
    char ear[256], eal[320], ekey[128], url[1200], err[128] = "";
    url_encode_s(al->artist, ear, sizeof(ear));
    url_encode_s(al->album, eal, sizeof(eal));
    url_encode_s(lfm_key, ekey, sizeof(ekey));

    /* 1. album.getTopTags (homonym-safe!) */
    snprintf(url, sizeof(url), "%s%s/2.0/?method=album.getTopTags&artist=%s&album=%s&api_key=%s&autocorrect=0&format=json",
             base, is_mock ? "/lfm" : "", ear, eal, ekey);
    size_t rlen = 0, got = 0;
    uint8_t *raw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (raw) {
        got = enr_harvest_lfm_tags((const char *)raw, rlen, row, al->artist);
        free(raw);
    }

    /* 2. Fallback to track.getTopTags if album had < 2 usable tags */
    if (got < 2 && al->ntrack_samples > 0) {
        char etr[256];
        url_encode_s(al->tracks[0], etr, sizeof(etr));
        snprintf(url, sizeof(url), "%s%s/2.0/?method=track.getTopTags&artist=%s&track=%s&api_key=%s&autocorrect=0&format=json",
                 base, is_mock ? "/lfm" : "", ear, etr, ekey);
        raw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
        if (raw) {
            got += enr_harvest_lfm_tags((const char *)raw, rlen, row, al->artist);
            free(raw);
        }
    }

    /* 3. track.getSimilar for up to 2 sample tracks (NEVER raw artist.getSimilar!) */
    size_t sim_got = 0;
    size_t nprobe = al->ntrack_samples < 2 ? al->ntrack_samples : 2;
    for (size_t k = 0; k < nprobe; k++) {
        char etr[256];
        url_encode_s(al->tracks[k], etr, sizeof(etr));
        snprintf(url, sizeof(url), "%s%s/2.0/?method=track.getSimilar&artist=%s&track=%s&limit=10&api_key=%s&autocorrect=0&format=json",
                 base, is_mock ? "/lfm" : "", ear, etr, ekey);
        raw = http_get_raw(url, NULL, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
        if (!raw) continue;
        const char *tp = strstr((const char *)raw, "\"track\"");
        const char *arr = tp ? strchr(tp + 7, '[') : NULL;
        const char *aend = arr ? enr_find_array_end(arr) : NULL;
        if (arr && aend) {
            const char *p = arr + 1;
            while (p < aend) {
                while (p < aend && *p != '{') p++;
                if (p >= aend) break;
                const char *end = find_matching_brace(p);
                if (!end || end > aend) break;
                const char *ao = strstr(p, "\"artist\"");
                const char *ab = (ao && ao < end) ? strchr(ao, '{') : NULL;
                const char *ae = (ab && ab < end) ? find_matching_brace(ab) : NULL;
                if (ab && ae && ae < end) {
                    char sname[96] = "";
                    if (j_str_in(ab, ae, "name", sname, sizeof(sname)) && sname[0]) {
                        enr_add_similar(row->similar, sizeof(row->similar), sname, al->artist);
                        sim_got++;
                    }
                }
                p = end + 1;
            }
        }
        free(raw);
    }

    if (got > 0 || sim_got > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "lfm");
}

/* ---- Source 4: Discogs Release Styles (optional token, reuses Music -> Settings token) ---- */

static void enr_harvest_str_array(const char *obj_s, const char *obj_e, const char *field_name,
                                  enrich_row_t *row, const char *artist_name, size_t *added) {
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", field_name);
    const char *fp = strstr(obj_s, pat);
    if (!fp || fp >= obj_e) return;
    const char *arr = strchr(fp + strlen(pat), '[');
    const char *aend = (arr && arr < obj_e) ? enr_find_array_end(arr) : NULL;
    if (!arr || !aend || aend > obj_e) return;
    const char *p = arr + 1;
    while (p < aend) {
        const char *q1 = strchr(p, '"');
        if (!q1 || q1 >= aend) break;
        const char *q2 = strchr(q1 + 1, '"');
        if (!q2 || q2 >= aend) break;
        char val[64];
        size_t l = (size_t)(q2 - q1 - 1);
        if (l > 0) {
            if (l >= sizeof(val)) l = sizeof(val) - 1;
            memcpy(val, q1 + 1, l); val[l] = '\0';
            enr_add_tag(row, val, artist_name);
            (*added)++;
        }
        p = q2 + 1;
    }
}

static void enr_fetch_discogs(const enrich_album_t *al, enrich_row_t *row,
                              const char *discogs_token, const char *api_base) {
    if (!discogs_token || !discogs_token[0]) return;
    bool is_mock = (api_base && api_base[0]);
    const char *base = is_mock ? api_base : "https://api.discogs.com";
    char ear[256], eal[320], url[1200], hdr[300], err[128] = "";
    url_encode_s(al->artist, ear, sizeof(ear));
    url_encode_s(al->album, eal, sizeof(eal));
    snprintf(url, sizeof(url), "%s%s/database/search?type=release&artist=%s&release_title=%s&per_page=3",
             base, is_mock ? "/discogs" : "", ear, eal);
    snprintf(hdr, sizeof(hdr), "Authorization: Discogs token=%s\r\n", discogs_token);

    size_t rlen = 0;
    uint8_t *raw = http_get_raw(url, hdr, 128 * 1024, &rlen, NULL, 0, err, sizeof(err));
    if (!raw) return;

    const char *rp = strstr((const char *)raw, "\"results\"");
    const char *arr = rp ? strchr(rp + 9, '[') : NULL;
    const char *aend = arr ? enr_find_array_end(arr) : NULL;
    int loc_yr = atoi(al->year);
    size_t added = 0;

    if (arr && aend) {
        const char *p = arr + 1;
        while (p < aend) {
            while (p < aend && *p != '{') p++;
            if (p >= aend) break;
            const char *end = find_matching_brace(p);
            if (!end || end > aend) break;
            char full_t[256] = "", yr_s[16] = "";
            j_str_in(p, end, "title", full_t, sizeof(full_t));
            j_str_in(p, end, "year", yr_s, sizeof(yr_s));
            char *sep = strstr(full_t, " - ");
            bool ok = false;
            if (sep) {
                *sep = '\0';
                ok = enr_artist_matches(al->artist, full_t) && enr_title_sim(al->album, sep + 3) >= 0.65;
            }
            int dyr = atoi(yr_s);
            if (ok && loc_yr > 0 && dyr > 0 && abs(loc_yr - dyr) > 5) ok = false;
            if (ok) {
                size_t before_st = added;
                enr_harvest_str_array(p, end, "style", row, al->artist, &added);
                if (added == before_st) enr_harvest_str_array(p, end, "genre", row, al->artist, &added);
                break;
            }
            p = end + 1;
        }
    }
    if (added > 0) enr_append_csv_src(row->sources, sizeof(row->sources), "dc");
    free(raw);
}

/* ---- Main Entry Point (called in forked worker) ---- */

bool korra_music_radio_enrich(const char *cache_dir, const char *lastfm_api_key,
                              const char *discogs_token, bool force,
                              const char *api_base_override) {
    if (!cache_dir || !cache_dir[0]) return false;
    char tsv_path[620], stop_path[620];
    snprintf(tsv_path, sizeof(tsv_path), "%.560s/radio-meta.tsv", cache_dir);
    snprintf(stop_path, sizeof(stop_path), "%.560s/.enrich-stop", cache_dir);
    unlink(stop_path);

    size_t ntracks = 0;
    const korra_track_t *tracks = korra_music_mmap_tracks(cache_dir, &ntracks);
    if (!tracks || ntracks == 0) {
        enr_write_status(cache_dir, false, 0, 0, 0, 0, 0, "", "empty_library");
        return true;
    }

    enrich_album_t *albums = calloc(ENRICH_MAX_ALBUMS, sizeof(enrich_album_t));
    enrich_row_t   *rows   = calloc(ENRICH_MAX_ALBUMS, sizeof(enrich_row_t));
    enrich_artist_cache_t *acache = calloc(ENRICH_MAX_CACHE, sizeof(enrich_artist_cache_t));
    if (!albums || !rows || !acache) {
        free(albums); free(rows); free(acache);
        enr_write_status(cache_dir, false, 0, 0, 0, 0, 1, "", "oom");
        return false;
    }

    /* Group Music-root tracks by folder_id (strictly exclude Downloads/Soulseek root_idx != 0) */
    size_t nalbums = 0;
    for (size_t i = 0; i < ntracks; i++) {
        const korra_track_t *t = &tracks[i];
        if (t->root_idx != 0) continue;
        enrich_album_t *a = NULL;
        for (size_t j = 0; j < nalbums; j++) {
            if (strcmp(albums[j].folder_id, t->folder_id) == 0) { a = &albums[j]; break; }
        }
        if (!a) {
            if (nalbums >= ENRICH_MAX_ALBUMS) continue;
            a = &albums[nalbums++];
            snprintf(a->folder_id, sizeof(a->folder_id), "%.16s", t->folder_id);
            const char *ar = t->album_artist[0] ? t->album_artist : (t->artist[0] ? t->artist : "");
            const char *al = t->album[0] ? t->album : "";
            snprintf(a->artist, sizeof(a->artist), "%.127s", ar);
            snprintf(a->album, sizeof(a->album), "%.159s", al);
            snprintf(a->year, sizeof(a->year), "%.7s", t->year);
        }
        a->track_count++;
        if (a->local_bpm == 0 && t->bpm > 0) a->local_bpm = t->bpm;
        if (a->ntrack_samples < 3 && t->title[0]) {
            snprintf(a->tracks[a->ntrack_samples++], 128, "%.127s", t->title);
        }
    }

    size_t nrows = enr_load_tsv(tsv_path, rows, ENRICH_MAX_ALBUMS);
    size_t ac_cnt = 0;
    size_t done = 0, enriched = 0, skipped = 0, errors = 0;
    const char *stop_reason = "completed";
    int64_t now_ts = (int64_t)time(NULL);

    enr_write_status(cache_dir, true, 0, nalbums, 0, 0, 0, "", "");

    for (size_t i = 0; i < nalbums; i++) {
        if (access(stop_path, F_OK) == 0) { stop_reason = "stopped"; break; }
        if (!api_base_override && access("/run/korra-on-battery", F_OK) == 0) {
            stop_reason = "paused_battery";
            break;
        }

        const enrich_album_t *al = &albums[i];
        char cur_lbl[220];
        snprintf(cur_lbl, sizeof(cur_lbl), "%.95s - %.115s",
                 al->artist[0] ? al->artist : "?", al->album[0] ? al->album : al->folder_id);
        enr_write_status(cache_dir, true, done, nalbums, enriched, skipped, errors, cur_lbl, "");

        /* Skip unidentifiable albums */
        if (!al->artist[0] || !al->album[0] ||
            strcasecmp(al->artist, "Unknown Artist") == 0 ||
            strcasecmp(al->artist, "Various Artists") == 0) {
            skipped++; done++;
            continue;
        }

        /* Find existing cache entry */
        enrich_row_t *existing = NULL;
        for (size_t r = 0; r < nrows; r++) {
            if (strcmp(rows[r].folder_id, al->folder_id) == 0) { existing = &rows[r]; break; }
        }
        if (existing && !force) {
            bool has_data = (existing->styles[0] != '\0' || existing->similar[0] != '\0');
            if (has_data || (now_ts - existing->updated_at) < 7 * 86400) {
                skipped++; done++;
                continue;
            }
        }

        enrich_row_t rec;
        memset(&rec, 0, sizeof(rec));
        snprintf(rec.folder_id, sizeof(rec.folder_id), "%.16s", al->folder_id);
        rec.updated_at = (int64_t)time(NULL);

        /* Run album-first disambiguated cascade (free keyless sources first!) */
        enr_fetch_deezer(al, &rec, api_base_override, acache, &ac_cnt);
        enr_fetch_mb_and_lb(al, &rec, api_base_override, acache, &ac_cnt);
        enr_fetch_bandcamp(al, &rec, api_base_override);
        enr_fetch_theaudiodb(al, &rec, api_base_override, acache, &ac_cnt);
        enr_fetch_discogs(al, &rec, discogs_token, api_base_override);
        enr_fetch_lastfm(al, &rec, lastfm_api_key, api_base_override);

        /* Set fallback artist_label to primary style when MB disambiguation wasn't provided */
        if (!rec.artist_label[0] && rec.styles[0]) {
            const char *sc = strchr(rec.styles, ';');
            size_t sl = sc ? (size_t)(sc - rec.styles) : strlen(rec.styles);
            if (sl >= sizeof(rec.artist_label)) sl = sizeof(rec.artist_label) - 1;
            memcpy(rec.artist_label, rec.styles, sl);
            rec.artist_label[sl] = '\0';
        }

        if (rec.sources[0]) {
            enriched++;
            if (existing) *existing = rec;
            else if (nrows < ENRICH_MAX_ALBUMS) rows[nrows++] = rec;
        } else {
            /* Cache negative timestamp so we don't hammer APIs on every incremental run */
            errors++;
            if (existing) existing->updated_at = rec.updated_at;
            else if (nrows < ENRICH_MAX_ALBUMS) rows[nrows++] = rec;
        }

        done++;
        if ((done % 5) == 0) (void)enr_save_tsv(tsv_path, rows, nrows);
    }

    (void)enr_save_tsv(tsv_path, rows, nrows);
    unlink(stop_path);
    enr_write_status(cache_dir, false, done, nalbums, enriched, skipped, errors, "", stop_reason);
    free(albums);
    free(rows);
    free(acache);
    return true;
}
