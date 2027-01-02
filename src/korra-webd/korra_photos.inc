/*
 * KorraOS Photos HTTP API Handlers (included by korra-webd.c)
 */

#include "korra_photos.h"
#include <inttypes.h>

typedef struct {
    char roots[512];
    int  auto_xmp;
} web_photos_cfg_t;

static pid_t g_photos_scan_pid = -1;
static pid_t g_sd_photos_scan_pid = -1;
static dev_t g_sd_photos_dev = 0;

static void web_photos_db_path(char *out, size_t osz) {
    snprintf(out, osz, "%s/.korraos/photos/photos.sqlite", g_data_root);
}

static void web_photos_sd_db_path(char *out, size_t osz) {
    if (g_sd_root_override) {
        snprintf(out, osz, "%s/.korraos/photos/sd-photos.sqlite", g_data_root);
    } else {
        snprintf(out, osz, "/run/korra-sd-photos.sqlite");
    }
}

static bool photos_is_sd_source(const char *qs) {
    char src[16] = "";
    return qs && query_param(qs, "source", src, sizeof(src)) && strcmp(src, "sd") == 0;
}

static bool photos_body_is_sd(const char *body) {
    char src[16] = "";
    return body && json_get_str(body, "source", src, sizeof(src)) && strcmp(src, "sd") == 0;
}

static void sd_photos_unlink_db(void) {
    korra_photos_close_cache();
    char db_path[640], aux[660];
    web_photos_sd_db_path(db_path, sizeof(db_path));
    unlink(db_path);
    snprintf(aux, sizeof(aux), "%s-wal", db_path);
    unlink(aux);
    snprintf(aux, sizeof(aux), "%s-shm", db_path);
    unlink(aux);
    g_sd_photos_dev = 0;
}

static void sd_photos_stop_and_purge(void) {
    if (g_sd_photos_scan_pid > 0) {
        kill(g_sd_photos_scan_pid, SIGTERM);
        for (int i = 0; i < 20; i++) {
            int st = 0;
            pid_t r = waitpid(g_sd_photos_scan_pid, &st, WNOHANG);
            if (r == g_sd_photos_scan_pid || (r < 0 && errno == ECHILD)) {
                g_sd_photos_scan_pid = -1;
                break;
            }
            usleep(10000);
        }
        if (g_sd_photos_scan_pid > 0) {
            kill(g_sd_photos_scan_pid, SIGKILL);
            (void)waitpid(g_sd_photos_scan_pid, NULL, 0);
            g_sd_photos_scan_pid = -1;
        }
    }
    sd_photos_unlink_db();
}

static void web_photos_cfg_load(web_photos_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->roots, sizeof(c->roots), "%.240s/Photos,%.240s/Imports", g_data_root, g_data_root);
    c->auto_xmp = 1;
    char path[600];
    snprintf(path, sizeof(path), "%s/photos/photos.conf", g_cfg_dir);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[768];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "PHOTOS_ROOTS=", 13) == 0 && line[13]) {
            snprintf(c->roots, sizeof(c->roots), "%.511s", line + 13);
        } else if (strncmp(line, "PHOTOS_AUTO_XMP=", 16) == 0) {
            c->auto_xmp = atoi(line + 16) ? 1 : 0;
        }
    }
    fclose(f);
}

static bool web_photos_cfg_save(const web_photos_cfg_t *c) {
    char dir[560], path[600], tmp[620];
    snprintf(dir, sizeof(dir), "%s/photos", g_cfg_dir);
    mkdir(dir, 0700);
    chmod(dir, 0700);
    snprintf(path, sizeof(path), "%s/photos.conf", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp); return false; }
    fprintf(f, "PHOTOS_ROOTS=%s\nPHOTOS_AUTO_XMP=%d\n", c->roots, c->auto_xmp ? 1 : 0);
    bool ok = !ferror(f) && !fflush(f) && !fsync(fd);
    if (fclose(f) != 0 || !ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    chmod(path, 0600);
    return true;
}

static void photos_scan_reap(void) {
    if (g_photos_scan_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_photos_scan_pid, &st, WNOHANG);
        if (r == g_photos_scan_pid || (r < 0 && errno == ECHILD)) {
            g_photos_scan_pid = -1;
        }
    }
    if (g_sd_photos_scan_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_sd_photos_scan_pid, &st, WNOHANG);
        if (r == g_sd_photos_scan_pid || (r < 0 && errno == ECHILD)) {
            g_sd_photos_scan_pid = -1;
        }
    }
}

static bool sd_photos_start_scan(bool sync_now) {
    photos_scan_reap();
    if (!sd_is_mounted()) return false;
    if (g_sd_photos_scan_pid > 0) return true;
    struct stat mst;
    if (stat(g_sd_root, &mst) == 0) g_sd_photos_dev = mst.st_dev;
    char db_path[640];
    web_photos_sd_db_path(db_path, sizeof(db_path));

    if (sync_now) {
        return korra_photos_scan_db(db_path, g_sd_root, g_sd_root, NULL);
    }

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        close_worker_inherited_fds();
        if (nice(10) < 0) { /* best-effort lower priority */ }
        korra_photos_scan_db(db_path, g_sd_root, g_sd_root, NULL);
        _exit(0);
    }
    g_sd_photos_scan_pid = pid;
    return true;
}

static bool photos_start_scan(bool sync_now) {
    photos_scan_reap();
    if (g_photos_scan_pid > 0) return true;
    web_photos_cfg_t cfg;
    web_photos_cfg_load(&cfg);
    char db_path[640];
    web_photos_db_path(db_path, sizeof(db_path));
    unlink("/run/korra-photos-dirty");

    if (sync_now) {
        return korra_photos_scan_db(db_path, g_data_root, cfg.roots, NULL);
    }

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        close_worker_inherited_fds();
        if (nice(10) < 0) { /* best-effort lower priority */ }
        korra_photos_scan_db(db_path, g_data_root, cfg.roots, NULL);
        _exit(0);
    }
    g_photos_scan_pid = pid;
    return true;
}

static const char *photo_fmt_mime(const char *fmt) {
    if (!fmt) return "application/octet-stream";
    if (strcmp(fmt, "jpg") == 0)  return "image/jpeg";
    if (strcmp(fmt, "png") == 0)  return "image/png";
    if (strcmp(fmt, "webp") == 0) return "image/webp";
    if (strcmp(fmt, "gif") == 0)  return "image/gif";
    if (strcmp(fmt, "bmp") == 0)  return "image/bmp";
    if (strcmp(fmt, "avif") == 0) return "image/avif";
    if (strcmp(fmt, "heic") == 0 || strcmp(fmt, "heif") == 0) return "image/heic";
    if (strcmp(fmt, "svg") == 0)  return "image/svg+xml";
    return "application/octet-stream";
}

static bool photo_resolve_jailed_root(const char *root_dir, const char *rel_path, char *full_out, size_t fsz) {
    if (!root_dir || !root_dir[0] || !rel_path || !rel_path[0] || rel_path[0] == '/' || strstr(rel_path, "..") != NULL) return false;
    int n = snprintf(full_out, fsz, "%s/%s", root_dir, rel_path);
    if (n <= 0 || (size_t)n >= fsz) return false;
    char rp_root[PATH_MAX], rp_file[PATH_MAX];
    if (!realpath(root_dir, rp_root) || !realpath(full_out, rp_file)) return false;
    size_t rl = strlen(rp_root);
    if (strncmp(rp_file, rp_root, rl) != 0 || rp_file[rl] != '/') return false;
    snprintf(full_out, fsz, "%s", rp_file);
    return true;
}

static bool photo_resolve_jailed(const char *rel_path, char *full_out, size_t fsz) {
    return photo_resolve_jailed_root(g_data_root, rel_path, full_out, fsz);
}

static void handle_photos_status(int fd, const char *qs) {
    photos_scan_reap();
    if (photos_is_sd_source(qs)) {
        if (!sd_is_mounted()) {
            sd_photos_unlink_db();
            send_json(fd, 200, "OK",
                "{\"ok\":true,\"source\":\"sd\",\"readonly\":true,\"sd_mounted\":false,"
                "\"scanning\":false,\"roots\":\"\",\"auto_xmp\":false,"
                "\"total\":0,\"raw_count\":0,\"gps_count\":0,\"starred_count\":0,"
                "\"rejected_count\":0,\"total_bytes\":0}");
            return;
        }
        char db_path[640];
        web_photos_sd_db_path(db_path, sizeof(db_path));
        struct stat mst;
        if (stat(g_sd_root, &mst) == 0 && g_sd_photos_dev != 0 && mst.st_dev != g_sd_photos_dev && g_sd_photos_scan_pid <= 0) {
            sd_photos_unlink_db();
        }
        if (g_sd_photos_scan_pid <= 0 && access(db_path, F_OK) != 0) {
            sd_photos_start_scan(false);
        }
        korra_photos_stats_t st;
        (void)korra_photos_get_stats(db_path, &st);
        char er[1040];
        json_escape(g_sd_root, er, sizeof(er));
        char out[1536];
        snprintf(out, sizeof(out),
            "{\"ok\":true,\"source\":\"sd\",\"readonly\":true,\"sd_mounted\":true,\"scanning\":%s,"
            "\"roots\":\"%s\",\"auto_xmp\":false,"
            "\"total\":%" PRId64 ",\"raw_count\":%" PRId64 ",\"gps_count\":%" PRId64 ","
            "\"starred_count\":%" PRId64 ",\"rejected_count\":%" PRId64 ",\"total_bytes\":%llu}",
            g_sd_photos_scan_pid > 0 ? "true" : "false",
            er, st.total, st.raw_count, st.gps_count, st.starred_count, st.rejected_count,
            (unsigned long long)st.total_bytes);
        send_json(fd, 200, "OK", out);
        return;
    }

    web_photos_cfg_t cfg;
    web_photos_cfg_load(&cfg);
    char db_path[640];
    web_photos_db_path(db_path, sizeof(db_path));

    /* Auto-trigger background scan if DB does not exist yet or SD import flagged dirty */
    if (g_photos_scan_pid <= 0 && (access(db_path, F_OK) != 0 || access("/run/korra-photos-dirty", F_OK) == 0)) {
        photos_start_scan(false);
    }

    korra_photos_stats_t st;
    (void)korra_photos_get_stats(db_path, &st);

    char er[1040];
    json_escape(cfg.roots, er, sizeof(er));
    char out[1536];
    snprintf(out, sizeof(out),
        "{\"ok\":true,\"source\":\"ssd\",\"readonly\":false,\"scanning\":%s,\"roots\":\"%s\",\"auto_xmp\":%s,"
        "\"total\":%" PRId64 ",\"raw_count\":%" PRId64 ",\"gps_count\":%" PRId64 ","
        "\"starred_count\":%" PRId64 ",\"rejected_count\":%" PRId64 ",\"total_bytes\":%llu}",
        g_photos_scan_pid > 0 ? "true" : "false",
        er, cfg.auto_xmp ? "true" : "false",
        st.total, st.raw_count, st.gps_count, st.starred_count, st.rejected_count,
        (unsigned long long)st.total_bytes);
    send_json(fd, 200, "OK", out);
}

static bool photos_roots_allowed(const char *roots_csv) {
    if (!roots_csv || !roots_csv[0] || strstr(roots_csv, "..") != NULL) return false;
    char copy[512];
    if (strlen(roots_csv) >= sizeof(copy)) return false;
    snprintf(copy, sizeof(copy), "%s", roots_csv);
    char *save = NULL;
    int valid_cnt = 0;
    for (char *tok = strtok_r(copy, ",;\r\n", &save); tok; tok = strtok_r(NULL, ",;\r\n", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        size_t tl = strlen(tok);
        while (tl > 1 && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t' || tok[tl - 1] == '/')) tok[--tl] = '\0';
        if (!tok[0]) continue;
        char candidate[PATH_MAX];
        if (tok[0] == '/') {
            snprintf(candidate, sizeof(candidate), "%s", tok);
        } else {
            snprintf(candidate, sizeof(candidate), "%s/%s", g_data_root, tok);
        }
        if (!debrid_dest_allowed(candidate)) return false;
        valid_cnt++;
    }
    return valid_cnt > 0;
}

static void handle_photos_config(int fd, const char *body) {
    web_photos_cfg_t cfg;
    web_photos_cfg_load(&cfg);
    char roots[512] = "";
    if (json_get_str(body, "roots", roots, sizeof(roots)) && roots[0]) {
        if (!photos_roots_allowed(roots)) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_roots\"}");
            return;
        }
        snprintf(cfg.roots, sizeof(cfg.roots), "%.511s", roots);
    }
    long ax = -1;
    if (json_get_int(body, "auto_xmp", &ax)) cfg.auto_xmp = ax ? 1 : 0;
    if (!web_photos_cfg_save(&cfg)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    photos_start_scan(false);
    handle_photos_status(fd, NULL);
}

static void handle_photos_rescan(int fd, const char *qs) {
    char sync_s[8] = "";
    bool sync_now = (query_param(qs, "sync", sync_s, sizeof(sync_s)) && strcmp(sync_s, "1") == 0);
    if (photos_is_sd_source(qs)) {
        if (!sd_is_mounted()) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"sd_not_mounted\"}");
            return;
        }
        if (!sd_photos_start_scan(sync_now)) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"scan_failed\"}");
            return;
        }
        handle_photos_status(fd, qs);
        return;
    }
    if (!photos_start_scan(sync_now)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"scan_failed\"}");
        return;
    }
    handle_photos_status(fd, qs);
}

static void handle_photos_list(int fd, const char *qs) {
    char db_path[640];
    if (photos_is_sd_source(qs)) {
        if (!sd_is_mounted()) {
            send_json(fd, 200, "OK", "{\"ok\":true,\"items\":[],\"has_more\":false,\"next_cursor_ts\":0,\"next_cursor_id\":0}");
            return;
        }
        web_photos_sd_db_path(db_path, sizeof(db_path));
    } else {
        web_photos_db_path(db_path, sizeof(db_path));
    }

    char s_cts[32] = "", s_cid[32] = "", s_lim[16] = "", folder[384] = "", s_raw[8] = "", s_rat[16] = "", cam[96] = "", q[128] = "";
    int64_t cursor_ts = query_param(qs, "cursor_ts", s_cts, sizeof(s_cts)) ? strtoll(s_cts, NULL, 10) : 0;
    int64_t cursor_id = query_param(qs, "cursor_id", s_cid, sizeof(s_cid)) ? strtoll(s_cid, NULL, 10) : 0;
    int limit = query_param(qs, "limit", s_lim, sizeof(s_lim)) ? atoi(s_lim) : 120;
    (void)query_param(qs, "folder", folder, sizeof(folder));
    int raw_only = (query_param(qs, "raw_only", s_raw, sizeof(s_raw)) && strcmp(s_raw, "1") == 0) ? 1 : 0;
    int rating_filter = 0;
    if (query_param(qs, "rating", s_rat, sizeof(s_rat))) {
        if (strcmp(s_rat, "starred") == 0) rating_filter = 99;
        else if (strcmp(s_rat, "rejected") == 0) rating_filter = -1;
        else rating_filter = atoi(s_rat);
    }
    (void)query_param(qs, "camera", cam, sizeof(cam));
    (void)query_param(qs, "q", q, sizeof(q));

    char *json = korra_photos_list_json(db_path, cursor_ts, cursor_id, limit, folder, raw_only, rating_filter, cam, q);
    if (!json) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    send_json(fd, 200, "OK", json);
    free(json);
}

static void handle_photos_buckets(int fd, const char *qs) {
    char db_path[640];
    if (photos_is_sd_source(qs)) {
        if (!sd_is_mounted()) {
            send_json(fd, 200, "OK", "{\"ok\":true,\"months\":[],\"folders\":[],\"cameras\":[]}");
            return;
        }
        web_photos_sd_db_path(db_path, sizeof(db_path));
    } else {
        web_photos_db_path(db_path, sizeof(db_path));
    }
    char *json = korra_photos_buckets_json(db_path);
    if (!json) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    send_json(fd, 200, "OK", json);
    free(json);
}

static void handle_photos_geo(int fd, const char *qs) {
    char db_path[640];
    if (photos_is_sd_source(qs)) {
        if (!sd_is_mounted()) {
            send_json(fd, 200, "OK", "{\"ok\":true,\"points\":[]}");
            return;
        }
        web_photos_sd_db_path(db_path, sizeof(db_path));
    } else {
        web_photos_db_path(db_path, sizeof(db_path));
    }
    char *json = korra_photos_geo_json(db_path, 5000);
    if (!json) { send_json(fd, 500, "Error", "{\"ok\":false}"); return; }
    send_json(fd, 200, "OK", json);
    free(json);
}

static void handle_photos_media(int fd, const char *qs, const char *hdrs, int kind) {
    /* kind: 0 = thumb, 1 = preview, 2 = original download */
    bool is_sd = photos_is_sd_source(qs);
    if (is_sd && !sd_is_mounted()) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "SD Not Mounted\n", 15);
        return;
    }
    char s_id[32] = "";
    if (!query_param(qs, "id", s_id, sizeof(s_id))) {
        send_http(fd, 400, "Bad Request", "text/plain", NULL, "missing id\n", 11);
        return;
    }
    int64_t id = strtoll(s_id, NULL, 10);
    char db_path[640];
    if (is_sd) web_photos_sd_db_path(db_path, sizeof(db_path));
    else web_photos_db_path(db_path, sizeof(db_path));

    korra_photo_row_t row;
    if (!korra_photos_get_by_id(db_path, id, &row)) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }

    char full[PATH_MAX];
    if (!photo_resolve_jailed_root(is_sd ? g_sd_root : g_data_root, row.rel_path, full, sizeof(full))) {
        send_http(fd, 403, "Forbidden", "text/plain", NULL, "Forbidden\n", 10);
        return;
    }

    int ffd = open(full, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (ffd < 0) {
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    struct stat sb;
    if (fstat(ffd, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        close(ffd);
        send_http(fd, 404, "Not Found", "text/plain", NULL, "Not Found\n", 10);
        return;
    }
    uint64_t fsize = (uint64_t)sb.st_size;

    uint64_t slice_off = 0, slice_len = fsize;
    const char *mime = photo_fmt_mime(row.m.fmt);

    if (kind == 0) {
        /* Thumb: prefer EXIF/RAW embedded thumbnail -> fallback RAW preview -> fallback direct web image */
        if (row.m.thumb_len > 0 && row.m.thumb_off <= fsize && row.m.thumb_len <= fsize - row.m.thumb_off) {
            slice_off = row.m.thumb_off;
            slice_len = row.m.thumb_len;
            mime = "image/jpeg";
        } else if (row.m.is_raw) {
            if (row.m.prev_len > 0 && row.m.prev_off <= fsize && row.m.prev_len <= fsize - row.m.prev_off) {
                slice_off = row.m.prev_off;
                slice_len = row.m.prev_len;
                mime = "image/jpeg";
            } else {
                close(ffd);
                send_http(fd, 204, "No Content", "text/plain", NULL, "", 0);
                return;
            }
        }
    } else if (kind == 1) {
        /* Preview: for RAW serve zero-copy embedded large JPEG (fallback to thumb); for web images serve original */
        if (row.m.is_raw) {
            if (row.m.prev_len > 0 && row.m.prev_off <= fsize && row.m.prev_len <= fsize - row.m.prev_off) {
                slice_off = row.m.prev_off;
                slice_len = row.m.prev_len;
                mime = "image/jpeg";
            } else if (row.m.thumb_len > 0 && row.m.thumb_off <= fsize && row.m.thumb_len <= fsize - row.m.thumb_off) {
                slice_off = row.m.thumb_off;
                slice_len = row.m.thumb_len;
                mime = "image/jpeg";
            } else {
                close(ffd);
                send_http(fd, 204, "No Content", "text/plain", NULL, "", 0);
                return;
            }
        }
    } else {
        /* Original download with attachment Content-Disposition */
        char safe_fn[256];
        size_t j = 0;
        for (size_t i = 0; row.filename[i] && j + 1 < sizeof(safe_fn); i++) {
            unsigned char c = (unsigned char)row.filename[i];
            if (c < 32 || c == '"' || c == '\\' || c == '/' || c == ';' || c == '\r' || c == '\n') continue;
            safe_fn[j++] = (char)c;
        }
        safe_fn[j] = '\0';
        if (!safe_fn[0]) snprintf(safe_fn, sizeof(safe_fn), "photo.bin");

        char hdr[768];
        int hn = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: %s\r\n"
            "Content-Length: %" PRIu64 "\r\n"
            "Content-Disposition: attachment; filename=\"%s\"\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "Connection: close\r\n\r\n",
            mime, fsize, safe_fn);
        if (fsize > 262144ULL && fd == g_client_conn.fd) {
            reap_workers();
            if (g_active_workers >= MAX_STREAM_WORKERS) {
                close(ffd);
                send_http(fd, 503, "Service Unavailable", "text/plain", "Retry-After: 5\r\n", "Server busy\n", 12);
                return;
            }
            pid_t pid = fork();
            if (pid == 0) {
                close_worker_inherited_fds();
                struct timeval tv = { .tv_sec = 20, .tv_usec = 0 };
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
                    stream_fd_to_client(fd, ffd, 0, (int64_t)fsize);
                }
                close(ffd);
#ifdef KORRA_TLS
                if (g_client_conn.is_tls && g_client_conn.tls) {
                    (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
                    gnutls_deinit(g_client_conn.tls);
                }
#endif
                graceful_close_fd(fd);
                _exit(0);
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
        g_client_conn.keep_alive = false;
        if (hn > 0 && (size_t)hn < sizeof(hdr) && net_write_all(fd, hdr, (size_t)hn) == hn) {
            stream_fd_to_client(fd, ffd, 0, (int64_t)fsize);
        }
        close(ffd);
        return;
    }

    /* ETag / 304 for fast thumbnail & preview caching */
    const char *svg_csp = (strcmp(mime, "image/svg+xml") == 0)
        ? "Content-Security-Policy: sandbox; default-src 'none'; style-src 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'self'\r\n"
        : "";
    char etag[96];
    snprintf(etag, sizeof(etag), "\"ph-%s%d-%" PRId64 "-%lld-%" PRIu64 "\"",
             is_sd ? "sd-" : "", kind, row.id, (long long)sb.st_mtime, slice_len);
    const char *inm = strcasestr(hdrs, "\r\nIf-None-Match:");
    if (inm) {
        inm += 16;
        while (*inm == ' ' || *inm == '\t') inm++;
        if (strncmp(inm, etag, strlen(etag)) == 0) {
            close(ffd);
            char ex[384];
            snprintf(ex, sizeof(ex), "ETag: %s\r\nCache-Control: private, max-age=604800\r\n%s", etag, svg_csp);
            send_http(fd, 304, "Not Modified", mime, ex, "", 0);
            return;
        }
    }

    /* Fast inline path for small thumbnails (<= 256 KiB): preserves Keep-Alive! */
    if (slice_len <= 262144ULL) {
        uint8_t *buf = malloc((size_t)slice_len);
        if (buf) {
            ssize_t rn = pread(ffd, buf, (size_t)slice_len, (off_t)slice_off);
            close(ffd);
            if (rn == (ssize_t)slice_len) {
                char ex[384];
                snprintf(ex, sizeof(ex), "ETag: %s\r\nCache-Control: private, max-age=604800\r\n%s", etag, svg_csp);
                send_http(fd, 200, "OK", mime, ex, buf, (size_t)slice_len);
                free(buf);
                return;
            }
            free(buf);
            send_http(fd, 500, "Error", "text/plain", NULL, "read error\n", 11);
            return;
        }
    }

    /* Zero-copy sendfile / fork-offload streaming for full previews */
    send_knowledge_file(fd, hdrs, ffd, mime, (int64_t)slice_off, (int64_t)slice_len);
}

static void handle_photos_rate(int fd, const char *body) {
    long id = 0, rating = 0, wx = -1;
    if (!json_get_int(body, "id", &id) || id <= 0 ||
        !json_get_int(body, "rating", &rating) || rating < -1 || rating > 5) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_params\"}");
        return;
    }
    web_photos_cfg_t cfg;
    web_photos_cfg_load(&cfg);
    bool write_xmp = json_get_int(body, "write_xmp", &wx) ? (wx != 0) : (cfg.auto_xmp != 0);

    char db_path[640];
    web_photos_db_path(db_path, sizeof(db_path));
    if (!korra_photos_set_rating(db_path, g_data_root, (int64_t)id, (int)rating, write_xmp)) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not_found\"}");
        return;
    }
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"id\":%ld,\"rating\":%ld,\"xmp\":%s}",
             id, rating, write_xmp ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static bool delete_one_photo_id(const char *db_path, int64_t id, bool *trashed_out) {
    korra_photo_row_t row;
    if (!korra_photos_get_by_id(db_path, id, &row)) return false;
    char full[PATH_MAX];
    if (!photo_resolve_jailed(row.rel_path, full, sizeof(full))) return false;
    struct stat lst;
    if (lstat(full, &lst) != 0 || !S_ISREG(lst.st_mode)) return false;
    char terr[64] = "";
    if (trash_move_path(full, NULL, 0, terr, sizeof(terr)) == 0) {
        if (trashed_out) *trashed_out = true;
    } else if (strcmp(terr, "outside_data_root") == 0) {
        if (unlink(full) != 0 && errno != ENOENT) return false;
    } else if (strcmp(terr, "not_found") != 0) {
        return false;
    }

    /* Move matching .xmp sidecar to Trash if it exists and is a regular file */
    const char *dot = strrchr(full, '.');
    const char *sl  = strrchr(full, '/');
    if (dot && (!sl || dot > sl)) {
        char xp[PATH_MAX];
        size_t slen = (size_t)(dot - full);
        if (slen + 5 < sizeof(xp)) {
            memcpy(xp, full, slen);
            memcpy(xp + slen, ".xmp", 5);
            if (lstat(xp, &lst) == 0 && S_ISREG(lst.st_mode)) {
                char xerr[64] = "";
                if (trash_move_path(xp, NULL, 0, xerr, sizeof(xerr)) != 0 &&
                    strcmp(xerr, "outside_data_root") == 0)
                    unlink(xp);
            }
        }
    }
    return korra_photos_delete_row(db_path, id);
}

static void handle_photos_delete(int fd, const char *body) {
    char db_path[640];
    web_photos_db_path(db_path, sizeof(db_path));

    long id = 0, del_rej = 0;
    int deleted = 0;
    bool trashed = false;
    if (json_get_int(body, "id", &id) && id > 0) {
        if (delete_one_photo_id(db_path, (int64_t)id, &trashed)) deleted = 1;
    } else if (json_get_int(body, "delete_rejected", &del_rej) && del_rej) {
        /* Batch-delete all photos flagged rating = -1 (Rejected) */
        char *j = korra_photos_list_json(db_path, 0, 0, 500, NULL, 0, -1, NULL, NULL);
        if (j) {
            const char *p = j;
            while ((p = strstr(p, "\"id\":")) != NULL) {
                p += 5;
                int64_t rid = strtoll(p, NULL, 10);
                if (rid > 0 && delete_one_photo_id(db_path, rid, &trashed)) deleted++;
            }
            free(j);
        }
    } else {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_id\"}");
        return;
    }

    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%d,\"trashed\":%s}", deleted, trashed ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static void handle_photos_delete_folder(int fd, const char *body) {
    char folder[384] = "";
    if (!json_get_str(body, "folder", folder, sizeof(folder)) || !folder[0] || folder[0] == '/' ||
        strstr(folder, "..") != NULL) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }
    size_t fl = strlen(folder);
    while (fl > 0 && folder[fl - 1] == '/') folder[--fl] = '\0';
    if (fl == 0) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }
    for (size_t i = 0; i < fl; i++) {
        if ((unsigned char)folder[i] < 0x20 || folder[i] == '\\') {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder\"}");
            return;
        }
    }

    char raw_full[PATH_MAX];
    int rn = snprintf(raw_full, sizeof(raw_full), "%s/%s", g_data_root, folder);
    if (rn <= 0 || (size_t)rn >= sizeof(raw_full)) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }
    struct stat lst;
    if (lstat(raw_full, &lst) != 0) {
        send_json(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"folder_not_found\"}");
        return;
    }
    if (S_ISLNK(lst.st_mode) || !S_ISDIR(lst.st_mode)) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"not_a_directory\"}");
        return;
    }

    char full[PATH_MAX];
    if (!photo_resolve_jailed(folder, full, sizeof(full))) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"invalid_folder\"}");
        return;
    }

    web_photos_cfg_t cfg;
    web_photos_cfg_load(&cfg);
    bool in_roots = false, is_root_dir = false;
    char roots_copy[512];
    snprintf(roots_copy, sizeof(roots_copy), "%s", cfg.roots);
    char *save = NULL;
    for (char *tok = strtok_r(roots_copy, ",;\r\n", &save); tok; tok = strtok_r(NULL, ",;\r\n", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        size_t tl = strlen(tok);
        while (tl > 1 && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t' || tok[tl - 1] == '/')) tok[--tl] = '\0';
        if (!tok[0]) continue;
        char rp_root[PATH_MAX];
        if (!realpath(tok, rp_root)) continue;
        size_t rl = strlen(rp_root);
        if (strcmp(full, rp_root) == 0) {
            in_roots = true;
            is_root_dir = true;
            break;
        }
        if (strncmp(full, rp_root, rl) == 0 && full[rl] == '/') {
            in_roots = true;
        }
    }
    if (!in_roots) {
        send_json(fd, 403, "Forbidden", "{\"ok\":false,\"error\":\"outside_photo_roots\"}");
        return;
    }

    char db_path[640];
    web_photos_db_path(db_path, sizeof(db_path));
    int deleted = 0;
    bool removed_dir = false, trashed = false;
    char tid[40] = "";

    if (is_root_dir) {
        /* Never delete a configured root directory itself or its subfolders; trash only photos directly inside it */
        DIR *d = opendir(full);
        if (!d) {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (!korra_photos_classify_ext(de->d_name, NULL, 0, NULL)) continue;
            char fpath[PATH_MAX];
            int fn = snprintf(fpath, sizeof(fpath), "%s/%s", full, de->d_name);
            if (fn <= 0 || (size_t)fn >= sizeof(fpath)) continue;
            struct stat fst;
            if (lstat(fpath, &fst) != 0 || !S_ISREG(fst.st_mode)) continue;
            char ferr[64] = "";
            bool ok = false;
            if (trash_move_path(fpath, NULL, 0, ferr, sizeof(ferr)) == 0) {
                trashed = true;
                ok = true;
            } else if (strcmp(ferr, "outside_data_root") == 0 && unlink(fpath) == 0) {
                ok = true;
            }
            if (ok) {
                const char *dot = strrchr(fpath, '.');
                const char *sl  = strrchr(fpath, '/');
                if (dot && (!sl || dot > sl)) {
                    char xp[PATH_MAX];
                    size_t slen = (size_t)(dot - fpath);
                    if (slen + 5 < sizeof(xp)) {
                        memcpy(xp, fpath, slen);
                        memcpy(xp + slen, ".xmp", 5);
                        if (lstat(xp, &fst) == 0 && S_ISREG(fst.st_mode)) {
                            char xerr[64] = "";
                            if (trash_move_path(xp, NULL, 0, xerr, sizeof(xerr)) != 0 &&
                                strcmp(xerr, "outside_data_root") == 0)
                                unlink(xp);
                        }
                    }
                }
            }
        }
        closedir(d);
        deleted = korra_photos_delete_folder_rows(db_path, folder, false);
    } else {
        char terr[64] = "";
        if (trash_move_path(full, tid, sizeof(tid), terr, sizeof(terr)) == 0) {
            trashed = true;
        } else if (strcmp(terr, "outside_data_root") == 0) {
            if (remove_tree_jailed(full, 0) != 0) {
                send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
                return;
            }
        } else {
            send_json(fd, 409, "Conflict", "{\"ok\":false,\"error\":\"delete_failed\"}");
            return;
        }
        removed_dir = true;
        deleted = korra_photos_delete_folder_rows(db_path, folder, true);
    }

    char out[192];
    if (trashed && tid[0])
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%d,\"removed_dir\":%s,\"trashed\":true,\"id\":\"%s\"}",
                 deleted > 0 ? deleted : 0, removed_dir ? "true" : "false", tid);
    else
        snprintf(out, sizeof(out), "{\"ok\":true,\"deleted\":%d,\"removed_dir\":%s,\"trashed\":%s}",
                 deleted > 0 ? deleted : 0, removed_dir ? "true" : "false", trashed ? "true" : "false");
    send_json(fd, 200, "OK", out);
}

static bool photos_dispatch(int cfd, const char *method, const char *target,
                            const char *qs, const char *hdrs, const char *body) {
    if (strncmp(target, "/api/photos/", 12) != 0) return false;
    if (!is_authenticated(hdrs)) {
        send_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"auth_required\"}");
        return true;
    }
    touch_web_activity();
    if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/status") == 0) {
        handle_photos_status(cfd, qs);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/photos/config") == 0) {
        if (photos_is_sd_source(qs) || photos_body_is_sd(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_source\"}");
            return true;
        }
        handle_photos_config(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/photos/rescan") == 0) {
        handle_photos_rescan(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/list") == 0) {
        handle_photos_list(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/buckets") == 0) {
        handle_photos_buckets(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/geo") == 0) {
        handle_photos_geo(cfd, qs);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/thumb") == 0) {
        handle_photos_media(cfd, qs, hdrs, 0);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/preview") == 0) {
        handle_photos_media(cfd, qs, hdrs, 1);
    } else if (strcmp(method, "GET") == 0 && strcmp(target, "/api/photos/original") == 0) {
        handle_photos_media(cfd, qs, hdrs, 2);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/photos/rate") == 0) {
        if (photos_is_sd_source(qs) || photos_body_is_sd(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_source\"}");
            return true;
        }
        handle_photos_rate(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/photos/delete") == 0) {
        if (photos_is_sd_source(qs) || photos_body_is_sd(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_source\"}");
            return true;
        }
        handle_photos_delete(cfd, body);
    } else if (strcmp(method, "POST") == 0 && strcmp(target, "/api/photos/delete-folder") == 0) {
        if (photos_is_sd_source(qs) || photos_body_is_sd(body)) {
            send_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"read_only_source\"}");
            return true;
        }
        handle_photos_delete_folder(cfd, body);
    } else {
        send_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"unknown_endpoint\"}");
    }
    return true;
}
