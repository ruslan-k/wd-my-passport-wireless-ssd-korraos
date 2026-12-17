/* Komga reader subset. One comic/PDF is one series with one book; IDs survive rescans. */
#define KG_LIBRARY "{\"id\":\"books\",\"name\":\"KorraOS Comics & PDF\",\"root\":\"/Books\",\"unavailable\":false," \
    "\"scanInterval\":\"DISABLED\",\"scanOnStartup\":true,\"scanCbx\":true,\"scanPdf\":true,\"scanEpub\":false," \
    "\"scanDirectoryExclusions\":[],\"scanForceModifiedTime\":false,\"seriesCover\":\"FIRST\",\"oneshotsDirectory\":null," \
    "\"hashFiles\":false,\"hashPages\":false,\"hashKoreader\":true,\"analyzeDimensions\":true,\"repairExtensions\":false," \
    "\"convertToCbz\":false,\"emptyTrashAfterScan\":false,\"importComicInfoBook\":false,\"importComicInfoSeries\":false," \
    "\"importComicInfoCollection\":false,\"importComicInfoReadList\":false,\"importComicInfoSeriesAppendVolume\":false," \
    "\"importEpubBook\":false,\"importEpubSeries\":false,\"importMylarSeries\":false,\"importLocalArtwork\":false,\"importBarcodeIsbn\":false}"
#define KG_SORT "{\"empty\":false,\"sorted\":true,\"unsorted\":false}"

static bool kg_is_pdf(const korra_book_t *b) { return !strcasecmp(b->fmt, "pdf"); }
static bool kg_has_book(const korra_book_t *b) { return b->pages > 0 || kg_is_pdf(b); }

static bool kg_save(const korra_book_t *b, int page, bool finished) {
    if (!finished && page <= 0) return books_prog_remove(b->id);
    const book_prog_t *prev = books_prog_find(b->id);
    int total = b->pages ? (int)b->pages : (prev && prev->total > 0 ? prev->total : 0);
    if (finished && total > 0) page = total;
    else if (page < 1) page = 1;
    double pct = finished ? 1.0 : (total > 0 ? (double)page / total : 0.01);
    if (pct > 1.0) pct = 1.0;
    book_prog_t rec = { .page = page, .total = total, .pct = pct,
                        .finished = finished || (total > 0 && page >= total),
                        .updated_at = (long)time(NULL) };
    memcpy(rec.id, b->id, sizeof(rec.id));
    return books_prog_store(rec);
}

static const char *kg_progress(const korra_book_t *b, char *out, size_t size) {
    const book_prog_t *p = books_prog_find(b->id);
    if (!p || (!p->finished && p->page < 1)) return "null";
    char dt[32];
    iso8601_utc(p->updated_at, dt, sizeof(dt));
    int pg = p->page > 0 ? p->page : 1;
    if (b->pages && (p->finished || pg > (int)b->pages)) pg = (int)b->pages;
    snprintf(out, size, "{\"page\":%d,\"completed\":%s,\"readDate\":\"%s\",\"created\":\"%s\",\"lastModified\":\"%s\","
             "\"deviceId\":\"korraos\",\"deviceName\":\"KorraOS\"}",
             pg, p->finished ? "true" : "false", dt, dt, dt);
    return out;
}

static bool kg_item(char **buf, size_t *len, size_t *cap, const korra_book_t *b, bool series) {
    char title[1600], dt[32], progress[300];
    json_escape(b->title, title, sizeof(title));
    iso8601_utc(b->mtime, dt, sizeof(dt));
    if (!json_append_fmt(buf, len, cap,
        "{\"id\":\"%s\",\"libraryId\":\"books\",\"name\":\"%s\",\"url\":\"/Books/%s.%s\",\"deleted\":false,\"oneshot\":true,"
        "\"created\":\"%s\",\"lastModified\":\"%s\",\"fileLastModified\":\"%s\",\"metadata\":{\"title\":\"%s\",\"titleLock\":false,"
        "\"summary\":\"\",\"summaryLock\":false,\"tags\":[],\"tagsLock\":false,\"links\":[],\"linksLock\":false,"
        "\"created\":\"%s\",\"lastModified\":\"%s\",", b->id, title, b->id, b->fmt, dt, dt, dt, title, dt, dt)) return false;
    if (series) {
        const book_prog_t *p = books_prog_find(b->id);
        int done = p && p->finished, active = !done && p && p->page > 0;
        return json_append_fmt(buf, len, cap,
            "\"titleSort\":\"%s\",\"titleSortLock\":false,\"alternateTitles\":[],\"alternateTitlesLock\":false,"
            "\"status\":\"ENDED\",\"statusLock\":false,\"publisher\":\"\",\"publisherLock\":false,\"ageRating\":null,\"ageRatingLock\":false,"
            "\"readingDirection\":\"LEFT_TO_RIGHT\",\"readingDirectionLock\":false,\"language\":\"\",\"languageLock\":false,"
            "\"genres\":[],\"genresLock\":false,\"sharingLabels\":[],\"sharingLabelsLock\":false,\"totalBookCount\":1,\"totalBookCountLock\":false},"
            "\"booksMetadata\":{\"authors\":[],\"tags\":[],\"releaseDate\":null,\"summary\":\"\",\"summaryNumber\":\"\",\"created\":\"%s\",\"lastModified\":\"%s\"},"
            "\"booksCount\":1,\"booksReadCount\":%d,\"booksUnreadCount\":%d,\"booksInProgressCount\":%d}",
            title, dt, dt, done, !done && !active, active);
    }
    return json_append_fmt(buf, len, cap,
        "\"number\":\"1\",\"numberLock\":false,\"numberSort\":1,\"numberSortLock\":false,\"authors\":[],\"authorsLock\":false,"
        "\"isbn\":\"\",\"isbnLock\":false,\"releaseDate\":null,\"releaseDateLock\":false},"
        "\"seriesId\":\"%s\",\"seriesTitle\":\"%s\",\"number\":1,\"sizeBytes\":%llu,\"size\":\"%llu B\",\"fileHash\":\"\","
        "\"media\":{\"status\":\"READY\",\"mediaType\":\"%s\",\"pagesCount\":%u,\"mediaProfile\":\"%s\",\"comment\":\"\","
        "\"epubDivinaCompatible\":false,\"epubIsKepub\":false},\"readProgress\":%s}",
        b->id, title, (unsigned long long)b->size, (unsigned long long)b->size,
        kg_is_pdf(b) ? "application/pdf" : !strcasecmp(b->fmt, "cbr") ? "application/x-rar-compressed" : "application/zip",
        b->pages, kg_is_pdf(b) ? "PDF" : "DIVINA", kg_progress(b, progress, sizeof(progress)));
}

static void kg_result(int fd, const korra_book_t *items, bool series, size_t n, size_t total, size_t page, size_t size) {
    size_t len = 0, cap = 4096;
    char *buf = malloc(cap);
    bool ok = buf && (!size || json_append_fmt(&buf, &len, &cap, "{\"content\":["));
    for (size_t i = 0; ok && i < n; i++) {
        ok = (!i || json_append_fmt(&buf, &len, &cap, ",")) && kg_item(&buf, &len, &cap, &items[i], series);
    }
    if (ok && size) ok = json_append_fmt(&buf, &len, &cap,
        "],\"totalElements\":%zu,\"totalPages\":%zu,\"number\":%zu,\"size\":%zu,\"numberOfElements\":%zu,"
        "\"first\":%s,\"last\":%s,\"empty\":%s,\"sort\":" KG_SORT ",\"pageable\":{\"sort\":" KG_SORT ","
        "\"pageNumber\":%zu,\"pageSize\":%zu,\"offset\":%zu,\"paged\":true,\"unpaged\":false}}",
        total, (total+size-1)/size, page, size, n, page ? "false":"true", page*size+n >= total ? "true":"false",
        n ? "false":"true", page, size, page*size);
    if (ok) send_json(fd, 200, "OK", buf);
    else send_json(fd, 500, "Error", "{}");
    free(buf);
}

static void handle_komga(int fd, const char *method, const char *path, const char *qs,
                         const char *hdrs, const char *body, uint32_t ip) {
    web_books_cfg_t cfg;
    web_books_cfg_load(&cfg);
    if (!cfg.opds_enabled) goto missing;
    bool rl = false;
    if (!check_basic_or_cookie_auth(hdrs, ip, "komga", &rl)) {
        if (rl) send_json(fd, 429, "Too Many Requests", "{}");
        else send_http(fd, 401, "Unauthorized", "application/json", "WWW-Authenticate: Basic realm=\"KorraOS Comics\"\r\n", "{}", 2);
        return;
    }
    bool get = !strcmp(method, "GET"), post = !strcmp(method, "POST");
    if (get && !strcmp(path, "users/me")) {
        send_json(fd, 200, "OK", "{\"id\":\"reader\",\"email\":\"reader@korraos.local\",\"roles\":[\"USER\",\"FILE_DOWNLOAD\","
            "\"PAGE_STREAMING\"],\"sharedAllLibraries\":true,\"sharedLibrariesIds\":[],\"labelsAllow\":[],\"labelsExclude\":[],\"ageRestriction\":null}");
        return;
    }
    if (get && !strcmp(path, "libraries")) { send_json(fd, 200, "OK", "[" KG_LIBRARY "]"); return; }
    if (get && !strcmp(path, "libraries/books")) { send_json(fd, 200, "OK", KG_LIBRARY); return; }
    if (get && (!strcmp(path,"tags") || !strcmp(path,"genres") || !strcmp(path,"publishers") ||
                !strcmp(path,"authors") || !strcmp(path,"languages") || !strcmp(path,"age-ratings"))) {
        send_json(fd, 200, "OK", "[]"); return;
    }
    if ((get || post) && (!strcmp(path,"collections") || !strcmp(path,"readlists") ||
        !strcmp(path,"collections/list") || !strcmp(path,"readlists/list"))) {
        kg_result(fd, NULL, false, 0, 0, 0, 20); return;
    }
    bool series = !strncmp(path, "series", 6);
    if (!series && strncmp(path, "books", 5)) goto missing;
    const char *tail = path + (series ? 6 : 5);
    char cache[540];
    web_books_cache_dir(cache, sizeof(cache));
    books_prog_ensure_loaded();
    bool deck = !strcmp(tail, "/ondeck");
    if ((get && (!*tail || deck || !strcmp(tail,"/new") || !strcmp(tail,"/updated") || !strcmp(tail,"/latest"))) ||
        ((get || post) && !strcmp(tail,"/list"))) {
        char q[256] = "", pg[24] = "0", sz[24] = "20", sort[96] = "", status[40] = "", unpaged[12] = "";
        query_param(qs, "page", pg, sizeof(pg));
        query_param(qs, "size", sz, sizeof(sz));
        query_param(qs, "sort", sort, sizeof(sort));
        query_param(qs, "read_status", status, sizeof(status));
        query_param(qs, "unpaged", unpaged, sizeof(unpaged));
        if (!json_get_str(body, "fullTextSearch", q, sizeof(q))) query_param(qs, "search", q, sizeof(q));
        if (!*status && body) {
            const char *rs = strstr(body, "\"readStatus\"");
            char op[16] = "";
            if (rs && json_get_str(rs, "operator", op, sizeof(op)) && !strcmp(op, "is"))
                json_get_str(rs, "value", status, sizeof(status));
        }
        if (!series && body) {
            const char *sid = strstr(body, "\"seriesId\"");
            char op[16] = "", wanted[32] = "";
            if (sid && json_get_str(sid, "operator", op, sizeof(op)) && !strcmp(op, "is") &&
                json_get_str(sid, "value", wanted, sizeof(wanted))) {
                korra_book_t one;
                bool ok = korra_books_get_by_id(cache, wanted, &one) && kg_has_book(&one);
                kg_result(fd, ok ? &one : NULL, false, ok ? 1 : 0, ok ? 1 : 0, 0, 20);
                return;
            }
        }
        unsigned long page = !strcmp(unpaged, "true") ? 0 : strtoul(pg, NULL, 10);
        unsigned long size = !strcmp(unpaged, "true") ? 500 : strtoul(sz, NULL, 10);
        if (page > 65536 || !size) goto bad;
        if (size > 500) size = 500;
        bool recent = (*tail && strcmp(tail,"/list")) || strstr(sort,"Date,desc");
        korra_book_t *items = calloc(size, sizeof(*items));
        if (!items) goto error;
        size_t total = 0;
        size_t n = korra_books_query(cache, q, "komga", NULL, recent, deck ? "IN_PROGRESS" : status,
                                     books_prog_cb, page*size, size, items, &total);
        kg_result(fd, items, series, n, total, page, size);
        free(items);
        return;
    }
    if (*tail != '/' || strlen(tail+1) < 16) goto missing;
    tail++;
    char id[17], query[64];
    memcpy(id, tail, 16); id[16] = 0;
    tail += 16;
    korra_book_t book;
    if (!korra_books_get_by_id(cache, id, &book) || !kg_has_book(&book)) goto missing;
    snprintf(query, sizeof(query), "id=%s", id);
    if (get && !*tail) { kg_result(fd, &book, series, 1, 1, 0, 0); return; }
    if (get && !strcmp(tail,"/thumbnail")) { handle_books_cover(fd, query); return; }
    if (get && series && !strcmp(tail,"/books")) { kg_result(fd, &book, false, 1, 1, 0, 1); return; }
    if (get && ((!series && !strcmp(tail,"/readlists")) || (series && !strcmp(tail,"/collections")))) {
        send_json(fd, 200, "OK", "[]"); return;
    }
    if (get && !series && !strcmp(tail,"/file")) { handle_books_download(fd, query, hdrs); return; }
    if (get && !series && !strcmp(tail,"/pages")) {
        if (!book.pages) goto missing;
        /* Header reads and unrar must not stall the device's HTTP loop. */
        reap_workers();
        pid_t pid = g_active_workers >= MAX_STREAM_WORKERS ? -1 : fork();
        if (pid < 0) { send_json(fd, 503, "Service Unavailable", "{}"); return; }
        if (pid > 0) { register_worker_pid(pid); g_client_conn.handed_off = true; return; }
        close_worker_inherited_fds();
        g_client_conn.allow_keep_alive = false;
        handle_books_comic_pages(fd, query, true);
#ifdef KORRA_TLS
        if (g_client_conn.is_tls) (void)gnutls_bye(g_client_conn.tls, GNUTLS_SHUT_WR);
#endif
        graceful_close_fd(fd);
        _exit(0);
    }
    if (get && !series && !strncmp(tail,"/pages/",7)) {
        if (!book.pages) goto missing;
        char *end, zb[16] = "";
        bool zero = query_param(qs, "zero_based", zb, sizeof(zb)) && (!strcasecmp(zb, "true") || !strcmp(zb, "1"));
        long page = strtol(tail+7, &end, 10);
        long idx = zero ? page : page - 1;
        if (!isdigit((unsigned char)tail[7]) || idx < 0 || idx >= (long)book.pages || (*end && strcmp(end,"/thumbnail"))) goto missing;
        snprintf(query, sizeof(query), "id=%s&idx=%ld", id, idx);
        handle_books_comic_page(fd, query); return;
    }
    int page = 0;
    bool finished = false;
    if (series && !strcmp(tail,"/read-progress/tachiyomi")) {
        if (get) {
            const book_prog_t *p = books_prog_find(id);
            int done = p && p->finished, active = !done && p && p->page > 0;
            char row[320];
            snprintf(row, sizeof(row), "{\"booksCount\":1,\"booksReadCount\":%d,\"booksUnreadCount\":%d,\"booksInProgressCount\":%d,"
                "\"lastReadContinuousIndex\":%d,\"lastReadContinuousNumberSort\":%d,\"maxNumberSort\":1}", done,!active&&!done,active,done,done);
            send_json(fd, 200, "OK", row); return;
        }
        if (strcmp(method,"PUT")) goto missing;
        double chapter;
        if ((!book_json_get_double(body,"lastBookNumberSortRead",&chapter) && !book_json_get_double(body,"lastBookRead",&chapter)) ||
            (chapter != 0 && chapter != 1)) goto bad;
        finished = chapter != 0;
        page = finished ? (book.pages ? (int)book.pages : 1) : 0;
    } else if (!strcmp(tail,"/read-progress")) {
        if (!strcmp(method,"DELETE")) { page = 0; finished = false; }
        else if (series && post) { finished = true; page = book.pages ? (int)book.pages : 1; }
        else if (!series && !strcmp(method,"PATCH")) {
            bool done = false;
            double pos = 0;
            bool has_done = book_json_get_bool(body, "completed", &done);
            bool has_pos = book_json_get_double(body, "page", &pos);
            double max_page = book.pages ? (double)book.pages : 100000.0;
            if (has_pos && (pos < 1 || pos > max_page || (int)pos != pos)) goto bad;
            if (has_done && done) {
                finished = true;
                page = has_pos ? (int)pos : (book.pages ? (int)book.pages : 1);
            } else if (has_pos) {
                page = (int)pos;
                finished = book.pages > 0 && page == (int)book.pages;
            } else goto bad;
        } else goto missing;
    } else goto missing;
    if (!kg_save(&book, page, finished)) goto error;
    send_http(fd, 204, "No Content", "application/json", NULL, "", 0);
    return;
bad:
    send_json(fd, 400, "Bad Request", "{}"); return;
missing:
    send_json(fd, 404, "Not Found", "{}"); return;
error:
    send_json(fd, 500, "Error", "{}");
}
#undef KG_SORT
#undef KG_LIBRARY
