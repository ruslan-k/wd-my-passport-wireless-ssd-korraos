/*
 * korra_video.inc — Lightweight Video Library, Direct Play, Remux & Subtitle API
 *
 * Strictly jailed to <g_data_root>/Videos (~/Videos).
 * Zero idle RAM: probes/remuxes/subtitles spawn on demand with strict single-PID
 * bounds (at most 1 remux ffmpeg + 1 subtitle ffmpeg) and process-group SIGKILL.
 * No video transcoding: -c:v copy only, optional stereo AAC audio transcode.
 */

#ifndef KORRA_VIDEO_INC
#define KORRA_VIDEO_INC

#define VID_TOKEN_SLOTS      16
#define VID_TOKEN_TTL_S      21600
#define VID_PROBE_CACHE_MAX  32
#define VID_PROBE_MAX_JSON   32768
#define VID_FFPROBE_MAX_OUT  262144
#define VID_SUB_MAX_BYTES    (4 * 1024 * 1024)
#define VID_SUB_CACHE_MAX    (2 * 1024 * 1024)
#define VID_SUB_CACHE_FILES  64
#define VID_LIST_MAX_ITEMS   500
#define VID_LIST_MAX_DIRS    200
#define VID_COUNT_CAP        500
#define VID_MAX_CHAPTERS     64
#define VID_MAX_TRACKS       32

typedef struct {
    char   token[49];
    char   rel[768];
    time_t expires;
} vid_token_t;

typedef struct {
    char    rel[768];
    time_t  mtime;
    time_t  dir_mtime;
    int64_t size;
    int64_t last_use;
    char   *json;
    size_t  json_len;
    bool    acopy_ok;
    bool    has_hevc;
    bool    delay_moov;
    char    audio_codecs[VID_MAX_TRACKS][24];
    int     audio_channels[VID_MAX_TRACKS];
    int     audio_cnt;
} vid_probe_cache_t;

static pid_t g_video_remux_pid = 0;
static pid_t g_video_sub_pid   = 0;
static pid_t g_video_sync_pid  = 0;
static vid_token_t g_video_tokens[VID_TOKEN_SLOTS];
static int g_video_tok_next = 0;
static vid_probe_cache_t *g_video_probe_cache = NULL;
static int64_t g_video_probe_tick = 0;

/* ---- Path Jail & Extension Whitelists ---- */

static void video_get_root(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/Videos", g_data_root);
}

static bool video_ext_in(const char *path, const char *const *exts) {
    if (!path) return false;
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base) return false;
    for (int i = 0; exts[i]; i++) {
        if (strcasecmp(dot, exts[i]) == 0) return true;
    }
    return false;
}

static bool video_is_video_ext(const char *path) {
    static const char *const exts[] = {
        ".mp4", ".m4v", ".mkv", ".webm", ".mov",
        ".m2ts", ".ts", ".avi", ".mpeg", ".mpg",
        ".ogv", ".flv", ".3gp", NULL
    };
    return video_ext_in(path, exts);
}

static bool video_is_audio_ext(const char *path) {
    static const char *const exts[] = {
        ".mka", ".ac3", ".eac3", ".dts", ".aac", ".m4a",
        ".flac", ".mp3", ".ogg", ".opus", ".wav", NULL
    };
    return video_ext_in(path, exts);
}

static bool video_is_sub_ext(const char *path) {
    static const char *const exts[] = { ".srt", ".vtt", ".ass", ".ssa", NULL };
    return video_ext_in(path, exts);
}

static bool video_is_poster_ext(const char *path) {
    static const char *const exts[] = { ".jpg", ".jpeg", ".png", ".webp", NULL };
    return video_ext_in(path, exts);
}

static bool video_is_poster_name(const char *name) {
    static const char *const names[] = {
        "poster.jpg", "poster.jpeg", "poster.png", "poster.webp",
        "cover.jpg", "cover.jpeg", "cover.png", "cover.webp",
        "folder.jpg", "folder.jpeg", "folder.png", "folder.webp",
        "fanart.jpg", "fanart.jpeg", "fanart.png", "fanart.webp",
        NULL
    };
    if (!name) return false;
    for (int i = 0; names[i]; i++) {
        if (strcasecmp(name, names[i]) == 0) return true;
    }
    return false;
}

static bool video_rel_safe(const char *rel, bool allow_empty) {
    if (!rel) return allow_empty;
    while (*rel == '/') rel++;
    if (!rel[0]) return allow_empty;
    size_t n = strlen(rel);
    if (n > 760) return false;
    if (strstr(rel, "..") != NULL) return false;
    const char *p = rel;
    while (*p) {
        if (*p == '.') return false; /* reject any hidden segment (incl. .korra-trash) */
        while (*p && *p != '/') {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20 || c == 0x7f || c == '\\' || c == '\t') return false;
            p++;
        }
        while (*p == '/') p++;
    }
    return true;
}

static bool video_norm_rel(const char *in, char *out, size_t osz, bool allow_empty) {
    if (!in) {
        if (!allow_empty || osz < 1) return false;
        out[0] = '\0';
        return true;
    }
    while (*in == '/') in++;
    size_t n = strlen(in);
    while (n > 0 && in[n - 1] == '/') n--;
    if (n == 0) {
        if (!allow_empty || osz < 1) return false;
        out[0] = '\0';
        return true;
    }
    if (n >= osz || n > 760) return false;
    memcpy(out, in, n);
    out[n] = '\0';
    return video_rel_safe(out, allow_empty);
}

static bool video_resolve_file(const char *raw_rel, char *norm_out, size_t nsz,
                               char *full_out, size_t fsz,
                               bool (*ext_ok)(const char *), struct stat *st_out) {
    char norm[768];
    if (!video_norm_rel(raw_rel, norm, sizeof(norm), false)) return false;
    char vroot[600];
    video_get_root(vroot, sizeof(vroot));
    char full[PATH_MAX];
    if (!resolve_jailed_path(vroot, norm, full, sizeof(full), false)) return false;
    if (ext_ok && !ext_ok(full)) return false;
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (norm_out) snprintf(norm_out, nsz, "%s", norm);
    if (full_out) snprintf(full_out, fsz, "%s", full);
    if (st_out) *st_out = st;
    return true;
}

static const char *video_find_bin(const char *env_var, const char *def_path, const char *alt_path) {
    const char *env = env_var ? getenv(env_var) : NULL;
    if (env && env[0] && access(env, X_OK) == 0) return env;
    if (def_path && access(def_path, X_OK) == 0) return def_path;
    if (alt_path && access(alt_path, X_OK) == 0) return alt_path;
    return NULL;
}

static const char *video_ffmpeg_bin(void) {
    return video_find_bin("KORRA_FFMPEG_BIN", "/usr/bin/ffmpeg", "/usr/local/bin/ffmpeg");
}

static const char *video_ffprobe_bin(void) {
    return video_find_bin("KORRA_FFPROBE_BIN", "/usr/bin/ffprobe", "/usr/local/bin/ffprobe");
}

static int video_natcmp(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)(a ? a : "");
    const unsigned char *pb = (const unsigned char *)(b ? b : "");
    while (*pa && *pb) {
        if (isdigit(*pa) && isdigit(*pb)) {
            const unsigned char *za = pa, *zb = pb;
            while (*pa == '0') pa++;
            while (*pb == '0') pb++;
            const unsigned char *ea = pa, *eb = pb;
            while (isdigit(*ea)) ea++;
            while (isdigit(*eb)) eb++;
            size_t la = (size_t)(ea - pa), lb = (size_t)(eb - pb);
            if (la != lb) return (la < lb) ? -1 : 1;
            int d = memcmp(pa, pb, la);
            if (d != 0) return (d < 0) ? -1 : 1;
            size_t zla = (size_t)(pa - za), zlb = (size_t)(pb - zb);
            if (zla != zlb) return (zla < zlb) ? 1 : -1;
            pa = ea; pb = eb;
            continue;
        }
        int ca = tolower(*pa), cb = tolower(*pb);
        if (ca != cb) return (ca < cb) ? -1 : 1;
        pa++; pb++;
    }
    if (*pa == *pb) return 0;
    return *pa ? 1 : -1;
}

static const char *video_basename(const char *p) {
    if (!p) return "";
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void video_stem(const char *name, char *out, size_t osz) {
    if (!name || osz < 1) { if (osz > 0) out[0] = '\0'; return; }
    const char *dot = strrchr(name, '.');
    size_t n = (dot && dot != name) ? (size_t)(dot - name) : strlen(name);
    if (n >= osz) n = osz - 1;
    memcpy(out, name, n);
    out[n] = '\0';
}

static void video_dirname(const char *rel, char *out, size_t osz) {
    if (!rel || osz < 1) { if (osz > 0) out[0] = '\0'; return; }
    const char *s = strrchr(rel, '/');
    if (!s) { out[0] = '\0'; return; }
    size_t n = (size_t)(s - rel);
    if (n >= osz) n = osz - 1;
    memcpy(out, rel, n);
    out[n] = '\0';
}

static bool video_is_mp4_like_ext(const char *path) {
    static const char *const exts[] = { ".mp4", ".m4v", ".mov", NULL };
    return video_ext_in(path, exts);
}

static bool video_is_webm_ext(const char *path) {
    static const char *const exts[] = { ".webm", NULL };
    return video_ext_in(path, exts);
}

static bool video_is_acopy_container(const char *path) {
    static const char *const exts[] = { ".mkv", ".mp4", ".m4v", ".mov", ".webm", NULL };
    return video_ext_in(path, exts);
}

static bool video_is_ts_ext(const char *path) {
    static const char *const exts[] = { ".m2ts", ".mts", ".ts", NULL };
    return video_ext_in(path, exts);
}

static bool video_audio_copyable(const char *codec, long long ch, bool cont_ok) {
    if (!cont_ok || !codec || ch <= 0 || ch > 2) return false;
    return (strcmp(codec, "aac") == 0 || strcmp(codec, "flac") == 0 || strcmp(codec, "mp3") == 0);
}

static const char *video_mime_for_ext(const char *path) {
    const char *dot = strrchr(path ? path : "", '.');
    if (!dot) return "application/octet-stream";
    if (strcasecmp(dot, ".mp4") == 0 || strcasecmp(dot, ".m4v") == 0) return "video/mp4";
    if (strcasecmp(dot, ".mkv") == 0) return "video/x-matroska";
    if (strcasecmp(dot, ".webm") == 0) return "video/webm";
    if (strcasecmp(dot, ".mov") == 0) return "video/quicktime";
    if (strcasecmp(dot, ".m2ts") == 0 || strcasecmp(dot, ".ts") == 0) return "video/mp2t";
    if (strcasecmp(dot, ".avi") == 0) return "video/x-msvideo";
    if (strcasecmp(dot, ".mpeg") == 0 || strcasecmp(dot, ".mpg") == 0) return "video/mpeg";
    if (strcasecmp(dot, ".ogv") == 0) return "video/ogg";
    if (strcasecmp(dot, ".flv") == 0) return "video/x-flv";
    if (strcasecmp(dot, ".3gp") == 0) return "video/3gpp";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(dot, ".png") == 0) return "image/png";
    if (strcasecmp(dot, ".webp") == 0) return "image/webp";
    return "application/octet-stream";
}

/* ---- Single-Active-PID Process Manager ---- */

static void video_reap_slot(pid_t *slot) {
    if (*slot <= 0) return;
    pid_t r = waitpid(*slot, NULL, WNOHANG);
    if (r == *slot || (r < 0 && errno == ECHILD)) {
        *slot = 0;
    }
}

static void video_kill_pid(pid_t *slot, int wait_ms) {
    if (*slot <= 0) return;
    pid_t p = *slot;
    (void)kill(-p, SIGKILL);
    (void)kill(p, SIGKILL);
    int waited = 0;
    for (;;) {
        pid_t r = waitpid(p, NULL, WNOHANG);
        if (r == p || (r < 0 && errno == ECHILD)) break;
        if (waited >= wait_ms) break;
        usleep(10000);
        waited += 10;
    }
    *slot = 0;
}

static void video_reap_pids(void) {
    video_reap_slot(&g_video_remux_pid);
    video_reap_slot(&g_video_sub_pid);
    video_reap_slot(&g_video_sync_pid);
}

static void video_kill_all(void) {
    video_kill_pid(&g_video_remux_pid, 200);
    video_kill_pid(&g_video_sub_pid, 100);
    video_kill_pid(&g_video_sync_pid, 150);
}

static void video_child_setup_oom_nice(int nice_inc, bool deathsig) {
    if (deathsig) (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
    int oom_fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
    if (oom_fd >= 0) {
        ssize_t r = write(oom_fd, "500\n", 4);
        (void)r;
        close(oom_fd);
    }
    if (nice_inc > 0) {
        int r = nice(nice_inc);
        (void)r;
    }
}

static void video_worker_exit(int cfd) {
#ifdef KORRA_TLS
    if (g_client_conn.is_tls && g_client_conn.tls) {
        (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
        gnutls_deinit(g_client_conn.tls);
        g_client_conn.tls = NULL;
    }
#endif
    graceful_close_fd(cfd);
    _exit(0);
}

static bool video_write_chunk(int cfd, const void *buf, size_t len) {
    if (len == 0) return true;
    char chdr[32];
    int hn = snprintf(chdr, sizeof(chdr), "%zx\r\n", len);
    if (hn <= 0) return false;
    if (net_write_all(cfd, chdr, (size_t)hn) != hn) return false;
    if (net_write_all(cfd, buf, len) != (ssize_t)len) return false;
    if (net_write_all(cfd, "\r\n", 2) != 2) return false;
    return true;
}

/* ---- Short-Lived Single-File Play Tokens ---- */

static void video_clear_tokens(void) {
    secure_zero(g_video_tokens, sizeof(g_video_tokens));
    g_video_tok_next = 0;
}

static bool video_dir_match_sub(const char *vid_rel, const char *sub_rel) {
    char vdir[768], sdir[768];
    video_dirname(vid_rel, vdir, sizeof(vdir));
    video_dirname(sub_rel, sdir, sizeof(sdir));
    if (strcmp(vdir, sdir) == 0) return true;
    size_t vl = strlen(vdir);
    if (vl == 0) {
        /* video is in ~/Videos root: allow direct child folder like Subs/foo.srt */
        return (sdir[0] != '\0' && strchr(sdir, '/') == NULL);
    }
    if (strncmp(sdir, vdir, vl) == 0 && sdir[vl] == '/') {
        return (strchr(sdir + vl + 1, '/') == NULL);
    }
    return false;
}

static bool video_token_valid(const char *tok, const char *raw_rel, bool allow_same_dir) {
    if (!tok || strlen(tok) != 48 || !raw_rel) return false;
    char norm[768];
    if (!video_norm_rel(raw_rel, norm, sizeof(norm), false)) return false;
    time_t now = time(NULL);
    bool ok = false;
    for (int i = 0; i < VID_TOKEN_SLOTS; i++) {
        if (!g_video_tokens[i].token[0]) continue;
        if (g_video_tokens[i].expires < now) {
            secure_zero(&g_video_tokens[i], sizeof(g_video_tokens[i]));
            continue;
        }
        if (ct_streq(g_video_tokens[i].token, tok)) {
            if (strcmp(g_video_tokens[i].rel, norm) == 0) ok = true;
            else if (allow_same_dir && video_dir_match_sub(g_video_tokens[i].rel, norm)) ok = true;
        }
    }
    return ok;
}

static bool video_request_token_authorized(const char *target, const char *qs) {
    char tok[64] = "";
    if (!query_param(qs, "tok", tok, sizeof(tok)) || strlen(tok) != 48) return false;
    if (strcmp(target, "/api/video/direct") == 0 || strcmp(target, "/api/video/playlist.m3u") == 0) {
        char rel[800] = "";
        if (!query_param(qs, "path", rel, sizeof(rel))) return false;
        return video_token_valid(tok, rel, false);
    }
    if (strcmp(target, "/api/video/subtitle") == 0) {
        char ext[800] = "";
        if (!query_param(qs, "ext", ext, sizeof(ext))) return false;
        return video_token_valid(tok, ext, true);
    }
    return false;
}

static void handle_video_token(int fd, const char *body) {
    char raw[800] = "", norm[768] = "", full[PATH_MAX];
    if (!json_get_str(body, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, NULL)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    uint8_t rnd[24];
    if (!read_urandom(rnd, sizeof(rnd))) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"rng_failed\"}");
        return;
    }
    static const char hex[] = "0123456789abcdef";
    char tok[49];
    for (int i = 0; i < 24; i++) {
        tok[i * 2] = hex[rnd[i] >> 4];
        tok[i * 2 + 1] = hex[rnd[i] & 0x0f];
    }
    tok[48] = '\0';
    secure_zero(rnd, sizeof(rnd));

    int slot = g_video_tok_next;
    g_video_tok_next = (g_video_tok_next + 1) % VID_TOKEN_SLOTS;
    memset(&g_video_tokens[slot], 0, sizeof(g_video_tokens[slot]));
    memcpy(g_video_tokens[slot].token, tok, 49);
    snprintf(g_video_tokens[slot].rel, sizeof(g_video_tokens[slot].rel), "%s", norm);
    g_video_tokens[slot].expires = time(NULL) + VID_TOKEN_TTL_S;

    char enc[2400], out[5200];
    url_encode_str(norm, enc, sizeof(enc));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"token\":\"%s\",\"expires_in\":%d,"
             "\"url\":\"/api/video/direct?path=%.2399s&tok=%s\","
             "\"m3u_url\":\"/api/video/playlist.m3u?path=%.2399s&tok=%s\"}",
             tok, VID_TOKEN_TTL_S, enc, tok, enc, tok);
    send_json(fd, 200, "OK", out);
}

/* ---- Compact Bounds-Checked JSON Helpers for ffprobe Output ---- */

static const char *vj_skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *vj_skip_val(const char *p, const char *end);

static const char *vj_parse_str(const char *p, const char *end, char *out, size_t osz) {
    if (p >= end || *p != '"') return NULL;
    p++;
    size_t w = 0;
    while (p < end && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c == '\\' && p < end) {
            char e = *p++;
            if (e == '"' || e == '\\' || e == '/') c = (unsigned char)e;
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'u' && end - p >= 4) {
                unsigned int cp = 0;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned int)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned int)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned int)(h - 'A' + 10);
                }
                p += 4;
                if (cp < 0x80) {
                    if (out && w + 1 < osz) out[w++] = (char)cp;
                } else if (cp < 0x800) {
                    if (out && w + 2 < osz) {
                        out[w++] = (char)(0xC0 | (cp >> 6));
                        out[w++] = (char)(0x80 | (cp & 0x3F));
                    }
                } else {
                    if (out && w + 3 < osz) {
                        out[w++] = (char)(0xE0 | (cp >> 12));
                        out[w++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[w++] = (char)(0x80 | (cp & 0x3F));
                    }
                }
                continue;
            } else {
                c = (unsigned char)e;
            }
        }
        if (out && w + 1 < osz) out[w++] = (char)c;
    }
    if (out && osz > 0) out[w] = '\0';
    if (p < end && *p == '"') p++;
    return p;
}

static const char *vj_skip_val(const char *p, const char *end) {
    p = vj_skip_ws(p, end);
    if (p >= end) return end;
    if (*p == '"') return vj_parse_str(p, end, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (p < end) {
            if (*p == '"') {
                const char *np = vj_parse_str(p, end, NULL, 0);
                if (!np) return end;
                p = np;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                depth--;
                p++;
                if (depth == 0) return p;
                continue;
            }
            p++;
        }
        return end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

/* Find direct child key inside a JSON object [obj, obj_end). Returns pointer to value start. */
static const char *vj_obj_get(const char *obj, const char *obj_end, const char *key, const char **val_end_out) {
    if (!obj || obj >= obj_end) return NULL;
    const char *p = vj_skip_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return NULL;
    p++;
    while (p < obj_end) {
        p = vj_skip_ws(p, obj_end);
        if (p >= obj_end || *p == '}') return NULL;
        if (*p != '"') return NULL;
        char kbuf[128];
        p = vj_parse_str(p, obj_end, kbuf, sizeof(kbuf));
        if (!p) return NULL;
        p = vj_skip_ws(p, obj_end);
        if (p >= obj_end || *p != ':') return NULL;
        p = vj_skip_ws(p + 1, obj_end);
        const char *ve = vj_skip_val(p, obj_end);
        if (!ve) return NULL;
        if (strcmp(kbuf, key) == 0) {
            if (val_end_out) *val_end_out = ve;
            return p;
        }
        p = vj_skip_ws(ve, obj_end);
        if (p < obj_end && *p == ',') p++;
    }
    return NULL;
}

static bool vj_obj_str(const char *obj, const char *obj_end, const char *key, char *out, size_t osz) {
    if (osz > 0) out[0] = '\0';
    const char *ve = NULL;
    const char *v = vj_obj_get(obj, obj_end, key, &ve);
    if (!v || *v != '"') return false;
    return vj_parse_str(v, ve, out, osz) != NULL;
}

static bool vj_obj_int(const char *obj, const char *obj_end, const char *key, long long *out) {
    const char *ve = NULL;
    const char *v = vj_obj_get(obj, obj_end, key, &ve);
    if (!v) return false;
    char tmp[64];
    size_t n = (size_t)(ve - v);
    if (*v == '"') {
        if (!vj_parse_str(v, ve, tmp, sizeof(tmp))) return false;
    } else {
        if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
        memcpy(tmp, v, n);
        tmp[n] = '\0';
    }
    char *ep = NULL;
    long long val = strtoll(tmp, &ep, 10);
    if (ep == tmp) return false;
    *out = val;
    return true;
}

static bool vj_obj_double(const char *obj, const char *obj_end, const char *key, double *out) {
    const char *ve = NULL;
    const char *v = vj_obj_get(obj, obj_end, key, &ve);
    if (!v) return false;
    char tmp[64];
    if (*v == '"') {
        if (!vj_parse_str(v, ve, tmp, sizeof(tmp))) return false;
    } else {
        size_t n = (size_t)(ve - v);
        if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
        memcpy(tmp, v, n);
        tmp[n] = '\0';
    }
    char *ep = NULL;
    double val = strtod(tmp, &ep);
    if (ep == tmp) return false;
    *out = val;
    return true;
}

static double vj_parse_rate(const char *s) {
    if (!s || !s[0]) return 0.0;
    double a = strtod(s, NULL);
    const char *sl = strchr(s, '/');
    if (sl) {
        double b = strtod(sl + 1, NULL);
        if (b > 0.0) return a / b;
        return 0.0;
    }
    return a;
}

/* Iterate elements of a JSON array starting at arr. */
static const char *vj_arr_first(const char *arr, const char *arr_end, const char **el_end_out) {
    const char *p = vj_skip_ws(arr, arr_end);
    if (p >= arr_end || *p != '[') return NULL;
    p = vj_skip_ws(p + 1, arr_end);
    if (p >= arr_end || *p == ']') return NULL;
    const char *ee = vj_skip_val(p, arr_end);
    if (!ee) return NULL;
    *el_end_out = ee;
    return p;
}

static const char *vj_arr_next(const char *el_end, const char *arr_end, const char **next_end_out) {
    const char *p = vj_skip_ws(el_end, arr_end);
    if (p >= arr_end || *p != ',') return NULL;
    p = vj_skip_ws(p + 1, arr_end);
    if (p >= arr_end || *p == ']') return NULL;
    const char *ee = vj_skip_val(p, arr_end);
    if (!ee) return NULL;
    *next_end_out = ee;
    return p;
}

/* ---- Global Subtitle Style & Per-Video Track/Sync Helpers ---- */

typedef struct {
    int  sz;
    int  pos;
    int  ow;
    int  bo;
    int  pad;
    int  b;
    char col[8];
    char oc[8];
    char bc[8];
    char f[16];
} vid_sub_style_t;

static void video_clean_id(const char *in, char *out, size_t osz) {
    if (!out || osz == 0) return;
    size_t w = 0;
    if (in) {
        for (size_t i = 0; in[i] && w + 1 < osz; i++) {
            unsigned char c = (unsigned char)in[i];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-') {
                out[w++] = (char)c;
            }
        }
    }
    out[w] = '\0';
}

static void video_clean_hex_color(const char *in, char out[8], const char *def) {
    if (in && in[0] == '#' && strlen(in) == 7) {
        bool ok = true;
        char tmp[8];
        tmp[0] = '#';
        for (int i = 1; i < 7; i++) {
            unsigned char c = (unsigned char)in[i];
            if (isxdigit(c)) tmp[i] = (char)tolower(c);
            else { ok = false; break; }
        }
        tmp[7] = '\0';
        if (ok) { memcpy(out, tmp, 8); return; }
    }
    snprintf(out, 8, "%.7s", def);
}

static void video_clean_sub_font(const char *in, char out[16]) {
    static const char *const allowed[] = {
        "sans", "rubik", "golos", "opensans", "nunito", "cond", "serif", "mono", NULL
    };
    if (in) {
        for (int i = 0; allowed[i]; i++) {
            if (strcmp(in, allowed[i]) == 0) {
                snprintf(out, 16, "%s", allowed[i]);
                return;
            }
        }
    }
    snprintf(out, 16, "sans");
}

static void video_sub_style_defaults(vid_sub_style_t *s) {
    s->sz = 22;
    s->pos = 6;
    s->ow = 2;
    s->bo = 0;
    s->pad = 8;
    s->b = 1;
    snprintf(s->col, sizeof(s->col), "#ffffff");
    snprintf(s->oc, sizeof(s->oc), "#000000");
    snprintf(s->bc, sizeof(s->bc), "#000000");
    snprintf(s->f, sizeof(s->f), "sans");
}

static void video_sub_style_clamp(vid_sub_style_t *s) {
    if (s->sz < 12) s->sz = 12;
    if (s->sz > 48) s->sz = 48;
    if (s->pos < 2) s->pos = 2;
    if (s->pos > 35) s->pos = 35;
    if (s->ow < 0) s->ow = 0;
    if (s->ow > 4) s->ow = 4;
    if (s->bo < 0) s->bo = 0;
    if (s->bo > 100) s->bo = 100;
    if (s->pad < 0) s->pad = 0;
    if (s->pad > 20) s->pad = 20;
    s->b = s->b ? 1 : 0;
    video_clean_hex_color(s->col, s->col, "#ffffff");
    video_clean_hex_color(s->oc, s->oc, "#000000");
    video_clean_hex_color(s->bc, s->bc, "#000000");
    video_clean_sub_font(s->f, s->f);
}

static void video_sub_style_parse_obj(const char *body, vid_sub_style_t *s) {
    if (!body) return;
    const char *end = body + strlen(body);
    long long iv = 0;
    char cb[32] = "";
    if (vj_obj_int(body, end, "sz", &iv)) s->sz = (int)iv;
    if (vj_obj_int(body, end, "pos", &iv)) s->pos = (int)iv;
    if (vj_obj_int(body, end, "ow", &iv)) s->ow = (int)iv;
    if (vj_obj_int(body, end, "bo", &iv)) s->bo = (int)iv;
    if (vj_obj_int(body, end, "pad", &iv)) s->pad = (int)iv;
    if (vj_obj_int(body, end, "b", &iv)) s->b = (int)iv;
    if (vj_obj_str(body, end, "col", cb, sizeof(cb))) video_clean_hex_color(cb, s->col, "#ffffff");
    if (vj_obj_str(body, end, "oc", cb, sizeof(cb))) video_clean_hex_color(cb, s->oc, "#000000");
    if (vj_obj_str(body, end, "bc", cb, sizeof(cb))) video_clean_hex_color(cb, s->bc, "#000000");
    if (vj_obj_str(body, end, "f", cb, sizeof(cb))) video_clean_sub_font(cb, s->f);
    video_sub_style_clamp(s);
}

static void video_sub_style_fmt(const vid_sub_style_t *s, char *out, size_t osz) {
    snprintf(out, osz,
             "{\"sz\":%d,\"pos\":%d,\"col\":\"%s\",\"ow\":%d,\"oc\":\"%s\","
             "\"bo\":%d,\"bc\":\"%s\",\"pad\":%d,\"b\":%d,\"f\":\"%s\"}",
             s->sz, s->pos, s->col, s->ow, s->oc, s->bo, s->bc, s->pad, s->b, s->f);
}

static bool video_sub_style_load(vid_sub_style_t *s) {
    video_sub_style_defaults(s);
    char path[600];
    snprintf(path, sizeof(path), "%.480s/.korraos/video/sub-style.json", g_data_root);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    char buf[1024];
    ssize_t r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0) return false;
    buf[r] = '\0';
    video_sub_style_parse_obj(buf, s);
    return true;
}

static bool video_sub_style_save(const vid_sub_style_t *s) {
    char dir[540], tmp[620], fin[600], json[256];
    snprintf(dir, sizeof(dir), "%.480s/.korraos/video", g_data_root);
    mkdir_p_simple(dir, 0700);
    snprintf(tmp, sizeof(tmp), "%s/sub-style.json.tmp.%d", dir, (int)getpid());
    snprintf(fin, sizeof(fin), "%s/sub-style.json", dir);
    video_sub_style_fmt(s, json, sizeof(json));
    size_t jlen = strlen(json);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = (write_all(fd, json, jlen) == (ssize_t)jlen);
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp, fin) != 0) { unlink(tmp); return false; }
    chmod(fin, 0600);
    return true;
}

static void handle_video_sub_style_post(int fd, const char *body) {
    vid_sub_style_t s;
    video_sub_style_defaults(&s);
    video_sub_style_parse_obj(body, &s);
    if (!video_sub_style_save(&s)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char ss_json[256], out[320];
    video_sub_style_fmt(&s, ss_json, sizeof(ss_json));
    snprintf(out, sizeof(out), "{\"ok\":true,\"sub_style\":%s}", ss_json);
    send_json(fd, 200, "OK", out);
}

/* ---- Resume Helper (shared with Files via vid_state_load/save under "Videos/<rel>") ---- */

static void video_lookup_resume_full(const vid_prog_t *arr, size_t cnt, const char *rel,
                                     double *pos_out, double *dur_out, long *upd_out,
                                     char *aud_out, size_t asz,
                                     char *sub_out, size_t ssz,
                                     double *sub_off_out) {
    if (pos_out) *pos_out = 0.0;
    if (dur_out) *dur_out = 0.0;
    if (upd_out) *upd_out = 0;
    if (aud_out && asz > 0) aud_out[0] = '\0';
    if (sub_out && ssz > 0) sub_out[0] = '\0';
    if (sub_off_out) *sub_off_out = 0.0;
    char key[800];
    snprintf(key, sizeof(key), "Videos/%.760s", rel);
    for (size_t i = 0; i < cnt; i++) {
        if (strcmp(arr[i].path, key) == 0) {
            if (pos_out) *pos_out = arr[i].pos;
            if (dur_out) *dur_out = arr[i].dur;
            if (upd_out) *upd_out = arr[i].updated;
            if (aud_out && asz > 0) snprintf(aud_out, asz, "%s", arr[i].aud);
            if (sub_out && ssz > 0) snprintf(sub_out, ssz, "%s", arr[i].sub);
            if (sub_off_out) *sub_off_out = arr[i].sub_off;
            return;
        }
    }
}

static void video_lookup_resume(const vid_prog_t *arr, size_t cnt, const char *rel,
                                double *pos_out, double *dur_out, long *upd_out) {
    video_lookup_resume_full(arr, cnt, rel, pos_out, dur_out, upd_out, NULL, 0, NULL, 0, NULL);
}

static void handle_video_state_post(int fd, const char *body) {
    char raw_p[800] = "", norm[768] = "";
    if (!json_get_str(body, "path", raw_p, sizeof(raw_p)) ||
        !video_norm_rel(raw_p, norm, sizeof(norm), false)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    char key[800];
    snprintf(key, sizeof(key), "Videos/%.760s", norm);
    double pos = 0.0, dur = 0.0, sub_off = 0.0;
    (void)ab_json_get_double(body, "pos", &pos);
    (void)ab_json_get_double(body, "dur", &dur);
    if (pos < 0.0) pos = 0.0;
    if (pos > 360000.0) pos = 360000.0;
    if (dur < 0.0) dur = 0.0;
    if (dur > 360000.0) dur = 360000.0;

    char raw_aud[64] = "", raw_sub[64] = "", aud[32] = "", sub[32] = "";
    bool has_aud = json_get_str(body, "aud", raw_aud, sizeof(raw_aud));
    bool has_sub = json_get_str(body, "sub", raw_sub, sizeof(raw_sub));
    bool has_off = ab_json_get_double(body, "sub_off", &sub_off);
    if (has_aud) video_clean_id(raw_aud, aud, sizeof(aud));
    if (has_sub) video_clean_id(raw_sub, sub, sizeof(sub));
    if (has_off) {
        if (sub_off != sub_off) sub_off = 0.0;
        if (sub_off < -300.0) sub_off = -300.0;
        if (sub_off > 300.0) sub_off = 300.0;
    }

    vid_prog_t *arr = malloc(VID_MAX_STATE * sizeof(*arr));
    if (!arr) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t cnt = vid_state_load(arr, VID_MAX_STATE);
    size_t slot = cnt;
    for (size_t i = 0; i < cnt; i++) {
        if (strcmp(arr[i].path, key) == 0) { slot = i; break; }
    }

    char eff_aud[32] = "", eff_sub[32] = "";
    double eff_off = 0.0;
    if (slot < cnt) {
        snprintf(eff_aud, sizeof(eff_aud), "%s", arr[slot].aud);
        snprintf(eff_sub, sizeof(eff_sub), "%s", arr[slot].sub);
        eff_off = arr[slot].sub_off;
    }
    if (has_aud) snprintf(eff_aud, sizeof(eff_aud), "%s", aud);
    if (has_sub) snprintf(eff_sub, sizeof(eff_sub), "%s", sub);
    if (has_off) eff_off = sub_off;
    bool has_prefs = (eff_aud[0] || eff_sub[0] || eff_off <= -0.05 || eff_off >= 0.05);

    if (pos <= 0.5 && !has_prefs) {
        if (slot < cnt) {
            for (size_t j = slot + 1; j < cnt; j++) arr[j - 1] = arr[j];
            cnt--;
        }
    } else {
        if (slot == cnt) {
            if (cnt < VID_MAX_STATE) slot = cnt++;
            else {
                slot = 0;
                for (size_t i = 1; i < cnt; i++)
                    if (arr[i].updated < arr[slot].updated) slot = i;
            }
        }
        memset(&arr[slot], 0, sizeof(arr[slot]));
        snprintf(arr[slot].path, sizeof(arr[slot].path), "%.767s", key);
        arr[slot].pos = (pos <= 0.5) ? 0.0 : pos;
        arr[slot].dur = dur;
        arr[slot].updated = (long)time(NULL);
        snprintf(arr[slot].aud, sizeof(arr[slot].aud), "%s", eff_aud);
        snprintf(arr[slot].sub, sizeof(arr[slot].sub), "%s", eff_sub);
        arr[slot].sub_off = eff_off;
    }
    bool ok = vid_state_save(arr, cnt);
    free(arr);
    if (!ok) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char ep[1600], out[2200];
    json_escape(norm, ep, sizeof(ep));
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"path\":\"%s\",\"pos\":%.2f,\"dur\":%.2f,"
             "\"aud\":\"%s\",\"sub\":\"%s\",\"sub_off\":%.1f}",
             ep, (pos <= 0.5) ? 0.0 : pos, dur, eff_aud, eff_sub, eff_off);
    send_json(fd, 200, "OK", out);
}

/* ---- Directory Listing, Search, BDMV Surfacing & Continue Watching ---- */

typedef struct {
    char    name[256];
    char    rel[768];
    char    poster[768];
    int     video_count;
    int64_t size;
    time_t  mtime;
} vid_dir_entry_t;

typedef struct {
    char    name[256];
    char    rel[768];
    int64_t size;
    time_t  mtime;
    double  pos;
    double  dur;
    long    updated;
    bool    is_bdmv;
} vid_file_entry_t;

static int cmp_vid_dir(const void *a, const void *b) {
    const vid_dir_entry_t *da = (const vid_dir_entry_t *)a;
    const vid_dir_entry_t *db = (const vid_dir_entry_t *)b;
    return video_natcmp(da->name, db->name);
}

static int cmp_vid_file(const void *a, const void *b) {
    const vid_file_entry_t *fa = (const vid_file_entry_t *)a;
    const vid_file_entry_t *fb = (const vid_file_entry_t *)b;
    return video_natcmp(fa->name, fb->name);
}

static int cmp_vid_cont(const void *a, const void *b) {
    const vid_file_entry_t *fa = (const vid_file_entry_t *)a;
    const vid_file_entry_t *fb = (const vid_file_entry_t *)b;
    if (fa->updated != fb->updated) return (fa->updated > fb->updated) ? -1 : 1;
    return video_natcmp(fa->name, fb->name);
}

static void video_count_rec(const char *abs_dir, int depth, int *count, int64_t *total_bytes, int *visited) {
    if (depth > 6 || *count >= VID_COUNT_CAP || *visited >= 1500) return;
    DIR *d = opendir(abs_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (*count >= VID_COUNT_CAP || *visited >= 1500) break;
        if (de->d_name[0] == '.') continue;
        if (strcasecmp(de->d_name, "CERTIFICATE") == 0) continue;
        (*visited)++;
        char child[PATH_MAX];
        if (snprintf(child, sizeof(child), "%s/%s", abs_dir, de->d_name) >= (int)sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            video_count_rec(child, depth + 1, count, total_bytes, visited);
        } else if (S_ISREG(st.st_mode) && video_is_video_ext(de->d_name)) {
            (*count)++;
            if (total_bytes) *total_bytes += (int64_t)st.st_size;
        }
    }
    closedir(d);
}

static bool video_find_dir_poster(const char *abs_dir, const char *rel_dir, char *out, size_t osz) {
    out[0] = '\0';
    DIR *d = opendir(abs_dir);
    if (!d) return false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!video_is_poster_name(de->d_name)) continue;
        char child[PATH_MAX];
        if (snprintf(child, sizeof(child), "%s/%s", abs_dir, de->d_name) >= (int)sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(out, osz, "%.500s/%.255s", rel_dir, de->d_name);
            closedir(d);
            return true;
        }
    }
    closedir(d);
    return false;
}

static bool video_find_bdmv_main(const char *abs_dir, const char *rel_dir, vid_file_entry_t *out) {
    char sdir[PATH_MAX];
    if (snprintf(sdir, sizeof(sdir), "%s/BDMV/STREAM", abs_dir) >= (int)sizeof(sdir)) return false;
    DIR *d = opendir(sdir);
    if (!d) return false;
    int64_t best_sz = -1;
    char best_name[256] = "";
    time_t best_mt = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!video_is_video_ext(de->d_name)) continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", sdir, de->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISREG(st.st_mode) && (int64_t)st.st_size > best_sz) {
            best_sz = (int64_t)st.st_size;
            best_mt = st.st_mtime;
            snprintf(best_name, sizeof(best_name), "%s", de->d_name);
        }
    }
    closedir(d);
    if (best_sz < 0 || !best_name[0]) return false;
    memset(out, 0, sizeof(*out));
    const char *base = rel_dir[0] ? video_basename(rel_dir) : "BDMV";
    snprintf(out->name, sizeof(out->name), "%.200s (%.40s)", base, best_name);
    if (rel_dir[0]) snprintf(out->rel, sizeof(out->rel), "%.480s/BDMV/STREAM/%.255s", rel_dir, best_name);
    else snprintf(out->rel, sizeof(out->rel), "BDMV/STREAM/%.255s", best_name);
    out->size = best_sz;
    out->mtime = best_mt;
    out->is_bdmv = true;
    return true;
}

static bool video_str_icontains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

static void video_search_rec(const char *abs_dir, const char *rel_dir, const char *q,
                             int depth, vid_file_entry_t *items, size_t *item_n,
                             const vid_prog_t *st_arr, size_t st_cnt) {
    if (depth > 6 || *item_n >= VID_LIST_MAX_ITEMS) return;
    DIR *d = opendir(abs_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (*item_n >= VID_LIST_MAX_ITEMS) break;
        if (de->d_name[0] == '.') continue;
        if (strcasecmp(de->d_name, "CERTIFICATE") == 0) continue;
        char child_abs[PATH_MAX], child_rel[768];
        if (snprintf(child_abs, sizeof(child_abs), "%s/%s", abs_dir, de->d_name) >= (int)sizeof(child_abs)) continue;
        if (rel_dir[0]) {
            if (snprintf(child_rel, sizeof(child_rel), "%.500s/%.255s", rel_dir, de->d_name) >= (int)sizeof(child_rel)) continue;
        } else {
            snprintf(child_rel, sizeof(child_rel), "%.255s", de->d_name);
        }
        struct stat st;
        if (lstat(child_abs, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            video_search_rec(child_abs, child_rel, q, depth + 1, items, item_n, st_arr, st_cnt);
        } else if (S_ISREG(st.st_mode) && video_is_video_ext(de->d_name)) {
            if (video_str_icontains(child_rel, q)) {
                vid_file_entry_t *fe = &items[(*item_n)++];
                memset(fe, 0, sizeof(*fe));
                snprintf(fe->name, sizeof(fe->name), "%.255s", de->d_name);
                snprintf(fe->rel, sizeof(fe->rel), "%.767s", child_rel);
                fe->size = (int64_t)st.st_size;
                fe->mtime = st.st_mtime;
                video_lookup_resume(st_arr, st_cnt, fe->rel, &fe->pos, &fe->dur, &fe->updated);
            }
        }
    }
    closedir(d);
}

static void video_append_file_json(char **buf, size_t *len, size_t *cap, const vid_file_entry_t *fe, bool *first) {
    char en[600], er[1600], row[2400];
    json_escape(fe->name, en, sizeof(en));
    json_escape(fe->rel, er, sizeof(er));
    int n = snprintf(row, sizeof(row),
                     "%s{\"name\":\"%s\",\"path\":\"%s\",\"size\":%lld,\"mtime\":%lld,"
                     "\"pos\":%.2f,\"dur\":%.2f,\"updated\":%ld,\"bdmv\":%s}",
                     *first ? "" : ",", en, er,
                     (long long)fe->size, (long long)fe->mtime,
                     fe->pos, fe->dur, fe->updated,
                     fe->is_bdmv ? "true" : "false");
    if (n > 0 && (size_t)n < sizeof(row)) {
        (void)sb_append(buf, len, cap, row, (size_t)n);
        *first = false;
    }
}

static void handle_video_list(int fd, const char *qs) {
    char raw_dir[800] = "", dir_rel[768] = "", q[128] = "";
    (void)query_param(qs, "dir", raw_dir, sizeof(raw_dir));
    (void)query_param(qs, "q", q, sizeof(q));
    if (!video_norm_rel(raw_dir, dir_rel, sizeof(dir_rel), true)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }

    char vroot[600];
    video_get_root(vroot, sizeof(vroot));
    struct stat vst;
    if (stat(vroot, &vst) != 0 || !S_ISDIR(vst.st_mode)) {
        char out[256];
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"exists\":false,\"dir\":\"\",\"ffmpeg_available\":%s,\"remux_active\":%s,"
                 "\"continue_watching\":[],\"folders\":[],\"items\":[]}",
                 video_ffmpeg_bin() ? "true" : "false",
                 g_video_remux_pid > 0 ? "true" : "false");
        send_json(fd, 200, "OK", out);
        return;
    }

    char target_abs[PATH_MAX];
    if (!resolve_jailed_path(vroot, dir_rel, target_abs, sizeof(target_abs), false)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"dir_not_found\"}");
        return;
    }
    struct stat tst;
    if (lstat(target_abs, &tst) != 0 || !S_ISDIR(tst.st_mode)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_a_dir\"}");
        return;
    }

    vid_prog_t *st_arr = malloc(VID_MAX_STATE * sizeof(*st_arr));
    size_t st_cnt = st_arr ? vid_state_load(st_arr, VID_MAX_STATE) : 0;

    vid_dir_entry_t *dirs = calloc(VID_LIST_MAX_DIRS, sizeof(*dirs));
    vid_file_entry_t *items = calloc(VID_LIST_MAX_ITEMS, sizeof(*items));
    vid_file_entry_t *cont = calloc(16, sizeof(*cont));
    size_t dir_n = 0, item_n = 0, cont_n = 0;

    if (!dirs || !items || !cont) {
        free(st_arr); free(dirs); free(items); free(cont);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        return;
    }

    if (q[0]) {
        video_search_rec(vroot, "", q, 0, items, &item_n, st_arr, st_cnt);
    } else {
        DIR *d = opendir(target_abs);
        if (d) {
            bool has_bdmv_dir = false;
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] == '.') continue;
                if (strcasecmp(de->d_name, "CERTIFICATE") == 0) continue;
                if (strcasecmp(de->d_name, "BDMV") == 0) { has_bdmv_dir = true; continue; }
                char child_abs[PATH_MAX], child_rel[768];
                if (snprintf(child_abs, sizeof(child_abs), "%s/%s", target_abs, de->d_name) >= (int)sizeof(child_abs)) continue;
                if (dir_rel[0]) {
                    if (snprintf(child_rel, sizeof(child_rel), "%.500s/%.255s", dir_rel, de->d_name) >= (int)sizeof(child_rel)) continue;
                } else {
                    snprintf(child_rel, sizeof(child_rel), "%.255s", de->d_name);
                }
                struct stat st;
                if (lstat(child_abs, &st) != 0 || S_ISLNK(st.st_mode)) continue;
                if (S_ISDIR(st.st_mode)) {
                    if (dir_n >= VID_LIST_MAX_DIRS) continue;
                    int vc = 0, visited = 0;
                    int64_t vbytes = 0;
                    video_count_rec(child_abs, 0, &vc, &vbytes, &visited);
                    if (vc == 0) continue; /* hide pure audio/subtitle sidecar folders */
                    vid_dir_entry_t *dr = &dirs[dir_n++];
                    memset(dr, 0, sizeof(*dr));
                    snprintf(dr->name, sizeof(dr->name), "%.255s", de->d_name);
                    snprintf(dr->rel, sizeof(dr->rel), "%.767s", child_rel);
                    dr->video_count = vc;
                    dr->size = vbytes;
                    dr->mtime = st.st_mtime;
                    (void)video_find_dir_poster(child_abs, child_rel, dr->poster, sizeof(dr->poster));
                } else if (S_ISREG(st.st_mode) && video_is_video_ext(de->d_name)) {
                    if (item_n >= VID_LIST_MAX_ITEMS) continue;
                    vid_file_entry_t *fe = &items[item_n++];
                    memset(fe, 0, sizeof(*fe));
                    snprintf(fe->name, sizeof(fe->name), "%.255s", de->d_name);
                    snprintf(fe->rel, sizeof(fe->rel), "%.767s", child_rel);
                    fe->size = (int64_t)st.st_size;
                    fe->mtime = st.st_mtime;
                    video_lookup_resume(st_arr, st_cnt, fe->rel, &fe->pos, &fe->dur, &fe->updated);
                }
            }
            closedir(d);

            if (has_bdmv_dir && item_n < VID_LIST_MAX_ITEMS) {
                vid_file_entry_t bf;
                if (video_find_bdmv_main(target_abs, dir_rel, &bf)) {
                    video_lookup_resume(st_arr, st_cnt, bf.rel, &bf.pos, &bf.dur, &bf.updated);
                    items[item_n++] = bf;
                }
            }
        }
    }

    if (dir_n > 1) qsort(dirs, dir_n, sizeof(*dirs), cmp_vid_dir);
    if (item_n > 1) qsort(items, item_n, sizeof(*items), cmp_vid_file);

    /* Continue Watching on root listing */
    if (!dir_rel[0] && !q[0] && st_arr && st_cnt > 0) {
        vid_file_entry_t *tmp_c = calloc(st_cnt, sizeof(*tmp_c));
        size_t tc_n = 0;
        if (tmp_c) {
            for (size_t i = 0; i < st_cnt; i++) {
                if (strncmp(st_arr[i].path, "Videos/", 7) != 0) continue;
                if (st_arr[i].pos <= 3.0) continue;
                if (st_arr[i].dur > 60.0 && st_arr[i].pos >= st_arr[i].dur * 0.97) continue;
                const char *vrel = st_arr[i].path + 7;
                char norm[768], full[PATH_MAX];
                struct stat st;
                if (!video_resolve_file(vrel, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) continue;
                vid_file_entry_t *ce = &tmp_c[tc_n++];
                memset(ce, 0, sizeof(*ce));
                snprintf(ce->name, sizeof(ce->name), "%.255s", video_basename(norm));
                snprintf(ce->rel, sizeof(ce->rel), "%.767s", norm);
                ce->size = (int64_t)st.st_size;
                ce->mtime = st.st_mtime;
                ce->pos = st_arr[i].pos;
                ce->dur = st_arr[i].dur;
                ce->updated = st_arr[i].updated;
            }
            if (tc_n > 1) qsort(tmp_c, tc_n, sizeof(*tmp_c), cmp_vid_cont);
            cont_n = tc_n > 8 ? 8 : tc_n;
            if (cont_n > 0) memcpy(cont, tmp_c, cont_n * sizeof(*cont));
            free(tmp_c);
        }
    }

    char *buf = NULL;
    size_t len = 0, cap = 0;
    char edir[1600], head[1920];
    json_escape(dir_rel, edir, sizeof(edir));
    snprintf(head, sizeof(head),
             "{\"ok\":true,\"exists\":true,\"dir\":\"%s\",\"ffmpeg_available\":%s,\"remux_active\":%s,\"continue_watching\":[",
             edir, video_ffmpeg_bin() ? "true" : "false", g_video_remux_pid > 0 ? "true" : "false");
    sb_puts(&buf, &len, &cap, head);

    bool first = true;
    for (size_t i = 0; i < cont_n; i++) video_append_file_json(&buf, &len, &cap, &cont[i], &first);

    sb_puts(&buf, &len, &cap, "],\"folders\":[");
    first = true;
    for (size_t i = 0; i < dir_n; i++) {
        char en[600], er[1600], ep[1600], row[4096];
        json_escape(dirs[i].name, en, sizeof(en));
        json_escape(dirs[i].rel, er, sizeof(er));
        json_escape(dirs[i].poster, ep, sizeof(ep));
        int n = snprintf(row, sizeof(row),
                         "%s{\"name\":\"%s\",\"path\":\"%s\",\"video_count\":%d,\"size\":%lld,\"mtime\":%lld,\"poster\":\"%s\"}",
                         first ? "" : ",", en, er, dirs[i].video_count,
                         (long long)dirs[i].size, (long long)dirs[i].mtime, ep);
        if (n > 0 && (size_t)n < sizeof(row)) {
            (void)sb_append(&buf, &len, &cap, row, (size_t)n);
            first = false;
        }
    }

    sb_puts(&buf, &len, &cap, "],\"items\":[");
    first = true;
    for (size_t i = 0; i < item_n; i++) video_append_file_json(&buf, &len, &cap, &items[i], &first);
    sb_puts(&buf, &len, &cap, "]}");

    free(st_arr); free(dirs); free(items); free(cont);
    if (buf) {
        send_json(fd, 200, "OK", buf);
        free(buf);
    } else {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
    }
}

/* ---- Poster Image Serving ---- */

static void handle_video_poster(int fd, const char *qs) {
    char raw[800] = "", full[PATH_MAX];
    struct stat st;
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, NULL, 0, full, sizeof(full), video_is_poster_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (st.st_size <= 0 || st.st_size > 4 * 1024 * 1024) {
        send_json(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"too_large\"}");
        return;
    }
    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"open_failed\"}"); return; }
    size_t sz = (size_t)st.st_size;
    uint8_t *img = malloc(sz);
    if (!img) { close(ffd); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t got = 0;
    while (got < sz) {
        ssize_t r = read(ffd, img + got, sz - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(ffd);
    send_http(fd, 200, "OK", video_mime_for_ext(full),
              "Content-Security-Policy: default-src 'none'; sandbox\r\nCache-Control: private, max-age=3600\r\n",
              img, got);
    free(img);
}

/* ---- Probe (ffprobe + RFC 6381 Codec Strings + External Sidecar Discovery + LRU Cache) ---- */

static void video_probe_cache_init(void) {
    if (!g_video_probe_cache) {
        g_video_probe_cache = calloc(VID_PROBE_CACHE_MAX, sizeof(*g_video_probe_cache));
    }
}

static time_t video_parent_mtime(const char *full) {
    if (!full || !full[0]) return 0;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", full);
    char *sl = strrchr(dir, '/');
    if (!sl) return 0;
    if (sl == dir) sl[1] = '\0';
    else *sl = '\0';
    struct stat dst;
    return (stat(dir, &dst) == 0) ? dst.st_mtime : 0;
}

static vid_probe_cache_t *video_probe_cache_find(const char *rel, time_t mtime, int64_t size, time_t dir_mtime) {
    if (!g_video_probe_cache) return NULL;
    for (int i = 0; i < VID_PROBE_CACHE_MAX; i++) {
        vid_probe_cache_t *c = &g_video_probe_cache[i];
        if (c->json && strcmp(c->rel, rel) == 0 && c->mtime == mtime &&
            c->size == size && c->dir_mtime == dir_mtime) {
            c->last_use = ++g_video_probe_tick;
            return c;
        }
    }
    return NULL;
}

static void video_probe_cache_invalidate(const char *rel) {
    if (!g_video_probe_cache || !rel) return;
    for (int i = 0; i < VID_PROBE_CACHE_MAX; i++) {
        vid_probe_cache_t *c = &g_video_probe_cache[i];
        if (c->json && strcmp(c->rel, rel) == 0) {
            free(c->json);
            memset(c, 0, sizeof(*c));
        }
    }
}

static int video_run_capture_bin(const char *bin, char *const argv[], char *out, size_t osz, int timeout_ms, int nice_inc) {
    if (!bin || !out || osz < 2) return -1;
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        (void)setpgid(0, 0);
        video_child_setup_oom_nice(nice_inc, true);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        close_extra_fds();
        execv(bin, argv);
        _exit(127);
    }
    close(pfd[1]);
    (void)fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    size_t got = 0;
    int64_t deadline = mono_now_ms() + timeout_ms;
    bool eof = false;
    while (!eof && got + 1 < osz) {
        int rem = (int)(deadline - mono_now_ms());
        if (rem <= 0) {
            (void)kill(-pid, SIGKILL);
            (void)kill(pid, SIGKILL);
            break;
        }
        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int pr = poll(&p, 1, rem > 500 ? 500 : rem);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        ssize_t r = read(pfd[0], out + got, osz - 1 - got);
        if (r > 0) got += (size_t)r;
        else if (r == 0) eof = true;
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
    }
    close(pfd[0]);
    if (!eof) { (void)kill(-pid, SIGKILL); (void)kill(pid, SIGKILL); }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    out[got] = '\0';
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0 && eof) ? 0 : -1;
}

static bool video_ext_stem_match(const char *vid_stem, const char *fname) {
    char fstem[256];
    video_stem(fname, fstem, sizeof(fstem));
    size_t vl = strlen(vid_stem);
    size_t fl = strlen(fstem);
    if (vl == 0 || fl < vl) return false;
    if (strncasecmp(fstem, vid_stem, vl) != 0) return false;
    char next = fstem[vl];
    return (next == '\0' || next == '.' || next == '_' || next == '-' || next == ' ');
}

static void video_ext_label_from_name(const char *vid_stem, const char *fname, const char *sub_dir_name,
                                      char *label_out, size_t lsz) {
    char fstem[256];
    video_stem(fname, fstem, sizeof(fstem));
    size_t vl = strlen(vid_stem);
    const char *rest = "";
    if (strlen(fstem) > vl && strncasecmp(fstem, vid_stem, vl) == 0) {
        rest = fstem + vl;
        while (*rest == '.' || *rest == '_' || *rest == '-' || *rest == ' ') rest++;
    }
    if (sub_dir_name && sub_dir_name[0] && rest[0]) {
        snprintf(label_out, lsz, "%.80s · %.80s", sub_dir_name, rest);
    } else if (sub_dir_name && sub_dir_name[0]) {
        snprintf(label_out, lsz, "%.120s", sub_dir_name);
    } else if (rest[0]) {
        snprintf(label_out, lsz, "%.120s", rest);
    } else {
        snprintf(label_out, lsz, "%.120s", fname);
    }
}

static void video_discover_sidecars(const char *full_vid, const char *rel_vid,
                                    char **aud_buf, size_t *aud_len, size_t *aud_cap, int *aud_idx,
                                    char **sub_buf, size_t *sub_len, size_t *sub_cap, int *sub_idx) {
    char abs_dir[PATH_MAX], rel_dir[768], vstem[256];
    video_dirname(full_vid, abs_dir, sizeof(abs_dir));
    if (!abs_dir[0]) snprintf(abs_dir, sizeof(abs_dir), ".");
    video_dirname(rel_vid, rel_dir, sizeof(rel_dir));
    video_stem(video_basename(rel_vid), vstem, sizeof(vstem));
    if (!vstem[0]) return;

    DIR *d = opendir(abs_dir);
    if (!d) return;
    int subdirs_checked = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (strcasecmp(de->d_name, "BDMV") == 0 || strcasecmp(de->d_name, "CERTIFICATE") == 0) continue;
        char p[PATH_MAX], srel[768];
        if (snprintf(p, sizeof(p), "%s/%s", abs_dir, de->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (lstat(p, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISREG(st.st_mode)) {
            if (!video_ext_stem_match(vstem, de->d_name)) continue;
            if (rel_dir[0]) snprintf(srel, sizeof(srel), "%.500s/%.255s", rel_dir, de->d_name);
            else snprintf(srel, sizeof(srel), "%.255s", de->d_name);
            char lbl[200], elbl[420], erel[1600], row[2400];
            video_ext_label_from_name(vstem, de->d_name, NULL, lbl, sizeof(lbl));
            json_escape(lbl, elbl, sizeof(elbl));
            json_escape(srel, erel, sizeof(erel));
            if (video_is_sub_ext(de->d_name) && *sub_idx < VID_MAX_TRACKS) {
                const char *dot = strrchr(de->d_name, '.');
                const char *fmt = dot ? dot + 1 : "srt";
                int n = snprintf(row, sizeof(row),
                                 "%s{\"id\":\"es%d\",\"stream_idx\":-1,\"codec\":\"%s\",\"lang\":\"\","
                                 "\"title\":\"%s\",\"default\":false,\"text_based\":true,\"external\":\"%s\"}",
                                 *sub_len > 0 ? "," : "", (*sub_idx)++, fmt, elbl, erel);
                if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(sub_buf, sub_len, sub_cap, row, (size_t)n);
            } else if (video_is_audio_ext(de->d_name) && *aud_idx < VID_MAX_TRACKS) {
                const char *dot = strrchr(de->d_name, '.');
                const char *fmt = dot ? dot + 1 : "mka";
                int n = snprintf(row, sizeof(row),
                                 "%s{\"id\":\"ea%d\",\"rel_idx\":-1,\"stream_idx\":-1,\"codec\":\"%s\","
                                 "\"channels\":0,\"sample_rate\":0,\"lang\":\"\",\"title\":\"%s\","
                                 "\"default\":false,\"can_copy\":false,\"external\":\"%s\"}",
                                 *aud_len > 0 ? "," : "", (*aud_idx)++, fmt, elbl, erel);
                if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(aud_buf, aud_len, aud_cap, row, (size_t)n);
            }
        } else if (S_ISDIR(st.st_mode) && subdirs_checked < 32) {
            subdirs_checked++;
            DIR *sd = opendir(p);
            if (!sd) continue;
            struct dirent *sde;
            while ((sde = readdir(sd)) != NULL) {
                if (sde->d_name[0] == '.') continue;
                if (!video_ext_stem_match(vstem, sde->d_name)) continue;
                char sp[PATH_MAX];
                if (snprintf(sp, sizeof(sp), "%s/%s", p, sde->d_name) >= (int)sizeof(sp)) continue;
                struct stat sst;
                if (lstat(sp, &sst) != 0 || !S_ISREG(sst.st_mode)) continue;
                if (rel_dir[0]) snprintf(srel, sizeof(srel), "%.300s/%.200s/%.255s", rel_dir, de->d_name, sde->d_name);
                else snprintf(srel, sizeof(srel), "%.255s/%.255s", de->d_name, sde->d_name);
                char lbl[200], elbl[420], erel[1600], row[2400];
                video_ext_label_from_name(vstem, sde->d_name, de->d_name, lbl, sizeof(lbl));
                json_escape(lbl, elbl, sizeof(elbl));
                json_escape(srel, erel, sizeof(erel));
                if (video_is_sub_ext(sde->d_name) && *sub_idx < VID_MAX_TRACKS) {
                    const char *dot = strrchr(sde->d_name, '.');
                    const char *fmt = dot ? dot + 1 : "srt";
                    int n = snprintf(row, sizeof(row),
                                     "%s{\"id\":\"es%d\",\"stream_idx\":-1,\"codec\":\"%s\",\"lang\":\"\","
                                     "\"title\":\"%s\",\"default\":false,\"text_based\":true,\"external\":\"%s\"}",
                                     *sub_len > 0 ? "," : "", (*sub_idx)++, fmt, elbl, erel);
                    if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(sub_buf, sub_len, sub_cap, row, (size_t)n);
                } else if (video_is_audio_ext(sde->d_name) && *aud_idx < VID_MAX_TRACKS) {
                    const char *dot = strrchr(sde->d_name, '.');
                    const char *fmt = dot ? dot + 1 : "mka";
                    int n = snprintf(row, sizeof(row),
                                     "%s{\"id\":\"ea%d\",\"rel_idx\":-1,\"stream_idx\":-1,\"codec\":\"%s\","
                                     "\"channels\":0,\"sample_rate\":0,\"lang\":\"\",\"title\":\"%s\","
                                     "\"default\":false,\"can_copy\":false,\"external\":\"%s\"}",
                                     *aud_len > 0 ? "," : "", (*aud_idx)++, fmt, elbl, erel);
                    if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(aud_buf, aud_len, aud_cap, row, (size_t)n);
                }
            }
            closedir(sd);
        }
    }
    closedir(d);
}

static bool video_codec_browser_native(const char *codec) {
    if (!codec || !codec[0]) return false;
    return (strcmp(codec, "h264") == 0 || strcmp(codec, "hevc") == 0 ||
            strcmp(codec, "vp9") == 0 || strcmp(codec, "vp8") == 0 ||
            strcmp(codec, "av1") == 0);
}

static bool video_codec_wasm_legacy(const char *codec) {
    if (!codec || !codec[0]) return false;
    return (strcmp(codec, "mpeg4") == 0 || strcmp(codec, "mpeg2video") == 0 ||
            strcmp(codec, "mpeg1video") == 0 || strcmp(codec, "h263") == 0 ||
            strcmp(codec, "mjpeg") == 0 || strcmp(codec, "vc1") == 0 ||
            strcmp(codec, "wmv3") == 0);
}

static bool video_audio_native_for_container(const char *codec, const char *path) {
    if (!codec || !codec[0]) return true;
    if (video_is_webm_ext(path)) {
        return (strcmp(codec, "opus") == 0 || strcmp(codec, "vorbis") == 0);
    }
    if (video_is_mp4_like_ext(path)) {
        return (strcmp(codec, "aac") == 0 || strcmp(codec, "mp3") == 0 ||
                strcmp(codec, "opus") == 0 || strcmp(codec, "flac") == 0);
    }
    return false;
}

static void video_build_rfc6381(const char *codec, const char *profile, long long level,
                                int bit_depth, char *out, size_t osz) {
    out[0] = '\0';
    if (!codec) return;
    if (strcmp(codec, "h264") == 0) {
        int lv = (level >= 10 && level <= 62) ? (int)level : 40;
        const char *pfx = "6400";
        if (profile && strcasestr(profile, "Baseline")) pfx = "42e0";
        else if (profile && strcasestr(profile, "Main")) pfx = "4d40";
        else if (profile && strcasestr(profile, "High 10")) pfx = "6e00";
        snprintf(out, osz, "avc1.%s%02x", pfx, lv);
    } else if (strcmp(codec, "hevc") == 0) {
        snprintf(out, osz, "%s", bit_depth >= 10 ? "hvc1.2.4.L123.B0" : "hvc1.1.6.L120.90");
    } else if (strcmp(codec, "vp9") == 0) {
        snprintf(out, osz, "%s", bit_depth >= 10 ? "vp09.02.41.10" : "vp09.00.41.08");
    } else if (strcmp(codec, "av1") == 0) {
        snprintf(out, osz, "%s", bit_depth >= 10 ? "av01.0.08M.10" : "av01.0.08M.08");
    } else if (strcmp(codec, "vp8") == 0) {
        snprintf(out, osz, "vp8");
    }
}

static bool video_probe_build_json(const char *norm, const char *full, const struct stat *st,
                                   vid_probe_cache_t *slot) {
    char *raw = NULL;
    const char *ffp = video_ffprobe_bin();
    bool probed = false;
    if (ffp) {
        raw = malloc(VID_FFPROBE_MAX_OUT);
        if (raw) {
            char file_arg[PATH_MAX + 8];
            snprintf(file_arg, sizeof(file_arg), "file:%s", full);
            char *argv[] = {
                (char *)ffp, "-v", "error",
                "-probesize", "2M", "-analyzeduration", "2000000",
                "-print_format", "json",
                "-show_format", "-show_streams", "-show_chapters",
                file_arg, NULL
            };
            if (video_run_capture_bin(ffp, argv, raw, VID_FFPROBE_MAX_OUT, 10000, 10) == 0 && raw[0] == '{') {
                probed = true;
            }
        }
    }

    double duration = 0.0;
    long long bitrate = 0;
    bool has_video = false;
    long long v_idx = -1, v_w = 0, v_h = 0, v_level = 0, v_dovi = 0;
    int v_bits = 8;
    double v_fps = 0.0;
    bool v_hdr = false;
    char v_codec[32] = "", v_profile[64] = "", v_pix[32] = "", v_cstr[48] = "", v_warn[32] = "";

    char *aud_buf = NULL, *sub_buf = NULL, *chap_buf = NULL;
    size_t aud_len = 0, aud_cap = 0, sub_len = 0, sub_cap = 0, chap_len = 0, chap_cap = 0;
    int aud_rel = 0, ext_aud_i = 0, emb_sub_i = 0, ext_sub_i = 0, chap_cnt = 0;
    bool def_aud_native = true;
    bool has_def_aud = false;
    bool has_any_aud = false;

    slot->audio_cnt = 0;
    slot->has_hevc = false;
    slot->acopy_ok = video_is_acopy_container(full);

    if (probed && raw) {
        const char *rend = raw + strlen(raw);
        const char *fmt_end = NULL;
        const char *fmt = vj_obj_get(raw, rend, "format", &fmt_end);
        if (fmt) {
            (void)vj_obj_double(fmt, fmt_end, "duration", &duration);
            (void)vj_obj_int(fmt, fmt_end, "bit_rate", &bitrate);
        }

        const char *streams_end = NULL;
        const char *streams = vj_obj_get(raw, rend, "streams", &streams_end);
        if (streams) {
            const char *se = NULL;
            for (const char *s = vj_arr_first(streams, streams_end, &se); s; s = vj_arr_next(se, streams_end, &se)) {
                char ctype[24] = "", cname[32] = "";
                (void)vj_obj_str(s, se, "codec_type", ctype, sizeof(ctype));
                (void)vj_obj_str(s, se, "codec_name", cname, sizeof(cname));
                long long sidx = -1;
                (void)vj_obj_int(s, se, "index", &sidx);

                const char *disp_end = NULL;
                const char *disp = vj_obj_get(s, se, "disposition", &disp_end);
                long long is_def = 0, is_pic = 0;
                if (disp) {
                    (void)vj_obj_int(disp, disp_end, "default", &is_def);
                    (void)vj_obj_int(disp, disp_end, "attached_pic", &is_pic);
                }
                const char *tags_end = NULL;
                const char *tags = vj_obj_get(s, se, "tags", &tags_end);
                char lang[24] = "", title[160] = "";
                if (tags) {
                    (void)vj_obj_str(tags, tags_end, "language", lang, sizeof(lang));
                    (void)vj_obj_str(tags, tags_end, "title", title, sizeof(title));
                }

                if (strcmp(ctype, "video") == 0 && !is_pic && !has_video) {
                    has_video = true;
                    v_idx = sidx;
                    snprintf(v_codec, sizeof(v_codec), "%s", cname);
                    (void)vj_obj_str(s, se, "profile", v_profile, sizeof(v_profile));
                    (void)vj_obj_str(s, se, "pix_fmt", v_pix, sizeof(v_pix));
                    (void)vj_obj_int(s, se, "width", &v_w);
                    (void)vj_obj_int(s, se, "height", &v_h);
                    (void)vj_obj_int(s, se, "level", &v_level);
                    char rfr[32] = "", ct[32] = "";
                    if (vj_obj_str(s, se, "avg_frame_rate", rfr, sizeof(rfr))) v_fps = vj_parse_rate(rfr);
                    if (v_fps <= 0.1 && vj_obj_str(s, se, "r_frame_rate", rfr, sizeof(rfr))) v_fps = vj_parse_rate(rfr);
                    if (vj_obj_str(s, se, "color_transfer", ct, sizeof(ct))) {
                        if (strcmp(ct, "smpte2084") == 0 || strcmp(ct, "arib-std-b67") == 0) v_hdr = true;
                    }
                    if (strstr(v_pix, "10") || strstr(v_pix, "p10") || strstr(v_pix, "12")) v_bits = 10;
                    const char *sdl_end = NULL;
                    const char *sdl = vj_obj_get(s, se, "side_data_list", &sdl_end);
                    if (sdl) {
                        const char *sde = NULL;
                        for (const char *sd = vj_arr_first(sdl, sdl_end, &sde); sd; sd = vj_arr_next(sde, sdl_end, &sde)) {
                            long long dvp = 0;
                            if (vj_obj_int(sd, sde, "dv_profile", &dvp) && dvp > 0) {
                                v_dovi = dvp;
                                v_hdr = true;
                            }
                        }
                    }
                    if (strcmp(v_codec, "hevc") == 0) slot->has_hevc = true;
                    if (strcmp(v_codec, "vc1") == 0 || strcmp(v_codec, "wmv3") == 0) slot->delay_moov = true;
                    video_build_rfc6381(v_codec, v_profile, v_level, v_bits, v_cstr, sizeof(v_cstr));
                    if (v_dovi == 5) snprintf(v_warn, sizeof(v_warn), "dovi5");
                    else if (strcmp(v_codec, "h264") == 0 && (v_bits >= 10 || strcasestr(v_profile, "High 10")))
                        snprintf(v_warn, sizeof(v_warn), "hi10p");
                    else if (!video_codec_browser_native(v_codec) && !video_codec_wasm_legacy(v_codec))
                        snprintf(v_warn, sizeof(v_warn), "unsupported_codec");
                } else if (strcmp(ctype, "audio") == 0 && aud_rel < VID_MAX_TRACKS) {
                    long long ch = 0, sr = 0;
                    (void)vj_obj_int(s, se, "channels", &ch);
                    (void)vj_obj_int(s, se, "sample_rate", &sr);
                    bool can_copy = video_audio_copyable(cname, ch, slot->acopy_ok);
                    if (slot->audio_cnt < VID_MAX_TRACKS) {
                        snprintf(slot->audio_codecs[slot->audio_cnt], 24, "%.23s", cname);
                        slot->audio_channels[slot->audio_cnt] = (int)ch;
                        slot->audio_cnt++;
                    }
                    if (!has_any_aud || (is_def && !has_def_aud)) {
                        has_any_aud = true;
                        if (is_def) has_def_aud = true;
                        def_aud_native = video_audio_native_for_container(cname, full);
                    }
                    char elang[64], etitle[340], ec[64], row[640];
                    json_escape(cname, ec, sizeof(ec));
                    json_escape(lang, elang, sizeof(elang));
                    json_escape(title, etitle, sizeof(etitle));
                    int n = snprintf(row, sizeof(row),
                                     "%s{\"id\":\"a%d\",\"rel_idx\":%d,\"stream_idx\":%lld,\"codec\":\"%s\","
                                     "\"channels\":%lld,\"sample_rate\":%lld,\"lang\":\"%s\",\"title\":\"%s\","
                                     "\"default\":%s,\"can_copy\":%s,\"external\":\"\"}",
                                     aud_len > 0 ? "," : "", aud_rel, aud_rel, sidx, ec,
                                     ch, sr, elang, etitle,
                                     is_def ? "true" : "false", can_copy ? "true" : "false");
                    if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(&aud_buf, &aud_len, &aud_cap, row, (size_t)n);
                    aud_rel++;
                } else if (strcmp(ctype, "subtitle") == 0 && emb_sub_i < VID_MAX_TRACKS) {
                    bool txt = (strcmp(cname, "subrip") == 0 || strcmp(cname, "srt") == 0 ||
                                strcmp(cname, "ass") == 0 || strcmp(cname, "ssa") == 0 ||
                                strcmp(cname, "mov_text") == 0 || strcmp(cname, "webvtt") == 0);
                    char elang[64], etitle[340], ec[64], row[640];
                    json_escape(cname, ec, sizeof(ec));
                    json_escape(lang, elang, sizeof(elang));
                    json_escape(title, etitle, sizeof(etitle));
                    int n = snprintf(row, sizeof(row),
                                     "%s{\"id\":\"s%d\",\"stream_idx\":%lld,\"codec\":\"%s\","
                                     "\"lang\":\"%s\",\"title\":\"%s\",\"default\":%s,"
                                     "\"text_based\":%s,\"external\":\"\"}",
                                     sub_len > 0 ? "," : "", emb_sub_i++, sidx, ec,
                                     elang, etitle, is_def ? "true" : "false", txt ? "true" : "false");
                    if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(&sub_buf, &sub_len, &sub_cap, row, (size_t)n);
                }
            }
        }

        const char *chaps_end = NULL;
        const char *chaps = vj_obj_get(raw, rend, "chapters", &chaps_end);
        if (chaps) {
            const char *ce = NULL;
            for (const char *c = vj_arr_first(chaps, chaps_end, &ce); c && chap_cnt < VID_MAX_CHAPTERS;
                 c = vj_arr_next(ce, chaps_end, &ce)) {
                double cs = 0.0, ce_t = 0.0;
                (void)vj_obj_double(c, ce, "start_time", &cs);
                (void)vj_obj_double(c, ce, "end_time", &ce_t);
                const char *te = NULL;
                const char *t = vj_obj_get(c, ce, "tags", &te);
                char title[160] = "", etitle[340], row[460];
                if (t) (void)vj_obj_str(t, te, "title", title, sizeof(title));
                json_escape(title, etitle, sizeof(etitle));
                int n = snprintf(row, sizeof(row),
                                 "%s{\"start\":%.2f,\"end\":%.2f,\"title\":\"%s\"}",
                                 chap_len > 0 ? "," : "", cs, ce_t, etitle);
                if (n > 0 && (size_t)n < sizeof(row)) (void)sb_append(&chap_buf, &chap_len, &chap_cap, row, (size_t)n);
                chap_cnt++;
            }
        }
    }
    free(raw);

    video_discover_sidecars(full, norm,
                            &aud_buf, &aud_len, &aud_cap, &ext_aud_i,
                            &sub_buf, &sub_len, &sub_cap, &ext_sub_i);

    bool direct_ok = false;
    if (probed && has_video && !v_warn[0] &&
        (video_is_mp4_like_ext(full) || video_is_webm_ext(full)) &&
        video_codec_browser_native(v_codec) && def_aud_native) {
        direct_ok = true;
    } else if (!probed && (video_is_mp4_like_ext(full) || video_is_webm_ext(full))) {
        direct_ok = true;
    }

    char *out = NULL;
    size_t olen = 0, ocap = 0;
    char en[600], er[1600], evc[80], evp[160], evx[80], ecs[120], ew[80];
    json_escape(video_basename(norm), en, sizeof(en));
    json_escape(norm, er, sizeof(er));
    json_escape(v_codec, evc, sizeof(evc));
    json_escape(v_profile, evp, sizeof(evp));
    json_escape(v_pix, evx, sizeof(evx));
    json_escape(v_cstr, ecs, sizeof(ecs));
    json_escape(v_warn, ew, sizeof(ew));

    bool v_wasm_legacy = has_video && video_codec_wasm_legacy(v_codec);
    char hdr[4096];
    snprintf(hdr, sizeof(hdr),
             "{\"ok\":true,\"path\":\"%s\",\"name\":\"%s\",\"size\":%lld,\"duration\":%.2f,\"bit_rate\":%lld,"
             "\"probed\":%s,\"ffmpeg_available\":%s,\"direct_play_possible\":%s,"
             "\"video\":{\"present\":%s,\"stream_idx\":%lld,\"codec\":\"%s\",\"profile\":\"%s\","
             "\"level\":%lld,\"pix_fmt\":\"%s\",\"width\":%lld,\"height\":%lld,\"fps\":%.3f,"
             "\"bit_depth\":%d,\"dovi_profile\":%lld,\"hdr\":%s,\"wasm_legacy\":%s,\"codec_string\":\"%s\",\"browser_warn\":\"%s\"},"
             "\"audio\":[",
             er, en, (long long)st->st_size, duration, bitrate,
             probed ? "true" : "false", video_ffmpeg_bin() ? "true" : "false",
             direct_ok ? "true" : "false",
             has_video ? "true" : "false", v_idx, evc, evp,
             v_level, evx, v_w, v_h, v_fps,
             v_bits, v_dovi, v_hdr ? "true" : "false", v_wasm_legacy ? "true" : "false", ecs, ew);
    sb_puts(&out, &olen, &ocap, hdr);
    if (aud_buf && aud_len > 0) (void)sb_append(&out, &olen, &ocap, aud_buf, aud_len);
    sb_puts(&out, &olen, &ocap, "],\"subtitles\":[");
    if (sub_buf && sub_len > 0) (void)sb_append(&out, &olen, &ocap, sub_buf, sub_len);
    sb_puts(&out, &olen, &ocap, "],\"chapters\":[");
    if (chap_buf && chap_len > 0) (void)sb_append(&out, &olen, &ocap, chap_buf, chap_len);
    sb_puts(&out, &olen, &ocap, "]}");

    free(aud_buf); free(sub_buf); free(chap_buf);

    if (!out || olen >= VID_PROBE_MAX_JSON) {
        free(out);
        return false;
    }
    free(slot->json);
    slot->json = out;
    slot->json_len = olen;
    snprintf(slot->rel, sizeof(slot->rel), "%s", norm);
    slot->mtime = st->st_mtime;
    slot->dir_mtime = video_parent_mtime(full);
    slot->size = (int64_t)st->st_size;
    slot->last_use = ++g_video_probe_tick;
    return true;
}

static void handle_video_probe(int fd, const char *qs) {
    char raw[800] = "", norm[768] = "", full[PATH_MAX];
    struct stat st;
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    video_probe_cache_init();
    vid_probe_cache_t *c = video_probe_cache_find(norm, st.st_mtime, (int64_t)st.st_size, video_parent_mtime(full));
    if (!c && g_video_probe_cache) {
        int evict = 0;
        for (int i = 1; i < VID_PROBE_CACHE_MAX; i++) {
            if (!g_video_probe_cache[i].json) { evict = i; break; }
            if (g_video_probe_cache[i].last_use < g_video_probe_cache[evict].last_use) evict = i;
        }
        if (video_probe_build_json(norm, full, &st, &g_video_probe_cache[evict])) {
            c = &g_video_probe_cache[evict];
        }
    }
    if (!c || !c->json) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"probe_failed\"}");
        return;
    }
    /* Append live resume state & global subtitle style without poisoning cached probe JSON */
    vid_prog_t *st_arr = malloc(VID_MAX_STATE * sizeof(*st_arr));
    double pos = 0.0, dur = 0.0, sub_off = 0.0;
    long upd = 0;
    char aud[32] = "", sub[32] = "";
    if (st_arr) {
        size_t sc = vid_state_load(st_arr, VID_MAX_STATE);
        video_lookup_resume_full(st_arr, sc, norm, &pos, &dur, &upd,
                                 aud, sizeof(aud), sub, sizeof(sub), &sub_off);
        free(st_arr);
    }
    vid_sub_style_t ss;
    bool has_ss = video_sub_style_load(&ss);
    char ss_json[256] = "null";
    if (has_ss) video_sub_style_fmt(&ss, ss_json, sizeof(ss_json));
    size_t out_cap = c->json_len + 512;
    char *out = malloc(out_cap);
    if (!out) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    size_t base_len = c->json_len;
    while (base_len > 0 && c->json[base_len - 1] != '}') base_len--;
    if (base_len > 0) base_len--;
    memcpy(out, c->json, base_len);
    int tail = snprintf(out + base_len, out_cap - base_len,
                        ",\"resume\":{\"pos\":%.2f,\"dur\":%.2f,\"updated\":%ld,"
                        "\"aud\":\"%s\",\"sub\":\"%s\",\"sub_off\":%.1f},\"sub_style\":%s}",
                        pos, dur, upd, aud, sub, sub_off, ss_json);
    if (tail > 0) send_json(fd, 200, "OK", out);
    else send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"format_error\"}");
    free(out);
}

/* ---- Direct Play (sendfile + HTTP 206 Range + HEAD + POSIX_FADV_DONTNEED) ---- */

static void handle_video_direct(int fd, const char *method, const char *qs, const char *hdrs) {
    char raw[800] = "", full[PATH_MAX];
    struct stat st;
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, NULL, 0, full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    int64_t total = (int64_t)st.st_size;
    int64_t start = 0, end = total > 0 ? total - 1 : 0;
    bool partial = false;
    const char *rng = hdrs ? strcasestr(hdrs, "\r\nRange:") : NULL;
    if (rng) {
        const char *eq = strstr(rng, "bytes=");
        if (eq) {
            eq += 6;
            const char *dash = strchr(eq, '-');
            if (dash) {
                if (dash == eq) {
                    int64_t suf = strtoll(dash + 1, NULL, 10);
                    if (suf > 0) { start = total > suf ? total - suf : 0; partial = true; }
                } else {
                    start = strtoll(eq, NULL, 10);
                    if (isdigit((unsigned char)dash[1])) end = strtoll(dash + 1, NULL, 10);
                    partial = true;
                }
            }
        }
    }
    if (partial && (start < 0 || start >= total || end < start)) {
        char r416[256];
        int n = snprintf(r416, sizeof(r416),
                         "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%lld\r\n"
                         "Content-Length: 0\r\nConnection: close\r\n\r\n",
                         (long long)total);
        if (n > 0) (void)net_write_all(fd, r416, (size_t)n);
        return;
    }
    if (end >= total && total > 0) end = total - 1;
    int64_t send_len = (total == 0) ? 0 : (end - start + 1);
    const char *mime = video_mime_for_ext(full);
    bool is_head = (strcmp(method, "HEAD") == 0);

    char hdr[768];
    int hn;
    if (partial) {
        hn = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 206 Partial Content\r\n"
                      "Content-Type: %s\r\n"
                      "Content-Range: bytes %lld-%lld/%lld\r\n"
                      "Accept-Ranges: bytes\r\n"
                      "Content-Length: %lld\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
                      "Cache-Control: private, max-age=30\r\n"
                      "Connection: close\r\n\r\n",
                      mime, (long long)start, (long long)end, (long long)total, (long long)send_len);
    } else {
        hn = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\n"
                      "Content-Type: %s\r\n"
                      "Accept-Ranges: bytes\r\n"
                      "Content-Length: %lld\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
                      "Cache-Control: private, max-age=30\r\n"
                      "Connection: close\r\n\r\n",
                      mime, (long long)send_len);
    }
    if (is_head) {
        if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);
        return;
    }

    int ffd = open(full, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"open_failed\"}"); return; }

    if (send_len > 65536 || partial) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            close(ffd);
            send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close_worker_inherited_fds();
            struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                stream_fd_to_client(fd, ffd, start, send_len);
            }
            close(ffd);
            video_worker_exit(fd);
        } else if (pid > 0) {
            register_worker_pid(pid);
            close(ffd);
            g_client_conn.handed_off = true;
            return;
        }
        close(ffd);
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
        return;
    }
    if (hn > 0 && (size_t)hn < sizeof(hdr)) (void)net_write_all(fd, hdr, (size_t)hn);
    stream_fd_to_client(fd, ffd, start, send_len);
    close(ffd);
}

/* ---- Remux / Direct Stream (strictly 1 ffmpeg process, -c:v copy, stereo AAC) ---- */

static double video_find_keyframe_time(const char *full, double seek_t) {
    if (seek_t <= 0.05) return 0.0;
    const char *ffp = video_ffprobe_bin();
    if (!ffp) return seek_t;
    char file_arg[PATH_MAX + 8], ri[40], out[256];
    snprintf(file_arg, sizeof(file_arg), "file:%s", full);
    snprintf(ri, sizeof(ri), "%.2f%%+#1", seek_t);
    char *argv[] = {
        (char *)ffp, "-v", "error",
        "-probesize", "32768", "-analyzeduration", "0",
        "-select_streams", "v:0",
        "-read_intervals", ri,
        "-show_entries", "packet=pts_time,flags",
        "-of", "csv=p=0",
        file_arg, NULL
    };
    if (video_run_capture_bin(ffp, argv, out, sizeof(out), 2000, 5) != 0) return seek_t;
    char *ep = NULL;
    double kf = strtod(out, &ep);
    if (ep != out && kf == kf && strstr(ep, ",K") != NULL &&
        kf >= 0.0 && kf <= seek_t + 0.5 && (seek_t - kf) <= 30.0) {
        return kf;
    }
    return seek_t;
}

static void handle_video_stream(int fd, const char *qs) {
    char raw[800] = "", norm[768] = "", full[PATH_MAX];
    struct stat st;
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    char ext_a_raw[800] = "", ext_a_full[PATH_MAX] = "";
    bool has_ext_a = false;
    if (query_param(qs, "ext_a", ext_a_raw, sizeof(ext_a_raw)) && ext_a_raw[0]) {
        if (!video_resolve_file(ext_a_raw, NULL, 0, ext_a_full, sizeof(ext_a_full), video_is_audio_ext, NULL)) {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"audio_not_found\"}");
            return;
        }
        has_ext_a = true;
    }

    const char *ff = video_ffmpeg_bin();
    if (!ff) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"ffmpeg_unavailable\"}");
        return;
    }

    char t_buf[32] = "", a_buf[16] = "", hevc_buf[8] = "", acopy_buf[8] = "", dm_buf[8] = "";
    double seek_t = 0.0;
    if (query_param(qs, "t", t_buf, sizeof(t_buf))) seek_t = strtod(t_buf, NULL);
    if (seek_t < 0.0 || seek_t != seek_t) seek_t = 0.0;
    if (seek_t > 360000.0) seek_t = 360000.0;

    int a_idx = 0;
    if (query_param(qs, "a", a_buf, sizeof(a_buf)) && a_buf[0]) a_idx = atoi(a_buf);
    if (a_idx < -1) a_idx = -1;
    if (a_idx > 31) a_idx = 31;

    bool want_hevc = (query_param(qs, "hevc", hevc_buf, sizeof(hevc_buf)) && hevc_buf[0] == '1');
    bool want_acopy = (query_param(qs, "acopy", acopy_buf, sizeof(acopy_buf)) && acopy_buf[0] == '1');
    bool want_delay_moov = (query_param(qs, "dmoov", dm_buf, sizeof(dm_buf)) && dm_buf[0] == '1');

    /* Re-verify acopy & hevc flags safely on server side */
    if (has_ext_a || !video_is_acopy_container(full) || a_idx < 0) want_acopy = false;
    vid_probe_cache_t *pc = video_probe_cache_find(norm, st.st_mtime, (int64_t)st.st_size, video_parent_mtime(full));
    if (pc) {
        if (want_hevc && !pc->has_hevc) want_hevc = false;
        if (pc->delay_moov) want_delay_moov = true;
        if (want_acopy) {
            if (a_idx < pc->audio_cnt &&
                video_audio_copyable(pc->audio_codecs[a_idx], pc->audio_channels[a_idx], pc->acopy_ok)) {
                want_acopy = true;
            } else {
                want_acopy = false;
            }
        }
    }

    /* Strictly one active ffmpeg remux process group at a time */
    video_kill_pid(&g_video_remux_pid, 250);

    pid_t pid = fork();
    if (pid < 0) {
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 2\r\n", "Fork failed\n", 12);
        return;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        close_worker_inherited_fds();
        struct timeval tv = { .tv_sec = 60, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        int sndbuf = 524288;
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

        int pfd[2];
        if (pipe(pfd) != 0) _exit(1);
#ifdef F_SETPIPE_SZ
        (void)fcntl(pfd[1], F_SETPIPE_SZ, 1048576);
#endif

        bool is_ts = video_is_ts_ext(full);
        double actual_start = (seek_t > 0.05) ? (is_ts ? seek_t : video_find_keyframe_time(full, seek_t)) : 0.0;
        char vid_arg[PATH_MAX + 8], aud_arg[PATH_MAX + 8], ss_str[32], ext_ss_str[32], amap[24];
        snprintf(vid_arg, sizeof(vid_arg), "file:%s", full);
        if (has_ext_a) snprintf(aud_arg, sizeof(aud_arg), "file:%s", ext_a_full);
        snprintf(ss_str, sizeof(ss_str), "%.2f", seek_t);
        snprintf(ext_ss_str, sizeof(ext_ss_str), "%.3f", actual_start);
        snprintf(amap, sizeof(amap), "0:a:%d?", a_idx);

        char *argv[64];
        int k = 0;
        argv[k++] = (char *)ff;
        argv[k++] = "-hide_banner";
        argv[k++] = "-loglevel"; argv[k++] = "error";
        argv[k++] = "-nostdin";
        argv[k++] = "-threads"; argv[k++] = "2";
        argv[k++] = "-probesize"; argv[k++] = is_ts ? "512k" : "2M";
        argv[k++] = "-analyzeduration"; argv[k++] = is_ts ? "500000" : "2000000";
        if (seek_t > 0.05) {
            if (!is_ts) argv[k++] = "-noaccurate_seek";
            argv[k++] = "-ss"; argv[k++] = ss_str;
        }
        argv[k++] = "-i"; argv[k++] = vid_arg;
        if (has_ext_a) {
            if (actual_start > 0.05) { argv[k++] = "-ss"; argv[k++] = ext_ss_str; }
            argv[k++] = "-i"; argv[k++] = aud_arg;
        }
        argv[k++] = "-map"; argv[k++] = "0:v:0";
        if (has_ext_a) {
            argv[k++] = "-map"; argv[k++] = "1:a:0?";
        } else if (a_idx >= 0) {
            argv[k++] = "-map"; argv[k++] = amap;
        }
        argv[k++] = "-c:v"; argv[k++] = "copy";
        if (want_hevc) { argv[k++] = "-tag:v"; argv[k++] = "hvc1"; }
        if (has_ext_a || a_idx >= 0) {
            if (want_acopy) {
                argv[k++] = "-c:a"; argv[k++] = "copy";
            } else {
                argv[k++] = "-c:a"; argv[k++] = "aac";
                argv[k++] = "-aac_coder"; argv[k++] = "fast";
                argv[k++] = "-ac"; argv[k++] = "2";
                argv[k++] = "-b:a"; argv[k++] = is_ts ? "128k" : "160k";
            }
        } else {
            argv[k++] = "-an";
        }
        argv[k++] = "-sn";
        argv[k++] = "-dn";
        argv[k++] = "-map_chapters"; argv[k++] = "-1";
        argv[k++] = "-map_metadata"; argv[k++] = "-1";
        argv[k++] = "-avoid_negative_ts"; argv[k++] = "make_zero";
        argv[k++] = "-max_muxing_queue_size"; argv[k++] = "512";
        argv[k++] = "-movflags";
        argv[k++] = want_delay_moov
            ? "frag_keyframe+delay_moov+default_base_moof+skip_sidx+skip_trailer"
            : "frag_keyframe+empty_moov+default_base_moof+skip_sidx+skip_trailer";
        argv[k++] = "-frag_duration"; argv[k++] = (is_ts || want_delay_moov) ? "1000000" : "2000000";
        argv[k++] = "-f"; argv[k++] = "mp4";
        argv[k++] = "pipe:1";
        argv[k] = NULL;

        pid_t ff_pid = fork();
        if (ff_pid == 0) {
            video_child_setup_oom_nice(2, true);
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            dup2(pfd[1], STDOUT_FILENO);
            close(pfd[0]);
            close(pfd[1]);
            close_extra_fds();
            execv(ff, argv);
            _exit(127);
        }
        close(pfd[1]);
        if (ff_pid < 0) {
            close(pfd[0]);
            video_worker_exit(fd);
        }

        char resp_hdr[512];
        int rhn = snprintf(resp_hdr, sizeof(resp_hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: video/mp4\r\n"
            "Transfer-Encoding: chunked\r\n"
            "Accept-Ranges: none\r\n"
            "Cache-Control: no-store\r\n"
            "X-Video-Start: %.3f\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Content-Security-Policy: default-src 'none'; frame-ancestors 'self'\r\n"
            "Connection: close\r\n\r\n", actual_start);
        bool ok = (rhn > 0 && (size_t)rhn < sizeof(resp_hdr) &&
                   net_write_all(fd, resp_hdr, (size_t)rhn) == (ssize_t)rhn);
        const size_t stream_buf_sz = 262144;
        const size_t hdr_pad = 24;
        uint8_t *io_raw = ok ? malloc(hdr_pad + stream_buf_sz + 2) : NULL;
        if (ok && io_raw) {
            uint8_t *io = io_raw + hdr_pad;
            for (;;) {
                ssize_t r = read(pfd[0], io, stream_buf_sz);
                if (r < 0 && errno == EINTR) continue;
                if (r == 0) {
                    (void)net_write_all(fd, "0\r\n\r\n", 5);
                    break;
                }
                if (r < 0) { ok = false; break; }
                char chdr[24];
                int hn = snprintf(chdr, sizeof(chdr), "%zx\r\n", (size_t)r);
                if (hn <= 0 || (size_t)hn > hdr_pad) { ok = false; break; }
                memcpy(io - hn, chdr, (size_t)hn);
                io[r] = '\r';
                io[r + 1] = '\n';
                size_t total = (size_t)hn + (size_t)r + 2;
                if (net_write_all(fd, io - hn, total) != (ssize_t)total) { ok = false; break; }
            }
        }
        free(io_raw);
        close(pfd[0]);
        if (!ok) (void)kill(ff_pid, SIGKILL);
        int status = 0;
        (void)waitpid(ff_pid, &status, 0);
        video_worker_exit(fd);
    }

    g_video_remux_pid = pid;
    g_client_conn.handed_off = true;
}

static void handle_video_stop(int fd) {
    video_kill_pid(&g_video_remux_pid, 200);
    video_kill_pid(&g_video_sub_pid, 100);
    send_json(fd, 200, "OK", "{\"ok\":true}");
}

/* ---- Subtitles: Pure-C SRT->WebVTT + Incremental Embedded Streaming + Disk Cache ---- */

static uint64_t video_fnv1a64(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    return h;
}

static void video_sub_cache_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/video/sub-cache", g_data_root);
}

static void video_sub_cache_key(const char *norm, time_t mtime, int64_t size, int sidx, char out[24]) {
    char seed[900];
    snprintf(seed, sizeof(seed), "%.767s|%lld|%lld|%d", norm, (long long)mtime, (long long)size, sidx);
    snprintf(out, 24, "%016llx", (unsigned long long)video_fnv1a64(seed));
}

typedef struct {
    char   name[64];
    time_t mtime;
} vid_sc_ent_t;

static int cmp_vid_sc(const void *a, const void *b) {
    const vid_sc_ent_t *ea = (const vid_sc_ent_t *)a;
    const vid_sc_ent_t *eb = (const vid_sc_ent_t *)b;
    if (ea->mtime != eb->mtime) return (ea->mtime < eb->mtime) ? -1 : 1;
    return strcmp(ea->name, eb->name);
}

static void video_sub_cache_prune(const char *cdir) {
    DIR *d = opendir(cdir);
    if (!d) return;
    vid_sc_ent_t ents[256];
    size_t n = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 256) {
        if (de->d_name[0] == '.' || !strstr(de->d_name, ".vtt")) continue;
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", cdir, de->d_name) >= (int)sizeof(p)) continue;
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISREG(st.st_mode)) {
            snprintf(ents[n].name, sizeof(ents[n].name), "%.63s", de->d_name);
            ents[n].mtime = st.st_mtime;
            n++;
        }
    }
    closedir(d);
    if (n <= VID_SUB_CACHE_FILES) return;
    qsort(ents, n, sizeof(*ents), cmp_vid_sc);
    size_t to_del = n - VID_SUB_CACHE_FILES;
    for (size_t i = 0; i < to_del; i++) {
        char p[PATH_MAX];
        if (snprintf(p, sizeof(p), "%s/%s", cdir, ents[i].name) < (int)sizeof(p)) unlink(p);
    }
}

static void video_srt_to_vtt(const char *in, size_t in_len, char **out_buf, size_t *out_len) {
    size_t off = 0;
    if (in_len >= 3 && (unsigned char)in[0] == 0xEF && (unsigned char)in[1] == 0xBB && (unsigned char)in[2] == 0xBF) {
        off = 3;
    }
    size_t cap = in_len + 16;
    char *out = malloc(cap);
    if (!out) { *out_buf = NULL; *out_len = 0; return; }
    size_t w = 0;
    memcpy(out, "WEBVTT\n\n", 8);
    w = 8;

    size_t pos = off;
    while (pos < in_len) {
        size_t line_start = pos;
        while (pos < in_len && in[pos] != '\n') pos++;
        size_t line_end = pos;
        if (pos < in_len && in[pos] == '\n') pos++;
        while (line_end > line_start && in[line_end - 1] == '\r') line_end--;
        size_t ll = line_end - line_start;
        bool is_cue = (ll >= 17 && memmem(in + line_start, ll, "-->", 3) != NULL);
        for (size_t i = 0; i < ll && w + 2 < cap; i++) {
            char c = in[line_start + i];
            if (is_cue && c == ',') c = '.';
            out[w++] = c;
        }
        if (w + 1 < cap) out[w++] = '\n';
    }
    out[w] = '\0';
    *out_buf = out;
    *out_len = w;
}

static void handle_video_subtitle(int fd, const char *qs) {
    char ext_raw[800] = "";
    if (query_param(qs, "ext", ext_raw, sizeof(ext_raw)) && ext_raw[0]) {
        char full[PATH_MAX];
        struct stat st;
        if (!video_resolve_file(ext_raw, NULL, 0, full, sizeof(full), video_is_sub_ext, &st)) {
            send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"sub_not_found\"}");
            return;
        }
        if (st.st_size < 0 || st.st_size > VID_SUB_MAX_BYTES) {
            send_json(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"sub_too_large\"}");
            return;
        }
        const char *dot = strrchr(full, '.');
        if (dot && (strcasecmp(dot, ".ass") == 0 || strcasecmp(dot, ".ssa") == 0)) {
            const char *ff = video_ffmpeg_bin();
            if (!ff) {
                send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"ffmpeg_unavailable\"}");
                return;
            }
            char *vtt = malloc(VID_SUB_MAX_BYTES);
            if (!vtt) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
            char arg_in[PATH_MAX + 8];
            snprintf(arg_in, sizeof(arg_in), "file:%s", full);
            char *argv[] = {
                (char *)ff, "-hide_banner", "-loglevel", "error", "-nostdin",
                "-threads", "1", "-i", arg_in, "-c:s", "webvtt", "-f", "webvtt", "pipe:1", NULL
            };
            if (video_run_capture_bin(ff, argv, vtt, VID_SUB_MAX_BYTES, 10000, 10) == 0) {
                send_http(fd, 200, "OK", "text/vtt; charset=utf-8",
                          "Cache-Control: no-store\r\n", vtt, strlen(vtt));
            } else {
                send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"sub_convert_failed\"}");
            }
            free(vtt);
            return;
        }

        int sfd = open(full, O_RDONLY | O_NOFOLLOW);
        if (sfd < 0) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"open_failed\"}"); return; }
        size_t sz = (size_t)st.st_size;
        char *raw = malloc(sz + 1);
        if (!raw) { close(sfd); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
        size_t got = 0;
        while (got < sz) {
            ssize_t r = read(sfd, raw + got, sz - got);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += (size_t)r;
        }
        close(sfd);
        raw[got] = '\0';
        if (dot && strcasecmp(dot, ".vtt") == 0) {
            send_http(fd, 200, "OK", "text/vtt; charset=utf-8",
                      "Cache-Control: no-store\r\n", raw, got);
            free(raw);
            return;
        }
        char *vtt = NULL;
        size_t vlen = 0;
        video_srt_to_vtt(raw, got, &vtt, &vlen);
        free(raw);
        if (!vtt) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
        send_http(fd, 200, "OK", "text/vtt; charset=utf-8",
                  "Cache-Control: no-store\r\n", vtt, vlen);
        free(vtt);
        return;
    }

    /* Embedded subtitle track extraction (cached or incrementally streamed) */
    char raw[800] = "", norm[768] = "", full[PATH_MAX];
    struct stat st;
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    char s_buf[16] = "", t_buf[32] = "";
    if (!query_param(qs, "s", s_buf, sizeof(s_buf)) || !isdigit((unsigned char)s_buf[0])) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_stream_idx\"}");
        return;
    }
    int sidx = atoi(s_buf);
    if (sidx < 0 || sidx > 128) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_stream_idx\"}");
        return;
    }
    double seek_t = 0.0;
    if (query_param(qs, "t", t_buf, sizeof(t_buf))) seek_t = strtod(t_buf, NULL);
    if (seek_t < 0.0 || seek_t != seek_t) seek_t = 0.0;
    if (seek_t > 360000.0) seek_t = 360000.0;

    char cdir[560], ckey[24], cfile[620];
    video_sub_cache_dir(cdir, sizeof(cdir));
    video_sub_cache_key(norm, st.st_mtime, (int64_t)st.st_size, sidx, ckey);
    snprintf(cfile, sizeof(cfile), "%s/%s.vtt", cdir, ckey);

    struct stat cst;
    if (lstat(cfile, &cst) == 0 && S_ISREG(cst.st_mode) && cst.st_size > 0 && cst.st_size <= VID_SUB_MAX_BYTES) {
        int cfd = open(cfile, O_RDONLY | O_NOFOLLOW);
        if (cfd >= 0) {
            size_t sz = (size_t)cst.st_size;
            char *buf = malloc(sz);
            if (buf) {
                size_t got = 0;
                while (got < sz) {
                    ssize_t r = read(cfd, buf + got, sz - got);
                    if (r < 0 && errno == EINTR) continue;
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                close(cfd);
                send_http(fd, 200, "OK", "text/vtt; charset=utf-8",
                          "Cache-Control: private, max-age=300\r\n", buf, got);
                free(buf);
                return;
            }
            close(cfd);
        }
    }

    const char *ff = video_ffmpeg_bin();
    if (!ff) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"ffmpeg_unavailable\"}");
        return;
    }

    video_kill_pid(&g_video_sub_pid, 150);

    pid_t pid = fork();
    if (pid < 0) {
        send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 2\r\n", "Fork failed\n", 12);
        return;
    }
    if (pid == 0) {
        (void)setpgid(0, 0);
        close_worker_inherited_fds();
        struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        int pfd[2];
        if (pipe(pfd) != 0) _exit(1);
        char vid_arg[PATH_MAX + 8], smap[24], ss_str[32];
        snprintf(vid_arg, sizeof(vid_arg), "file:%s", full);
        snprintf(smap, sizeof(smap), "0:%d", sidx);
        snprintf(ss_str, sizeof(ss_str), "%.2f", seek_t);

        char *argv[32];
        int k = 0;
        argv[k++] = (char *)ff;
        argv[k++] = "-hide_banner";
        argv[k++] = "-loglevel"; argv[k++] = "error";
        argv[k++] = "-nostdin";
        argv[k++] = "-threads"; argv[k++] = "1";
        if (seek_t > 0.05) {
            argv[k++] = "-ss"; argv[k++] = ss_str;
            argv[k++] = "-copyts";
        }
        argv[k++] = "-i"; argv[k++] = vid_arg;
        argv[k++] = "-map"; argv[k++] = smap;
        argv[k++] = "-vn"; argv[k++] = "-an";
        argv[k++] = "-c:s"; argv[k++] = "webvtt";
        argv[k++] = "-f"; argv[k++] = "webvtt";
        argv[k++] = "-flush_packets"; argv[k++] = "1";
        argv[k++] = "pipe:1";
        argv[k] = NULL;

        pid_t ff_pid = fork();
        if (ff_pid == 0) {
            video_child_setup_oom_nice(10, true);
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            dup2(pfd[1], STDOUT_FILENO);
            close(pfd[0]);
            close(pfd[1]);
            close_extra_fds();
            execv(ff, argv);
            _exit(127);
        }
        close(pfd[1]);
        if (ff_pid < 0) { close(pfd[0]); video_worker_exit(fd); }

        const char *hdr =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/vtt; charset=utf-8\r\n"
            "Transfer-Encoding: chunked\r\n"
            "Cache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Connection: close\r\n\r\n";
        bool ok = (net_write_all(fd, hdr, strlen(hdr)) == (ssize_t)strlen(hdr));
        bool do_cache = (seek_t <= 0.05);
        char *cbuf = (ok && do_cache) ? malloc(VID_SUB_CACHE_MAX) : NULL;
        size_t clen = 0;
        bool cfull = false;
        char io[16384];
        bool eof_ok = false;

        if (ok) {
            for (;;) {
                ssize_t r = read(pfd[0], io, sizeof(io));
                if (r < 0 && errno == EINTR) continue;
                if (r == 0) {
                    eof_ok = true;
                    (void)net_write_all(fd, "0\r\n\r\n", 5);
                    break;
                }
                if (r < 0) { ok = false; break; }
                if (cbuf && !cfull) {
                    if (clen + (size_t)r <= VID_SUB_CACHE_MAX) {
                        memcpy(cbuf + clen, io, (size_t)r);
                        clen += (size_t)r;
                    } else {
                        cfull = true;
                    }
                }
                if (!video_write_chunk(fd, io, (size_t)r)) { ok = false; break; }
            }
        }
        close(pfd[0]);
        if (!ok) (void)kill(ff_pid, SIGKILL);
        int status = 0;
        (void)waitpid(ff_pid, &status, 0);
        if (cbuf && !cfull && eof_ok && clen > 6 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            mkdir_p_simple(cdir, 0700);
            char tmp[660];
            snprintf(tmp, sizeof(tmp), "%s.tmp.%d", cfile, (int)getpid());
            int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
            if (wfd >= 0) {
                size_t wr = 0;
                while (wr < clen) {
                    ssize_t w = write(wfd, cbuf + wr, clen - wr);
                    if (w < 0 && errno == EINTR) continue;
                    if (w <= 0) break;
                    wr += (size_t)w;
                }
                close(wfd);
                if (wr == clen && rename(tmp, cfile) == 0) {
                    chmod(cfile, 0600);
                    video_sub_cache_prune(cdir);
                } else {
                    unlink(tmp);
                }
            }
        }
        free(cbuf);
        video_worker_exit(fd);
    }

    g_video_sub_pid = pid;
    g_client_conn.handed_off = true;
}

/* ---- M3U External Player Playlist ---- */

static void handle_video_playlist_m3u(int fd, const char *qs, const char *hdrs) {
    char raw[800] = "", norm[768] = "", full[PATH_MAX];
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, NULL)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    char tok[64] = "";
    (void)query_param(qs, "tok", tok, sizeof(tok));
    char host[256] = "korraos.local";
    (void)extract_header_val(hdrs, "Host", host, sizeof(host));
    for (char *p = host; *p; p++) {
        if (*p == '\r' || *p == '\n') *p = '\0';
    }
    const char *scheme = (g_client_conn.is_tls || g_client_conn.is_tunnel) ? "https" : "http";
    char enc[2400];
    url_encode_str(norm, enc, sizeof(enc));

    char base_clean[128];
    const char *bn = video_basename(norm);
    size_t bw = 0;
    for (size_t i = 0; bn[i] && bw + 1 < sizeof(base_clean); i++) {
        unsigned char c = (unsigned char)bn[i];
        if (c == '\r' || c == '\n' || c == '"' || c == '\\' || c == '/') continue;
        base_clean[bw++] = (char)c;
    }
    base_clean[bw] = '\0';
    if (!base_clean[0]) strcpy(base_clean, "video");

    char body[3400];
    int blen;
    if (tok[0]) {
        blen = snprintf(body, sizeof(body),
                        "#EXTM3U\n#EXTINF:-1,%s\n%s://%s/api/video/direct?path=%s&tok=%s\n",
                        base_clean, scheme, host, enc, tok);
    } else {
        blen = snprintf(body, sizeof(body),
                        "#EXTM3U\n#EXTINF:-1,%s\n%s://%s/api/video/direct?path=%s\n",
                        base_clean, scheme, host, enc);
    }
    if (blen <= 0 || (size_t)blen >= sizeof(body)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"format_error\"}");
        return;
    }
    char extra[256];
    snprintf(extra, sizeof(extra),
             "Content-Disposition: attachment; filename=\"%.100s.m3u\"\r\n"
             "Cache-Control: no-store\r\n",
             base_clean);
    send_http(fd, 200, "OK", "audio/x-mpegurl; charset=utf-8", extra, body, (size_t)blen);
}

#include "korra_video_subs.inc"
#include "korra_video_sync.inc"

/* ---- Router Dispatch ---- */

static bool video_rel_matches(const char *entry_rel, const char *target_rel, bool is_dir) {
    if (!entry_rel || !target_rel || !target_rel[0]) return false;
    if (strcmp(entry_rel, target_rel) == 0) return true;
    if (!is_dir) return false;
    size_t tl = strlen(target_rel);
    return strncmp(entry_rel, target_rel, tl) == 0 && entry_rel[tl] == '/';
}

static void video_probe_cache_purge(const char *norm, bool is_dir) {
    if (!g_video_probe_cache) return;
    for (int i = 0; i < VID_PROBE_CACHE_MAX; i++) {
        if (!g_video_probe_cache[i].rel[0]) continue;
        if (video_rel_matches(g_video_probe_cache[i].rel, norm, is_dir)) {
            free(g_video_probe_cache[i].json);
            memset(&g_video_probe_cache[i], 0, sizeof(g_video_probe_cache[i]));
        }
    }
}

static void video_tokens_purge(const char *norm, bool is_dir) {
    for (int i = 0; i < VID_TOKEN_SLOTS; i++) {
        if (!g_video_tokens[i].token[0]) continue;
        if (video_rel_matches(g_video_tokens[i].rel, norm, is_dir)) {
            secure_zero(&g_video_tokens[i], sizeof(g_video_tokens[i]));
        }
    }
}

static void video_state_purge(const char *norm, bool is_dir) {
    vid_prog_t *arr = malloc(VID_MAX_STATE * sizeof(*arr));
    if (!arr) return;
    size_t cnt = vid_state_load(arr, VID_MAX_STATE);
    size_t w = 0;
    bool changed = false;
    for (size_t i = 0; i < cnt; i++) {
        if (strncmp(arr[i].path, "Videos/", 7) == 0 &&
            video_rel_matches(arr[i].path + 7, norm, is_dir)) {
            changed = true;
            continue;
        }
        if (w != i) arr[w] = arr[i];
        w++;
    }
    if (changed) (void)vid_state_save(arr, w);
    free(arr);
}

static void handle_video_delete(int fd, const char *body) {
    char raw_p[800] = "", norm[768] = "", kind[16] = "";
    if (!json_get_str(body, "path", raw_p, sizeof(raw_p)) ||
        !video_norm_rel(raw_p, norm, sizeof(norm), false)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    (void)json_get_str(body, "kind", kind, sizeof(kind));

    char vroot[600], vroot_real[PATH_MAX], raw_full[PATH_MAX], full[PATH_MAX];
    video_get_root(vroot, sizeof(vroot));
    if (!realpath(vroot, vroot_real)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    int rn = snprintf(raw_full, sizeof(raw_full), "%s/%s", vroot, norm);
    if (rn <= 0 || (size_t)rn >= sizeof(raw_full)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }
    struct stat lst;
    if (lstat(raw_full, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"symlink_forbidden\"}");
        return;
    }
    if (!resolve_jailed_path(vroot, norm, full, sizeof(full), false) ||
        strcmp(full, vroot_real) == 0) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_path\"}");
        return;
    }

    bool is_dir = S_ISDIR(lst.st_mode);
    bool is_reg = S_ISREG(lst.st_mode);
    if (strcmp(kind, "folder") == 0 && !is_dir) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_directory\"}");
        return;
    }
    if (strcmp(kind, "file") == 0 && !is_reg) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_file\"}");
        return;
    }
    if (is_reg && !video_is_video_ext(full)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_video\"}");
        return;
    }
    if (!is_dir && !is_reg) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"unsupported_type\"}");
        return;
    }

    if (g_video_remux_pid > 0 || g_video_sub_pid > 0 || g_video_sync_pid > 0)
        video_kill_all();

    char tid[40] = "", terr[64] = "";
    bool trashed = false;
    if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
        trashed = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        int rc = is_dir ? remove_tree_jailed(full, 0) : unlink(full);
        if (rc != 0) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
    } else {
        send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
        return;
    }

    video_probe_cache_purge(norm, is_dir);
    video_tokens_purge(norm, is_dir);
    video_state_purge(norm, is_dir);

    char out[160];
    if (trashed)
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted_kind\":\"%s\",\"trashed\":true,\"id\":\"%s\"}",
                 is_dir ? "folder" : "file", tid);
    else
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted_kind\":\"%s\",\"trashed\":false}",
                 is_dir ? "folder" : "file");
    send_json(fd, 200, "OK", out);
}

static bool video_dispatch(int cfd, const char *method, const char *target,
                           const char *qs, const char *hdrs, const char *body) {
    if (strncmp(target, "/api/video/", 11) != 0) return false;
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/list") == 0) {
        handle_video_list(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/delete") == 0) {
        handle_video_delete(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/poster") == 0) {
        handle_video_poster(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/probe") == 0) {
        handle_video_probe(cfd, qs);
    } else if ((strcmp(method, "GET") == 0 || strcmp(method, "HEAD") == 0) && strcmp(target, "/api/video/direct") == 0) {
        handle_video_direct(cfd, method, qs, hdrs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/stream") == 0) {
        handle_video_stream(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/stop") == 0) {
        handle_video_stop(cfd);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/subtitle") == 0) {
        handle_video_subtitle(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/state") == 0) {
        handle_video_state_post(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/sub-style") == 0) {
        handle_video_sub_style_post(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/subs-cfg") == 0) {
        handle_video_subs_cfg_get(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/subs-cfg") == 0) {
        handle_video_subs_cfg_post(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/subs-search") == 0) {
        handle_video_subs_search(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/subs-download") == 0) {
        handle_video_subs_download(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/sub-autosync") == 0) {
        handle_video_sub_autosync(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/sub-apply-sync") == 0) {
        handle_video_sub_apply_sync(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/audio-clip") == 0) {
        handle_video_audio_clip(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/asr-status") == 0) {
        handle_video_asr_status(cfd);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/asr-download") == 0) {
        handle_video_asr_download(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/asr-asset") == 0) {
        handle_video_asr_asset(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/video/token") == 0) {
        handle_video_token(cfd, body);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/video/playlist.m3u") == 0) {
        handle_video_playlist_m3u(cfd, qs, hdrs);
    } else {
        send_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_video_endpoint\"}");
    }
    return true;
}

#endif /* KORRA_VIDEO_INC */
