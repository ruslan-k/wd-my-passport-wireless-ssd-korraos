/* Multi-point automatic subtitle synchronization (Native C VAD + FFT on WD,
 * 0 extra models, ~4-6 MiB RAM, language-agnostic) + WAV clip extraction &
 * on-demand SSD cache for optional browser-side TinyASR WASM word alignment. */
#ifndef KORRA_VIDEO_SYNC_INC
#define KORRA_VIDEO_SYNC_INC

#include <math.h>

#define VSYNC_SR          8000
#define VSYNC_HOP         160        /* 20 ms => 50 Hz envelope */
#define VSYNC_ENV_HZ      50
#define VSYNC_FFT_N       16384      /* 327.68 s at 50 Hz */
#define VSYNC_MAX_CUES    8192
#define VSYNC_MAX_ANCHORS 5
#define VSYNC_NUM_SCALES  7
#define VSYNC_ASR_STATUS  "/run/korra-asr-dl.status"

static const double VSYNC_SCALES[VSYNC_NUM_SCALES] = {
    1.0,
    25.0 / 23.976023976023978,
    23.976023976023978 / 25.0,
    25.0 / 24.0,
    24.0 / 25.0,
    24.0 / 23.976023976023978,
    23.976023976023978 / 24.0,
};

typedef struct {
    double s;
    double e;
} vsync_cue_t;

typedef struct {
    double t;
    double lag;
    double z;
} vsync_anchor_t;

static pid_t g_asr_dl_pid = -1;

/* ---- Iterative Radix-2 Cooley-Tukey FFT ---- */

static void vsync_fft(float *re, float *im, int n, bool inv) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float tr = re[i]; re[i] = re[j]; re[j] = tr;
            float ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    const double sgn = inv ? 1.0 : -1.0;
    for (int len = 2; len <= n; len <<= 1) {
        double ang = sgn * 2.0 * 3.14159265358979323846 / (double)len;
        float wlr = (float)cos(ang);
        float wli = (float)sin(ang);
        for (int i = 0; i < n; i += len) {
            float wr = 1.0f, wi = 0.0f;
            int half = len >> 1;
            for (int k = 0; k < half; k++) {
                int u = i + k, v = u + half;
                float vr = re[v] * wr - im[v] * wi;
                float vi = re[v] * wi + im[v] * wr;
                re[v] = re[u] - vr;
                im[v] = im[u] - vi;
                re[u] += vr;
                im[u] += vi;
                float nwr = wr * wlr - wi * wli;
                wi = wr * wli + wi * wlr;
                wr = nwr;
            }
        }
    }
    if (inv) {
        float sc = 1.0f / (float)n;
        for (int i = 0; i < n; i++) { re[i] *= sc; im[i] *= sc; }
    }
}

/* ---- SRT / VTT Parsing & Timestamp Rewrite ---- */

static double vsync_parse_ts(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    int a = 0, b = 0, c = 0, ms = 0;
    const char *p = s;
    while (isdigit((unsigned char)*p)) { a = a * 10 + (*p - '0'); p++; }
    if (*p != ':') return -1.0;
    p++;
    while (isdigit((unsigned char)*p)) { b = b * 10 + (*p - '0'); p++; }
    if (*p == ':') {
        p++;
        while (isdigit((unsigned char)*p)) { c = c * 10 + (*p - '0'); p++; }
    } else {
        c = b; b = a; a = 0;
    }
    if (*p == '.' || *p == ',') {
        p++;
        int mult = 100;
        while (isdigit((unsigned char)*p) && mult > 0) { ms += (*p - '0') * mult; mult /= 10; p++; }
    }
    return (double)(a * 3600 + b * 60 + c) + (double)ms / 1000.0;
}

static bool vsync_cue_has_speech(const char *p) {
    int paren = 0, brack = 0, brace = 0, angle = 0;
    const unsigned char *u = (const unsigned char *)p;
    while (*u) {
        /* Stop at blank line */
        if (*u == '\n') {
            const unsigned char *n = u + 1;
            while (*n == '\r' || *n == ' ' || *n == '\t') n++;
            if (*n == '\n' || *n == '\0') break;
            u++;
            continue;
        }
        if (*u == '(') { paren++; u++; continue; }
        if (*u == ')') { if (paren > 0) paren--; u++; continue; }
        if (*u == '[') { brack++; u++; continue; }
        if (*u == ']') { if (brack > 0) brack--; u++; continue; }
        if (*u == '{') { brace++; u++; continue; }
        if (*u == '}') { if (brace > 0) brace--; u++; continue; }
        if (*u == '<') { angle++; u++; continue; }
        if (*u == '>') { if (angle > 0) angle--; u++; continue; }
        if (paren || brack || brace || angle) { u++; continue; }
        /* Skip musical notes (U+266A/266B), general/math punctuation (U+2000..206F), guillemets */
        if (u[0] == 0xE2 && (u[1] == 0x99 || u[1] == 0x80 || u[1] == 0x81) && u[2]) { u += 3; continue; }
        if (u[0] == 0xC2 && (u[1] == 0xAB || u[1] == 0xBB)) { u += 2; continue; }
        if (isalnum(*u) || *u >= 0xC0) return true;
        u++;
    }
    return false;
}

static size_t vsync_parse_cues_ex(const char *txt, vsync_cue_t *out, size_t max_n, bool skip_sdh) {
    if (!txt || !out || !max_n) return 0;
    size_t cnt = 0;
    const char *p = txt;
    while (*p && cnt < max_n) {
        const char *eol = strchr(p, '\n');
        size_t ll = eol ? (size_t)(eol - p) : strlen(p);
        if (ll < 260) {
            char line[264];
            memcpy(line, p, ll);
            line[ll] = '\0';
            char *arr = strstr(line, "-->");
            if (arr) {
                double s = vsync_parse_ts(line);
                double e = vsync_parse_ts(arr + 3);
                if (s >= 0.0 && e > s) {
                    const char *body_p = eol ? eol + 1 : "";
                    if (!skip_sdh || vsync_cue_has_speech(body_p)) {
                        out[cnt].s = s;
                        out[cnt].e = e;
                        cnt++;
                    }
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return cnt;
}

static char *vsync_load_sub_text(const char *vid_full, const char *ext_raw, int stream_idx, size_t *out_len) {
    if (out_len) *out_len = 0;
    const size_t max_sz = 2u * 1024u * 1024u;
    if (ext_raw && ext_raw[0]) {
        char sub_full[PATH_MAX];
        if (!video_resolve_file(ext_raw, NULL, 0, sub_full, sizeof(sub_full), video_is_sub_ext, NULL))
            return NULL;
        int fd = open(sub_full, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) return NULL;
        char *buf = malloc(max_sz + 1);
        if (!buf) { close(fd); return NULL; }
        size_t got = 0;
        while (got < max_sz) {
            ssize_t r = read(fd, buf + got, max_sz - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        close(fd);
        buf[got] = '\0';
        if (out_len) *out_len = got;
        return buf;
    }
    if (stream_idx < 0 || !vid_full) return NULL;
    const char *ff = video_ffmpeg_bin();
    if (!ff) return NULL;
    char file_arg[PATH_MAX + 8], smap[24];
    snprintf(file_arg, sizeof(file_arg), "file:%s", vid_full);
    snprintf(smap, sizeof(smap), "0:%d", stream_idx);
    char *argv[] = {
        (char *)ff, "-hide_banner", "-loglevel", "error", "-nostdin",
        "-i", file_arg, "-map", smap, "-f", "webvtt", "pipe:1", NULL
    };
    char *buf = malloc(max_sz + 1);
    if (!buf) return NULL;
    buf[0] = '\0';
    if (video_run_capture_bin(ff, argv, buf, max_sz, 20000, 10) != 0 || !buf[0]) {
        free(buf);
        return NULL;
    }
    if (out_len) *out_len = strlen(buf);
    return buf;
}

static void vsync_fmt_srt_ts(double sec, char out[24]) {
    if (sec < 0.0) sec = 0.0;
    if (sec > 359999.0) sec = 359999.0;
    unsigned long long ms = (unsigned long long)(sec * 1000.0 + 0.5);
    unsigned h = (unsigned)((ms / 3600000ULL) % 100ULL); ms %= 3600000ULL;
    unsigned m = (unsigned)(ms / 60000ULL);              ms %= 60000ULL;
    unsigned s = (unsigned)(ms / 1000ULL);               ms %= 1000ULL;
    snprintf(out, 24, "%02u:%02u:%02u,%03u", h, m, s, (unsigned)ms);
}

static bool vsync_rewrite_to_srt(const char *src, double offset_s, double scale, char **out_buf, size_t *out_len) {
    char *out = NULL;
    size_t olen = 0, ocap = 0;
    const char *p = src;
    if (strncmp(p, "\xEF\xBB\xBF", 3) == 0) p += 3;
    if (strncmp(p, "WEBVTT", 6) == 0) {
        const char *nl = strstr(p, "\n\n");
        if (nl) p = nl + 2;
        else { const char *nl1 = strchr(p, '\n'); if (nl1) p = nl1 + 1; }
    }
    int cue_no = 0;
    while (*p) {
        /* Skip blank lines & numeric index */
        while (*p == '\r' || *p == '\n' || *p == ' ') p++;
        if (!*p) break;
        const char *eol = strchr(p, '\n');
        size_t ll = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        size_t cl = ll < sizeof(line) - 1 ? ll : sizeof(line) - 1;
        memcpy(line, p, cl); line[cl] = '\0';
        char *arr = strstr(line, "-->");
        if (!arr) {
            if (!eol) break;
            p = eol + 1;
            continue;
        }
        double s = vsync_parse_ts(line);
        double e = vsync_parse_ts(arr + 3);
        if (s < 0.0 || e <= s) {
            if (!eol) break;
            p = eol + 1;
            continue;
        }
        double ns = s * scale + offset_s;
        double ne = e * scale + offset_s;
        if (ns < 0.0) ns = 0.0;
        if (ne <= ns) ne = ns + 0.2;
        char t1[24], t2[24], hdr[80];
        vsync_fmt_srt_ts(ns, t1);
        vsync_fmt_srt_ts(ne, t2);
        int had_prev = cue_no;
        cue_no++;
        int hn = snprintf(hdr, sizeof(hdr), "%s%d\n%s --> %s\n", had_prev ? "\n" : "", cue_no, t1, t2);
        (void)sb_append(&out, &olen, &ocap, hdr, (size_t)hn);
        p = eol ? eol + 1 : p + ll;
        while (*p) {
            const char *te = strchr(p, '\n');
            size_t tl = te ? (size_t)(te - p) : strlen(p);
            while (tl > 0 && p[tl - 1] == '\r') tl--;
            if (tl == 0) { if (te) p = te + 1; else p += tl; break; }
            (void)sb_append(&out, &olen, &ocap, p, tl);
            (void)sb_append(&out, &olen, &ocap, "\n", 1);
            if (!te) { p += tl; break; }
            p = te + 1;
        }
    }
    if (!out || cue_no == 0) { free(out); return false; }
    *out_buf = out;
    *out_len = olen;
    return true;
}

/* ---- Streaming Dialogue-Isolated VAD Extraction (8 kHz -> 50 Hz, < 4 MiB RAM) ---- */

static int vsync_cmp_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static int vsync_probe_audio_channels(const char *vid_full, int a_idx) {
    const char *ffp = video_ffprobe_bin();
    if (!ffp || !vid_full) return 0;
    char sel[24], fa[PATH_MAX + 8], out[64] = "";
    snprintf(sel, sizeof(sel), "a:%d", a_idx < 0 ? 0 : a_idx);
    snprintf(fa, sizeof(fa), "file:%s", vid_full);
    char *argv[] = {
        (char *)ffp, "-v", "error", "-select_streams", sel,
        "-show_entries", "stream=channels", "-of", "csv=p=0", fa, NULL
    };
    if (video_run_capture_bin(ffp, argv, out, sizeof(out), 5000, 10) != 0) return 0;
    int ch = atoi(out);
    return (ch > 0 && ch <= 32) ? ch : 0;
}

static size_t vsync_extract_vad(const char *vid_full, double start_s, double dur_s,
                                int a_idx, int audio_ch, float *vad_out, size_t max_bins) {
    const char *ff = video_ffmpeg_bin();
    if (!ff || dur_s <= 1.0) return 0;
    int ch = (audio_ch >= 5) ? 6 : (audio_ch == 2 ? 2 : 1);
    int pfd[2];
    if (pipe(pfd) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return 0; }
    if (pid == 0) {
        (void)setpgid(0, 0);
        video_child_setup_oom_nice(10, true);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, STDIN_FILENO); dup2(dn, STDERR_FILENO); if (dn > 2) close(dn); }
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]); close(pfd[1]);
        char ss[32], ds[32], fa[PATH_MAX + 8], amap[24], chs[8];
        snprintf(ss, sizeof(ss), "%.2f", start_s < 0.0 ? 0.0 : start_s);
        snprintf(ds, sizeof(ds), "%.2f", dur_s);
        snprintf(fa, sizeof(fa), "file:%s", vid_full);
        snprintf(amap, sizeof(amap), "0:a:%d?", a_idx < 0 ? 0 : a_idx);
        snprintf(chs, sizeof(chs), "%d", ch);
        execl(ff, ff, "-hide_banner", "-loglevel", "error", "-nostdin", "-threads", "1",
              "-ss", ss, "-t", ds, "-i", fa, "-map", amap, "-vn", "-sn",
              "-ar", "8000", "-ac", chs, "-f", "s16le", "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);

    float *fc_e  = calloc(max_bins, sizeof(float));
    float *lr_e  = calloc(max_bins, sizeof(float));
    float *mid_e = (ch == 6) ? calloc(max_bins, sizeof(float)) : NULL;
    if (!fc_e || !lr_e || (ch == 6 && !mid_e)) {
        free(fc_e); free(lr_e); free(mid_e);
        close(pfd[0]); (void)kill(-pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 0;
    }

    const size_t frame_bytes = (size_t)ch * 2u;
    uint8_t raw_buf[4096];
    size_t rem_n = 0, bin = 0, in_bin = 0;
    /* 1-pole high-pass ~300 Hz @ 8 kHz (already < 4 kHz by Nyquist) */
    float px = 0.0f, py = 0.0f, mpx = 0.0f, mpy = 0.0f;
    float sfc = 0.0f, slr = 0.0f, smid = 0.0f;
    time_t t0 = time(NULL);

    for (;;) {
        if (time(NULL) - t0 > 35) break;
        ssize_t nr = read(pfd[0], raw_buf + rem_n, sizeof(raw_buf) - rem_n);
        if (nr <= 0) break;
        size_t total_b = rem_n + (size_t)nr;
        size_t nf = total_b / frame_bytes;
        size_t used_b = nf * frame_bytes;
        for (size_t fi = 0; fi < nf && bin < max_bins; fi++) {
            int16_t s[6];
            memcpy(s, raw_buf + fi * frame_bytes, frame_bytes);
            if (ch == 6) {
                float fl = (float)s[0] * (1.0f / 32768.0f);
                float fr = (float)s[1] * (1.0f / 32768.0f);
                float fc = (float)s[2] * (1.0f / 32768.0f);
                float sl = (float)s[4] * (1.0f / 32768.0f);
                float sr = (float)s[5] * (1.0f / 32768.0f);
                float y = 0.8f * (py + fc - px);
                px = fc; py = y;
                sfc += y * y;
                slr += 0.25f * (fl * fl + fr * fr + sl * sl + sr * sr);
                float md = 0.5f * (fl + fr);
                float ym = 0.8f * (mpy + md - mpx);
                mpx = md; mpy = ym;
                smid += ym * ym;
            } else if (ch == 2) {
                float fl = (float)s[0] * (1.0f / 32768.0f);
                float fr = (float)s[1] * (1.0f / 32768.0f);
                float md = 0.5f * (fl + fr);
                float sd = 0.5f * (fl - fr);
                float y = 0.8f * (py + md - px);
                px = md; py = y;
                sfc += y * y;
                slr += sd * sd;
            } else {
                float x = (float)s[0] * (1.0f / 32768.0f);
                float y = 0.8f * (py + x - px);
                px = x; py = y;
                sfc += y * y;
            }
            if (++in_bin == VSYNC_HOP) {
                const float inv_hop = 1.0f / (float)VSYNC_HOP;
                fc_e[bin] = sqrtf(sfc * inv_hop);
                lr_e[bin] = sqrtf(slr * inv_hop);
                if (mid_e) mid_e[bin] = sqrtf(smid * inv_hop);
                bin++;
                in_bin = 0; sfc = 0.0f; slr = 0.0f; smid = 0.0f;
            }
        }
        rem_n = total_b - used_b;
        if (rem_n > 0) memmove(raw_buf, raw_buf + used_b, rem_n);
        if (bin >= max_bins) break;
    }
    close(pfd[0]);
    (void)kill(-pid, SIGKILL);
    (void)waitpid(pid, NULL, 0);

    if (bin < 50) { free(fc_e); free(lr_e); free(mid_e); return 0; }

    float *iso     = malloc(bin * sizeof(float));
    float *voice_e = malloc(bin * sizeof(float));
    float *sorted  = malloc(bin * sizeof(float));
    if (!iso || !voice_e || !sorted) {
        free(iso); free(voice_e); free(sorted);
        free(fc_e); free(lr_e); free(mid_e);
        return 0;
    }

    bool fc_silent = false;
    if (ch == 6 && mid_e) {
        memcpy(sorted, fc_e, bin * sizeof(float));
        qsort(sorted, bin, sizeof(float), vsync_cmp_float);
        float p85_fc = sorted[(bin * 85) / 100];
        memcpy(sorted, lr_e, bin * sizeof(float));
        qsort(sorted, bin, sizeof(float), vsync_cmp_float);
        float p85_lr = sorted[(bin * 85) / 100];
        fc_silent = (p85_fc < 0.003f && p85_lr > 0.01f);
    }

    for (size_t i = 0; i < bin; i++) {
        if (ch == 6 && mid_e && fc_silent) {
            voice_e[i] = mid_e[i];
            iso[i] = log1pf(mid_e[i] * 80.0f);
        } else if (ch == 6) {
            float dom = fc_e[i] / (fc_e[i] + lr_e[i] + 0.002f);
            voice_e[i] = fc_e[i];
            iso[i] = log1pf(fc_e[i] * 80.0f) * dom * dom;
        } else if (ch == 2) {
            float dom = fc_e[i] / (fc_e[i] + 0.7f * lr_e[i] + 0.002f);
            voice_e[i] = fc_e[i];
            iso[i] = log1pf(fc_e[i] * 80.0f) * dom;
        } else {
            voice_e[i] = fc_e[i];
            iso[i] = log1pf(fc_e[i] * 80.0f);
        }
    }
    free(fc_e); free(lr_e); free(mid_e);

    memcpy(sorted, iso, bin * sizeof(float));
    qsort(sorted, bin, sizeof(float), vsync_cmp_float);
    float p25 = sorted[(bin * 25) / 100];
    float p_hi = sorted[(bin * 85) / 100];
    if (p_hi <= p25 + 0.05f) p_hi = sorted[(bin * 95) / 100];
    free(sorted);
    float thr = p25 + (p_hi - p25) * 0.25f;

    /* Binary speech decision + 140 ms hangover smoothing (7 bins @ 50 Hz) */
    int hang = 0;
    for (size_t i = 0; i < bin; i++) {
        bool sp = (voice_e[i] >= 0.0015f && iso[i] > thr);
        if (sp) { hang = 7; vad_out[i] = 1.0f; }
        else if (hang > 0) { hang--; vad_out[i] = 0.6f; }
        else vad_out[i] = 0.0f;
    }
    free(iso);
    free(voice_e);
    return bin;
}

static int vsync_cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static bool vsync_correlate_linear(const float *fa_re, const float *fa_im, size_t n_vad,
                                   const vsync_cue_t *cues, size_t n_cues,
                                   double ws, double s_cand, int L_bins,
                                   float *re_s, float *im_s,
                                   float *z_out, int *best_k_out, double *best_z_out) {
    if (n_vad < 100 || L_bins < 1) return false;
    size_t n_sub = n_vad + 2u * (size_t)L_bins;
    if (n_sub >= (size_t)VSYNC_FFT_N) return false;
    double sub_t0 = ws - (double)L_bins / (double)VSYNC_ENV_HZ;

    memset(re_s, 0, VSYNC_FFT_N * sizeof(float));
    memset(im_s, 0, VSYNC_FFT_N * sizeof(float));

    size_t s_on = 0;
    double win_end_s = (double)n_sub / (double)VSYNC_ENV_HZ;
    for (size_t c = 0; c < n_cues; c++) {
        double cs = cues[c].s * s_cand - sub_t0;
        double ce = cues[c].e * s_cand - sub_t0;
        if (ce < 0.0 || cs >= win_end_s) continue;
        int i0 = (int)(cs * VSYNC_ENV_HZ);
        int i1 = (int)(ce * VSYNC_ENV_HZ);
        if (i0 < 0) i0 = 0;
        if (i1 > (int)n_sub) i1 = (int)n_sub;
        for (int i = i0; i < i1; i++) {
            if (re_s[i] == 0.0f) { re_s[i] = 1.0f; s_on++; }
        }
    }
    if (s_on < 20) return false;
    float mean_s = (float)((double)s_on / (double)n_sub);
    for (size_t i = 0; i < n_sub; i++) re_s[i] -= mean_s;

    vsync_fft(re_s, im_s, VSYNC_FFT_N, false);
    for (int i = 0; i < VSYNC_FFT_N; i++) {
        float sr = re_s[i], si = im_s[i], ar = fa_re[i], ai = fa_im[i];
        /* S * conj(A) -> R[k] = sum_m s[m+k]*a[m]; lag = (L_bins - k)/50.0 */
        re_s[i] = sr * ar + si * ai;
        im_s[i] = si * ar - sr * ai;
    }
    vsync_fft(re_s, im_s, VSYNC_FFT_N, true);

    int n_lags = 2 * L_bins + 1;
    double sum = 0.0, sum2 = 0.0, best = -1e30;
    int best_k = L_bins;
    for (int k = 0; k < n_lags; k++) {
        double v = re_s[k];
        sum += v;
        sum2 += v * v;
        if (v > best) { best = v; best_k = k; }
    }
    double mu = sum / (double)n_lags;
    double var = sum2 / (double)n_lags - mu * mu;
    double sd = var > 1e-9 ? sqrt(var) : 1.0;
    if (z_out) {
        for (int k = 0; k < n_lags; k++) z_out[k] = (float)((re_s[k] - mu) / sd);
    }
    if (best_k_out) *best_k_out = best_k;
    if (best_z_out) *best_z_out = (best - mu) / sd;
    return true;
}

static double vsync_snap_scale(double scale) {
    for (int k = 1; k < VSYNC_NUM_SCALES; k++) {
        if (fabs(scale - VSYNC_SCALES[k]) < 0.0004) return VSYNC_SCALES[k];
    }
    return scale;
}

static void handle_video_sub_autosync(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    char raw_path[800] = "", norm[768] = "", full[PATH_MAX], ext_sub[800] = "";
    struct stat st;
    if (!json_get_str(body, "path", raw_path, sizeof(raw_path)) ||
        !video_resolve_file(raw_path, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, &st)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    long s_idx = -1, a_idx = 0, a_ch = 0;
    (void)json_get_str(body, "ext_sub", ext_sub, sizeof(ext_sub));
    (void)json_get_int(body, "stream_idx", &s_idx);
    (void)json_get_int(body, "audio_idx", &a_idx);
    (void)json_get_int(body, "audio_ch", &a_ch);

    double dur_in = 0.0;
    const char *de = NULL, *dv = vj_obj_get(body, body + strlen(body), "duration", &de);
    if (dv) dur_in = strtod(dv, NULL);

    /* Cancel any previous autosync and run extraction + FFT off the main loop */
    video_kill_pid(&g_video_sync_pid, 200);
    pid_t pid = fork();
    if (pid < 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"fork_failed\"}");
        return;
    }
    if (pid > 0) {
        g_video_sync_pid = pid;
        g_client_conn.handed_off = true;
        return;
    }
    (void)setpgid(0, 0);
    close_worker_inherited_fds();
    g_client_conn.allow_keep_alive = false;

    size_t slen = 0;
    char *stxt = vsync_load_sub_text(full, ext_sub, (int)s_idx, &slen);
    if (!stxt) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"subtitle_not_found\"}");
        video_worker_exit(fd);
    }
    vsync_cue_t *cues = malloc(VSYNC_MAX_CUES * sizeof(vsync_cue_t));
    if (!cues) {
        free(stxt);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        video_worker_exit(fd);
    }
    size_t raw_cues = vsync_parse_cues_ex(stxt, cues, VSYNC_MAX_CUES, false);
    size_t n_cues = vsync_parse_cues_ex(stxt, cues, VSYNC_MAX_CUES, true);
    if (n_cues < 2 || n_cues < raw_cues / 5) {
        n_cues = vsync_parse_cues_ex(stxt, cues, VSYNC_MAX_CUES, false);
    }
    free(stxt);
    if (n_cues < 2) {
        free(cues);
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"too_few_cues\"}");
        video_worker_exit(fd);
    }

    double sub_end = cues[n_cues - 1].e;
    double dur = sub_end + 10.0;
    if (dur_in > 20.0) dur = dur_in;
    if (a_ch <= 0) a_ch = vsync_probe_audio_channels(full, (int)a_idx);

    /* Select anchor windows (60s each @ 50 Hz -> fast extraction + wide ±120s linear FFT lag) */
    int n_win = dur < 180.0 ? 1 : (dur < 480.0 ? 3 : VSYNC_MAX_ANCHORS);
    double win_dur = dur < 180.0 ? (dur > 120.0 ? 120.0 : dur) : 60.0;
    double max_lag = dur < 180.0 ? (dur * 0.45 < 60.0 ? dur * 0.45 : 60.0)
                                 : (dur < 480.0 ? 90.0 : 120.0);
    static const double fracs5[5] = { 0.12, 0.30, 0.50, 0.70, 0.86 };
    static const double fracs3[3] = { 0.18, 0.50, 0.82 };

    float *vad = calloc(VSYNC_FFT_N, sizeof(float));
    float *fa_re[VSYNC_MAX_ANCHORS] = {0};
    float *fa_im[VSYNC_MAX_ANCHORS] = {0};
    size_t vad_bins[VSYNC_MAX_ANCHORS] = {0};
    double ws_arr[VSYNC_MAX_ANCHORS] = {0};
    double t_anc[VSYNC_MAX_ANCHORS] = {0};
    int n_valid = 0;
    size_t max_vad_bins = 0;

    if (!vad) {
        free(cues);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        video_worker_exit(fd);
    }

    for (int w = 0; w < n_win; w++) {
        double center = (n_win == 1) ? (dur * 0.5)
                      : (n_win == 3) ? (dur * fracs3[w])
                      : (dur * fracs5[w]);
        double ws = center - win_dur * 0.5;
        if (ws < 0.0) ws = 0.0;
        double wd = win_dur;
        if (ws + wd > dur) wd = dur - ws;
        if (wd < 10.0) continue;
        size_t max_b = (size_t)(wd * VSYNC_ENV_HZ) + 1;
        if (max_b > VSYNC_FFT_N - 4) max_b = VSYNC_FFT_N - 4;
        size_t bins = vsync_extract_vad(full, ws, wd, (int)a_idx, (int)a_ch, vad, max_b);
        if (bins < 100) continue;
        float *re = calloc(VSYNC_FFT_N, sizeof(float));
        float *im = calloc(VSYNC_FFT_N, sizeof(float));
        if (!re || !im) { free(re); free(im); break; }
        double mean_a = 0.0;
        for (size_t i = 0; i < bins; i++) mean_a += vad[i];
        mean_a /= (double)bins;
        for (size_t i = 0; i < bins; i++) re[i] = vad[i] - (float)mean_a;
        vsync_fft(re, im, VSYNC_FFT_N, false);
        fa_re[n_valid] = re;
        fa_im[n_valid] = im;
        vad_bins[n_valid] = bins;
        ws_arr[n_valid] = ws;
        t_anc[n_valid] = ws + wd * 0.5;
        if (bins > max_vad_bins) max_vad_bins = bins;
        n_valid++;
    }
    free(vad);

    if (n_valid == 0) {
        free(cues);
        send_json(fd, 422, "Unprocessable", "{\"ok\":false,\"error\":\"no_speech_overlap\"}");
        video_worker_exit(fd);
    }

    int L_bins = (int)(max_lag * VSYNC_ENV_HZ);
    int max_L = ((int)VSYNC_FFT_N - 1 - (int)max_vad_bins) / 2;
    if (L_bins > max_L) L_bins = max_L;
    if (L_bins < 50) {
        for (int i = 0; i < n_valid; i++) { free(fa_re[i]); free(fa_im[i]); }
        free(cues);
        send_json(fd, 422, "Unprocessable", "{\"ok\":false,\"error\":\"window_too_large\"}");
        video_worker_exit(fd);
    }
    int n_lags = 2 * L_bins + 1;

    float *re_s = calloc(VSYNC_FFT_N, sizeof(float));
    float *im_s = calloc(VSYNC_FFT_N, sizeof(float));
    float *z_w = calloc((size_t)n_lags, sizeof(float));
    float *z_sum = calloc((size_t)n_lags, sizeof(float));
    if (!re_s || !im_s || !z_w || !z_sum) {
        free(re_s); free(im_s); free(z_w); free(z_sum);
        for (int i = 0; i < n_valid; i++) { free(fa_re[i]); free(fa_im[i]); }
        free(cues);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        video_worker_exit(fd);
    }

    /* Pass 1: coherent multi-scale consensus across standard FPS ratios */
    int n_scales = (n_valid == 1) ? 1 : VSYNC_NUM_SCALES;
    int win_scale_idx = 0, win_best_k = L_bins;
    double win_score = -1e30;
    bool any_scale_ok = false;
    double unc_lag[VSYNC_MAX_ANCHORS] = {0}, unc_z[VSYNC_MAX_ANCHORS] = {0};
    bool unc_ok[VSYNC_MAX_ANCHORS] = {false};

    for (int si = 0; si < n_scales; si++) {
        memset(z_sum, 0, (size_t)n_lags * sizeof(float));
        int ok_cnt = 0;
        for (int w = 0; w < n_valid; w++) {
            int bk = L_bins;
            double bz = 0.0;
            if (!vsync_correlate_linear(fa_re[w], fa_im[w], vad_bins[w], cues, n_cues,
                                        ws_arr[w], VSYNC_SCALES[si], L_bins, re_s, im_s, z_w, &bk, &bz)) {
                continue;
            }
            if (si == 0) {
                unc_lag[w] = (double)(L_bins - bk) / (double)VSYNC_ENV_HZ;
                unc_z[w] = bz;
                unc_ok[w] = true;
            }
            for (int k = 0; k < n_lags; k++) {
                float zv = z_w[k] > -1.0f ? z_w[k] : -1.0f;
                z_sum[k] += zv;
            }
            ok_cnt++;
        }
        if (ok_cnt == 0) continue;
        int best_k = L_bins;
        float best_sum = -1e30f;
        for (int k = 0; k < n_lags; k++) {
            if (z_sum[k] > best_sum) { best_sum = z_sum[k]; best_k = k; }
        }
        double cand_score = (double)best_sum + (si == 0 ? 0.5 : 0.0);
        if (!any_scale_ok || cand_score > win_score) {
            any_scale_ok = true;
            win_score = cand_score;
            win_scale_idx = si;
            win_best_k = best_k;
        }
    }

    if (!any_scale_ok) {
        free(re_s); free(im_s); free(z_w); free(z_sum);
        for (int i = 0; i < n_valid; i++) { free(fa_re[i]); free(fa_im[i]); }
        free(cues);
        send_json(fd, 422, "Unprocessable", "{\"ok\":false,\"error\":\"no_speech_overlap\"}");
        video_worker_exit(fd);
    }

    /* Pass 2: refine per-window local peak within ±1.5 s around winning lag */
    double best_scale = VSYNC_SCALES[win_scale_idx];
    double loc_lag[VSYNC_MAX_ANCHORS] = {0}, loc_z[VSYNC_MAX_ANCHORS] = {0};
    bool loc_ok[VSYNC_MAX_ANCHORS] = {false};
    int k0 = win_best_k - (3 * VSYNC_ENV_HZ) / 2; if (k0 < 0) k0 = 0;
    int k1 = win_best_k + (3 * VSYNC_ENV_HZ) / 2; if (k1 >= n_lags) k1 = n_lags - 1;

    for (int w = 0; w < n_valid; w++) {
        if (!vsync_correlate_linear(fa_re[w], fa_im[w], vad_bins[w], cues, n_cues,
                                    ws_arr[w], best_scale, L_bins, re_s, im_s, z_w, NULL, NULL)) {
            continue;
        }
        int best_kl = win_best_k;
        float best_zl = -1e30f;
        for (int k = k0; k <= k1; k++) {
            if (z_w[k] > best_zl) { best_zl = z_w[k]; best_kl = k; }
        }
        loc_lag[w] = (double)(L_bins - best_kl) / (double)VSYNC_ENV_HZ;
        loc_z[w] = (double)best_zl;
        loc_ok[w] = true;
    }

    free(re_s); free(im_s); free(z_w); free(z_sum);
    for (int i = 0; i < n_valid; i++) { free(fa_re[i]); free(fa_im[i]); }
    free(cues);

    int good_idx[VSYNC_MAX_ANCHORS];
    int n_good = 0, best_w = -1;
    for (int w = 0; w < n_valid; w++) {
        if (!loc_ok[w]) continue;
        if (best_w < 0 || loc_z[w] > loc_z[best_w]) best_w = w;
        if (loc_z[w] >= 2.0) good_idx[n_good++] = w;
    }
    if (n_good == 0 && best_w >= 0) good_idx[n_good++] = best_w;

    double final_scale = best_scale;
    double offset_s = 0.0;
    if (n_good >= 4) {
        double slopes[16];
        int ns = 0;
        for (int i = 0; i < n_good; i++) {
            for (int j = i + 1; j < n_good && ns < 16; j++) {
                int wi = good_idx[i], wj = good_idx[j];
                double dt = t_anc[wj] - t_anc[wi];
                if (fabs(dt) > 60.0) slopes[ns++] = (loc_lag[wj] - loc_lag[wi]) / dt;
            }
        }
        if (ns > 0) {
            qsort(slopes, (size_t)ns, sizeof(double), vsync_cmp_double);
            double med_slope = slopes[ns / 2];
            double drift_hr = med_slope * 3600.0;
            if (fabs(drift_hr) > 4.0 && fabs(drift_hr) < 300.0) {
                final_scale = vsync_snap_scale(best_scale * (1.0 + med_slope));
            }
        }
        double ints[VSYNC_MAX_ANCHORS];
        double ratio = final_scale / best_scale;
        for (int i = 0; i < n_good; i++) {
            int wi = good_idx[i];
            ints[i] = loc_lag[wi] - (ratio - 1.0) * t_anc[wi];
        }
        qsort(ints, (size_t)n_good, sizeof(double), vsync_cmp_double);
        offset_s = ints[n_good / 2];
    } else if (n_good > 0) {
        double lags[VSYNC_MAX_ANCHORS];
        for (int i = 0; i < n_good; i++) lags[i] = loc_lag[good_idx[i]];
        qsort(lags, (size_t)n_good, sizeof(double), vsync_cmp_double);
        offset_s = lags[n_good / 2];
    }

    double sum_good_z = 0.0;
    for (int w = 0; w < n_valid; w++) {
        if (loc_ok[w] && loc_z[w] >= 1.2) sum_good_z += loc_z[w];
    }
    double rep_scale = best_scale;
    double rep_lag[VSYNC_MAX_ANCHORS];
    double rep_z[VSYNC_MAX_ANCHORS];
    bool rep_ok[VSYNC_MAX_ANCHORS];
    for (int w = 0; w < n_valid; w++) {
        rep_lag[w] = loc_lag[w];
        rep_z[w] = loc_z[w];
        rep_ok[w] = loc_ok[w];
    }

    /* Unconstrained non-standard FPS fallback from scale=1.0 peaks */
    if (n_valid >= 3) {
        int u_idx[VSYNC_MAX_ANCHORS];
        int nu = 0;
        for (int w = 0; w < n_valid; w++) {
            if (unc_ok[w] && unc_z[w] >= 3.0) u_idx[nu++] = w;
        }
        if (nu >= 3) {
            double slopes[16];
            int ns = 0;
            for (int i = 0; i < nu; i++) {
                for (int j = i + 1; j < nu && ns < 16; j++) {
                    double dt = t_anc[u_idx[j]] - t_anc[u_idx[i]];
                    if (fabs(dt) > 60.0) slopes[ns++] = (unc_lag[u_idx[j]] - unc_lag[u_idx[i]]) / dt;
                }
            }
            if (ns > 0) {
                qsort(slopes, (size_t)ns, sizeof(double), vsync_cmp_double);
                double med_slope = slopes[ns / 2];
                double unc_scale = vsync_snap_scale(1.0 + med_slope);
                double ints[VSYNC_MAX_ANCHORS];
                for (int i = 0; i < nu; i++) ints[i] = unc_lag[u_idx[i]] - (unc_scale - 1.0) * t_anc[u_idx[i]];
                qsort(ints, (size_t)nu, sizeof(double), vsync_cmp_double);
                double unc_off = ints[nu / 2];
                int inl = 0;
                double inl_z = 0.0;
                for (int i = 0; i < nu; i++) {
                    int w = u_idx[i];
                    double pred = (unc_scale - 1.0) * t_anc[w] + unc_off;
                    if (fabs(unc_lag[w] - pred) <= 0.5) { inl++; inl_z += unc_z[w]; }
                }
                if (inl >= 3 && inl_z > win_score && unc_scale >= 0.85 && unc_scale <= 1.15) {
                    final_scale = unc_scale;
                    offset_s = unc_off;
                    rep_scale = 1.0;
                    sum_good_z = inl_z;
                    for (int w = 0; w < n_valid; w++) {
                        rep_lag[w] = unc_lag[w];
                        rep_z[w] = unc_z[w];
                        rep_ok[w] = unc_ok[w];
                    }
                }
            }
        }
    }

    double conf = sum_good_z / ((double)n_valid * 3.0);
    if (conf < 0.0) conf = 0.0;
    if (conf > 1.0) conf = 1.0;

    char out[2048];
    size_t off = (size_t)snprintf(out, sizeof(out),
        "{\"ok\":true,\"engine\":\"vad\",\"offset_s\":%.3f,\"scale\":%.6f,"
        "\"drift_s_per_hr\":%.2f,\"confidence\":%.2f,\"anchors\":[",
        offset_s, final_scale, (final_scale - 1.0) * 3600.0, conf);
    int emitted = 0;
    for (int w = 0; w < n_valid && off + 100 < sizeof(out); w++) {
        if (!rep_ok[w]) continue;
        double eff_lag = t_anc[w] - (t_anc[w] - rep_lag[w]) / rep_scale;
        off += (size_t)snprintf(out + off, sizeof(out) - off,
            "%s{\"t\":%.1f,\"lag\":%.2f,\"z\":%.2f}",
            emitted ? "," : "", t_anc[w], eff_lag, rep_z[w]);
        emitted++;
    }
    snprintf(out + off, sizeof(out) - off, "]}");
    send_json(fd, 200, "OK", out);
    video_worker_exit(fd);
}

static void handle_video_sub_apply_sync(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    char raw_path[800] = "", norm[768] = "", full[PATH_MAX], ext_sub[800] = "";
    if (!json_get_str(body, "path", raw_path, sizeof(raw_path)) ||
        !video_resolve_file(raw_path, norm, sizeof(norm), full, sizeof(full), video_is_video_ext, NULL)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    long s_idx = -1;
    (void)json_get_str(body, "ext_sub", ext_sub, sizeof(ext_sub));
    (void)json_get_int(body, "stream_idx", &s_idx);

    double offset_s = 0.0, scale = 1.0;
    const char *ve = NULL, *vv = vj_obj_get(body, body + strlen(body), "offset_s", &ve);
    if (vv) offset_s = strtod(vv, NULL);
    vv = vj_obj_get(body, body + strlen(body), "scale", &ve);
    if (vv) scale = strtod(vv, NULL);
    if (scale < 0.85 || scale > 1.15 || scale != scale) scale = 1.0;
    if (offset_s < -600.0 || offset_s > 600.0 || offset_s != offset_s) offset_s = 0.0;

    size_t slen = 0;
    char *stxt = vsync_load_sub_text(full, ext_sub, (int)s_idx, &slen);
    if (!stxt) { send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"subtitle_not_found\"}"); return; }

    char *rewritten = NULL;
    size_t rlen = 0;
    bool rok = vsync_rewrite_to_srt(stxt, offset_s, scale, &rewritten, &rlen);
    free(stxt);
    if (!rok) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"rewrite_failed\"}");
        return;
    }

    char rel_out[800] = "", id_out[820] = "";
    bool saved = false;
    char sub_full[PATH_MAX];
    if (ext_sub[0] && video_resolve_file(ext_sub, rel_out, sizeof(rel_out), sub_full, sizeof(sub_full), video_is_sub_ext, NULL) &&
        strlen(sub_full) > 4 && strcasecmp(sub_full + strlen(sub_full) - 4, ".srt") == 0) {
        char tmp_full[PATH_MAX + 32];
        snprintf(tmp_full, sizeof(tmp_full), "%s.tmp.%d", sub_full, (int)getpid());
        int ofd = open(tmp_full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (ofd >= 0) {
            saved = (write_all(ofd, rewritten, rlen) == (ssize_t)rlen);
            if (close(ofd) != 0) saved = false;
            if (saved) saved = (rename(tmp_full, sub_full) == 0);
            else (void)unlink(tmp_full);
            if (saved) {
                fm_align_shared_path(sub_full);
                snprintf(id_out, sizeof(id_out), "ext:%s", rel_out);
                video_probe_cache_invalidate(norm);
            }
        }
    } else {
        saved = vsubs_save_beside(norm, full, "synced", (const uint8_t *)rewritten, rlen,
                                  rel_out, sizeof(rel_out), id_out, sizeof(id_out), NULL);
    }
    free(rewritten);
    if (!saved) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}"); return; }
    char er[1620], ei[1660], out[3400];
    json_escape(rel_out, er, sizeof(er));
    json_escape(id_out, ei, sizeof(ei));
    snprintf(out, sizeof(out), "{\"ok\":true,\"sub_path\":\"%s\",\"sub_id\":\"%s\"}", er, ei);
    send_json(fd, 200, "OK", out);
}

static void handle_video_audio_clip(int fd, const char *qs) {
    char raw[800] = "", full[PATH_MAX];
    if (!query_param(qs, "path", raw, sizeof(raw)) ||
        !video_resolve_file(raw, NULL, 0, full, sizeof(full), video_is_video_ext, NULL)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"video_not_found\"}");
        return;
    }
    const char *ff = video_ffmpeg_bin();
    if (!ff) { send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"ffmpeg_unavailable\"}"); return; }
    char tb[32] = "", db[32] = "", ab[16] = "";
    double t = query_param(qs, "t", tb, sizeof(tb)) ? strtod(tb, NULL) : 0.0;
    double dur = query_param(qs, "dur", db, sizeof(db)) ? strtod(db, NULL) : 30.0;
    int a_idx = query_param(qs, "a", ab, sizeof(ab)) ? atoi(ab) : 0;
    if (t < 0.0 || t != t) t = 0.0;
    if (dur < 1.0 || dur != dur) dur = 1.0;
    if (dur > 45.0) dur = 45.0;
    if (a_idx < 0) a_idx = 0;
    if (a_idx > 31) a_idx = 31;

    pid_t wpid = fork();
    if (wpid < 0) {
        send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"fork_failed\"}");
        return;
    }
    if (wpid > 0) {
        register_worker_pid(wpid);
        g_client_conn.handed_off = true;
        return;
    }
    (void)setpgid(0, 0);
    close_worker_inherited_fds();
    g_client_conn.allow_keep_alive = false;

    char ss[32], ds[32], fa[PATH_MAX + 8], amap[24];
    snprintf(ss, sizeof(ss), "%.2f", t);
    snprintf(ds, sizeof(ds), "%.2f", dur);
    snprintf(fa, sizeof(fa), "file:%s", full);
    snprintf(amap, sizeof(amap), "0:a:%d?", a_idx);
    char *argv[] = {
        (char *)ff, "-hide_banner", "-loglevel", "error", "-nostdin", "-threads", "1",
        "-ss", ss, "-t", ds, "-i", fa, "-map", amap, "-vn", "-sn",
        "-ar", "16000", "-ac", "1", "-c:a", "pcm_s16le", "-f", "wav", "pipe:1", NULL
    };
    const size_t max_wav = (size_t)(dur * 32000.0) + 8192u;
    uint8_t *buf = malloc(max_wav);
    if (!buf) { send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); video_worker_exit(fd); }

    int pfd[2];
    if (pipe(pfd) != 0) { free(buf); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"pipe\"}"); video_worker_exit(fd); }
    pid_t pid = fork();
    if (pid == 0) {
        (void)setpgid(0, 0);
        video_child_setup_oom_nice(10, true);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, STDIN_FILENO); dup2(dn, STDERR_FILENO); if (dn > 2) close(dn); }
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]); close(pfd[1]);
        execv(ff, argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t got = 0;
    time_t t0 = time(NULL);
    while (got < max_wav && time(NULL) - t0 < 20) {
        ssize_t r = read(pfd[0], buf + got, max_wav - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(pfd[0]);
    (void)waitpid(pid, NULL, 0);
    if (got < 44) {
        free(buf);
        send_json(fd, 422, "Unprocessable", "{\"ok\":false,\"error\":\"clip_failed\"}");
        video_worker_exit(fd);
    }
    send_http(fd, 200, "OK", "audio/wav", "Cache-Control: no-store\r\n", buf, got);
    free(buf);
    video_worker_exit(fd);
}

/* ---- On-Demand TinyASR SSD Cache (/mnt/data/.korraos/video/asr/) ---- */

static const char *const VSYNC_ASR_PACKS[] = {
    "en-ru-uk", "en-es-it-pt", "fr-de", "pl-cs-sk", "ja", "ko", "zh", "tr-az", "ka-hy", NULL
};

static bool vsync_asr_pack_ok(const char *pack) {
    if (!pack || !pack[0]) return false;
    for (int i = 0; VSYNC_ASR_PACKS[i]; i++) if (strcmp(pack, VSYNC_ASR_PACKS[i]) == 0) return true;
    return false;
}

static bool vsync_asr_asset_ok(const char *name) {
    if (!name || !name[0]) return false;
    if (strcmp(name, "tinyasr.wasm") == 0 || strcmp(name, "silero_vad.onnx") == 0) return true;
    size_t l = strlen(name);
    if (l > 4 && strcmp(name + l - 4, ".tzf") == 0) {
        char base[48];
        if (l - 4 >= sizeof(base)) return false;
        memcpy(base, name, l - 4);
        base[l - 4] = '\0';
        return vsync_asr_pack_ok(base);
    }
    return false;
}

static void vsync_asr_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/video/asr", g_data_root);
}

static bool vsync_asr_url_ok(const char *url) {
    if (!url || !url[0]) return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p < 0x21 || *p > 0x7e) return false;
    }
    if (strncmp(url, "https://raw.githubusercontent.com/dkaraush/tinyasr/", 51) == 0 ||
        strncmp(url, "https://huggingface.co/TelegramMessenger/TinyASR/", 49) == 0)
        return true;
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
    return vsubs_host_eq_or_sub(host, "hf.co");
}

static void vsync_asr_write_status(bool running, const char *pack, const char *step, const char *err) {
    char buf[384], eerr[128], estep[64];
    json_escape(err ? err : "", eerr, sizeof(eerr));
    json_escape(step ? step : "", estep, sizeof(estep));
    int n = snprintf(buf, sizeof(buf),
                     "{\"running\":%s,\"pack\":\"%s\",\"step\":\"%s\",\"error\":\"%s\"}",
                     running ? "true" : "false", pack ? pack : "", estep, eerr);
    int fd = open(VSYNC_ASR_STATUS, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd >= 0) { (void)write_all(fd, buf, (size_t)n); close(fd); }
}

static bool vsync_asr_dl_file(const char *url, const char *dst, bool gunzip_it, size_t max_bytes) {
    struct stat st;
    if (stat(dst, &st) == 0 && st.st_size > 1024) return true;
    if (!vsync_asr_url_ok(url)) return false;

    char tmp[PATH_MAX + 32], dl_tmp[PATH_MAX + 48];
    int tn = snprintf(tmp, sizeof(tmp), "%.4050s.tmp.%d", dst, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return false;
    int dn = snprintf(dl_tmp, sizeof(dl_tmp), gunzip_it ? "%.4040s.gz" : "%.4050s", tmp);
    if (dn <= 0 || (size_t)dn >= sizeof(dl_tmp)) return false;

    bool fetched = false;
    if (access("/usr/bin/curl", X_OK) == 0) {
        char max_s[32];
        snprintf(max_s, sizeof(max_s), "%zu", max_bytes);
        pid_t pid = fork();
        if (pid == 0) {
            (void)setpgid(0, 0);
            video_child_setup_oom_nice(10, true);
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            execl("/usr/bin/curl", "/usr/bin/curl",
                  "-fsSL", "--proto", "=https", "--proto-redir", "=https",
                  "--max-redirs", "5", "--connect-timeout", "15", "--max-time", "300",
                  "--max-filesize", max_s, "-o", dl_tmp, url, (char *)NULL);
            _exit(127);
        }
        if (pid > 0) {
            int wst = 0;
            while (waitpid(pid, &wst, 0) < 0 && errno == EINTR) {}
            fetched = (WIFEXITED(wst) && WEXITSTATUS(wst) == 0 &&
                       stat(dl_tmp, &st) == 0 && st.st_size > 100);
        }
    } else {
        char err[64] = "";
        size_t rlen = 0;
        uint8_t *raw = korra_http_req("GET", url, NULL, NULL, 0, max_bytes, &rlen, NULL,
                                      NULL, 0, false, vsync_asr_url_ok, err, sizeof(err));
        if (raw && rlen > 100) {
            int fd = open(dl_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
            if (fd >= 0) {
                fetched = (write_all(fd, raw, rlen) == (ssize_t)rlen);
                if (close(fd) != 0) fetched = false;
            }
        }
        free(raw);
    }

    if (!fetched) {
        (void)unlink(dl_tmp);
        return false;
    }

    bool ok = false;
    if (!gunzip_it) {
        ok = (chmod(dl_tmp, 0644) == 0 || true) && (stat(dl_tmp, &st) == 0 && st.st_size > 1024);
    } else {
        gzFile gf = gzopen(dl_tmp, "rb");
        int ofd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (gf && ofd >= 0) {
            uint8_t buf[32768];
            int n;
            ok = true;
            while ((n = gzread(gf, buf, sizeof(buf))) > 0) {
                if (write_all(ofd, buf, (size_t)n) != n) { ok = false; break; }
            }
            if (n < 0) ok = false;
        }
        if (gf) gzclose(gf);
        if (ofd >= 0 && close(ofd) != 0) ok = false;
        (void)unlink(dl_tmp);
        if (ok && (stat(tmp, &st) != 0 || st.st_size <= 1024)) ok = false;
    }

    if (ok) ok = (rename(tmp, dst) == 0);
    if (!ok) {
        (void)unlink(dl_tmp);
        (void)unlink(tmp);
    }
    return ok;
}

static void handle_video_asr_status(int fd) {
    if (g_asr_dl_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_asr_dl_pid, &st, WNOHANG);
        if (r == g_asr_dl_pid || (r < 0 && errno == ECHILD)) g_asr_dl_pid = -1;
    }
    char dir[520], p[PATH_MAX];
    vsync_asr_dir(dir, sizeof(dir));
    struct stat st;
    snprintf(p, sizeof(p), "%s/tinyasr.wasm", dir);
    bool has_wasm = (stat(p, &st) == 0 && st.st_size > 10000);
    snprintf(p, sizeof(p), "%s/silero_vad.onnx", dir);
    bool has_vad = (stat(p, &st) == 0 && st.st_size > 10000);

    char dl_json[384] = "{\"running\":false,\"pack\":\"\",\"step\":\"\",\"error\":\"\"}";
    int dfd = open(VSYNC_ASR_STATUS, O_RDONLY | O_NOFOLLOW);
    if (dfd >= 0) {
        ssize_t n = read(dfd, dl_json, sizeof(dl_json) - 1);
        close(dfd);
        if (n > 0) dl_json[n] = '\0';
    }

    char packs[512] = "";
    size_t po = 0;
    for (int i = 0; VSYNC_ASR_PACKS[i]; i++) {
        snprintf(p, sizeof(p), "%s/%s.tzf", dir, VSYNC_ASR_PACKS[i]);
        bool inst = (stat(p, &st) == 0 && st.st_size > 100000);
        po += (size_t)snprintf(packs + po, sizeof(packs) - po,
                               "%s{\"id\":\"%s\",\"installed\":%s}",
                               i ? "," : "", VSYNC_ASR_PACKS[i], inst ? "true" : "false");
    }
    char out[1280];
    snprintf(out, sizeof(out),
             "{\"ok\":true,\"has_wasm\":%s,\"has_vad\":%s,\"download\":%s,\"packs\":[%s]}",
             has_wasm ? "true" : "false", has_vad ? "true" : "false", dl_json, packs);
    send_json(fd, 200, "OK", out);
}

static void handle_video_asr_download(int fd, const char *body) {
    char pack[48] = "";
    if (!body || !json_get_str(body, "pack", pack, sizeof(pack)) || !vsync_asr_pack_ok(pack)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_pack\"}");
        return;
    }
    if (g_asr_dl_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_asr_dl_pid, &st, WNOHANG);
        if (r == g_asr_dl_pid || (r < 0 && errno == ECHILD)) g_asr_dl_pid = -1;
        else { send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"already_downloading\"}"); return; }
    }
    vsync_asr_write_status(true, pack, "starting", "");
    pid_t pid = fork();
    if (pid == 0) {
        (void)setsid();
        char dir[520], dst[PATH_MAX], url[512];
        vsync_asr_dir(dir, sizeof(dir));
        mkdir_p_simple(dir, 0700);
        vsync_asr_write_status(true, pack, "tinyasr.wasm", "");
        snprintf(dst, sizeof(dst), "%s/tinyasr.wasm", dir);
        if (!vsync_asr_dl_file("https://raw.githubusercontent.com/dkaraush/tinyasr/main/web/tinyasr.wasm", dst, false, 4u * 1024u * 1024u)) {
            vsync_asr_write_status(false, pack, "", "wasm_dl_failed"); _exit(1);
        }
        vsync_asr_write_status(true, pack, "silero_vad.onnx", "");
        snprintf(dst, sizeof(dst), "%s/silero_vad.onnx", dir);
        if (!vsync_asr_dl_file("https://huggingface.co/TelegramMessenger/TinyASR/resolve/main/models/silero_vad.onnx.gz", dst, true, 8u * 1024u * 1024u)) {
            vsync_asr_write_status(false, pack, "", "vad_dl_failed"); _exit(1);
        }
        vsync_asr_write_status(true, pack, pack, "");
        snprintf(dst, sizeof(dst), "%s/%s.tzf", dir, pack);
        snprintf(url, sizeof(url), "https://huggingface.co/TelegramMessenger/TinyASR/resolve/main/models/%s.tzf.gz", pack);
        if (!vsync_asr_dl_file(url, dst, true, 96u * 1024u * 1024u)) {
            vsync_asr_write_status(false, pack, "", "model_dl_failed"); _exit(1);
        }
        vsync_asr_write_status(false, pack, "done", "");
        _exit(0);
    }
    if (pid < 0) {
        vsync_asr_write_status(false, pack, "", "fork_failed");
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"fork_failed\"}");
        return;
    }
    g_asr_dl_pid = pid;
    send_json(fd, 200, "OK", "{\"ok\":true,\"running\":true}");
}

static void handle_video_asr_asset(int fd, const char *qs) {
    char name[64] = "";
    if (!query_param(qs, "name", name, sizeof(name)) || !vsync_asr_asset_ok(name)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"asset_not_found\"}");
        return;
    }
    char dir[520], full[PATH_MAX];
    vsync_asr_dir(dir, sizeof(dir));
    snprintf(full, sizeof(full), "%s/%s", dir, name);
    struct stat st;
    if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_installed\"}");
        return;
    }
    const char *mime = strcmp(name, "tinyasr.wasm") == 0 ? "application/wasm" : "application/octet-stream";
    int afd = open(full, O_RDONLY | O_NOFOLLOW);
    if (afd < 0) { send_json(fd, 404, "Not Found", "{\"ok\":false}"); return; }
    pid_t pid = fork();
    if (pid == 0) {
        close_worker_inherited_fds();
        char hdr[256];
        int hn = snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lld\r\n"
                          "Cache-Control: private, max-age=604800\r\nConnection: close\r\n\r\n",
                          mime, (long long)st.st_size);
        if (hn > 0 && net_write_all(fd, hdr, (size_t)hn) == hn) {
            stream_fd_to_client(fd, afd, 0, (uint64_t)st.st_size);
        }
        close(afd);
        video_worker_exit(fd);
    } else if (pid > 0) {
        register_worker_pid(pid);
        close(afd);
        g_client_conn.handed_off = true;
        return;
    }
    close(afd);
    send_json(fd, 503, "Service Unavailable", "{\"ok\":false}");
}

#endif /* KORRA_VIDEO_SYNC_INC */
