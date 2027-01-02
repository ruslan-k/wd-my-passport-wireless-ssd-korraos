/* KorraOS Debrid IMDb Watchlist / Public List Integration
 *
 * Fetches public IMDb watchlists (ur...) and custom lists (ls...) directly
 * from IMDb's public GraphQL endpoint (no API key or third-party proxy).
 * Config: 0600 <cfg_dir>/debrid/imdb.conf (IMDB_ID=...)
 * Cache:  0600 <data_root>/.korraos/debrid/imdb-watchlist.json
 */

#ifndef KORRA_DEBRID_IMDB_INC
#define KORRA_DEBRID_IMDB_INC

#define IMDB_WL_MAX_ITEMS   3000
#define IMDB_WL_PAGE_SIZE   750
#define IMDB_WL_MAX_PAGES   4
#define IMDB_WL_MAX_RESP    (2 * 1024 * 1024)
#define IMDB_WL_CACHE_MAX       (2 * 1024 * 1024)
#define IMDB_WL_SYNC_INTERVAL_S (30LL * 86400LL)
#define IMDB_WL_ENDPOINT        "https://api.graphql.imdb.com/"

static bool imdb_wl_is_stale(long long updated_at) {
    if (updated_at <= 0) return true;
    time_t now = time(NULL);
    if ((long long)now < 1700000000LL) return false;
    return ((long long)now - updated_at) >= IMDB_WL_SYNC_INTERVAL_S;
}

static const char *imdb_wl_endpoint(void) {
    const char *ov = getenv("KORRA_IMDB_API_URL");
    if (ov && (strncmp(ov, "http://127.0.0.1:", 17) == 0 ||
               strncmp(ov, "http://localhost:", 17) == 0)) {
        return ov;
    }
    return IMDB_WL_ENDPOINT;
}

static bool imdb_wl_url_allowed(const char *url) {
    if (!url) return false;
    return strcmp(url, imdb_wl_endpoint()) == 0;
}

static void imdb_wl_cfg_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/debrid", g_cfg_dir);
}

static void imdb_wl_cfg_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/debrid/imdb.conf", g_cfg_dir);
}

static void imdb_wl_cache_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid", g_data_root);
}

static void imdb_wl_cache_path(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/debrid/imdb-watchlist.json", g_data_root);
}

static bool imdb_wl_valid_token(const char *s, size_t len, char *out, size_t osz) {
    if (!s || len < 6 || len > 18 || osz < len + 1) return false;
    char c0 = (char)tolower((unsigned char)s[0]);
    char c1 = (char)tolower((unsigned char)s[1]);
    if (!((c0 == 'u' && c1 == 'r') || (c0 == 'l' && c1 == 's'))) return false;
    size_t digits = len - 2;
    if (digits < 4 || digits > 16) return false;
    for (size_t i = 2; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
    }
    out[0] = c0;
    out[1] = c1;
    memcpy(out + 2, s + 2, digits);
    out[len] = '\0';
    return true;
}

static bool imdb_wl_normalize_id(const char *raw, char *out, size_t osz) {
    if (!osz) return false;
    out[0] = '\0';
    if (!raw) return true;
    while (*raw && isspace((unsigned char)*raw)) raw++;
    size_t len = strlen(raw);
    while (len > 0 && isspace((unsigned char)raw[len - 1])) len--;
    if (len == 0) return true;
    if (len >= 512) return false;

    char buf[512];
    memcpy(buf, raw, len);
    buf[len] = '\0';

    if (strcasestr(buf, "imdb.com/") != NULL || strstr(buf, "://") != NULL) {
        const char *host = strstr(buf, "://");
        host = host ? host + 3 : buf;
        size_t hlen = strcspn(host, "/?#");
        bool imdb_host = (hlen == 8 && !strncasecmp(host, "imdb.com", 8)) ||
                         (hlen > 9 && !strncasecmp(host + hlen - 9, ".imdb.com", 9));
        if (!imdb_host) return false;
        const char *path = host + hlen;
        const char *m = strcasestr(path, "/user/");
        size_t skip = 6;
        if (!m) { m = strcasestr(path, "/list/"); skip = 6; }
        if (!m) return false;
        const char *tok = m + skip;
        size_t tlen = strcspn(tok, "/?# \t\r\n");
        if (!imdb_wl_valid_token(tok, tlen, out, osz)) return false;
        if ((out[0] == 'u' && m != strcasestr(path, "/user/")) ||
            (out[0] == 'l' && m != strcasestr(path, "/list/"))) {
            out[0] = '\0';
            return false;
        }
        return true;
    }
    return imdb_wl_valid_token(buf, len, out, osz);
}

static void imdb_wl_cfg_load(char *id_out, size_t sz) {
    if (!sz) return;
    id_out[0] = '\0';
    char path[600];
    imdb_wl_cfg_path(path, sizeof(path));
    FILE *f = fopen_nofollow_reg(path);
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "IMDB_ID=", 8) == 0) {
            char norm[32] = "";
            if (imdb_wl_normalize_id(line + 8, norm, sizeof(norm)) && norm[0]) {
                snprintf(id_out, sz, "%s", norm);
            }
            break;
        }
    }
    fclose(f);
}

static bool imdb_wl_cfg_save(const char *id) {
    char prev[32] = "";
    imdb_wl_cfg_load(prev, sizeof(prev));

    char path[600], cpath[600];
    imdb_wl_cfg_path(path, sizeof(path));
    imdb_wl_cache_path(cpath, sizeof(cpath));

    if (!id || !id[0]) {
        (void)unlink(path);
        (void)unlink(cpath);
        return true;
    }

    char dir[544], tmp[640];
    imdb_wl_cfg_dir(dir, sizeof(dir));
    mkdir(dir, 0700);
    chmod(dir, 0700);
    chown_to_korra_user(dir);
    snprintf(tmp, sizeof(tmp), "%s/.imdb.conf.tmp.%d", dir, (int)getpid());

    char buf[96];
    int bl = snprintf(buf, sizeof(buf), "IMDB_ID=%.31s\n", id);
    if (bl <= 0 || (size_t)bl >= sizeof(buf)) return false;

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    bool ok = (write_all(fd, buf, (size_t)bl) == bl);
    if (fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    chmod(path, 0600);
    chown_to_korra_user(path);

    if (strcmp(prev, id) != 0) (void)unlink(cpath);
    return true;
}

static const char *imdb_wl_map_kind(const char *ttype) {
    if (!ttype || !ttype[0]) return "movie";
    if (strcmp(ttype, "tvSeries") == 0 ||
        strcmp(ttype, "tvMiniSeries") == 0 ||
        strcmp(ttype, "podcastSeries") == 0)
        return "series";
    if (strcmp(ttype, "movie") == 0 ||
        strcmp(ttype, "tvMovie") == 0 ||
        strcmp(ttype, "short") == 0 ||
        strcmp(ttype, "tvShort") == 0 ||
        strcmp(ttype, "video") == 0 ||
        strcmp(ttype, "tvSpecial") == 0)
        return "movie";
    return "other";
}

static bool imdb_wl_valid_tt(const char *s) {
    if (!s || s[0] != 't' || s[1] != 't') return false;
    size_t n = 0;
    for (const char *p = s + 2; *p; p++, n++) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return n >= 4 && n <= 16;
}

static bool imdb_wl_has_tt(char (*seen)[20], int count, const char *tt) {
    for (int i = 0; i < count; i++) {
        if (strcmp(seen[i], tt) == 0) return true;
    }
    return false;
}

static bool imdb_wl_buf_grow(char **buf, size_t *cap, size_t used, size_t need) {
    if (used + need <= *cap) return true;
    size_t nc = *cap ? *cap : 16384;
    while (nc < used + need) {
        if (nc >= IMDB_WL_CACHE_MAX) return false;
        nc *= 2;
        if (nc > IMDB_WL_CACHE_MAX) nc = IMDB_WL_CACHE_MAX;
    }
    if (used + need > nc) return false;
    char *nb = realloc(*buf, nc);
    if (!nb) return false;
    *buf = nb;
    *cap = nc;
    return true;
}

static bool imdb_wl_fetch_remote(const char *imdb_id, char **json_out, size_t *json_len_out,
                                 int *http_status_out, char *err_out, size_t esz) {
    *json_out = NULL;
    *json_len_out = 0;
    *http_status_out = 502;
    if (esz) err_out[0] = '\0';

    bool is_list = (imdb_id[0] == 'l' && imdb_id[1] == 's');
    const char *ep = imdb_wl_endpoint();
    const char *hdr =
        "Content-Type: application/json\r\n"
        "x-imdb-client-name: imdb-next-desktop\r\n"
        "User-Agent: Mozilla/5.0\r\n";

    static const char q_wl[] =
        "query WatchListPage($id: ID!, $first: Int!, $after: String) {"
        " predefinedList(classType: WATCH_LIST, userId: $id) {"
        "  id visibility { id }"
        "  titleListItemSearch(first: $first, after: $after, sort: { by: LIST_ORDER, order: DESC }) {"
        "   total pageInfo { hasNextPage endCursor }"
        "   edges { node { createdDate } listItem: title {"
        "    id titleText { text } originalTitleText { text } titleType { id }"
        "    releaseYear { year } ratingsSummary { aggregateRating }"
        "    titleGenres { genres { genre { text } } } runtime { seconds }"
        "   } }"
        "  }"
        " }"
        "}";

    static const char q_ls[] =
        "query ListPage($id: ID!, $first: Int!, $after: String) {"
        " list(id: $id) {"
        "  id name { originalText } visibility { id }"
        "  titleListItemSearch(first: $first, after: $after, sort: { by: LIST_ORDER, order: DESC }) {"
        "   total pageInfo { hasNextPage endCursor }"
        "   edges { node { createdDate } listItem: title {"
        "    id titleText { text } originalTitleText { text } titleType { id }"
        "    releaseYear { year } ratingsSummary { aggregateRating }"
        "    titleGenres { genres { genre { text } } } runtime { seconds }"
        "   } }"
        "  }"
        " }"
        "}";

    char (*seen)[20] = calloc(IMDB_WL_MAX_ITEMS, sizeof(*seen));
    char *items = malloc(16384);
    if (!seen || !items) {
        free(seen);
        free(items);
        snprintf(err_out, esz, "oom");
        return false;
    }
    size_t items_cap = 16384, items_len = 0;
    items[0] = '\0';
    int nitems = 0, total = 0;
    bool truncated = false;
    char list_id[32] = "";
    char list_name[160] = "";
    char cursor[1024] = "";

    for (int page = 0; page < IMDB_WL_MAX_PAGES; page++) {
        char req_body[4096];
        int rbn;
        if (page == 0 || !cursor[0]) {
            rbn = snprintf(req_body, sizeof(req_body),
                "{\"operationName\":\"%s\",\"query\":\"%s\",\"variables\":{\"id\":\"%.31s\",\"first\":%d}}",
                is_list ? "ListPage" : "WatchListPage",
                is_list ? q_ls : q_wl,
                imdb_id, IMDB_WL_PAGE_SIZE);
        } else {
            char ecursor[2048];
            json_escape(cursor, ecursor, sizeof(ecursor));
            rbn = snprintf(req_body, sizeof(req_body),
                "{\"operationName\":\"%s\",\"query\":\"%s\",\"variables\":{\"id\":\"%.31s\",\"first\":%d,\"after\":\"%s\"}}",
                is_list ? "ListPage" : "WatchListPage",
                is_list ? q_ls : q_wl,
                imdb_id, IMDB_WL_PAGE_SIZE, ecursor);
        }
        if (rbn <= 0 || (size_t)rbn >= sizeof(req_body)) {
            free(seen);
            free(items);
            snprintf(err_out, esz, "request_too_large");
            return false;
        }

        size_t rlen = 0;
        int code = 0;
        char req_err[128] = "";
        uint8_t *resp = korra_http_req("POST", ep, hdr,
                                       (const uint8_t *)req_body, (size_t)rbn,
                                       IMDB_WL_MAX_RESP, &rlen, &code, NULL, 0,
                                       true, imdb_wl_url_allowed,
                                       req_err, sizeof(req_err));
        if (!resp) {
            free(seen);
            free(items);
            *http_status_out = 502;
            snprintf(err_out, esz, "%s", req_err[0] ? req_err : "fetch_failed");
            return false;
        }
        if (code != 200) {
            free(resp);
            free(seen);
            free(items);
            *http_status_out = 502;
            snprintf(err_out, esz, "http_%d", code);
            return false;
        }

        const char *rstr = (const char *)resp;
        const char *rend = rstr + rlen;

        bool has_forbidden = false, has_not_found = false;
        const char *ee = NULL;
        const char *errs_v = srec_j_find_val(rstr, rend, "errors", &ee);
        if (errs_v && *errs_v == '[') {
            const char *it_e = NULL;
            for (const char *it = vj_arr_first(errs_v, ee, &it_e); it; it = vj_arr_next(it_e, ee, &it_e)) {
                char msg[256] = "", ecode[64] = "";
                const char *xe = NULL, *ext = srec_j_find_val(it, it_e, "extensions", &xe);
                if (ext && *ext == '{') (void)srec_j_str(ext, xe, "code", ecode, sizeof(ecode));
                (void)srec_j_str(it, it_e, "message", msg, sizeof(msg));
                if (strcasestr(ecode, "FORBIDDEN") || strcasestr(msg, "forbidden") || strcasestr(msg, "private"))
                    has_forbidden = true;
                if (strcasestr(ecode, "RESOURCE_NOT_FOUND") || strcasestr(ecode, "BAD_USER_INPUT"))
                    has_not_found = true;
            }
        }

        const char *de = NULL;
        const char *data_v = srec_j_find_val(rstr, rend, "data", &de);
        const char *ce = NULL;
        const char *cont = (data_v && *data_v == '{')
            ? srec_j_find_val(data_v, de, is_list ? "list" : "predefinedList", &ce)
            : NULL;

        char vis_id[32] = "";
        if (cont && *cont == '{') {
            const char *ve = NULL, *vis = srec_j_find_val(cont, ce, "visibility", &ve);
            if (vis && *vis == '{') (void)srec_j_str(vis, ve, "id", vis_id, sizeof(vis_id));
        }
        if (strcmp(vis_id, "PRIVATE") == 0 || has_forbidden) {
            free(resp);
            free(seen);
            free(items);
            *http_status_out = 403;
            snprintf(err_out, esz, "private_list");
            return false;
        }
        if (!cont || *cont == 'n') {
            free(resp);
            free(seen);
            free(items);
            if (has_not_found || (cont && *cont == 'n')) {
                *http_status_out = 404;
                snprintf(err_out, esz, "not_found");
            } else {
                *http_status_out = 502;
                snprintf(err_out, esz, "bad_response");
            }
            return false;
        }
        if (*cont != '{') {
            free(resp);
            free(seen);
            free(items);
            *http_status_out = 502;
            snprintf(err_out, esz, "bad_response");
            return false;
        }

        if (!list_id[0]) (void)srec_j_str(cont, ce, "id", list_id, sizeof(list_id));
        if (is_list && !list_name[0]) {
            const char *ne = NULL, *nobj = srec_j_find_val(cont, ce, "name", &ne);
            if (nobj && *nobj == '{') (void)srec_j_str(nobj, ne, "originalText", list_name, sizeof(list_name));
        }

        const char *se = NULL;
        const char *srch = srec_j_find_val(cont, ce, "titleListItemSearch", &se);
        if (!srch || *srch != '{') {
            free(resp);
            free(seen);
            free(items);
            *http_status_out = 502;
            snprintf(err_out, esz, "bad_response");
            return false;
        }
        double tot_d = 0;
        if (srec_j_num(srch, se, "total", &tot_d) && tot_d > total) total = (int)tot_d;

        const char *ege = NULL;
        const char *edges = srec_j_find_val(srch, se, "edges", &ege);
        if (edges && *edges == '[') {
            const char *edge_e = NULL;
            for (const char *edge = vj_arr_first(edges, ege, &edge_e); edge; edge = vj_arr_next(edge_e, ege, &edge_e)) {
                if (nitems >= IMDB_WL_MAX_ITEMS) { truncated = true; break; }
                const char *lie = NULL;
                const char *li = srec_j_find_val(edge, edge_e, "listItem", &lie);
                if (!li || *li != '{') continue;

                char tt[20] = "", title[256] = "", orig[256] = "", ttype[40] = "";
                if (!srec_j_str(li, lie, "id", tt, sizeof(tt)) || !imdb_wl_valid_tt(tt)) continue;
                if (imdb_wl_has_tt(seen, nitems, tt)) continue;

                const char *tte = NULL, *tto = srec_j_find_val(li, lie, "titleText", &tte);
                if (!tto || *tto != '{' || !srec_j_str(tto, tte, "text", title, sizeof(title)) || !title[0])
                    continue;

                const char *ote = NULL, *oto = srec_j_find_val(li, lie, "originalTitleText", &ote);
                if (oto && *oto == '{') {
                    (void)srec_j_str(oto, ote, "text", orig, sizeof(orig));
                    if (orig[0] && strcasecmp(orig, title) == 0) orig[0] = '\0';
                }

                const char *tpe = NULL, *tpo = srec_j_find_val(li, lie, "titleType", &tpe);
                if (tpo && *tpo == '{') (void)srec_j_str(tpo, tpe, "id", ttype, sizeof(ttype));
                const char *kind = imdb_wl_map_kind(ttype);

                int year = 0, runtime = 0;
                double rating = 0.0;
                const char *ye = NULL, *yo = srec_j_find_val(li, lie, "releaseYear", &ye);
                if (yo && *yo == '{') { double d = 0; if (srec_j_num(yo, ye, "year", &d) && d > 1800 && d < 2200) year = (int)d; }
                const char *re = NULL, *ro = srec_j_find_val(li, lie, "ratingsSummary", &re);
                if (ro && *ro == '{') { double d = 0; if (srec_j_num(ro, re, "aggregateRating", &d) && d > 0.0 && d <= 10.0) rating = d; }
                const char *rte = NULL, *rto = srec_j_find_val(li, lie, "runtime", &rte);
                if (rto && *rto == '{') { double d = 0; if (srec_j_num(rto, rte, "seconds", &d) && d > 0.0) runtime = (int)d; }

                char added[12] = "";
                const char *nde = NULL, *nd = srec_j_find_val(edge, edge_e, "node", &nde);
                if (nd && *nd == '{') {
                    char cdt[40] = "";
                    if (srec_j_str(nd, nde, "createdDate", cdt, sizeof(cdt)) && strlen(cdt) >= 10 &&
                        isdigit((unsigned char)cdt[0]) && cdt[4] == '-' && cdt[7] == '-') {
                        memcpy(added, cdt, 10);
                        added[10] = '\0';
                    }
                }

                char genres[128] = "";
                size_t gw = 0;
                int ng = 0;
                const char *tge = NULL, *tgo = srec_j_find_val(li, lie, "titleGenres", &tge);
                if (tgo && *tgo == '{') {
                    const char *gae = NULL, *ga = srec_j_find_val(tgo, tge, "genres", &gae);
                    if (ga && *ga == '[') {
                        const char *gle = NULL;
                        for (const char *gl = vj_arr_first(ga, gae, &gle); gl && ng < 3; gl = vj_arr_next(gle, gae, &gle)) {
                            const char *ge2 = NULL, *go2 = srec_j_find_val(gl, gle, "genre", &ge2);
                            char gn[48] = "";
                            if (go2 && *go2 == '{' && srec_j_str(go2, ge2, "text", gn, sizeof(gn)) && gn[0]) {
                                size_t gnl = strlen(gn);
                                if (gw + (ng ? 2 : 0) + gnl + 1 < sizeof(genres)) {
                                    if (ng) { genres[gw++] = ','; genres[gw++] = ' '; }
                                    memcpy(genres + gw, gn, gnl);
                                    gw += gnl;
                                    genres[gw] = '\0';
                                    ng++;
                                }
                            }
                        }
                    }
                }

                char etitle[520], eorig[520], egen[260];
                json_escape(title, etitle, sizeof(etitle));
                json_escape(orig, eorig, sizeof(eorig));
                json_escape(genres, egen, sizeof(egen));

                char row_buf[1600];
                int rn = snprintf(row_buf, sizeof(row_buf),
                    "%s{\"id\":\"%s\",\"title\":\"%s\",\"orig\":\"%s\",\"kind\":\"%s\","
                    "\"year\":%d,\"rating\":%.1f,\"genres\":\"%s\",\"runtime\":%d,\"added\":\"%s\"}",
                    nitems ? "," : "", tt, etitle, eorig, kind, year, rating, egen, runtime, added);
                if (rn <= 0 || (size_t)rn >= sizeof(row_buf)) continue;
                if (!imdb_wl_buf_grow(&items, &items_cap, items_len, (size_t)rn + 1)) {
                    truncated = true;
                    break;
                }
                memcpy(items + items_len, row_buf, (size_t)rn);
                items_len += (size_t)rn;
                items[items_len] = '\0';
                snprintf(seen[nitems], sizeof(seen[nitems]), "%s", tt);
                nitems++;
            }
        }

        char has_next_s[16] = "", next_cursor[1024] = "";
        const char *pie = NULL, *pi = srec_j_find_val(srch, se, "pageInfo", &pie);
        if (pi && *pi == '{') {
            (void)srec_j_str(pi, pie, "hasNextPage", has_next_s, sizeof(has_next_s));
            (void)srec_j_str(pi, pie, "endCursor", next_cursor, sizeof(next_cursor));
        }
        bool has_next = (strcmp(has_next_s, "true") == 0 && next_cursor[0] != '\0');
        free(resp);

        if (!has_next || truncated) break;
        if (page + 1 >= IMDB_WL_MAX_PAGES) { truncated = true; break; }
        snprintf(cursor, sizeof(cursor), "%s", next_cursor);
    }

    free(seen);

    if (total < nitems) total = nitems;
    char elname[340], elid[64], eiid[64];
    json_escape(list_name, elname, sizeof(elname));
    json_escape(list_id, elid, sizeof(elid));
    json_escape(imdb_id, eiid, sizeof(eiid));

    size_t out_cap = items_len + 640;
    char *out = malloc(out_cap);
    if (!out) {
        free(items);
        snprintf(err_out, esz, "oom");
        return false;
    }
    int ol = snprintf(out, out_cap,
        "{\"ok\":true,\"imdb_id\":\"%s\",\"list_id\":\"%s\",\"list_name\":\"%s\","
        "\"cached\":true,\"updated_at\":%lld,\"total\":%d,\"count\":%d,"
        "\"truncated\":%s,\"items\":[%s]}",
        eiid, elid, elname, (long long)time(NULL), total, nitems,
        truncated ? "true" : "false", items);
    free(items);
    if (ol <= 0 || (size_t)ol >= out_cap) {
        free(out);
        snprintf(err_out, esz, "oom");
        return false;
    }

    /* Persist cache atomically on SSD (0600) */
    char cdir[544], cpath[600], ctmp[640];
    imdb_wl_cache_dir(cdir, sizeof(cdir));
    mkdir_p_simple(cdir, 0700);
    imdb_wl_cache_path(cpath, sizeof(cpath));
    snprintf(ctmp, sizeof(ctmp), "%s.tmp.%d", cpath, (int)getpid());
    int cfd = open(ctmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (cfd >= 0) {
        bool wok = (write_all(cfd, out, (size_t)ol) == ol);
        if (fsync(cfd) != 0) wok = false;
        if (close(cfd) != 0) wok = false;
        if (wok) (void)rename(ctmp, cpath);
        else (void)unlink(ctmp);
    }

    *json_out = out;
    *json_len_out = (size_t)ol;
    *http_status_out = 200;
    return true;
}

static void handle_debrid_watchlist_get(int fd, const char *qs) {
    char sum_s[8] = "";
    bool summary = (qs && query_param(qs, "summary", sum_s, sizeof(sum_s)) && strcmp(sum_s, "1") == 0);

    char imdb_id[32] = "";
    imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));
    if (!imdb_id[0]) {
        send_json(fd, 200, "OK", summary
            ? "{\"ok\":true,\"imdb_id\":\"\",\"list_name\":\"\",\"cached\":false,\"stale\":false,\"count\":0,\"total\":0,\"updated_at\":0}"
            : "{\"ok\":true,\"imdb_id\":\"\",\"cached\":false,\"stale\":false,\"count\":0,\"total\":0,\"updated_at\":0,\"items\":[]}");
        return;
    }

    char cpath[600];
    imdb_wl_cache_path(cpath, sizeof(cpath));
    struct stat st;
    if (stat(cpath, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 2 && st.st_size <= IMDB_WL_CACHE_MAX) {
        int cfd = open(cpath, O_RDONLY | O_NOFOLLOW);
        if (cfd >= 0) {
            char *buf = malloc((size_t)st.st_size + 1);
            if (buf) {
                ssize_t nr = read(cfd, buf, (size_t)st.st_size);
                close(cfd);
                if (nr > 0) {
                    buf[nr] = '\0';
                    const char *end = buf + nr;
                    char cid[32] = "";
                    if (srec_j_str(buf, end, "imdb_id", cid, sizeof(cid)) && strcmp(cid, imdb_id) == 0) {
                        double upd = 0;
                        (void)srec_j_num(buf, end, "updated_at", &upd);
                        bool stale = imdb_wl_is_stale((long long)upd);
                        if (summary) {
                            double cnt = 0, tot = 0;
                            char lname[160] = "", elname[340] = "", out[580];
                            (void)srec_j_num(buf, end, "count", &cnt);
                            (void)srec_j_num(buf, end, "total", &tot);
                            (void)srec_j_str(buf, end, "list_name", lname, sizeof(lname));
                            json_escape(lname, elname, sizeof(elname));
                            snprintf(out, sizeof(out),
                                "{\"ok\":true,\"imdb_id\":\"%s\",\"list_name\":\"%s\","
                                "\"cached\":true,\"stale\":%s,\"count\":%d,\"total\":%d,\"updated_at\":%lld}",
                                imdb_id, elname, stale ? "true" : "false", (int)cnt, (int)tot, (long long)upd);
                            free(buf);
                            send_json(fd, 200, "OK", out);
                            return;
                        }
                        size_t trim_len = (size_t)nr;
                        while (trim_len > 0 && (buf[trim_len - 1] == ' ' || buf[trim_len - 1] == '\t' ||
                                                buf[trim_len - 1] == '\r' || buf[trim_len - 1] == '\n'))
                            trim_len--;
                        if (trim_len > 1 && buf[trim_len - 1] == '}') {
                            const char *tail = stale ? ",\"stale\":true}" : ",\"stale\":false}";
                            size_t tlen = strlen(tail);
                            char *out = malloc(trim_len - 1 + tlen + 1);
                            if (out) {
                                memcpy(out, buf, trim_len - 1);
                                memcpy(out + trim_len - 1, tail, tlen + 1);
                                free(buf);
                                send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, out, trim_len - 1 + tlen);
                                free(out);
                                return;
                            }
                        }
                        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, buf, (size_t)nr);
                        free(buf);
                        return;
                    }
                }
                free(buf);
            } else {
                close(cfd);
            }
        }
    }

    char out[240];
    snprintf(out, sizeof(out), summary
        ? "{\"ok\":true,\"imdb_id\":\"%s\",\"list_name\":\"\",\"cached\":false,\"stale\":true,\"count\":0,\"total\":0,\"updated_at\":0}"
        : "{\"ok\":true,\"imdb_id\":\"%s\",\"cached\":false,\"stale\":true,\"count\":0,\"total\":0,\"updated_at\":0,\"items\":[]}",
        imdb_id);
    send_json(fd, 200, "OK", out);
}

static void handle_debrid_watchlist_config(int fd, const char *body) {
    char raw_id[520] = "", norm[32] = "";
    if (!body || !json_get_str(body, "imdb_id", raw_id, sizeof(raw_id))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_imdb_id\"}");
        return;
    }
    if (!imdb_wl_normalize_id(raw_id, norm, sizeof(norm))) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_imdb_id\"}");
        return;
    }
    if (!imdb_wl_cfg_save(norm)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    char out[96];
    snprintf(out, sizeof(out), "{\"ok\":true,\"imdb_id\":\"%s\"}", norm);
    send_json(fd, 200, "OK", out);
}

static void handle_debrid_watchlist_refresh(int fd, const char *body) {
    char imdb_id[32] = "";
    char raw_id[520] = "";
    if (body && json_get_str(body, "imdb_id", raw_id, sizeof(raw_id))) {
        if (!imdb_wl_normalize_id(raw_id, imdb_id, sizeof(imdb_id))) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid_imdb_id\"}");
            return;
        }
        if (!imdb_id[0]) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"imdb_not_configured\"}");
            return;
        }
        if (!imdb_wl_cfg_save(imdb_id)) {
            send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
            return;
        }
    } else {
        imdb_wl_cfg_load(imdb_id, sizeof(imdb_id));
        if (!imdb_id[0]) {
            send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"imdb_not_configured\"}");
            return;
        }
    }

    bool in_worker = false;
    if (fd == g_client_conn.fd) {
        reap_workers();
        if (g_active_workers >= MAX_STREAM_WORKERS) {
            send_json(fd, 503, "Service Unavailable", "{\"ok\":false,\"error\":\"server_busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid > 0) {
            register_worker_pid(pid);
            g_client_conn.handed_off = true;
            return;
        } else if (pid < 0) {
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
    int http_st = 502;
    char err[128] = "";
    if (imdb_wl_fetch_remote(imdb_id, &json, &jlen, &http_st, err, sizeof(err))) {
        send_http(fd, 200, "OK", "application/json; charset=utf-8", NULL, json, jlen);
        free(json);
    } else {
        char eerr[260], out[384];
        json_escape(err[0] ? err : "fetch_failed", eerr, sizeof(eerr));
        snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"%s\",\"imdb_id\":\"%s\"}", eerr, imdb_id);
        const char *st_txt = http_st == 403 ? "Forbidden" : http_st == 404 ? "Not Found" : "Bad Gateway";
        send_json(fd, http_st, st_txt, out);
    }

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

#endif /* KORRA_DEBRID_IMDB_INC */
