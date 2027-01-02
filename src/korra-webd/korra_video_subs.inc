/* Online Subtitles: OpenSubtitles.com REST API v1 (primary, Kodi-compatible)
 * + optional Stremio Cinemeta / OpenSubtitles v3 fallback (no API key required).
 * Credentials stored in 0600 /config/korraos/video/subtitles.conf (excluded from backup). */
#ifndef KORRA_VIDEO_SUBS_INC
#define KORRA_VIDEO_SUBS_INC

#define VID_SUBS_MAX_RESP (4u * 1024u * 1024u)
#define VID_OS_UA         "KorraOS v1.9.0"
#define VSUBS_DL_MAX_LINES 512

static void vsubs_dl_src_key(const char *prov, long file_id, const char *url, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    if (prov && strcmp(prov, "opensubtitles") == 0 && file_id > 0) {
        snprintf(out, osz, "os:%ld", file_id);
        return;
    }
    size_t w = (size_t)snprintf(out, osz, "stremio:");
    for (const char *p = url ? url : ""; *p && w + 1 < osz; p++) {
        if (*p == '\t' || *p == '\r' || *p == '\n') continue;
        out[w++] = *p;
    }
    out[w] = '\0';
}

static void vsubs_dl_index_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/video/subs-dl.tsv", g_data_root);
}

static bool vsubs_dl_lookup(const char *vid_norm, const char *src_key, char *sub_rel_out, size_t rsz) {
    if (sub_rel_out && rsz) sub_rel_out[0] = '\0';
    if (!vid_norm || !vid_norm[0] || !src_key || !src_key[0]) return false;
    char path[PATH_MAX];
    vsubs_dl_index_path(path, sizeof(path));
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char line[2304], found[800] = "";
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        char *t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1++ = '\0';
        char *t2 = strchr(t1, '\t');
        if (!t2) continue;
        *t2++ = '\0';
        if (strcmp(line, vid_norm) == 0 && strcmp(t1, src_key) == 0 && t2[0]) {
            snprintf(found, sizeof(found), "%.799s", t2);
        }
    }
    fclose(fp);
    if (!found[0]) return false;
    char norm_chk[768], full_chk[PATH_MAX];
    struct stat st;
    if (!video_resolve_file(found, norm_chk, sizeof(norm_chk), full_chk, sizeof(full_chk), video_is_sub_ext, &st) ||
        !S_ISREG(st.st_mode)) {
        return false;
    }
    if (sub_rel_out && rsz) snprintf(sub_rel_out, rsz, "%s", norm_chk);
    return true;
}

static void vsubs_dl_record(const char *vid_norm, const char *src_key, const char *sub_rel) {
    if (!vid_norm || !vid_norm[0] || !src_key || !src_key[0] || !sub_rel || !sub_rel[0]) return;
    char dir[540], path[PATH_MAX], tmp[PATH_MAX + 32];
    snprintf(dir, sizeof(dir), "%.480s/.korraos/video", g_data_root);
    mkdir_p_simple(dir, 0700);
    vsubs_dl_index_path(path, sizeof(path));
    int tn = snprintf(tmp, sizeof(tmp), "%.4050s.tmp.%d", path, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return;

    char **lines = calloc(VSUBS_DL_MAX_LINES, sizeof(char *));
    if (!lines) return;
    size_t cnt = 0;

    FILE *fp = fopen(path, "r");
    if (fp) {
        char buf[2304];
        while (fgets(buf, sizeof(buf), fp)) {
            size_t l = strlen(buf);
            while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = '\0';
            if (!l) continue;
            char copy[2304];
            memcpy(copy, buf, l + 1);
            char *t1 = strchr(copy, '\t');
            char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (!t1 || !t2) continue;
            *t1++ = '\0';
            *t2++ = '\0';
            if (strcmp(copy, vid_norm) == 0 && strcmp(t1, src_key) == 0) continue;
            char *dup = strdup(buf);
            if (!dup) continue;
            if (cnt >= VSUBS_DL_MAX_LINES) {
                free(lines[0]);
                memmove(lines, lines + 1, (VSUBS_DL_MAX_LINES - 1) * sizeof(char *));
                cnt = VSUBS_DL_MAX_LINES - 1;
            }
            lines[cnt++] = dup;
        }
        fclose(fp);
    }

    char entry[2304];
    int en = snprintf(entry, sizeof(entry), "%.767s\t%.511s\t%.767s", vid_norm, src_key, sub_rel);
    if (en > 0 && (size_t)en < sizeof(entry)) {
        if (cnt >= VSUBS_DL_MAX_LINES) {
            free(lines[0]);
            memmove(lines, lines + 1, (VSUBS_DL_MAX_LINES - 1) * sizeof(char *));
            cnt = VSUBS_DL_MAX_LINES - 1;
        }
        lines[cnt++] = strdup(entry);
    }

    int ofd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    bool ok = (ofd >= 0);
    for (size_t i = 0; i < cnt && ok; i++) {
        if (!lines[i]) continue;
        size_t ll = strlen(lines[i]);
        if (write_all(ofd, lines[i], ll) != (ssize_t)ll || write_all(ofd, "\n", 1) != 1) ok = false;
    }
    if (ofd >= 0 && close(ofd) != 0) ok = false;
    if (ok) (void)rename(tmp, path);
    else (void)unlink(tmp);
    for (size_t i = 0; i < cnt; i++) free(lines[i]);
    free(lines);
}

static bool vsubs_bufs_equal_norm(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t i = 0, j = 0;
    if (alen >= 3 && a[0] == 0xEF && a[1] == 0xBB && a[2] == 0xBF) i = 3;
    if (blen >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) j = 3;
    for (;;) {
        while (i < alen && a[i] == '\r') i++;
        while (j < blen && b[j] == '\r') j++;
        if (i >= alen || j >= blen) return (i >= alen && j >= blen);
        if (a[i++] != b[j++]) return false;
    }
}

static uint64_t vsubs_content_hash_norm(const uint8_t *data, size_t len, size_t *norm_len_out) {
    uint64_t h = 14695981039346656037ULL;
    size_t i = 0, nlen = 0;
    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) i = 3;
    for (; i < len; i++) {
        if (data[i] == '\r') continue;
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
        nlen++;
    }
    if (norm_len_out) *norm_len_out = nlen;
    return h;
}

typedef struct {
    char provider[24];  /* "auto", "opensubtitles", "stremio" */
    char api_key[128];
    char username[96];
    char password[128];
    char langs[96];     /* comma-separated ISO-639-1 codes, e.g. "ru,en" */
} vid_subs_cfg_t;

static char   g_os_jwt[1024] = "";
static time_t g_os_jwt_ts    = 0;
static int    g_os_remaining = -1;

static void vsubs_cfg_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/video/subtitles.conf", g_cfg_dir);
}

static const char *vsubs_test_base(void) {
    const char *e = getenv("KORRA_SUBS_API_BASE");
    if (!e || !e[0]) return NULL;
    if (strncmp(e, "http://127.0.0.1:", 17) == 0 || strncmp(e, "http://localhost:", 17) == 0)
        return e;
    return NULL;
}

static bool vsubs_host_eq_or_sub(const char *host, const char *dom) {
    size_t hl = strlen(host), dl = strlen(dom);
    if (hl == dl && strcasecmp(host, dom) == 0) return true;
    if (hl > dl + 1 && host[hl - dl - 1] == '.' && strcasecmp(host + hl - dl, dom) == 0) return true;
    return false;
}

static bool vsubs_url_allowed(const char *url) {
    if (!url || !url[0]) return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p < 0x21 || *p > 0x7e) return false;
    }
    const char *tb = vsubs_test_base();
    if (tb) {
        size_t tbl = strlen(tb);
        if (strncmp(url, tb, tbl) == 0 && (url[tbl] == '/' || url[tbl] == '\0' || url[tbl] == '?'))
            return true;
    }
    if (strncasecmp(url, "https://", 8) != 0) return false;
    const char *hp = url + 8;
    const char *end = hp;
    while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    if (memchr(hp, '@', (size_t)(end - hp)) != NULL) return false;
    const char *col = memchr(hp, ':', (size_t)(end - hp));
    size_t hl = col ? (size_t)(col - hp) : (size_t)(end - hp);
    if (hl == 0 || hl > 250) return false;
    char host[256];
    memcpy(host, hp, hl);
    host[hl] = '\0';
    return vsubs_host_eq_or_sub(host, "opensubtitles.com") ||
           vsubs_host_eq_or_sub(host, "opensubtitles.org") ||
           vsubs_host_eq_or_sub(host, "strem.io");
}

static void vsubs_clean_langs(const char *in, char *out, size_t osz) {
    size_t w = 0;
    const char *p = in && in[0] ? in : "ru,en";
    while (*p && w + 2 < osz) {
        char c = (char)tolower((unsigned char)*p++);
        if ((c >= 'a' && c <= 'z') || c == '-' || c == ',') out[w++] = c;
    }
    while (w > 0 && out[w - 1] == ',') w--;
    out[w] = '\0';
    if (!out[0]) snprintf(out, osz, "ru,en");
}

static void vsubs_cfg_load(vid_subs_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->provider, sizeof(c->provider), "auto");
    snprintf(c->langs, sizeof(c->langs), "ru,en");
    char path[PATH_MAX];
    vsubs_cfg_path(path, sizeof(path));
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[2048];
    ssize_t nr = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (nr <= 0) return;
    buf[nr] = '\0';
    char *save = NULL;
    for (char *ln = strtok_r(buf, "\r\n", &save); ln; ln = strtok_r(NULL, "\r\n", &save)) {
        char *eq = strchr(ln, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = ln, *v = eq + 1;
        if (strcmp(k, "OS_PROVIDER") == 0) {
            if (strcmp(v, "opensubtitles") == 0 || strcmp(v, "stremio") == 0 || strcmp(v, "auto") == 0)
                snprintf(c->provider, sizeof(c->provider), "%s", v);
        } else if (strcmp(k, "OS_API_KEY") == 0) {
            snprintf(c->api_key, sizeof(c->api_key), "%.127s", v);
        } else if (strcmp(k, "OS_USERNAME") == 0) {
            snprintf(c->username, sizeof(c->username), "%.95s", v);
        } else if (strcmp(k, "OS_PASSWORD") == 0) {
            snprintf(c->password, sizeof(c->password), "%.127s", v);
        } else if (strcmp(k, "OS_LANGS") == 0) {
            vsubs_clean_langs(v, c->langs, sizeof(c->langs));
        }
    }
}

static bool vsubs_cfg_save(const vid_subs_cfg_t *c) {
    char dir[520], path[PATH_MAX], tmp[PATH_MAX + 32];
    snprintf(dir, sizeof(dir), "%.480s/video", g_cfg_dir);
    mkdir_p_simple(dir, 0700);
    vsubs_cfg_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    char buf[1024];
    int n = snprintf(buf, sizeof(buf),
                     "OS_PROVIDER=%s\nOS_API_KEY=%s\nOS_USERNAME=%s\nOS_PASSWORD=%s\nOS_LANGS=%s\n",
                     c->provider, c->api_key, c->username, c->password, c->langs);
    bool ok = (n > 0 && (size_t)n < sizeof(buf) && write_all(fd, buf, (size_t)n) == (ssize_t)n);
    if (close(fd) != 0) ok = false;
    if (ok) ok = (rename(tmp, path) == 0);
    else (void)unlink(tmp);
    return ok;
}

static void vsubs_url_enc(const char *src, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && w + 4 < osz; p++) {
        unsigned char ch = *p;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == ',') {
            out[w++] = (char)ch;
        } else if (ch == ' ') {
            out[w++] = '+';
        } else {
            out[w++] = '%';
            out[w++] = hex[ch >> 4];
            out[w++] = hex[ch & 0xf];
        }
    }
    if (osz) out[w] = '\0';
}

/* Standard 64-bit OpenSubtitles moviehash: file size + sum of first & last 64 KiB uint64 LE. */
static bool video_calc_moviehash(const char *full, int64_t fsize, char out[17]) {
    if (!full || fsize < 0) return false;
    int fd = open(full, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    uint64_t hash = (uint64_t)fsize;
    uint8_t buf[65536];
    size_t chunk = (fsize < (int64_t)sizeof(buf)) ? (size_t)fsize : sizeof(buf);
    chunk &= ~(size_t)7;
    if (chunk > 0 && chunk <= sizeof(buf)) {
        size_t got = 0;
        while (got < chunk) {
            size_t want = chunk - got;
            ssize_t r = read(fd, buf + got, want);
            if (r <= 0 || (size_t)r > want) break;
            got += (size_t)r;
        }
        for (size_t i = 0; i + 8 <= got; i += 8) {
            uint64_t v = 0;
            for (int b = 0; b < 8; b++) v |= ((uint64_t)buf[i + b]) << (b * 8);
            hash += v;
        }
    }
    if (fsize >= 65536) {
        if (lseek(fd, (off_t)(fsize - 65536), SEEK_SET) >= 0) {
            size_t got = 0;
            while (got < sizeof(buf)) {
                size_t want = sizeof(buf) - got;
                ssize_t r = read(fd, buf + got, want);
                if (r <= 0 || (size_t)r > want) break;
                got += (size_t)r;
            }
            for (size_t i = 0; i + 8 <= got; i += 8) {
                uint64_t v = 0;
                for (int b = 0; b < 8; b++) v |= ((uint64_t)buf[i + b]) << (b * 8);
                hash += v;
            }
        }
    }
    close(fd);
    snprintf(out, 17, "%016llx", (unsigned long long)hash);
    return true;
}

static void video_parse_media_name(const char *rel, char *title_out, size_t tsz,
                                   int *year_out, int *season_out, int *ep_out) {
    *year_out = 0; *season_out = 0; *ep_out = 0;
    if (tsz) title_out[0] = '\0';
    const char *base = video_basename(rel);
    char stem[256];
    video_stem(base, stem, sizeof(stem));
    char tmp[256];
    size_t w = 0;
    for (size_t i = 0; stem[i] && w + 1 < sizeof(tmp); ) {
        if (stem[i] == '[' || stem[i] == '(') {
            char cl = (stem[i] == '[') ? ']' : ')';
            const char *ce = strchr(stem + i + 1, cl);
            if (ce) {
                size_t sl = (size_t)(ce - (stem + i + 1));
                if (sl == 4 && isdigit((unsigned char)stem[i + 1]) &&
                    isdigit((unsigned char)stem[i + 2]) && isdigit((unsigned char)stem[i + 3]) &&
                    isdigit((unsigned char)stem[i + 4])) {
                    int y = atoi(stem + i + 1);
                    if (y >= 1900 && y <= 2035) *year_out = y;
                }
                i = (size_t)(ce - stem + 1);
                continue;
            }
        }
        char c = stem[i++];
        if (c == '.' || c == '_') c = ' ';
        tmp[w++] = c;
    }
    tmp[w] = '\0';

    /* Detect S01E02 or 1x02 */
    for (char *p = tmp; *p; p++) {
        if ((p[0] == 'S' || p[0] == 's') && isdigit((unsigned char)p[1])) {
            int s = 0, e = 0;
            const char *q = p + 1;
            while (isdigit((unsigned char)*q) && s < 99) { s = s * 10 + (*q - '0'); q++; }
            if ((*q == 'E' || *q == 'e') && isdigit((unsigned char)q[1])) {
                q++;
                while (isdigit((unsigned char)*q) && e < 999) { e = e * 10 + (*q - '0'); q++; }
                *season_out = s; *ep_out = e;
                *p = '\0';
                break;
            }
        }
        if (isdigit((unsigned char)p[0]) && (p[1] == 'x' || p[1] == 'X') && isdigit((unsigned char)p[2])) {
            *season_out = p[0] - '0';
            *ep_out = atoi(p + 2);
            *p = '\0';
            break;
        }
    }

    /* Truncate at release noise markers */
    static const char *const stops[] = {
        " 2160p", " 1080p", " 720p", " 480p", " 576p", " 4k", " bdrip", " brrip",
        " webrip", " web-dl", " webdl", " dvdrip", " hdtv", " x264", " x265",
        " h264", " h265", " hevc", " xvid", " divx", " avc", " ac3", " dts",
        " flac", " aac", " mp3", " 10bit", " hdr", " remux", " repack", NULL
    };
    for (int i = 0; stops[i]; i++) {
        char *hit = strcasestr(tmp, stops[i]);
        if (hit && hit > tmp) *hit = '\0';
    }
    /* Strip trailing year e.g. "Movie 2009" */
    size_t l = strlen(tmp);
    while (l > 0 && (tmp[l - 1] == ' ' || tmp[l - 1] == '-')) tmp[--l] = '\0';
    if (l >= 5 && tmp[l - 5] == ' ' && isdigit((unsigned char)tmp[l - 4]) &&
        isdigit((unsigned char)tmp[l - 3]) && isdigit((unsigned char)tmp[l - 2]) &&
        isdigit((unsigned char)tmp[l - 1])) {
        int y = atoi(tmp + l - 4);
        if (y >= 1900 && y <= 2035 && !*year_out) {
            *year_out = y;
            tmp[l - 5] = '\0';
        }
    }
    l = strlen(tmp);
    while (l > 0 && (tmp[l - 1] == ' ' || tmp[l - 1] == '-')) tmp[--l] = '\0';
    /* Collapse multiple spaces */
    char clean[256];
    size_t cw = 0;
    for (size_t i = 0; tmp[i] && cw + 1 < sizeof(clean); i++) {
        if (tmp[i] == ' ' && (cw == 0 || clean[cw - 1] == ' ')) continue;
        clean[cw++] = tmp[i];
    }
    clean[cw] = '\0';
    snprintf(title_out, tsz, "%s", clean);
}

static void vsubs_jwt_path(char *out, size_t osz) {
    if (access("/run", W_OK) == 0) snprintf(out, osz, "/run/korra-os-jwt");
    else snprintf(out, osz, "%.480s/video/.os_jwt", g_cfg_dir);
}

static void vsubs_jwt_load(void) {
    char p[PATH_MAX];
    vsubs_jwt_path(p, sizeof(p));
    int fd = open(p, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[1200];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    char *nl1 = strchr(buf, '\n');
    if (!nl1) return;
    *nl1++ = '\0';
    char *nl2 = strchr(nl1, '\n');
    if (!nl2) return;
    *nl2++ = '\0';
    char *nl3 = strchr(nl2, '\n');
    if (nl3) *nl3 = '\0';
    long long ts = atoll(buf);
    int rem = atoi(nl1);
    g_os_jwt_ts = (time_t)ts;
    if (rem >= 0) g_os_remaining = rem;
    snprintf(g_os_jwt, sizeof(g_os_jwt), "%.1023s", nl2);
}

static void vsubs_jwt_save(void) {
    char p[PATH_MAX], tmp[PATH_MAX + 32];
    vsubs_jwt_path(p, sizeof(p));
    if (strstr(p, "/.os_jwt") != NULL) {
        char d[520];
        snprintf(d, sizeof(d), "%.480s/video", g_cfg_dir);
        mkdir_p_simple(d, 0700);
    }
    int tn = snprintf(tmp, sizeof(tmp), "%.4050s.tmp.%d", p, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    char buf[1200];
    int n = snprintf(buf, sizeof(buf), "%lld\n%d\n%s\n", (long long)g_os_jwt_ts, g_os_remaining, g_os_jwt);
    bool ok = (n > 0 && (size_t)n < sizeof(buf) && write_all(fd, buf, (size_t)n) == (ssize_t)n);
    if (close(fd) != 0) ok = false;
    if (ok) (void)rename(tmp, p);
    else (void)unlink(tmp);
    secure_zero(buf, sizeof(buf));
}

static void vsubs_jwt_clear(void) {
    g_os_jwt[0] = '\0';
    g_os_jwt_ts = 0;
    g_os_remaining = -1;
    char p[PATH_MAX];
    vsubs_jwt_path(p, sizeof(p));
    (void)unlink(p);
}

static bool vsubs_os_login(const vid_subs_cfg_t *cfg, bool force) {
    if (!cfg->api_key[0] || !cfg->username[0] || !cfg->password[0]) return false;
    vsubs_jwt_load();
    time_t now = time(NULL);
    if (!force && g_os_jwt[0] && now - g_os_jwt_ts < 3600) return true;
    const char *tb = vsubs_test_base();
    char url[512];
    snprintf(url, sizeof(url), "%s/api/v1/login", tb ? tb : "https://api.opensubtitles.com");
    char eu[200], ep[260], req_b[600], hdr[384], err[96] = "";
    json_escape(cfg->username, eu, sizeof(eu));
    json_escape(cfg->password, ep, sizeof(ep));
    int bn = snprintf(req_b, sizeof(req_b), "{\"username\":\"%s\",\"password\":\"%s\"}", eu, ep);
    snprintf(hdr, sizeof(hdr),
             "Api-Key: %s\r\nUser-Agent: %s\r\nContent-Type: application/json\r\n",
             cfg->api_key, VID_OS_UA);
    size_t rlen = 0;
    int code = 0;
    uint8_t *resp = korra_http_req("POST", url, hdr, (const uint8_t *)req_b, (size_t)bn,
                                   65536, &rlen, &code, NULL, 0, true, vsubs_url_allowed, err, sizeof(err));
    secure_zero(req_b, sizeof(req_b));
    if (!resp) return false;
    const char *rend = (const char *)resp + rlen;
    char tok[1024] = "";
    bool ok = (code >= 200 && code < 300 && vj_obj_str((const char *)resp, rend, "token", tok, sizeof(tok)) && tok[0]);
    if (ok) {
        snprintf(g_os_jwt, sizeof(g_os_jwt), "%s", tok);
        g_os_jwt_ts = now;
        vsubs_jwt_save();
    }
    free(resp);
    return ok;
}

static void vsubs_iso639_2_to_1(const char *in, char out[8]) {
    if (!in || !in[0]) { snprintf(out, 8, "en"); return; }
    static const struct { const char *a; const char *b; } map[] = {
        { "rus", "ru" }, { "eng", "en" }, { "ukr", "uk" }, { "fra", "fr" }, { "fre", "fr" },
        { "deu", "de" }, { "ger", "de" }, { "spa", "es" }, { "ita", "it" }, { "por", "pt" },
        { "pol", "pl" }, { "ces", "cs" }, { "cze", "cs" }, { "jpn", "ja" }, { "kor", "ko" },
        { "zho", "zh" }, { "chi", "zh" }, { "tur", "tr" }, { "kat", "ka" }, { "geo", "ka" },
        { "ara", "ar" }, { "heb", "he" }, { "nld", "nl" }, { "dut", "nl" }, { "swe", "sv" },
        { NULL, NULL }
    };
    for (int i = 0; map[i].a; i++) {
        if (strcasecmp(in, map[i].a) == 0) { snprintf(out, 8, "%s", map[i].b); return; }
    }
    snprintf(out, 8, "%.2s", in);
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static bool vsubs_lang_wanted(const char *lang, const char *langs_csv) {
    if (!langs_csv || !langs_csv[0] || strcmp(langs_csv, "all") == 0) return true;
    char l1[8];
    vsubs_iso639_2_to_1(lang, l1);
    char copy[96];
    snprintf(copy, sizeof(copy), "%s", langs_csv);
    char *save = NULL;
    for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char t1[8];
        vsubs_iso639_2_to_1(tok, t1);
        if (strcasecmp(l1, t1) == 0 || strcasecmp(lang, tok) == 0) return true;
    }
    return false;
}

static void handle_video_subs_cfg_get(int fd) {
    vsubs_jwt_load();
    vid_subs_cfg_t c;
    vsubs_cfg_load(&c);
    char eprov[48], eu[200], el[200], out[640];
    json_escape(c.provider, eprov, sizeof(eprov));
    json_escape(c.username, eu, sizeof(eu));
    json_escape(c.langs, el, sizeof(el));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"provider\":\"%s\",\"has_api_key\":%s,\"username\":\"%s\","
             "\"has_password\":%s,\"langs\":\"%s\",\"remaining\":%d}",
             eprov, c.api_key[0] ? "true" : "false", eu,
             c.password[0] ? "true" : "false", el, g_os_remaining);
    secure_zero(&c, sizeof(c));
    send_json(fd, 200, "OK", out);
}

static void handle_video_subs_cfg_post(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    vid_subs_cfg_t c;
    vsubs_cfg_load(&c);
    char tmp[160];
    if (json_get_str(body, "provider", tmp, sizeof(tmp))) {
        if (strcmp(tmp, "auto") == 0 || strcmp(tmp, "opensubtitles") == 0 || strcmp(tmp, "stremio") == 0)
            snprintf(c.provider, sizeof(c.provider), "%.23s", tmp);
    }
    long clr_k = 0, clr_p = 0;
    (void)json_get_int(body, "clear_api_key", &clr_k);
    (void)json_get_int(body, "clear_password", &clr_p);
    if (clr_k) c.api_key[0] = '\0';
    else if (json_get_str(body, "api_key", tmp, sizeof(tmp)) && tmp[0])
        snprintf(c.api_key, sizeof(c.api_key), "%.127s", tmp);
    if (json_get_str(body, "username", tmp, sizeof(tmp)))
        snprintf(c.username, sizeof(c.username), "%.95s", tmp);
    if (clr_p) c.password[0] = '\0';
    else if (json_get_str(body, "password", tmp, sizeof(tmp)) && tmp[0])
        snprintf(c.password, sizeof(c.password), "%.127s", tmp);
    if (json_get_str(body, "langs", tmp, sizeof(tmp)) && tmp[0])
        vsubs_clean_langs(tmp, c.langs, sizeof(c.langs));
    vsubs_jwt_clear();
    bool ok = vsubs_cfg_save(&c);
    secure_zero(&c, sizeof(c));
    if (!ok) send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
    else handle_video_subs_cfg_get(fd);
}

static bool vsubs_search_os(const vid_subs_cfg_t *cfg, const char *vid_norm, const char *hash, const char *query,
                            const char *imdb_id, int season, int ep, const char *langs,
                            char **items_out, size_t *ilen, size_t *icap, int *cnt_out, char *err, size_t esz) {
    if (!cfg->api_key[0]) { snprintf(err, esz, "missing_api_key"); return false; }
    const char *tb = vsubs_test_base();
    char eq[256], el[128], ei[64];
    vsubs_url_enc(query, eq, sizeof(eq));
    vsubs_url_enc(langs, el, sizeof(el));
    vsubs_url_enc(imdb_id && imdb_id[0] ? imdb_id : "", ei, sizeof(ei));
    char url[1024];
    size_t ulen = (size_t)snprintf(url, sizeof(url), "%s/api/v1/subtitles?languages=%s",
                                   tb ? tb : "https://api.opensubtitles.com", el);
    if (hash && hash[0]) ulen += (size_t)snprintf(url + ulen, sizeof(url) - ulen, "&moviehash=%s", hash);
    if (ei[0]) ulen += (size_t)snprintf(url + ulen, sizeof(url) - ulen, "&imdb_id=%s", ei);
    if (eq[0]) ulen += (size_t)snprintf(url + ulen, sizeof(url) - ulen, "&query=%s", eq);
    if (season > 0) ulen += (size_t)snprintf(url + ulen, sizeof(url) - ulen, "&season_number=%d", season);
    if (ep > 0) snprintf(url + ulen, sizeof(url) - ulen, "&episode_number=%d", ep);

    char hdr[1400];
    if (cfg->username[0] && cfg->password[0] && vsubs_os_login(cfg, false)) {
        snprintf(hdr, sizeof(hdr), "Api-Key: %s\r\nUser-Agent: %s\r\nAuthorization: Bearer %s\r\n",
                 cfg->api_key, VID_OS_UA, g_os_jwt);
    } else {
        snprintf(hdr, sizeof(hdr), "Api-Key: %s\r\nUser-Agent: %s\r\n", cfg->api_key, VID_OS_UA);
    }

    size_t rlen = 0;
    int code = 0;
    uint8_t *resp = korra_http_req("GET", url, hdr, NULL, 0, VID_SUBS_MAX_RESP, &rlen, &code,
                                   NULL, 0, true, vsubs_url_allowed, err, esz);
    if (!resp) return false;
    if (code < 200 || code >= 300) {
        snprintf(err, esz, "os_http_%d", code);
        free(resp);
        return false;
    }
    const char *rend = (const char *)resp + rlen;
    const char *de = NULL, *data = vj_obj_get((const char *)resp, rend, "data", &de);
    const char *ee = NULL;
    int cnt = 0;
    for (const char *it = data ? vj_arr_first(data, de, &ee) : NULL; it && cnt < 40; it = vj_arr_next(ee, de, &ee)) {
        const char *ae = NULL, *at = vj_obj_get(it, ee, "attributes", &ae);
        if (!at) continue;
        char lang[24] = "", rel[240] = "", fname[240] = "";
        double fps = 0.0, rating = 0.0;
        long long dl_cnt = 0, file_id = 0, hmatch = 0, hi = 0;
        (void)vj_obj_str(at, ae, "language", lang, sizeof(lang));
        (void)vj_obj_str(at, ae, "release", rel, sizeof(rel));
        (void)vj_obj_double(at, ae, "fps", &fps);
        (void)vj_obj_double(at, ae, "ratings", &rating);
        (void)vj_obj_int(at, ae, "download_count", &dl_cnt);
        (void)vj_obj_int(at, ae, "moviehash_match", &hmatch);
        (void)vj_obj_int(at, ae, "hearing_impaired", &hi);
        const char *mhm_e = NULL, *mhm = vj_obj_get(at, ae, "moviehash_match", &mhm_e);
        bool is_hm = (hmatch != 0) || (mhm && strncmp(mhm, "true", 4) == 0);

        const char *fe = NULL, *files = vj_obj_get(at, ae, "files", &fe);
        if (files) {
            const char *f0e = NULL, *f0 = vj_arr_first(files, fe, &f0e);
            if (f0) {
                (void)vj_obj_int(f0, f0e, "file_id", &file_id);
                (void)vj_obj_str(f0, f0e, "file_name", fname, sizeof(fname));
            }
        }
        if (file_id <= 0) continue;
        if (!rel[0]) snprintf(rel, sizeof(rel), "%s", fname);
        char skey[128], ex_rel[800] = "", eex[1620] = "";
        vsubs_dl_src_key("opensubtitles", (long)file_id, "", skey, sizeof(skey));
        bool is_dl = vsubs_dl_lookup(vid_norm, skey, ex_rel, sizeof(ex_rel));
        if (is_dl) json_escape(ex_rel, eex, sizeof(eex));
        char er[480], ef[480], elg[48], row[2900];
        json_escape(rel, er, sizeof(er));
        json_escape(fname, ef, sizeof(ef));
        json_escape(lang, elg, sizeof(elg));
        int rn = snprintf(row, sizeof(row),
                          "%s{\"provider\":\"opensubtitles\",\"file_id\":%lld,\"url\":\"\","
                          "\"lang\":\"%s\",\"release\":\"%s\",\"file_name\":\"%s\","
                          "\"fps\":%.3f,\"downloads\":%lld,\"rating\":%.1f,"
                          "\"hash_match\":%s,\"hearing_impaired\":%s,"
                          "\"downloaded\":%s,\"sub_path\":\"%s\"}",
                          cnt ? "," : "", file_id, elg, er, ef, fps, dl_cnt, rating,
                          is_hm ? "true" : "false", hi ? "true" : "false",
                          is_dl ? "true" : "false", eex);
        if (rn > 0 && (size_t)rn < sizeof(row)) {
            (void)sb_append(items_out, ilen, icap, row, (size_t)rn);
            cnt++;
        }
    }
    free(resp);
    *cnt_out = cnt;
    return true;
}

static bool vsubs_search_stremio(const char *vid_norm, const char *hash, int64_t fsize, const char *query,
                                 const char *imdb_in, int want_year, int season, int ep, const char *langs,
                                 char *imdb_chosen, size_t icsz,
                                 char **matches_out, size_t *mlen, size_t *mcap,
                                 char **items_out, size_t *ilen, size_t *icap, int *cnt_out, char *err, size_t esz) {
    const char *tb = vsubs_test_base();
    char imdb[32] = "";
    if (imdb_chosen && icsz) imdb_chosen[0] = '\0';
    if (imdb_in && strncmp(imdb_in, "tt", 2) == 0) snprintf(imdb, sizeof(imdb), "%.24s", imdb_in);
    bool is_series = (season > 0 && ep > 0);

    if (!imdb[0] && query && query[0]) {
        char eq[256], curl[512];
        vsubs_url_enc(query, eq, sizeof(eq));
        snprintf(curl, sizeof(curl), "%s/catalog/%s/top/search=%s.json",
                 tb ? tb : "https://v3-cinemeta.strem.io",
                 is_series ? "series" : "movie", eq);
        size_t rlen = 0;
        uint8_t *resp = korra_http_req("GET", curl, NULL, NULL, 0, 512 * 1024, &rlen, NULL,
                                       NULL, 0, false, vsubs_url_allowed, err, esz);
        if (resp) {
            const char *rend = (const char *)resp + rlen;
            const char *me = NULL, *metas = vj_obj_get((const char *)resp, rend, "metas", &me);
            const char *m_end = NULL;
            char first_imdb[32] = "", year_imdb[32] = "", want_ys[16] = "";
            if (want_year >= 1900 && want_year <= 2035) snprintf(want_ys, sizeof(want_ys), "%d", want_year);
            int mcnt = 0;
            for (const char *m = metas ? vj_arr_first(metas, me, &m_end) : NULL;
                 m && mcnt < 6; m = vj_arr_next(m_end, me, &m_end)) {
                char mid[32] = "", mname[160] = "", myear[24] = "";
                (void)vj_obj_str(m, m_end, "imdb_id", mid, sizeof(mid));
                if (!mid[0]) (void)vj_obj_str(m, m_end, "id", mid, sizeof(mid));
                if (!mid[0] || strncmp(mid, "tt", 2) != 0) continue;
                (void)vj_obj_str(m, m_end, "name", mname, sizeof(mname));
                (void)vj_obj_str(m, m_end, "releaseInfo", myear, sizeof(myear));
                if (!first_imdb[0]) snprintf(first_imdb, sizeof(first_imdb), "%.24s", mid);
                if (want_ys[0] && !year_imdb[0] && strncmp(myear, want_ys, 4) == 0)
                    snprintf(year_imdb, sizeof(year_imdb), "%.24s", mid);
                if (matches_out && mlen && mcap) {
                    char emid[64], emname[340], emyear[64], mrow[520];
                    json_escape(mid, emid, sizeof(emid));
                    json_escape(mname, emname, sizeof(emname));
                    json_escape(myear, emyear, sizeof(emyear));
                    int mrn = snprintf(mrow, sizeof(mrow),
                                       "%s{\"imdb_id\":\"%s\",\"name\":\"%s\",\"year\":\"%s\"}",
                                       mcnt ? "," : "", emid, emname, emyear);
                    if (mrn > 0 && (size_t)mrn < sizeof(mrow))
                        (void)sb_append(matches_out, mlen, mcap, mrow, (size_t)mrn);
                }
                mcnt++;
            }
            if (year_imdb[0]) snprintf(imdb, sizeof(imdb), "%s", year_imdb);
            else if (first_imdb[0]) snprintf(imdb, sizeof(imdb), "%s", first_imdb);
            free(resp);
        }
    }
    if (!imdb[0]) { snprintf(err, esz, "imdb_not_found"); return false; }
    if (imdb_chosen && icsz) snprintf(imdb_chosen, icsz, "%s", imdb);

    char id_seg[64];
    if (is_series) snprintf(id_seg, sizeof(id_seg), "%s:%d:%d", imdb, season, ep);
    else snprintf(id_seg, sizeof(id_seg), "%s", imdb);

    char surl[768];
    if (hash && hash[0] && fsize > 0) {
        snprintf(surl, sizeof(surl), "%s/subtitles/%s/%s/videoHash=%s&videoSize=%lld.json",
                 tb ? tb : "https://opensubtitles-v3.strem.io",
                 is_series ? "series" : "movie", id_seg, hash, (long long)fsize);
    } else {
        snprintf(surl, sizeof(surl), "%s/subtitles/%s/%s.json",
                 tb ? tb : "https://opensubtitles-v3.strem.io",
                 is_series ? "series" : "movie", id_seg);
    }
    size_t rlen = 0;
    uint8_t *resp = korra_http_req("GET", surl, NULL, NULL, 0, VID_SUBS_MAX_RESP, &rlen, NULL,
                                   NULL, 0, false, vsubs_url_allowed, err, esz);
    if (!resp) return false;
    const char *rend = (const char *)resp + rlen;
    const char *se = NULL, *subs = vj_obj_get((const char *)resp, rend, "subtitles", &se);
    const char *ee = NULL;
    int cnt = 0;
    for (const char *it = subs ? vj_arr_first(subs, se, &ee) : NULL; it && cnt < 40; it = vj_arr_next(ee, se, &ee)) {
        char s_url[512] = "", lang[24] = "", rel[240] = "", fname[240] = "", l1[8] = "";
        long long fps_m = 0;
        if (!vj_obj_str(it, ee, "url", s_url, sizeof(s_url)) || !vsubs_url_allowed(s_url)) continue;
        (void)vj_obj_str(it, ee, "lang", lang, sizeof(lang));
        if (!vsubs_lang_wanted(lang, langs)) continue;
        vsubs_iso639_2_to_1(lang, l1);
        (void)vj_obj_str(it, ee, "movieReleaseName", rel, sizeof(rel));
        (void)vj_obj_str(it, ee, "subtitleFileName", fname, sizeof(fname));
        (void)vj_obj_int(it, ee, "fpsMilli", &fps_m);
        if (!rel[0]) snprintf(rel, sizeof(rel), "%s", fname);
        char skey[540], ex_rel[800] = "", eex[1620] = "";
        vsubs_dl_src_key("stremio", 0, s_url, skey, sizeof(skey));
        bool is_dl = vsubs_dl_lookup(vid_norm, skey, ex_rel, sizeof(ex_rel));
        if (is_dl) json_escape(ex_rel, eex, sizeof(eex));
        char eu[1024], er[480], ef[480], elg[32], row[3900];
        json_escape(s_url, eu, sizeof(eu));
        json_escape(rel, er, sizeof(er));
        json_escape(fname, ef, sizeof(ef));
        json_escape(l1, elg, sizeof(elg));
        int rn = snprintf(row, sizeof(row),
                          "%s{\"provider\":\"stremio\",\"file_id\":0,\"url\":\"%s\","
                          "\"lang\":\"%s\",\"release\":\"%s\",\"file_name\":\"%s\","
                          "\"fps\":%.3f,\"downloads\":0,\"rating\":0.0,"
                          "\"hash_match\":false,\"hearing_impaired\":false,"
                          "\"downloaded\":%s,\"sub_path\":\"%s\"}",
                          cnt ? "," : "", eu, elg, er, ef, fps_m > 0 ? (double)fps_m / 1000.0 : 0.0,
                          is_dl ? "true" : "false", eex);
        if (rn > 0 && (size_t)rn < sizeof(row)) {
            (void)sb_append(items_out, ilen, icap, row, (size_t)rn);
            cnt++;
        }
    }
    free(resp);
    *cnt_out = cnt;
    return true;
}

static void handle_video_subs_search(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    char raw_path[800] = "", norm[768] = "", full[PATH_MAX];
    struct stat st;
    if (!json_get_str(body, "path", raw_path, sizeof(raw_path)) ||
        !video_resolve_file(raw_path, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }

    char parsed_title[256] = "";
    int p_year = 0, p_s = 0, p_e = 0;
    video_parse_media_name(norm, parsed_title, sizeof(parsed_title), &p_year, &p_s, &p_e);

    char query[256] = "", imdb[32] = "", langs[96] = "", prov[24] = "";
    long s_in = -1, e_in = -1;
    (void)json_get_str(body, "query", query, sizeof(query));
    (void)json_get_str(body, "imdb_id", imdb, sizeof(imdb));
    (void)json_get_str(body, "langs", langs, sizeof(langs));
    (void)json_get_str(body, "provider", prov, sizeof(prov));
    (void)json_get_int(body, "season", &s_in);
    (void)json_get_int(body, "episode", &e_in);

    pid_t pid = fork();
    if (pid < 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"fork_failed\"}");
        return;
    }
    if (pid > 0) {
        register_worker_pid(pid);
        g_client_conn.handed_off = true;
        return;
    }
    close_worker_inherited_fds();
    g_client_conn.allow_keep_alive = false;

    char hash[17] = "";
    (void)video_calc_moviehash(full, (int64_t)st.st_size, hash);

    vid_subs_cfg_t cfg;
    vsubs_cfg_load(&cfg);

    int want_year = p_year;
    if (!query[0]) {
        snprintf(query, sizeof(query), "%s", parsed_title);
    } else {
        size_t ql = strlen(query);
        while (ql > 0 && query[ql - 1] == ' ') query[--ql] = '\0';
        if (ql >= 6 && query[ql - 5] == ' ' &&
            isdigit((unsigned char)query[ql - 4]) && isdigit((unsigned char)query[ql - 3]) &&
            isdigit((unsigned char)query[ql - 2]) && isdigit((unsigned char)query[ql - 1])) {
            int qy = atoi(query + ql - 4);
            if (qy >= 1900 && qy <= 2035) {
                want_year = qy;
                query[ql - 5] = '\0';
                while (ql > 5 && query[ql - 6] == ' ') query[(--ql) - 5] = '\0';
            }
        }
    }
    if (!langs[0]) snprintf(langs, sizeof(langs), "%s", cfg.langs);
    else vsubs_clean_langs(langs, langs, sizeof(langs));
    int season = s_in >= 0 ? (int)s_in : p_s;
    int ep = e_in >= 0 ? (int)e_in : p_e;

    const char *use_prov = prov[0] ? prov : cfg.provider;
    if (strcmp(use_prov, "auto") == 0)
        use_prov = cfg.api_key[0] ? "opensubtitles" : "stremio";

    char *items = NULL, *matches = NULL;
    size_t ilen = 0, icap = 0, mlen = 0, mcap = 0;
    char chosen_imdb[32] = "";
    int cnt = 0;
    char err[96] = "";
    bool ok = false;
    if (strcmp(use_prov, "opensubtitles") == 0) {
        ok = vsubs_search_os(&cfg, norm, hash, query, imdb, season, ep, langs, &items, &ilen, &icap, &cnt, err, sizeof(err));
        if (!ok && strcmp(cfg.provider, "auto") == 0 && strcmp(err, "missing_api_key") == 0) {
            use_prov = "stremio";
            err[0] = '\0';
            ok = vsubs_search_stremio(norm, hash, (int64_t)st.st_size, query, imdb, want_year, season, ep, langs,
                                      chosen_imdb, sizeof(chosen_imdb), &matches, &mlen, &mcap,
                                      &items, &ilen, &icap, &cnt, err, sizeof(err));
        }
    } else {
        ok = vsubs_search_stremio(norm, hash, (int64_t)st.st_size, query, imdb, want_year, season, ep, langs,
                                  chosen_imdb, sizeof(chosen_imdb), &matches, &mlen, &mcap,
                                  &items, &ilen, &icap, &cnt, err, sizeof(err));
    }
    secure_zero(&cfg, sizeof(cfg));

    char eq[520], eerr[192], eci[64], out_hdr[1152];
    json_escape(query, eq, sizeof(eq));
    json_escape(err, eerr, sizeof(eerr));
    json_escape(chosen_imdb[0] ? chosen_imdb : imdb, eci, sizeof(eci));
    char *out = NULL;
    size_t olen = 0, ocap = 0;
    snprintf(out_hdr, sizeof(out_hdr),
             "{\"ok\":%s,\"provider\":\"%s\",\"hash\":\"%s\",\"size\":%lld,"
             "\"parsed_title\":\"%s\",\"year\":%d,\"season\":%d,\"episode\":%d,"
             "\"imdb_id\":\"%s\",\"error\":\"%s\",\"matches\":[",
             ok ? "true" : "false", use_prov, hash, (long long)st.st_size,
             eq, p_year, season, ep, eci, eerr);
    sb_puts(&out, &olen, &ocap, out_hdr);
    if (matches && mlen > 0) (void)sb_append(&out, &olen, &ocap, matches, mlen);
    sb_puts(&out, &olen, &ocap, "],\"items\":[");
    if (items && ilen > 0) (void)sb_append(&out, &olen, &ocap, items, ilen);
    sb_puts(&out, &olen, &ocap, "]}");
    free(matches);
    free(items);
    if (out) { send_json(fd, ok ? 200 : 502, ok ? "OK" : "Bad Gateway", out); free(out); }
    else send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
    video_worker_exit(fd);
}

static bool vsubs_save_beside(const char *vid_norm, const char *vid_full, const char *lang,
                              const uint8_t *data, size_t len,
                              char *rel_out, size_t rsz, char *id_out, size_t isz, bool *dup_out) {
    if (dup_out) *dup_out = false;
    char vdir[768], stem[256], lclean[16] = "sub";
    video_dirname(vid_norm, vdir, sizeof(vdir));
    video_stem(video_basename(vid_norm), stem, sizeof(stem));
    size_t lw = 0;
    for (size_t i = 0; lang && lang[i] && lw < 8; i++) {
        if (isalnum((unsigned char)lang[i]) || lang[i] == '-') lclean[lw++] = (char)tolower((unsigned char)lang[i]);
    }
    if (lw) lclean[lw] = '\0';

    char fdir[PATH_MAX];
    snprintf(fdir, sizeof(fdir), "%s", vid_full);
    char *sl = strrchr(fdir, '/');
    if (!sl) return false;
    *sl = '\0';

    /* Layer B: content-level dedupe against existing sidecar subtitles for this video */
    if (dup_out && stem[0]) {
        size_t stem_len = strlen(stem);
        size_t want_nlen = 0;
        uint64_t want_hash = vsubs_content_hash_norm(data, len, &want_nlen);
        DIR *dir = opendir(fdir);
        if (dir) {
            struct dirent *ent;
            while ((ent = readdir(dir)) != NULL) {
                const char *en = ent->d_name;
                if (en[0] == '.' || !video_is_sub_ext(en)) continue;
                if (strncasecmp(en, stem, stem_len) != 0 || en[stem_len] != '.') continue;
                char cfull[PATH_MAX];
                int cn = snprintf(cfull, sizeof(cfull), "%.3700s/%.299s", fdir, en);
                if (cn <= 0 || (size_t)cn >= sizeof(cfull)) continue;
                struct stat cst;
                if (lstat(cfull, &cst) != 0 || !S_ISREG(cst.st_mode) ||
                    cst.st_size <= 0 || (size_t)cst.st_size > VID_SUBS_MAX_RESP) continue;
                int cfd = open(cfull, O_RDONLY | O_NOFOLLOW);
                if (cfd < 0) continue;
                size_t csz = (size_t)cst.st_size;
                uint8_t *cbuf = malloc(csz);
                if (!cbuf) { close(cfd); continue; }
                size_t got = 0;
                while (got < csz) {
                    ssize_t r = read(cfd, cbuf + got, csz - got);
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                close(cfd);
                size_t cnlen = 0;
                uint64_t chash = (got == csz) ? vsubs_content_hash_norm(cbuf, csz, &cnlen) : 0;
                bool match = (got == csz && cnlen == want_nlen && chash == want_hash &&
                              vsubs_bufs_equal_norm(cbuf, csz, data, len));
                free(cbuf);
                if (match) {
                    if (vdir[0]) snprintf(rel_out, rsz, "%.480s/%.299s", vdir, en);
                    else snprintf(rel_out, rsz, "%.299s", en);
                    snprintf(id_out, isz, "ext:%s", rel_out);
                    closedir(dir);
                    *dup_out = true;
                    return true;
                }
            }
            closedir(dir);
        }
    }

    char fname[300], dst_full[PATH_MAX], tmp_full[PATH_MAX + 32];
    int ntry = 0;
    for (;;) {
        if (ntry == 0) snprintf(fname, sizeof(fname), "%.220s.%s.srt", stem, lclean);
        else snprintf(fname, sizeof(fname), "%.210s.%s.%d.srt", stem, lclean, ntry + 1);
        int dn = snprintf(dst_full, sizeof(dst_full), "%.3700s/%.299s", fdir, fname);
        if (dn <= 0 || (size_t)dn >= sizeof(dst_full)) return false;
        struct stat st;
        if (lstat(dst_full, &st) != 0 || ntry >= 20) break;
        ntry++;
    }
    int tn = snprintf(tmp_full, sizeof(tmp_full), "%.4050s.tmp.%d", dst_full, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_full)) return false;
    int out_fd = open(tmp_full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (out_fd < 0) return false;
    bool ok = (write_all(out_fd, data, len) == (ssize_t)len);
    if (close(out_fd) != 0) ok = false;
    if (ok) ok = (rename(tmp_full, dst_full) == 0);
    else (void)unlink(tmp_full);
    if (!ok) return false;

    fm_align_shared_path(dst_full);
    if (vdir[0]) snprintf(rel_out, rsz, "%.480s/%.299s", vdir, fname);
    else snprintf(rel_out, rsz, "%.299s", fname);
    snprintf(id_out, isz, "ext:%s", rel_out);
    video_probe_cache_invalidate(vid_norm);
    return true;
}

static void handle_video_subs_download(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    char raw_path[800] = "", norm[768] = "", full[PATH_MAX];
    struct stat st;
    if (!json_get_str(body, "path", raw_path, sizeof(raw_path)) ||
        !video_resolve_file(raw_path, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }

    char prov[24] = "", dl_url[1024] = "", lang[24] = "en";
    long file_id = 0;
    (void)json_get_str(body, "provider", prov, sizeof(prov));
    (void)json_get_str(body, "url", dl_url, sizeof(dl_url));
    (void)json_get_str(body, "lang", lang, sizeof(lang));
    (void)json_get_int(body, "file_id", &file_id);

    pid_t pid = fork();
    if (pid < 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"fork_failed\"}");
        return;
    }
    if (pid > 0) {
        register_worker_pid(pid);
        g_client_conn.handed_off = true;
        return;
    }
    close_worker_inherited_fds();
    g_client_conn.allow_keep_alive = false;

    vsubs_jwt_load();
    char src_key[540], ex_rel[800] = "";
    vsubs_dl_src_key(prov, file_id, dl_url, src_key, sizeof(src_key));
    if (vsubs_dl_lookup(norm, src_key, ex_rel, sizeof(ex_rel))) {
        char eex[1620], eid[1660], out[3500];
        json_escape(ex_rel, eex, sizeof(eex));
        char ex_id[820];
        snprintf(ex_id, sizeof(ex_id), "ext:%s", ex_rel);
        json_escape(ex_id, eid, sizeof(eid));
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"duplicate\":true,\"sub_path\":\"%s\",\"sub_id\":\"%s\",\"remaining\":%d}",
                 eex, eid, g_os_remaining);
        send_json(fd, 200, "OK", out);
        video_worker_exit(fd);
    }

    vid_subs_cfg_t cfg;
    vsubs_cfg_load(&cfg);
    char err[96] = "";
    uint8_t *srt = NULL;
    size_t srt_len = 0;

    if (strcmp(prov, "opensubtitles") == 0 && file_id > 0) {
        if (!cfg.api_key[0]) {
            secure_zero(&cfg, sizeof(cfg));
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_api_key\"}");
            video_worker_exit(fd);
        }
        const char *tb = vsubs_test_base();
        char ep_url[512];
        snprintf(ep_url, sizeof(ep_url), "%s/api/v1/download", tb ? tb : "https://api.opensubtitles.com");
        char req_b[128];
        int bn = snprintf(req_b, sizeof(req_b), "{\"file_id\":%ld,\"sub_format\":\"srt\"}", file_id);
        uint8_t *dresp = NULL;
        size_t drlen = 0;
        int dcode = 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            char hdr[1400];
            bool has_jwt = (cfg.username[0] && cfg.password[0] && vsubs_os_login(&cfg, attempt == 1));
            if (has_jwt)
                snprintf(hdr, sizeof(hdr), "Api-Key: %s\r\nUser-Agent: %s\r\nContent-Type: application/json\r\nAuthorization: Bearer %s\r\n",
                         cfg.api_key, VID_OS_UA, g_os_jwt);
            else
                snprintf(hdr, sizeof(hdr), "Api-Key: %s\r\nUser-Agent: %s\r\nContent-Type: application/json\r\n",
                         cfg.api_key, VID_OS_UA);
            dresp = korra_http_req("POST", ep_url, hdr, (const uint8_t *)req_b, (size_t)bn,
                                   65536, &drlen, &dcode, NULL, 0, true, vsubs_url_allowed, err, sizeof(err));
            if (dresp && dcode == 401 && cfg.username[0] && cfg.password[0] && attempt == 0) {
                free(dresp); dresp = NULL; continue;
            }
            break;
        }
        if (!dresp || dcode < 200 || dcode >= 300) {
            secure_zero(&cfg, sizeof(cfg));
            free(dresp);
            char eerr[192], msg[320];
            json_escape(err[0] ? err : "os_download_failed", eerr, sizeof(eerr));
            snprintf(msg, sizeof(msg), "{\"ok\":false,\"error\":\"%s\",\"http_status\":%d}", eerr, dcode);
            send_json(fd, dcode == 406 ? 429 : 502, "Error", msg);
            video_worker_exit(fd);
        }
        const char *dend = (const char *)dresp + drlen;
        long long rem = -1;
        if (vj_obj_int((const char *)dresp, dend, "remaining", &rem) && rem >= 0) {
            g_os_remaining = (int)rem;
            vsubs_jwt_save();
        }
        if (!vj_obj_str((const char *)dresp, dend, "link", dl_url, sizeof(dl_url)) || !vsubs_url_allowed(dl_url)) {
            free(dresp);
            secure_zero(&cfg, sizeof(cfg));
            send_json(fd, 502, "Bad Gateway", "{\"ok\":false,\"error\":\"invalid_download_link\"}");
            video_worker_exit(fd);
        }
        free(dresp);
    }
    secure_zero(&cfg, sizeof(cfg));

    if (!vsubs_url_allowed(dl_url)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"url_not_allowed\"}");
        video_worker_exit(fd);
    }
    int fcode = 0;
    srt = korra_http_req("GET", dl_url, "User-Agent: KorraOS v1.9.0\r\n", NULL, 0,
                         VID_SUBS_MAX_RESP, &srt_len, &fcode, NULL, 0, false,
                         vsubs_url_allowed, err, sizeof(err));
    if (!srt || srt_len < 4) {
        free(srt);
        char eerr[192], msg[300];
        json_escape(err[0] ? err : "empty_subtitle", eerr, sizeof(eerr));
        snprintf(msg, sizeof(msg), "{\"ok\":false,\"error\":\"%s\"}", eerr);
        send_json(fd, 502, "Bad Gateway", msg);
        video_worker_exit(fd);
    }

    char rel_out[800] = "", id_out[820] = "";
    bool is_dup = false;
    bool saved = vsubs_save_beside(norm, full, lang, srt, srt_len, rel_out, sizeof(rel_out), id_out, sizeof(id_out), &is_dup);
    free(srt);
    if (!saved) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        video_worker_exit(fd);
    }
    vsubs_dl_record(norm, src_key, rel_out);
    char er[1620], ei[1660], out[3500];
    json_escape(rel_out, er, sizeof(er));
    json_escape(id_out, ei, sizeof(ei));
    snprintf(out, sizeof(out), "{\"ok\":true,\"duplicate\":%s,\"sub_path\":\"%s\",\"sub_id\":\"%s\",\"remaining\":%d}",
             is_dup ? "true" : "false", er, ei, g_os_remaining);
    send_json(fd, 200, "OK", out);
    video_worker_exit(fd);
}

#endif /* KORRA_VIDEO_SUBS_INC */
