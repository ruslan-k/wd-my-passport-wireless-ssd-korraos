#include <stdio.h>
#include <poll.h>
/* Torznab/Newznab v1 and Apibay feeds. Results only; grabs reuse the daemon's queue. */
void dlog(const char *fmt, ...);
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sqlite3.h>
#define RU_DIR "/mnt/data/.korraos/debrid/rutracker"
#define JAC_DIR "/mnt/data/.korraos/debrid/jacred"
#define JR_SOURCES "SELECT slug,n FROM counts WHERE n>0 AND length(slug) BETWEEN 1 AND 32 AND slug NOT GLOB '*[^a-z0-9]*' ORDER BY slug LIMIT 96"
#define RU_CONFIG "/config/korraos/debrid/debrid.conf"


struct g_br_ctx {
    pthread_mutex_t mu;
    search_indexer_t idx[SI_MAX];
    int nidx;
    char socket_path[108], cache_db[560], jac_db[560];
    dev_t sock_dev;
    ino_t sock_ino;
    bool sock_stat_ok;
    char key[96], key_path[540], cfg_path[512];
    int fd;
    pthread_t thr;
    bool stop;
};

static void sr_load(g_br_ctx_t *s) {
    search_indexer_t ni[SI_MAX]; memset(ni, 0, sizeof(ni)); int n = 0;
    char line[20480];
    char tmp_key[96] = {0};
    FILE *f = fopen(s->cfg_path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line); while (l && (line[l-1] == '\r' || line[l-1] == '\n')) line[--l] = 0;
            if (!strncmp(line, "DEBRID_SEARCH_INDEXERS=", 23)) {
                char *v = line + 23, *semi;
                while (v && *v && n < SI_MAX) {
                    semi = strchr(v, ';'); if (semi) *semi = 0;
                    char *p[6] = {0}; char *x = v;
                    for (int i = 0; i < 6 && x; i++) { p[i] = x; x = strchr(x, '|'); if (x) *x++ = 0; }
                    if (p[4] && (!strncasecmp(p[4], "https://", 8) || !strncasecmp(p[4], "http://", 7))) {
                        search_indexer_t *q = &ni[n++]; memset(q, 0, sizeof(*q));
                        snprintf(q->id, sizeof(q->id), "%.47s", p[0] && p[0][0] ? p[0] : "indexer");
                        snprintf(q->name, sizeof(q->name), "%.95s", p[1] && p[1][0] ? p[1] : q->id);
                        int us = p[2] && !strcasecmp(p[2], "usenet");
                        snprintf(q->protocol, sizeof(q->protocol), "%s", us ? "usenet" : "torrent");
                        snprintf(q->type, sizeof(q->type), "%.15s", p[3] && p[3][0] ? p[3] : (strstr(p[4], "apibay.org") ? "apibay" : (us ? "newznab" : "torznab")));
                        snprintf(q->url, sizeof(q->url), "%.511s", p[4]);
                        if (p[5]) snprintf(q->key, sizeof(q->key), "%.255s", p[5]);
                    }
                    v = semi ? semi + 1 : NULL;
                }
            } else if (!strncmp(line, "DEBRID_SEARCH_KEY=", 18)) {
                snprintf(tmp_key, sizeof(tmp_key), "%.63s", line + 18);
            }
        }
        fclose(f);
    }
    if (!n && access(s->cfg_path, F_OK) == 0) { /* keep an empty config empty: search can be disabled on purpose */ }
    pthread_mutex_lock(&s->mu);
    memcpy(s->idx, ni, sizeof(ni)); s->nidx = n;
    if (tmp_key[0] && !s->key[0]) snprintf(s->key, sizeof(s->key), "%.63s", tmp_key);
    pthread_mutex_unlock(&s->mu);
}


static bool sr_const_eq(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b), n = na > nb ? na : nb; unsigned d = (unsigned)(na ^ nb);
    for (size_t i = 0; i < n; i++) d |= (unsigned)((i < na ? a[i] : 0) ^ (i < nb ? b[i] : 0));
    return d == 0;
}

/* Private HTTP over a mode-0600 Unix socket. No CORS, no GET state changes apart from a read-only search. */
static int sr_send_all(int fd, const char *p, size_t n) {
    while (n) { ssize_t w = send(fd, p, n, MSG_NOSIGNAL); if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; } p += w; n -= (size_t)w; }
    return 0;
}
static int sr_reply(int fd, int code, const char *status, const char *ct, const char *body, size_t n) {
    char h[320]; int k = snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nServer: korra-debridd-search\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", code, status, ct, n);
    return (k > 0 && sr_send_all(fd, h, (size_t)k) == 0) ? sr_send_all(fd, body, n) : -1;
}
static int sr_err(int fd, int code, const char *status, int ncode, const char *msg) {
    char b[320]; int n = snprintf(b, sizeof(b), "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<error code=\"%d\" description=\"%s\"/>\n", ncode, msg);
    return sr_reply(fd, code, status, "application/xml; charset=utf-8", b, (size_t)n);
}

static char *sr_unesc(const char *v, size_t n, size_t osz) {
    char *o = malloc(osz + 1); if (!o) return NULL; size_t w = 0;
    for (size_t i = 0; i < n && w < osz; i++) {
        if (v[i] == '<') break;
        if (v[i] == '&' && i + 3 < n) {
            const char *semi = memchr(v + i, ';', (n - i < 9 ? n - i : 9));
            if (semi) {
                size_t k = (size_t)(semi - v - i - 1); const char *e = v + i + 1;
                int c = -1;
                if (k == 2 && !memcmp(e, "lt", 2)) c = '<'; else if (k == 2 && !memcmp(e, "gt", 2)) c = '>';
                else if (k == 3 && !memcmp(e, "amp", 3)) c = '&'; else if (k == 4 && !memcmp(e, "quot", 4)) c = '"'; else if (k == 3 && !memcmp(e, "apos", 3)) c = '\'';
                else if (k > 1 && e[0] == '#') {
                    char *ed = NULL; unsigned long z = strtoul(e + 1, &ed, e[1] == 'x' || e[1] == 'X' ? 16 : 10);
                    if (ed == semi && z >= 128 && z < 0x110000) {
                        if (w + 5 > osz) break;
                        if (z < 0x800) { o[w++] = (char)(0xC0 | (z >> 6)); o[w++] = (char)(0x80 | (z & 63)); }
                        else if (z < 0x10000) { if (z >= 0xD800 && z <= 0xDFFF) continue; o[w++] = (char)(0xE0 | (z>>12)); o[w++] = (char)(0x80 | ((z>>6)&63)); o[w++] = (char)(0x80 | (z&63)); }
                        i += k + 1; continue;
                    }
                    if (ed == semi && z >= 32 && z < 127) c = (int)z;
                }
                if (c >= 0) { o[w++] = (char)c; i += k + 1; continue; }
            }
        }
        unsigned char c = (unsigned char)v[i];
        if (c >= 32 || c == '\n') o[w++] = (char)c;
    }
    o[w] = 0; return o;
}

static bool sr_xml_val(const char *beg, const char *end, const char *tag, char *out, size_t osz) {
    char o[64]; int tl = snprintf(o, sizeof(o), "<%s", tag); if (tl < 0) return false;
    const char *p = beg;
    for (;;) {
        p = memmem(p, (size_t)(end - p), o, (size_t)tl); if (!p) return false;
        if (p[tl] == '>') { p += tl + 1; break; }
        if (p[tl] == ' ' || p[tl] == '\t' || p[tl] == '\r' || p[tl] == '\n') { p = memchr(p, '>', (size_t)(end - p)); if (!p) return false; p++; break; }
        p += (size_t)tl;
    }
    char cl[72]; int cn = snprintf(cl, sizeof(cl), "</%s>", tag); if (cn < 0) return false;
    const char *e = memmem(p, (size_t)(end - p), cl, (size_t)cn); if (!e) return false;
    const char *v = p; size_t l = (size_t)(e - p);
    if (l >= 9 && !memcmp(v, "<![CDATA[", 9)) { v += 9; l -= 9; const char *z = memmem(v, l, "]]>", 3); if (z) l = (size_t)(z - v); memcpy(out, v, l < osz - 1 ? l : osz - 1); out[l < osz - 1 ? l : osz - 1] = 0; return true; }
    char *u = sr_unesc(v, l, osz - 1); if (!u) return false; snprintf(out, osz, "%s", u); free(u); return true;
}

static bool sr_attr(const char *tag, const char *tagend, const char *name, char *out, size_t osz) {
    const char *p = tag; size_t nl = strlen(name); bool found = false; int tries = 0;
    { const char *sp = memchr(tag, ' ', (size_t)(tagend - tag)); if (sp) p = sp + 1; }
    while (p < tagend && tries++ < 16) {
        const char *e = memchr(p, '=', (size_t)(tagend - p)); if (!e) break;
        const char *ks = p; while (ks < e && (*(const unsigned char*)ks <= 32 || *ks == '/' || *ks == '<' || *ks == '?')) ks++;
        const char *ke = e; while (ke > ks && (*(const unsigned char*)(ke-1) <= 32)) ke--;
        // In `<torznab:attr name="..">` the element tag itself has an optional space before attributes;
        // start from the first whitespace after the element name, otherwise name is glued to prior slashless tag.
        if ((size_t)(ke - ks) == nl && !strncasecmp(ks, name, nl)) found = true;
        p = e + 1; while (p < tagend && (*(const unsigned char*)p <= 32)) p++;
        if (p >= tagend || (*p != '"' && *p != '\'')) break;
        char q = *p++; const char *ve = memchr(p, q, (size_t)(tagend - p)); if (!ve) break;
        if (found) {
            char *u = sr_unesc(p, (size_t)(ve - p), osz - 1); if (!u) return false;
            snprintf(out, osz, "%s", u); free(u); return true;
        }
        p = ve + 1;
    }
    return false;
}

static bool sr_hex(const char *h) { if (strlen(h) != 40) return false; for (int i = 0; i < 40; i++) if (!isxdigit((unsigned char)h[i])) return false; return true; }
static bool sr_url(const char *u) { return !strncasecmp(u, "https://", 8) || !strncasecmp(u, "http://", 7); }

static bool sr_item(const char *b, const char *e, const search_indexer_t *ix, sr_result_t *r) {
    memset(r, 0, sizeof(*r)); r->size = -1; r->seeds = -1; r->peers = -1;
    if (!sr_xml_val(b, e, "title", r->title, sizeof(r->title)) || !r->title[0]) return false;
    char a[1024] = {0}, g[1024] = {0};
    if (sr_xml_val(b, e, "link", a, sizeof(a)) && sr_url(a)) snprintf(r->dl, sizeof(r->dl), "%.1023s", a);
    sr_xml_val(b, e, "guid", g, sizeof(g));
    if (!r->dl[0] && sr_url(g) && strlen(g) < sizeof(r->dl)) snprintf(r->dl, sizeof(r->dl), "%.1023s", g);
    (void)sr_xml_val(b, e, "pubDate", r->pubdate, sizeof(r->pubdate));
    char z[96]; if (sr_xml_val(b, e, "size", z, sizeof(z))) r->size = atoll(z);
    const char *p = b;
    while ((p = memmem(p, (size_t)(e - p), "<", 1)) && p < e) {
        const char *q = memchr(p, '>', (size_t)(e - p)); if (!q) break;
        size_t tl = (size_t)(q - p); const char *t = p + 1;
        if (tl >= 9 && !strncasecmp(t, "enclosure", 9)) {
            if (r->size < 0 && sr_attr(t, q, "length", z, sizeof(z))) r->size = atoll(z);
            char ut[1024] = {0}; if (sr_attr(t, q, "url", ut, sizeof(ut)) && sr_url(ut) && !r->dl[0]) snprintf(r->dl, sizeof(r->dl), "%.1023s", ut);
        } else if (tl > 12 && (!strncasecmp(t, "torznab:attr", 12) || !strncasecmp(t, "newznab:attr", 12))) {
            char nm[40]={0}, vl[256]={0};
            const char *np = memmem(t, tl, "name=", 5); const char *vp = memmem(t, tl, "value=", 6);
            if (np && np + 6 < q) { char qc = np[5]; const char *ve = memchr(np + 6, qc, (size_t)(q - np - 6)); if (ve) { size_t l = (size_t)(ve - np - 6); if (l >= sizeof(nm)) l = sizeof(nm)-1; memcpy(nm, np+6, l); nm[l]=0; } }
            if (vp && vp + 7 < q) { char qc = vp[6]; const char *ve = memchr(vp + 7, qc, (size_t)(q - vp - 7)); if (ve) { size_t l = (size_t)(ve - vp - 7); if (l >= sizeof(vl)) l = sizeof(vl)-1; memcpy(vl, vp+7, l); vl[l]=0; } }
            if (!strncasecmp(nm, "infoHash", 8) || !strncasecmp(nm, "infohash", 8)) { char lw[64]; size_t ll=0; for (const char *a=vl; *a && ll<63; a++) lw[ll++]=(char)tolower((unsigned char)*a); lw[ll]=0; if (strlen(lw)==40 || strlen(lw)==32) snprintf(r->ih, sizeof(r->ih), "%.47s", lw); }
            if (!strcasecmp(nm, "seeders")) r->seeds = atoll(vl);
            else if (!strcasecmp(nm, "peers")) r->peers = atoll(vl);
            else if (!strcasecmp(nm, "infohash")) { char lw[64]; snprintf(lw, sizeof(lw), "%.63s", vl); for (char *h = lw; *h; h++) *h = (char)tolower((unsigned char)*h); if (strlen(lw) == 32 || sr_hex(lw)) snprintf(r->ih, sizeof(r->ih), "%.47s", lw); }
            else if (!strcasecmp(nm, "category") && isdigit((unsigned char)vl[0])) snprintf(r->category, sizeof(r->category), "%.127s", vl);
            else if (!strcasecmp(nm, "magneturl") && sr_url(vl) && !r->dl[0]) snprintf(r->dl, sizeof(r->dl), "%.1023s", vl);
        }
        p = q + 1;
    }
    if (!strcmp(ix->type, "nyaa")) {
        if (!sr_xml_val(b, e, "nyaa:infoHash", r->ih, sizeof(r->ih)) || !sr_hex(r->ih)) return false;
        if (sr_xml_val(b, e, "nyaa:categoryId", z, sizeof(z))) {
            const char *group = !strncmp(z, "1_", 2) ? "5070" : !strncmp(z, "2_", 2) ? "3000" :
                                !strncmp(z, "3_", 2) ? "7000" : !strncmp(z, "6_", 2) ? "4000" : "";
            strcpy(r->category, group);
        }
        r->dl[0] = 0; /* prefer magnet over the RSS detail page */
        if (sr_xml_val(b, e, "nyaa:seeders", z, sizeof(z))) r->seeds = atoll(z);
        if (sr_xml_val(b, e, "nyaa:leechers", z, sizeof(z))) r->peers = r->seeds + atoll(z);
        if (sr_xml_val(b, e, "nyaa:size", z, sizeof(z))) {
            char *unit;
            double v = strtod(z, &unit);
            while (*unit == ' ') unit++;
            v *= !strcmp(unit,"GiB") ? 1073741824 : !strcmp(unit,"MiB") ? 1048576 : !strcmp(unit,"KiB") ? 1024 : 1;
            if (v > 0 && v < 1e18) r->size = (int64_t)v;
        }
    }
    if (!r->category[0]) { char ct[128]; if (sr_xml_val(b, e, "category", ct, sizeof(ct)) && isdigit((unsigned char)ct[0])) snprintf(r->category, sizeof(r->category), "%s", ct); }
    if (!r->dl[0] && r->ih[0]) snprintf(r->dl, sizeof(r->dl), "magnet:?xt=urn:btih:%s", r->ih);
    /* Torrent feeds: a magnet needs no fetching and works on every debrid; prefer it over site links. */
    if (!strcmp(ix->protocol, "torrent") && r->ih[0])
        snprintf(r->dl, sizeof(r->dl), "magnet:?xt=urn:btih:%s", r->ih);
    /* A GUID is not a replacement for an indexer-signed grab URL. */
    if (!r->dl[0] && !strcmp(ix->type, "newznab") && g[0] && strlen(g) <= 128 &&
        strspn(g, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == strlen(g)) {
        snprintf(r->dl, sizeof(r->dl), "%.511s%ct=get&id=%.128s", ix->url, strchr(ix->url, '?') ? '&' : '?', g);
    }
    if (!r->dl[0]) return false;
    if (!r->pubdate[0]) snprintf(r->pubdate, sizeof(r->pubdate), "Thu, 01 Jan 2026 00:00:00 GMT");
    snprintf(r->idx_id, sizeof(r->idx_id), "%.47s", ix->id); snprintf(r->idx_name, sizeof(r->idx_name), "%.95s", ix->name); snprintf(r->protocol, sizeof(r->protocol), "%.15s", ix->protocol);
    return true;
}

/* Apibay JSON: "eye" cursor, "q" marshaling is optional for our own queries. */
static bool sr_apibay(const char *body, size_t bl, const search_indexer_t *ix, sr_result_t *out, int *nout, int max) {
    int n = 0; const char *p = body, *be = body + bl;
    while ((p = memchr(p, '{', (size_t)(be - p))) && n < max) {
        const char *e = memchr(p, '}', (size_t)(be - p)); if (!e) break;
        char nm[512]={0}, ih[64]={0}; long long sz=-1, sd=0, lc=0, category=0; bool clean = true;
        const char *k = p;
        int guard = 0;
        while (k < e && guard++ < 32) {
            const char *ks = memchr(k, '"', (size_t)(e - k)); if (!ks) break; const char *ke = memchr(ks+1, '"', (size_t)(e - ks)); if (!ke) break;
            char key[32]; size_t kl=(size_t)(ke-ks-1); if (kl >= sizeof(key)) break; memcpy(key,ks+1,kl); key[kl]=0;
            k = ke+1; while (k < e && (*(const unsigned char*)k <= 32 || *k == ':')) k++;
            if (k >= e) break;
            if (*k == '"') { const char *vs=k+1, *ve=memchr(vs, '"', (size_t)(e-vs)); if (!ve) break; size_t vl=(size_t)(ve-vs);
                if (!strcmp(key,"name") && vl < sizeof(nm)) { memcpy(nm,vs,vl); nm[vl]=0; }
                else if (!strcmp(key,"info_hash") && vl < sizeof(ih)) { memcpy(ih,vs,vl); ih[vl]=0; }
                /* apibay ships every value as a JSON string */
                else if (!strcmp(key,"size") || !strcmp(key,"seeders") || !strcmp(key,"leechers") || !strcmp(key,"category")) {
                    char nb[32]; size_t nl = vl < sizeof(nb) - 1 ? vl : sizeof(nb) - 1;
                    memcpy(nb, vs, nl); nb[nl] = 0;
                    long long vv = strtoll(nb, NULL, 10);
                    if (!strcmp(key,"size")) sz = vv; else if (!strcmp(key,"seeders")) sd = vv; else if (!strcmp(key,"category")) category = vv; else lc = vv;
                }
                k=ve+1;
            } else { char *ve=NULL; long long vv=strtoll(k,&ve,10); if (ve==k){clean=false;break;} k=ve;
                if (!strcmp(key,"size")) sz=vv; else if (!strcmp(key,"seeders")) sd=vv; else if (!strcmp(key,"leechers")) lc=vv; else if (!strcmp(key,"category")) category=vv; }
        }
        /* Apibay represents an empty search as one row with an all-zero info_hash. */
        if (clean && nm[0] && sr_hex(ih) && strspn(ih, "0") < 40 && sz >= 0 && strlen(nm) < 500) {
            sr_result_t *r = &out[n++]; memset(r,0,sizeof(*r)); snprintf(r->title,sizeof(r->title),"%s",nm); snprintf(r->ih,sizeof(r->ih),"%.47s",ih);
            r->size=sz; r->seeds=(int)sd; r->peers=(int)(sd+lc); snprintf(r->protocol,sizeof(r->protocol),"torrent"); r->idx=0;
            snprintf(r->idx_id,sizeof(r->idx_id),"%.47s",ix->id); snprintf(r->idx_name,sizeof(r->idx_name),"%.95s",ix->name);
            /* Apibay uses TPB codes, not Newznab codes. */
            const char *group = category == 205 || category == 208 || category == 212 ? "5000" :
                category == 201 || category == 202 || category == 207 || category == 211 ? "2000" :
                category == 601 || category == 602 ? "7000" : category / 100 == 1 ? "3000" :
                category / 100 == 3 || category == 401 ? "4000" : "";
            strcpy(r->category, group);
            for (char *h = r->ih; *h; h++) *h = (char)tolower((unsigned char)*h);
            snprintf(r->dl,sizeof(r->dl),"magnet:?xt=urn:btih:%s",r->ih);
            snprintf(r->pubdate,sizeof(r->pubdate),"Thu, 01 Jan 2026 00:00:00 GMT");
        }
        p = e+1;
    }
    *nout = n; return n > 0;
}

static const char *json_find_key(const char *, const char *);
static bool json_get_str(const char *, const char *, char *, size_t);
static void json_esc(const char *, char *, size_t);

/* Isolate each element before reading fields: a movie has one entry per quality. */
static char *sr_next_object(char *p, char **after) {
    while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
    if (*p != '{') return NULL;
    int depth = 0;
    bool quoted = false;
    for (char *s = p; *s; s++) {
        if (quoted && *s == '\\' && s[1]) { s++; continue; }
        if (*s == '"') quoted = !quoted;
        if (quoted) continue;
        if (*s == '{') depth++;
        if (*s == '}' && --depth == 0) { *s = 0; *after = s + 1; return p; }
    }
    return NULL;
}

static void sr_yts(char *body, const search_indexer_t *ix, sr_result_t *all, int *count, int limit) {
    char *p = (char *)json_find_key(body, "movies");
    if (!p || *p++ != '[') return;
    char *movie;
    while (*count < limit && (movie = sr_next_object(p, &p))) {
        char title[430];
        if (!json_get_str(movie, "title_long", title, sizeof(title)) &&
            !json_get_str(movie, "title", title, sizeof(title))) continue;
        char *t = (char *)json_find_key(movie, "torrents"), *v;
        if (!t || *t++ != '[') continue;
        while (*count < limit && (v = sr_next_object(t, &t))) {
            char hash[48], quality[32];
            if (!json_get_str(v,"hash",hash,sizeof(hash)) || !sr_hex(hash)) continue;
            json_get_str(v,"quality",quality,sizeof(quality));
            sr_result_t *r = &all[(*count)++];
            strcpy(r->idx_id, ix->id); strcpy(r->idx_name, ix->name); strcpy(r->protocol, "torrent");
            strcpy(r->ih, hash);
            strcpy(r->category, "2000");
            snprintf(r->title,sizeof(r->title),"%s %s", title, quality);
            snprintf(r->dl,sizeof(r->dl),"magnet:?xt=urn:btih:%s",hash);
            const char *sz = json_find_key(v,"size_bytes"), *sd = json_find_key(v,"seeds"), *pr = json_find_key(v,"peers");
            r->size = sz ? atoll(sz) : 0; r->seeds = sd ? atoll(sd) : 0; r->peers = pr ? atoll(pr) : 0;
        }
    }
}

/* RuTor returns one magnet per table row. Comment cells are optional, so use markers. */
static long sr_rutor_count(const char *row, const char *span) {
    const char *p = strstr(row, span);
    const char *end = p ? strstr(p, "</span>") : NULL;
    if (!end) return 0;
    while (end > p && isdigit((unsigned char)end[-1])) end--;
    long count = strtol(end, NULL, 10);
    return count > 100000000 ? 0 : count;
}

static bool sr_rutor(char *body, const search_indexer_t *ix, sr_result_t *all, int *count, int limit) {
    char *p = strstr(body, "id=\"index\"");
    if (!p) return false;
    int first = *count;
    bool empty = strstr(p, "Результатов поиска 0") != NULL;
    while (*count < limit && (p = strstr(p, "<tr"))) {
        char *row = p, *end = strstr(p, "</tr>");
        if (!end) break;
        *end = 0;
        p = end + 5;
        const char *prefix = "href=\"magnet:?xt=urn:btih:";
        const char *hash = strstr(row, prefix), *title = strstr(row, "href=\"/torrent/");
        if (!hash || !title || !(title = strchr(title, '>'))) continue;
        hash += strlen(prefix);
        if (strcspn(hash, "&\"") != 40 || !hash[40] || strspn(hash, "0") == 40) continue;
        sr_result_t r = {0};
        memcpy(r.ih, hash, 40);
        if (!sr_hex(r.ih)) continue;
        for (char *h = r.ih; *h; h++) *h = (char)tolower((unsigned char)*h);
        title++;
        size_t n = strcspn(title, "<");
        while (n && isspace((unsigned char)title[n-1])) n--;
        if (!n || n >= sizeof(r.title)) continue;
        char *decoded = sr_unesc(title, n, sizeof(r.title)-1);
        if (!decoded) continue;
        strcpy(r.title, decoded);
        free(decoded);
        if (!r.title[0]) continue;
        const char *cell = title;
        while ((cell = strstr(cell, "<td align=\"right\">"))) {
            cell = strchr(cell, '>') + 1;
            char *unit;
            double value = strtod(cell, &unit);
            if (strncmp(unit, "&nbsp;", 6)) continue;
            unit += 6;
            const char *units = "BKMGT";
            const char *scale = strchr(units, toupper((unsigned char)*unit));
            if (scale && *unit && value > 0 && value < 1000000) {
                r.size = (int64_t)(value * (1ULL << (10 * (scale - units))));
                break;
            }
        }
        r.seeds = sr_rutor_count(row, "class=\"green\"");
        r.peers = r.seeds + sr_rutor_count(row, "class=\"red\"");
        strcpy(r.idx_id, ix->id);
        strcpy(r.idx_name, ix->name);
        strcpy(r.protocol, "torrent");
        snprintf(r.dl, sizeof(r.dl), "magnet:?xt=urn:btih:%s", r.ih);
        all[(*count)++] = r;
    }
    return *count > first || empty;
}

/* Quote-aware, depth-aware JSON object helpers for native torrent search APIs. */
static const char *sr_json_skip_val(const char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\\') {
                if (!p[1]) return NULL;
                p += 2;
            } else {
                p++;
            }
        }
        return *p == '"' ? p + 1 : NULL;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        bool quoted = false;
        for (; *p; p++) {
            if (quoted) {
                if (*p == '\\') { if (!p[1]) return NULL; p++; }
                else if (*p == '"') quoted = false;
                continue;
            }
            if (*p == '"') quoted = true;
            else if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
        }
        return NULL;
    }
    const char *start = p;
    while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
    return p > start ? p : NULL;
}

static const char *sr_json_field(const char *obj, const char *key) {
    if (!obj || !key) return NULL;
    const char *p = obj;
    size_t target_len = strlen(key);
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '{') return NULL;
    p++;
    for (;;) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '}') return NULL;
        if (*p != '"') return NULL;
        const char *ks = p + 1;
        const char *ke = sr_json_skip_val(p);
        if (!ke || ke <= ks + 1) return NULL;
        size_t klen = (size_t)(ke - ks - 1);
        p = ke;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != ':') return NULL;
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
        if (klen == target_len && !memcmp(ks, key, target_len)) return p;
        p = sr_json_skip_val(p);
        if (!p) return NULL;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == ',') { p++; continue; }
        return NULL;
    }
}

static bool sr_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        if (!c || !isxdigit(c)) return false;
        v = (v << 4) | (uint32_t)(c <= '9' ? c - '0' : (tolower(c) - 'a' + 10));
    }
    *out = v;
    return true;
}

static bool sr_utf8_put(uint32_t cp, char *out, size_t *w, size_t osz) {
    if (cp < 0x80) {
        if (*w + 1 >= osz) return false;
        out[(*w)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*w + 2 >= osz) return false;
        out[(*w)++] = (char)(0xC0 | (cp >> 6));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        if (*w + 3 >= osz) return false;
        out[(*w)++] = (char)(0xE0 | (cp >> 12));
        out[(*w)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        if (*w + 4 >= osz) return false;
        out[(*w)++] = (char)(0xF0 | (cp >> 18));
        out[(*w)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*w)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    }
    return true;
}

static bool sr_json_str(const char *obj, const char *key, char *out, size_t osz) {
    if (osz) out[0] = 0;
    const char *v = sr_json_field(obj, key);
    if (!v || *v != '"' || !osz) return false;
    v++;
    size_t w = 0;
    while (*v && *v != '"' && w + 1 < osz) {
        if (*v == '\\') {
            if (!v[1]) break;
            v++;
            if (*v == 'n') { out[w++] = '\n'; v++; }
            else if (*v == 'r') { out[w++] = '\r'; v++; }
            else if (*v == 't') { out[w++] = '\t'; v++; }
            else if (*v == 'b' || *v == 'f') { out[w++] = ' '; v++; }
            else if (*v == '/' || *v == '\\' || *v == '"') { out[w++] = *v++; }
            else if (*v == 'u') {
                uint32_t u1 = 0, u2 = 0;
                if (!sr_hex4(v + 1, &u1)) { v++; continue; }
                uint32_t cp = u1;
                if (u1 >= 0xD800 && u1 <= 0xDBFF) {
                    if (v[5] == '\\' && v[6] == 'u' && sr_hex4(v + 7, &u2) && u2 >= 0xDC00 && u2 <= 0xDFFF) {
                        cp = 0x10000U + ((u1 - 0xD800U) << 10) + (u2 - 0xDC00U);
                        v += 11;
                    } else {
                        v += 5;
                        continue;
                    }
                } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
                    v += 5;
                    continue;
                } else {
                    v += 5;
                }
                if (cp < 0x20 && cp != '\t' && cp != '\n') cp = ' ';
                if (!sr_utf8_put(cp, out, &w, osz)) break;
            } else {
                out[w++] = *v++;
            }
        } else {
            unsigned char c = (unsigned char)*v;
            if (c >= 0x80) {
                size_t seq = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
                size_t avail = 0;
                while (avail < seq && v[avail] && v[avail] != '"') avail++;
                if (avail != seq || w + seq >= osz) {
                    if (avail != seq) { out[w++] = (char)*v++; continue; }
                    break;
                }
                memcpy(out + w, v, seq);
                w += seq;
                v += seq;
            } else {
                out[w++] = (c < 0x20 && c != '\t' && c != '\n') ? ' ' : (char)c;
                v++;
            }
        }
    }
    out[w] = 0;
    return true;
}

static bool sr_json_i64(const char *obj, const char *key, int64_t *out) {
    const char *v = sr_json_field(obj, key);
    if (!v) return false;
    bool quoted = (*v == '"');
    if (quoted) v++;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    errno = 0;
    char *end = NULL;
    long long val = strtoll(v, &end, 10);
    if (end == v || errno == ERANGE) return false;
    if (quoted) {
        if (*end != '"') return false;
    } else if (*end && *end != ',' && *end != '}' && *end != ']' && !isspace((unsigned char)*end)) {
        return false;
    }
    *out = (int64_t)val;
    return true;
}

static bool sr_unix_pubdate(int64_t ts, char *out, size_t osz) {
    if (ts > 100000000000LL) ts /= 1000;
    int64_t max_ts = (sizeof(time_t) <= 4) ? 2147483647LL : 4102444800LL;
    if (ts <= 0 || ts > max_ts) return false;
    time_t tt = (time_t)ts;
    struct tm tm_s;
    if (!gmtime_r(&tt, &tm_s)) return false;
    return strftime(out, osz, "%a, %d %b %Y %H:%M:%S GMT", &tm_s) > 0;
}

static bool sr_lower_hex40(const char *in, char *out, size_t osz) {
    if (!in || osz < 41 || !sr_hex(in) || strspn(in, "0") == 40) return false;
    for (int i = 0; i < 40; i++) out[i] = (char)tolower((unsigned char)in[i]);
    out[40] = 0;
    return true;
}

static bool sr_extract_btih(const char *mag, char *ih, size_t ihsz) {
    if (!mag || ihsz < 41) return false;
    const char *p = strcasestr(mag, "urn:btih:");
    if (!p) return false;
    p += 9;
    char tmp[41];
    for (int i = 0; i < 40; i++) {
        if (!p[i] || !isxdigit((unsigned char)p[i])) return false;
        tmp[i] = p[i];
    }
    if (p[40] && p[40] != '&') return false;
    tmp[40] = 0;
    return sr_lower_hex40(tmp, ih, ihsz);
}

static bool sr_cat_match(const char *filter_cat, const char *item_cat) {
    if (!filter_cat || !*filter_cat) return true;
    if (!item_cat || !*item_cat) return false;
    size_t il = strlen(item_cat);
    const char *p = filter_cat;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t tl = comma ? (size_t)(comma - p) : strlen(p);
        if (tl == il && !strncmp(p, item_cat, tl)) return true;
        if (tl == 4 && isdigit((unsigned char)p[0]) && !strncmp(p + 1, "000", 3) && item_cat[0] == p[0]) return true;
        p = comma ? comma + 1 : p + tl;
    }
    return false;
}

static bool sr_knaben(char *body, const search_indexer_t *ix, sr_result_t *all, int *count, int limit) {
    char *p = (char *)sr_json_field(body, "hits");
    if (!p || *p++ != '[') return false;
    char *obj;
    while (*count < limit && (obj = sr_next_object(p, &p))) {
        sr_result_t r = {0};
        if (!sr_json_str(obj, "title", r.title, sizeof(r.title)) || !r.title[0]) continue;
        char raw_hash[64] = {0}, mag[1024] = {0}, link[1024] = {0}, tracker[64] = {0}, cat[64] = {0};
        bool have_ih = (sr_json_str(obj, "hash", raw_hash, sizeof(raw_hash)) && sr_lower_hex40(raw_hash, r.ih, sizeof(r.ih))) ||
                       (sr_json_str(obj, "magnetUrl", mag, sizeof(mag)) && sr_extract_btih(mag, r.ih, sizeof(r.ih)));
        if (have_ih) {
            snprintf(r.dl, sizeof(r.dl), "magnet:?xt=urn:btih:%s", r.ih);
        } else if (sr_json_str(obj, "link", link, sizeof(link)) && sr_url(link)) {
            snprintf(r.dl, sizeof(r.dl), "%.1023s", link);
        } else {
            continue;
        }
        int64_t sz = 0, sd = 0, lc = 0;
        if (sr_json_i64(obj, "bytes", &sz) && sz > 0) r.size = sz;
        if (!sr_json_i64(obj, "seeders", &sd)) (void)sr_json_i64(obj, "liveSeeders", &sd);
        if (!sr_json_i64(obj, "peers", &lc)) (void)sr_json_i64(obj, "livePeers", &lc);
        r.seeds = sd > 0 ? sd : 0;
        r.peers = r.seeds + (lc > 0 ? lc : 0);
        if (sr_json_str(obj, "category", cat, sizeof(cat)) && cat[0]) {
            if (!strncasecmp(cat, "Movies", 6)) strcpy(r.category, "2000");
            else if (!strncasecmp(cat, "TV", 2)) strcpy(r.category, "5000");
            else if (!strncasecmp(cat, "Anime", 5)) strcpy(r.category, "5070");
            else if (!strncasecmp(cat, "Audio", 5)) strcpy(r.category, "3000");
            else if (!strncasecmp(cat, "PC", 2)) strcpy(r.category, "4000");
            else if (!strncasecmp(cat, "Console", 7)) strcpy(r.category, "6000");
            else if (!strncasecmp(cat, "Books", 5)) strcpy(r.category, "7000");
        }
        if (!r.category[0]) {
            const char *cid = sr_json_field(obj, "categoryId");
            if (cid && *cid == '[') {
                cid++;
                while (*cid && isspace((unsigned char)*cid)) cid++;
                long long code = strtoll(cid, NULL, 10);
                if (code >= 3000000 && code < 4000000) strcpy(r.category, "2000");
                else if (code >= 2000000 && code < 3000000) strcpy(r.category, "5000");
                else if (code >= 6000000 && code < 7000000) strcpy(r.category, "5070");
                else if (code >= 1000000 && code < 2000000) strcpy(r.category, "3000");
                else if (code >= 4000000 && code < 5000000) strcpy(r.category, "4000");
                else if (code >= 7000000 && code < 8000000) strcpy(r.category, "6000");
                else if (code >= 9000000 && code < 11000000) strcpy(r.category, "7000");
            }
        }
        (void)sr_json_str(obj, "date", r.pubdate, sizeof(r.pubdate));
        if (!r.pubdate[0]) snprintf(r.pubdate, sizeof(r.pubdate), "Thu, 01 Jan 2026 00:00:00 GMT");
        snprintf(r.idx_id, sizeof(r.idx_id), "%.47s", ix->id);
        if (sr_json_str(obj, "tracker", tracker, sizeof(tracker)) && tracker[0])
            snprintf(r.idx_name, sizeof(r.idx_name), "%.44s · %.44s", ix->name, tracker);
        else
            snprintf(r.idx_name, sizeof(r.idx_name), "%.95s", ix->name);
        strcpy(r.protocol, "torrent");
        all[(*count)++] = r;
    }
    return true;
}

static bool sr_torrentscsv(char *body, const search_indexer_t *ix, sr_result_t *all, int *count, int limit) {
    char *p = (char *)sr_json_field(body, "torrents");
    if (!p || *p++ != '[') return false;
    char *obj;
    while (*count < limit && (obj = sr_next_object(p, &p))) {
        sr_result_t r = {0};
        char raw_hash[64] = {0};
        if (!sr_json_str(obj, "name", r.title, sizeof(r.title)) || !r.title[0]) continue;
        if (!sr_json_str(obj, "infohash", raw_hash, sizeof(raw_hash)) || !sr_lower_hex40(raw_hash, r.ih, sizeof(r.ih))) continue;
        int64_t sz = 0, sd = 0, lc = 0, ts = 0;
        if (sr_json_i64(obj, "size_bytes", &sz) && sz > 0) r.size = sz;
        if (sr_json_i64(obj, "seeders", &sd) && sd > 0) r.seeds = sd;
        if (sr_json_i64(obj, "leechers", &lc) && lc > 0) r.peers = r.seeds + lc;
        else r.peers = r.seeds;
        if (!sr_json_i64(obj, "created_unix", &ts) || !sr_unix_pubdate(ts, r.pubdate, sizeof(r.pubdate)))
            snprintf(r.pubdate, sizeof(r.pubdate), "Thu, 01 Jan 2026 00:00:00 GMT");
        snprintf(r.dl, sizeof(r.dl), "magnet:?xt=urn:btih:%s", r.ih);
        snprintf(r.idx_id, sizeof(r.idx_id), "%.47s", ix->id);
        snprintf(r.idx_name, sizeof(r.idx_name), "%.95s", ix->name);
        strcpy(r.protocol, "torrent");
        all[(*count)++] = r;
    }
    return true;
}

static bool sr_therarbg(char *body, const search_indexer_t *ix, sr_result_t *all, int *count, int limit) {
    char *p = (char *)sr_json_field(body, "results");
    if (!p || *p++ != '[') return false;
    char *obj;
    while (*count < limit && (obj = sr_next_object(p, &p))) {
        sr_result_t r = {0};
        char raw_hash[64] = {0}, cat[64] = {0}, orig[64] = {0};
        if (!sr_json_str(obj, "n", r.title, sizeof(r.title)) || !r.title[0]) continue;
        if (!sr_json_str(obj, "h", raw_hash, sizeof(raw_hash)) || !sr_lower_hex40(raw_hash, r.ih, sizeof(r.ih))) continue;
        int64_t sz = 0, sd = 0, lc = 0, ts = 0;
        if (sr_json_i64(obj, "s", &sz) && sz > 0) r.size = sz;
        if (sr_json_i64(obj, "se", &sd) && sd > 0) r.seeds = sd;
        if (sr_json_i64(obj, "le", &lc) && lc > 0) r.peers = r.seeds + lc;
        else r.peers = r.seeds;
        if (!sr_json_i64(obj, "a", &ts) || !sr_unix_pubdate(ts, r.pubdate, sizeof(r.pubdate)))
            snprintf(r.pubdate, sizeof(r.pubdate), "Thu, 01 Jan 2026 00:00:00 GMT");
        if (sr_json_str(obj, "c", cat, sizeof(cat)) && cat[0]) {
            if (!strcasecmp(cat, "Movies")) strcpy(r.category, "2000");
            else if (!strcasecmp(cat, "TV")) strcpy(r.category, "5000");
            else if (!strcasecmp(cat, "Anime")) strcpy(r.category, "5070");
            else if (!strcasecmp(cat, "Music")) strcpy(r.category, "3000");
            else if (!strcasecmp(cat, "Apps") || !strcasecmp(cat, "Games") || !strcasecmp(cat, "Software")) strcpy(r.category, "4000");
            else if (!strcasecmp(cat, "Books") || !strcasecmp(cat, "E-books")) strcpy(r.category, "7000");
        }
        snprintf(r.dl, sizeof(r.dl), "magnet:?xt=urn:btih:%s", r.ih);
        snprintf(r.idx_id, sizeof(r.idx_id), "%.47s", ix->id);
        if (sr_json_str(obj, "u", orig, sizeof(orig)) && orig[0])
            snprintf(r.idx_name, sizeof(r.idx_name), "%.44s · %.44s", ix->name, orig);
        else
            snprintf(r.idx_name, sizeof(r.idx_name), "%.95s", ix->name);
        strcpy(r.protocol, "torrent");
        all[(*count)++] = r;
    }
    return true;
}

static size_t sr_esc(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && w + 8 < osz; p++) {
        const char *r = NULL;
        if (*p == '&') r = "&amp;"; else if (*p == '<') r = "&lt;"; else if (*p == '>') r = "&gt;"; else if (*p == '"') r = "&quot;";
        if (r) { memcpy(out + w, r, strlen(r)); w += strlen(r); }
        else if (*p == '\t' || *p == '\n' || *p >= 0x20) out[w++] = (char)*p;
    }
    out[w] = 0; return w;
}

typedef struct {
    char protocol[48], quality[48], sort[48];
    int64_t minsize, maxsize, minseeds;
} sr_filters_t;

static int64_t sr_number(const char *s, size_t n) {
    if (!n || n > 18) return -1;
    int64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) return -1;
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

static bool sr_matches(const sr_result_t *r, const sr_filters_t *f) {
    if (f->minsize && r->size < f->minsize) return false;
    if (f->maxsize && (r->size <= 0 || r->size > f->maxsize)) return false;
    if (f->minseeds && (strcmp(r->protocol, "torrent") || r->seeds < f->minseeds)) return false;
    if (!*f->quality || strcasestr(r->title, f->quality)) return true;
    return !strcmp(f->quality, "2160p") && strcasestr(r->title, "4K");
}

static bool sr_before(const sr_result_t *a, const sr_result_t *b, const char *sort) {
    if (!strcmp(sort, "largest")) return a->size > b->size;
    if (!strcmp(sort, "smallest")) return a->size > 0 && (b->size <= 0 || a->size < b->size);
    if (!strcmp(sort, "title")) return strcasecmp(a->title, b->title) < 0;
    if (strcmp(a->protocol, "torrent") || strcmp(b->protocol, "torrent"))
        return !strcmp(sort, "seeds") && !strcmp(a->protocol, "torrent");
    return a->seeds > b->seeds || (a->seeds == b->seeds && a->size > b->size);
}

/* FTS5 is queried locally. Open per search so atomic cache replacement never
 * disrupts an existing reader. Quote tokens: user text is not an FTS program. */
static bool sr_local(g_br_ctx_t *s, const search_indexer_t *ix, const char *q,
                     sr_result_t *all, int *count, int limit, const sr_filters_t *filters, const char *cat) {
    bool jac = !strcmp(ix->type,"jacred");
    char match[1600], tracker[36] = "";
    size_t used = 0;
    if (jac) {
        const char *slug=strrchr(ix->url,'/');
        if (!slug || !*++slug || strlen(slug)>32 || slug[strspn(slug,"abcdefghijklmnopqrstuvwxyz0123456789")]) return false;
        snprintf(tracker,sizeof(tracker),"jr%.32s",slug);
        used=(size_t)snprintf(match,sizeof(match),"%s",tracker);
    }
    size_t prefix=used;
    const unsigned char *p = (const unsigned char *)q;
    while (*p) {
        if (*p < 128 && !isalnum(*p)) { p++; continue; }
        const unsigned char *start = p;
        while (*p >= 128 || isalnum(*p)) p++;
        size_t n = (size_t)(p-start);
        if (used+n+4 >= sizeof(match)) return false;
        if (used) match[used++]=' ';
        match[used++]='"'; memcpy(match+used,start,n); used+=n; match[used++]='"';
    }
    if (used==prefix && (!jac || *q)) return true;
    match[used]=0;
    sqlite3 *db = NULL; sqlite3_stmt *stmt = NULL; int rc = SQLITE_ERROR;
    if (sqlite3_open_v2(jac ? s->jac_db : s->cache_db,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)) goto out;
    sqlite3_db_config(db,SQLITE_DBCONFIG_TRUSTED_SCHEMA,0,NULL);
    /* Torznab parent 5000 includes anime (5070), but not vice versa. */
    const char *sql=jac ? "SELECT title,hash,bytes,sid,peers,cat FROM topics WHERE topics MATCH ? AND tracker=? "
                          "AND (?3='' OR instr(','||?3||',', ','||cat||',') "
                          "OR (cat=5070 AND instr(','||?3||',', ',5000,'))) LIMIT 500" :
                          "SELECT title,hash,bytes FROM topics WHERE topics MATCH ? LIMIT 500";
    if (sqlite3_prepare_v2(db,sql,-1,&stmt,NULL) || sqlite3_bind_text(stmt,1,match,-1,SQLITE_STATIC) ||
        (jac && (sqlite3_bind_text(stmt,2,tracker,-1,SQLITE_STATIC) ||
                 sqlite3_bind_text(stmt,3,cat ? cat : "",-1,SQLITE_STATIC)))) goto out;
    while (*count < limit && (rc=sqlite3_step(stmt)) == SQLITE_ROW) {
        const char *title = (const char *)sqlite3_column_text(stmt,0);
        const char *hash = (const char *)sqlite3_column_text(stmt,1);
        if (!title || !*title || !hash || !sr_hex(hash)) continue;
        sr_result_t hit = {.seeds=-1,.peers=-1,.size=sqlite3_column_int64(stmt,2)};
        if (jac) {
            hit.seeds=sqlite3_column_int64(stmt,3);
            hit.peers=sqlite3_column_int64(stmt,4);
            int group=sqlite3_column_int(stmt,5);
            if (group) snprintf(hit.category,sizeof(hit.category),"%d",group);
        }
        size_t len = strlen(title);
        if (len >= sizeof(hit.title)) {
            len = sizeof(hit.title)-1;
            while (len && (title[len]&0xc0)==0x80) len--;
        }
        memcpy(hit.title,title,len);
        strcpy(hit.ih,hash);
        for (char *h=hit.ih;*h;h++) *h=(char)tolower((unsigned char)*h);
        strcpy(hit.idx_name,ix->name); strcpy(hit.idx_id,ix->id); strcpy(hit.protocol,"torrent");
        snprintf(hit.dl,sizeof(hit.dl),"magnet:?xt=urn:btih:%s",hit.ih);
        if (sr_matches(&hit,filters)) all[(*count)++]=hit;
    }
out:
    sqlite3_finalize(stmt); sqlite3_close(db);
    return rc == SQLITE_DONE || rc == SQLITE_ROW;
}

/* The main loop owns the child and reaps it. No cron or separate service. */
static pid_t cache_pid;
struct index_cache {
    const char *type, *dir, *state;
    time_t due;
    const char *cached_state;
    time_t cached_mtime;
    off_t  cached_size;
    char   cached_json[1024];
};
static struct index_cache ru={"rutracker",RU_DIR,"disabled",0,NULL,-1,-1,""}, jac={"jacred",JAC_DIR,"disabled",0,NULL,-1,-1,""};
static struct index_cache *running;
static int cache_tick(struct index_cache *job, g_br_ctx_t *s, bool stopping) {
    bool enabled = false;
    if (s && !stopping && !strcmp(s->cfg_path,RU_CONFIG)) {
        for (int i=0;i<s->nidx;i++) if (!strcmp(s->idx[i].type,job->type)) enabled=true;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    if (!enabled) {
        if (running==job) {
            kill(cache_pid,SIGTERM);
            while (waitpid(cache_pid,NULL,0)<0 && errno==EINTR) {}
            running=NULL;
        }
        job->state="disabled"; job->due=0;
        return -1;
    }
    const time_t period = (job == &jac) ? (7 * 86400) : 86400;
    if (running==job) {
        int status=0;
        pid_t r=waitpid(cache_pid,&status,WNOHANG);
        if (!r || (r<0 && errno==EINTR)) return 3000;
        bool ok=r>0 && WIFEXITED(status) && !WEXITSTATUS(status);
        job->state=ok ? "ready" : "retry";
        job->due=ts.tv_sec+(ok ? period : 3600);
        running=NULL;
    }
    if (job->due == 0 && job == &jac) {
        struct stat st;
        time_t now = time(NULL);
        if (stat(JAC_DIR "/search.db", &st) == 0 && st.st_size > 0 &&
            now >= st.st_mtime && (now - st.st_mtime) < period) {
            job->state = "ready";
            job->due = ts.tv_sec + (period - (now - st.st_mtime));
        }
    }
    if (ts.tv_sec >= job->due) {
        if (running) return 3000;
        /* Defer multi-GB download & FTS5 rebuild while running on battery */
        if (access("/run/korra-on-battery", F_OK) == 0 || access("/run/korra-pause-low", F_OK) == 0) {
            return 60000;
        }
        cache_pid=fork();
        if (!cache_pid) {
            for (int fd=3;fd<1024;fd++) close(fd);
            execl("/usr/sbin/korra-rucache","korra-rucache",job->dir,job==&jac ? "--jacred" : NULL,(char *)NULL);
            _exit(127);
        }
        if (cache_pid>0) { running=job; job->state="updating"; return 3000; }
        cache_pid=0; job->due=ts.tv_sec+3600; job->state="retry";
    }
    time_t rem = job->due - ts.tv_sec;
    if (rem > 86400) rem = 86400;
    return (int)rem * 1000;
}

static int caches_tick(g_br_ctx_t *s, bool stopping) {
    int j=cache_tick(&jac,s,stopping), r=cache_tick(&ru,s,stopping);
    return j<0 || (r>=0 && r<j) ? r : j;
}

static void cache_status(struct index_cache *job, char *out, size_t cap) {
    const char *path=job==&jac ? JAC_DIR "/search.db" : RU_DIR "/search.db";
    struct stat st;
    bool have_db = (strcmp(job->state,"disabled") != 0 && stat(path, &st) == 0);
    time_t mt = have_db ? st.st_mtime : 0;
    off_t  sz = have_db ? st.st_size  : 0;
    if (job->cached_state == job->state && job->cached_mtime == mt && job->cached_size == sz && job->cached_json[0]) {
        snprintf(out, cap, "%s", job->cached_json);
        return;
    }
    sqlite3 *db=NULL; sqlite3_stmt *qst=NULL;
    int rows=0, date=0;
    const char *counts=job==&jac ? "null" : "{}";
    const char *sql=job==&jac ? "SELECT rows,substr(name,5,8),(SELECT json_group_object(slug,n) FROM (" JR_SOURCES ")) FROM version" :
                               "SELECT rows,substr(name,5,8) FROM version";
    if (have_db && !sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL) &&
        !sqlite3_prepare_v2(db,sql,-1,&qst,NULL) && sqlite3_step(qst)==SQLITE_ROW) {
        rows=sqlite3_column_int(qst,0); date=sqlite3_column_int(qst,1);
        if (job==&jac && sqlite3_column_bytes(qst,2)>0 && sqlite3_column_bytes(qst,2)<(int)sizeof(job->cached_json)-100)
            counts=(const char *)sqlite3_column_text(qst,2);
    }
    snprintf(job->cached_json,sizeof(job->cached_json),"\"%s\":{%s\"state\":\"%s\",\"version\":%d,\"rows\":%d,\"sources\":%s}",job->type,
             job==&jac ? "\"dynamic\":true," : "",job->state,date,rows,counts);
    sqlite3_finalize(qst); sqlite3_close(db);
    job->cached_state = job->state;
    job->cached_mtime = mt;
    job->cached_size  = sz;
    snprintf(out, cap, "%s", job->cached_json);
}

/* Reopen counts per request so an atomic snapshot replacement needs no config reload. */
static int sr_sources(g_br_ctx_t *s, search_indexer_t *out, const search_indexer_t *probe, const char *indexer) {
    int n=0;
    search_indexer_t alias={0};
    bool alias_present=false;
    bool enabled=false;
    if (probe) {
        if (strcmp(probe->type,"jacred") || strcmp(probe->url,"https://jacred.su/database/latest.tar.zst")) {
            out[0]=*probe;
            return 1;
        }
    } else {
        pthread_mutex_lock(&s->mu);
        for (int i=0;i<s->nidx;i++) {
            if (strcmp(s->idx[i].type,"jacred")) out[n++]=s->idx[i];
            else {
                enabled=true;
                if (indexer && !strcasecmp(indexer,s->idx[i].id)) alias=s->idx[i];
            }
        }
        pthread_mutex_unlock(&s->mu);
        if (!enabled) return n;
    }
    sqlite3 *db=NULL; sqlite3_stmt *q=NULL;
    if (!sqlite3_open_v2(s->jac_db,&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL) &&
        !sqlite3_prepare_v2(db,JR_SOURCES,-1,&q,NULL)) {
        int end=n+SI_MAX;
        while (n<end && sqlite3_step(q)==SQLITE_ROW) {
            const char *slug=(const char *)sqlite3_column_text(q,0);
            if (!slug || strlen(slug)!=(size_t)sqlite3_column_bytes(q,0)) continue;
            search_indexer_t ix={.protocol="torrent",.type="jacred"};
            snprintf(ix.id,sizeof(ix.id),"%s%.32s",strcmp(slug,"rutracker") ? "jr_" : "",slug);
            snprintf(ix.url,sizeof(ix.url),"https://docs.jacred.stream/trackers/%.32s",slug);
            if (!strcmp(alias.url,ix.url)) alias_present=true;
            int j=0;
            while (j<n && strcasecmp(out[j].id,ix.id)) j++;
            if (j<n) continue;
            snprintf(ix.name,sizeof(ix.name),"JacRed · %.32s",slug);
            out[n++]=ix;
        }
    }
    sqlite3_finalize(q); sqlite3_close(db);
    /* Old per-tracker IDs are aliases only when no advertised ID matches. */
    if (alias_present) {
        for (int i=0;i<n;i++) if (!strcasecmp(out[i].id,alias.id)) return n;
        out[0]=alias;
        return 1;
    }
    return n;
}

static void sr_norm_text(const char *src, char *dst, size_t dsz) {
    size_t w = 0;
    bool sp = true;
    const unsigned char *p = (const unsigned char *)src;
    while (*p && w + 2 < dsz) {
        unsigned char c = *p;
        if (c == '\'') { p++; continue; }
        if (c == 0xE2 && p[1] == 0x80 && p[2] == 0x99) { p += 3; continue; }
        if (c == 0xD0 && p[1] == 0x81 && w + 2 < dsz) {
            dst[w++] = (char)0xD1; dst[w++] = (char)0x91; p += 2; sp = false; continue;
        }
        if (c == 0xD0 && p[1] >= 0x90 && p[1] <= 0x9F && w + 2 < dsz) {
            dst[w++] = (char)0xD0; dst[w++] = (char)(p[1] + 0x20); p += 2; sp = false; continue;
        }
        if (c == 0xD0 && p[1] >= 0xA0 && p[1] <= 0xAF && w + 2 < dsz) {
            dst[w++] = (char)0xD1; dst[w++] = (char)(p[1] - 0x20); p += 2; sp = false; continue;
        }
        if (c <= 0x20 || c == '.' || c == '-' || c == '_' || c == ':' || c == '/' || c == '\\' ||
            c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' || c == ',' ||
            c == '!' || c == '?' || c == ';' || c == '&' || c == '+' || c == '"' || c == '*' || c == '|') {
            if (!sp) { dst[w++] = ' '; sp = true; }
            p++;
            continue;
        }
        dst[w++] = (char)((c >= 'A' && c <= 'Z') ? (c + 32) : c);
        sp = false;
        p++;
    }
    while (w > 0 && dst[w - 1] == ' ') w--;
    dst[w] = '\0';
}

static bool sr_is_imdb_tok(const char *t, size_t len) {
    if (len < 8 || t[0] != 't' || t[1] != 't') return false;
    for (size_t i = 2; i < len; i++) if (!isdigit((unsigned char)t[i])) return false;
    return true;
}

static bool sr_query_match(const char *q, const char *title) {
    if (!q || !*q || !title) return true;
    char nq[400];
    sr_norm_text(q, nq, sizeof(nq));
    char toks[16][64];
    int ntok = 0;
    const char *p = nq;
    while (*p && ntok < 16) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ' ') e++;
        size_t tl = (size_t)(e - p);
        if (tl > 0 && tl < sizeof(toks[0]) &&
            !(tl == 1 && !isdigit((unsigned char)p[0])) &&
            !sr_is_imdb_tok(p, tl)) {
            memcpy(toks[ntok], p, tl);
            toks[ntok][tl] = '\0';
            ntok++;
        }
        p = e;
    }
    if (ntok < 2) return true;
    char nt[600];
    sr_norm_text(title, nt, sizeof(nt));
    for (int i = 0; i < ntok; i++) {
        if (!strstr(nt, toks[i])) return false;
    }
    return true;
}

static void sr_query(g_br_ctx_t *s, int fd, const char *t, const char *q, const char *cat, const char *imdb, const char *season, const char *ep, const char *off, const char *lim, const char *indexer, const sr_filters_t *f, const search_indexer_t *probe) {
    int maxlim = lim && *lim ? atoi(lim) : 50; if (maxlim < 1) maxlim = 50; if (maxlim > 100) maxlim = 100;
    int start = off && *off ? atoi(off) : 0; if (start < 0) start = 0;
    sr_result_t *all = calloc(512, sizeof(*all));
    search_indexer_t *idx = calloc(2 * SI_MAX, sizeof(*idx));
    if (!all || !idx) { free(all); free(idx); sr_err(fd, 500, "Error", 201, "out_of_memory"); return; }
    int nall = 0;
    int nidx=sr_sources(s,idx,probe,indexer);
    if (probe && !nidx) {
        const char msg[]="{\"ok\":false,\"error\":\"cache_not_ready\"}";
        sr_reply(fd,200,"OK","application/json",msg,sizeof(msg)-1); free(all); free(idx); return;
    }
    if (probe) maxlim = 1;
    else {
        int selected = 0;
        for (int i = 0; i < nidx; i++) {
            if (*indexer && strcasecmp(indexer, idx[i].id)) continue;
            if (*f->protocol && strcmp(f->protocol, idx[i].protocol)) continue;
            if (f->minseeds && strcmp(idx[i].protocol, "torrent")) continue;
            if (selected != i) idx[selected] = idx[i];
            selected++;
        }
        nidx = selected;
    }
    const char *mode = t[0] ? t : "search";
    /* shortcut: with many indexers, cap the PER-INDEXER query budget (page size stays maxlim) */
    int pagelim = maxlim;
    int perlim = nidx > 8 ? (500 / nidx < 10 ? 10 : 500 / nidx) : maxlim;
    if (perlim > pagelim) perlim = pagelim;
    /* deadline: 44 indexers x 25s worst case would run for minutes; bound the whole fan-out below webd's 90s */
    struct timespec ts0; clock_gettime(CLOCK_MONOTONIC, &ts0);
    bool any_ok = false;
    for (int i = 0; i < nidx && nall < 500; i++) {
        search_indexer_t *ix = &idx[i];
        int first = nall;
        if (i > 0) {
            struct timespec ts1; clock_gettime(CLOCK_MONOTONIC, &ts1);
            double el = (double)(ts1.tv_sec - ts0.tv_sec) + (double)(ts1.tv_nsec - ts0.tv_nsec) / 1e9;
            if (el > 75.0) { dlog("Search: deadline after %.0fs, skipping %d remaining indexers", el, nidx - i); break; }
        }
        bool jac = !strcmp(ix->type,"jacred");
        if (jac || !strcmp(ix->type,"rutracker")) {
            int stop = nall + perlim + (nidx==1 ? start : 0);
            bool ok = sr_local(s,ix,probe ? (jac ? "" : "ubuntu") : q,all,&nall,stop<500 ? stop : 500,f,cat);
            if (probe) {
                const char *msg = ok && !nall && jac ? "{\"ok\":false,\"error\":\"empty_snapshot\"}" : ok && nall ? "{\"ok\":true,\"status\":200}" : "{\"ok\":false,\"error\":\"cache_not_ready\"}";
                sr_reply(fd,200,"OK","application/json",msg,strlen(msg)); free(all); free(idx); return;
            }
            if (!ok && nidx==1) { free(all); free(idx); sr_err(fd,503,"Unavailable",100,"cache_not_ready"); return; }
            if (ok) any_ok=true;
            continue;
        }
        bool apib = !strcasecmp(ix->type, "apibay");
        bool yts = !strcmp(ix->type, "yts"), nyaa = !strcmp(ix->type, "nyaa");
        bool rutor = !strcmp(ix->type, "rutor");
        bool knaben = !strcmp(ix->type, "knaben");
        bool tcsv = !strcmp(ix->type, "torrentscsv");
        bool trbg = !strcmp(ix->type, "therarbg");
        char u[2048], post_body[1200] = {0};
        if (apib || yts || nyaa || rutor || knaben || tcsv || trbg) {
            size_t end = strlen(ix->url);
            while (end && ix->url[end-1] == '/') ix->url[--end] = 0;
            if (knaben) {
                const char *sp = strstr(ix->url, "://");
                bool has_path = sp && strchr(sp + 3, '/') != NULL;
                snprintf(u, sizeof(u), "%s%s", ix->url, has_path ? "" : "/v1");
                char jq[840], cbuf[160] = {0};
                json_esc(q, jq, sizeof(jq));
                if (!probe && cat && *cat) {
                    long kcats[8];
                    int nkcats = 0;
                    const char *cp = cat;
                    while (*cp && nkcats < 8) {
                        const char *comma = strchr(cp, ',');
                        size_t tl = comma ? (size_t)(comma - cp) : strlen(cp);
                        long kc = 0;
                        if (tl == 4) {
                            if (!strncmp(cp, "2000", 4)) kc = 3000000;
                            else if (!strncmp(cp, "5000", 4)) kc = 2000000;
                            else if (!strncmp(cp, "5070", 4)) kc = 6000000;
                            else if (!strncmp(cp, "3000", 4)) kc = 1000000;
                            else if (!strncmp(cp, "4000", 4)) kc = 4000000;
                            else if (!strncmp(cp, "6000", 4)) kc = 7000000;
                            else if (!strncmp(cp, "7000", 4)) kc = 9000000;
                        }
                        if (kc) {
                            bool dup = false;
                            for (int j = 0; j < nkcats; j++) if (kcats[j] == kc) dup = true;
                            if (!dup) kcats[nkcats++] = kc;
                        }
                        cp = comma ? comma + 1 : cp + tl;
                    }
                    if (nkcats > 0) {
                        size_t cw = (size_t)snprintf(cbuf, sizeof(cbuf), ",\"categories\":[");
                        for (int j = 0; j < nkcats && cw + 16 < sizeof(cbuf); j++)
                            cw += (size_t)snprintf(cbuf + cw, sizeof(cbuf) - cw, "%s%ld", j ? "," : "", kcats[j]);
                        snprintf(cbuf + cw, sizeof(cbuf) - cw, "]");
                    }
                }
                snprintf(post_body, sizeof(post_body),
                         "{\"query\":\"%s\",\"size\":%d,\"order_by\":\"seeders\",\"order_direction\":\"desc\",\"hide_unsafe\":true,\"hide_xxx\":false%s}",
                         jq, probe ? 1 : perlim, cbuf);
            } else if (tcsv) {
                char eq[480];
                dhttp_url_encode(q, eq, sizeof(eq));
                size_t ul = strlen(ix->url);
                bool has_ep = ul >= 15 && !strcmp(ix->url + ul - 15, "/service/search");
                snprintf(u, sizeof(u), "%s%s?q=%s&size=%d", ix->url, has_ep ? "" : "/service/search", eq, probe ? 1 : perlim);
            } else if (trbg) {
                char sq[400], eq[480];
                size_t sw = 0;
                bool prev_sp = true;
                for (const char *qp = q; *qp && sw + 1 < sizeof(sq); qp++) {
                    char ch = *qp;
                    if (ch == ':' || ch == '/' || ch == '\\' || ch == '?' || ch == '#') ch = ' ';
                    if (ch == ' ') { if (prev_sp) continue; prev_sp = true; }
                    else prev_sp = false;
                    sq[sw++] = ch;
                }
                while (sw && sq[sw - 1] == ' ') sw--;
                sq[sw] = 0;
                dhttp_url_encode(sq, eq, sizeof(eq));
                const char *cseg = "";
                if (!probe && cat) {
                    if (!strcmp(cat, "2000")) cseg = "category:Movies:";
                    else if (!strcmp(cat, "5000")) cseg = "category:TV:";
                    else if (!strcmp(cat, "5070")) cseg = "category:Anime:";
                    else if (!strcmp(cat, "3000")) cseg = "category:Music:";
                }
                snprintf(u, sizeof(u), "%s/get-posts/%skeywords:%s:order:-se:format:json/", ix->url, cseg, eq);
            } else {
                char eq[1200]; dhttp_url_encode(q, eq, sizeof(eq));
                const char *path = yts ? "/api/v2/list_movies.json?query_term=" : nyaa ? "/?page=rss&q=" : "/q.php?q=";
                if (rutor) snprintf(u, sizeof(u), "%s/search/0/0/100/0/%s/", ix->url, eq);
                else snprintf(u, sizeof(u), "%s%s%s", ix->url, path, eq);
            }
        } else {
            char b[512], eq[360], ec[180], ek[256]; snprintf(b, sizeof(b), "%.480s", ix->url); size_t l = strlen(b); while (l && b[l-1] == '/') b[--l] = 0;
            dhttp_url_encode(q, eq, sizeof(eq)); dhttp_url_encode(cat ? cat : "", ec, sizeof(ec)); dhttp_url_encode(ix->key, ek, sizeof(ek));
            snprintf(u, sizeof(u), "%.480s%st=%s&q=%s%s%s&limit=%d", b, strchr(b, '?') ? "&" : "?", mode, eq[0] ? eq : "%20", ec[0] ? "&cat=" : "", ec, perlim);
            size_t w = strlen(u);
            if (imdb && *imdb && w < sizeof(u) - 40) w += (size_t)snprintf(u + w, sizeof(u) - w, "&imdbid=%.20s", imdb);
            if (season && *season && w < sizeof(u) - 30) w += (size_t)snprintf(u + w, sizeof(u) - w, "&season=%.10s", season);
            if (ep && *ep && w < sizeof(u) - 30) w += (size_t)snprintf(u + w, sizeof(u) - w, "&ep=%.10s", ep);
            if (ek[0]) snprintf(u + w, sizeof(u) - w, "%sapikey=%s", strchr(u, '?') ? "&" : "?", ek);
        }
        dhttp_resp_t r; memset(&r, 0, sizeof(r));
        bool ok = dhttp_request(knaben ? "POST" : "GET", u, NULL,
                                knaben ? "application/json" : NULL,
                                knaben ? post_body : NULL,
                                knaben ? strlen(post_body) : 0,
                                2 * 1024 * 1024, &r);
        int st = r.status; char *body = (ok && r.body && st == 200) ? strdup(r.body) : NULL;
        dhttp_resp_free(&r);
        int stop = nall + perlim < 500 ? nall + perlim : 500;
        bool ru_ok = rutor && body && sr_rutor(body, ix, all, &nall, stop);
        bool j_ok = false;
        if (body) {
            if (knaben) j_ok = sr_knaben(body, ix, all, &nall, stop);
            else if (tcsv) j_ok = sr_torrentscsv(body, ix, all, &nall, stop);
            else if (trbg) j_ok = sr_therarbg(body, ix, all, &nall, stop);
        }
        if (probe) {
            char status[16];
            bool valid = body && ((knaben || tcsv || trbg) ? j_ok :
                rutor ? ru_ok && nall > 0 :
                yts ? (json_get_str(body, "status", status, sizeof(status)) && !strcmp(status,"ok") && json_find_key(body,"movie_count")) :
                apib ? (strchr(body, '[') && strstr(body, "\"info_hash\"")) :
                (strstr(body, "<rss") && strstr(body, "<channel") && strstr(body, "</rss>") && !strstr(body, "<error")));
            char msg[144];
            snprintf(msg, sizeof(msg), "{\"ok\":%s,\"status\":%d,\"error\":\"%s\"}", valid ? "true" : "false", st,
                     valid ? "" : !ok ? "unreachable" : st != 200 ? "http_error" : "invalid_feed");
            sr_reply(fd, 200, "OK", "application/json", msg, strlen(msg));
            free(body);
            free(all);
            free(idx);
            return;
        }
        if (!body) { dlog("Search indexer '%s' failed (ok=%d status=%d)", ix->id, ok, st); continue; }
        if (rutor && !ru_ok) { free(body); continue; }
        if ((knaben || tcsv || trbg) && !j_ok) { dlog("Search indexer '%s' invalid JSON feed", ix->id); free(body); continue; }
        any_ok = true;
        if (knaben || tcsv || trbg) {
            /* already parsed above */
        } else if (yts) {
            sr_yts(body, ix, all, &nall, stop);
        } else if (apib) {
            sr_result_t tmp[120]; int nn = 0;
            if (sr_apibay(body, strlen(body), ix, tmp, &nn, 120)) {  for (int k = 0; k < nn && nall < 500; k++) all[nall++] = tmp[k]; }
        } else if (!rutor) {
            if (strstr(body, "<!DOCTYPE") || strstr(body, "<!ENTITY")) { free(body); continue; }
            const char *p = body, *end = body + strlen(body), *it; int cnt = 0;
            while ((it = memmem(p, (size_t)(end - p), "<item", 5)) && cnt < 120 && nall < 500) {
                const char *gt = memchr(it + 5, '>', (size_t)(end - it)); if (!gt) break; it = gt + 1;
                const char *ie = memmem(it, (size_t)(end - it), "</item>", 7); if (!ie) break;
                if (sr_item(it, ie, ix, &all[nall])) { all[nall].idx = i; nall++; cnt++; }
                p = ie + 7;
            }
        }
        free(body);
        /* Torznab/Newznab apply cat upstream; native sources use normalized groups. */
        int end_count = nall;
        nall = first;
        for (int k = first; k < end_count; k++) {
            if ((apib || nyaa || yts || knaben || trbg) && *cat && !sr_cat_match(cat, all[k].category)) continue;
            if (trbg && !sr_query_match(q, all[k].title)) continue;
            if (!sr_matches(&all[k], f)) continue;
            if (nall != k) all[nall] = all[k];
            nall++;
        }
    }
    free(idx);
    idx = NULL;
    if (nidx && !any_ok) { free(all); sr_err(fd, 502, "Bad Gateway", 100, "upstream_unreachable"); return; }
    /* Torrents by seeders; usenet stays in source order. Feed insertion sort preserves source order for ties. */
    for (int i = 0; i < nall; i++) for (int k = i + 1; k < nall; k++) if (!strcmp(all[i].dl, all[k].dl) && !strcmp(all[i].title, all[k].title)) { memmove(&all[k], &all[k+1], (size_t)(nall - k - 1) * sizeof(*all)); nall--; k--; }
    for (int i = 1; i < nall; i++) {
        sr_result_t v = all[i]; int j = i - 1;
        while (j >= 0 && sr_before(&v, &all[j], f->sort)) { all[j + 1] = all[j]; j--; }
        all[j + 1] = v;
    }
    size_t cap = 8192, len = 0; char *resp = malloc(cap); if (!resp) { free(all); sr_err(fd, 500, "Error", 201, "out_of_memory"); return; }
    len += (size_t)snprintf(resp, cap, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\" xmlns:torznab=\"http://torznab.com/schemas/2015/feed\" xmlns:newznab=\"http://www.newznab.com/DTD/2010/feeds/attributes/\"><channel><title>KorraOS Search</title><description>Results from connected indexers</description><newznab:response offset=\"%d\" total=\"%d\"/>", start, nall);
    for (int k = 0; k < pagelim && start + k < nall; k++) {
        sr_result_t *r = &all[start + k];
        char tt[1140], tu[2140], tg[1140], tc[300], tp[180], ix[300];
        sr_esc(r->title, tt, sizeof(tt)); sr_esc(r->dl, tu, sizeof(tu)); sr_esc(r->idx_id[0] ? r->idx_id : r->dl, tg, sizeof(tg));
        sr_esc(r->category, tc, sizeof(tc)); sr_esc(r->pubdate, tp, sizeof(tp)); sr_esc(r->idx_name, ix, sizeof(ix));
        size_t need = strlen(tt) + 3 * strlen(tu) + strlen(tg) + strlen(tc) + strlen(tp) + strlen(ix) + 1600;
        if (len + need > cap) { if (len + need > 1000000) break; while (cap < len + need) cap *= 2; char *nr = realloc(resp, cap); if (!nr) break; resp = nr; }
        len += (size_t)snprintf(resp + len, cap - len, "<item><title>%s</title><guid isPermaLink=\"false\">%s</guid><link>%s</link><description>%s</description><pubDate>%s</pubDate><size>%lld</size><category>%s</category><enclosure url=\"%s\" length=\"%lld\" type=\"%s\"/><torznab:attr name=\"indexerId\" value=\"%s\"/><torznab:attr name=\"indexer\" value=\"%s\"/>", tt, tg, tu, tu, tp, (long long)(r->size > 0 ? r->size : 0), tc, tu, (long long)(r->size > 0 ? r->size : 0), !strcmp(r->protocol, "usenet") ? "application/x-nzb" : "application/x-bittorrent", tg, ix);
        len += (size_t)snprintf(resp + len, cap - len, "<torznab:attr name=\"protocol\" value=\"%s\"/>", r->protocol);
        if (r->ih[0]) { char hi[64]; sr_esc(r->ih, hi, sizeof(hi)); len += (size_t)snprintf(resp + len, cap - len, "<torznab:attr name=\"infohash\" value=\"%s\"/>", hi); }
        len += (size_t)snprintf(resp + len, cap - len, "<torznab:attr name=\"category\" value=\"%s\"/>", tc);
        if (r->seeds >= 0) len += (size_t)snprintf(resp + len, cap - len, "<torznab:attr name=\"seeders\" value=\"%lld\"/><torznab:attr name=\"peers\" value=\"%lld\"/>", (long long)r->seeds, (long long)(r->peers < r->seeds ? r->seeds : r->peers));
        len += (size_t)snprintf(resp + len, cap - len, "</item>\n");
    }
    len += (size_t)snprintf(resp + len, cap - len, "</channel></rss>\n");
    sr_reply(fd, 200, "OK", "application/xml; charset=utf-8", resp, len);
    free(resp); free(all);
}

static bool sr_urldec(const char *in, size_t n, char *out, size_t osz) {
    size_t w = 0;
    for (size_t i = 0; i < n && w + 1 < osz; i++) {
        if (in[i] == '+') out[w++] = ' ';
        else if (in[i] == '%' && i + 2 < n && isxdigit((unsigned char)in[i+1]) && isxdigit((unsigned char)in[i+2])) {
            char x[3] = { in[i+1], in[i+2], 0 }; out[w++] = (char)strtol(x, NULL, 16); i += 2;
        } else out[w++] = in[i];
    }
    out[w] = 0; return w > 0;
}

static void sr_caps(g_br_ctx_t *s, int fd, const char *v, const char *key, const char *indexer) {
    (void)v; (void)key;
    char *b = malloc(65536);
    search_indexer_t *idx = calloc(2 * SI_MAX, sizeof(*idx));
    if (!b || !idx) { free(b); free(idx); sr_err(fd, 500, "Error", 201, "out_of_memory"); return; }
    size_t w = 0;
    w += (size_t)snprintf(b + w, 65536 - w, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<caps><server title=\"KorraOS Search\" version=\"1.0\"/><limits max=\"100\" default=\"50\"/><searching><search available=\"yes\" supportedParams=\"q,cat,limit,offset\"/><tv-search available=\"yes\" supportedParams=\"q,cat,season,ep,imdbid\"/><movie-search available=\"yes\" supportedParams=\"q,cat,imdbid\"/><music-search available=\"yes\" supportedParams=\"q,cat\"/><book-search available=\"yes\" supportedParams=\"q,cat\"/></searching><categories><category id=\"2000\" name=\"Movies\"><subcat id=\"2040\" name=\"HD\"/><subcat id=\"2045\" name=\"UHD\"/><subcat id=\"2044\" name=\"SD\"/></category><category id=\"5000\" name=\"TV\"><subcat id=\"5040\" name=\"HD\"/><subcat id=\"5045\" name=\"UHD\"/><subcat id=\"5030\" name=\"SD\"/></category><category id=\"3000\" name=\"Audio\"><subcat id=\"3010\" name=\"MP3\"/><subcat id=\"3040\" name=\"Lossless\"/></category><category id=\"7000\" name=\"Books\"><subcat id=\"7020\" name=\"EBook\"/><subcat id=\"7030\" name=\"Comics\"/></category><category id=\"4000\" name=\"PC\"/><category id=\"6000\" name=\"Console\"/></categories>");
    int n=sr_sources(s,idx,NULL,indexer);
    for (int i = 0; i < n; i++) {
        if (indexer && *indexer && strcasecmp(indexer, idx[i].id) != 0) continue;
        if (65536 - w < 720) { free(b); free(idx); sr_err(fd,500,"Error",201,"caps_too_large"); return; }
        char ei[180], en[300], ep[80]; sr_esc(idx[i].id, ei, sizeof(ei)); sr_esc(idx[i].name, en, sizeof(en)); sr_esc(idx[i].protocol, ep, sizeof(ep));
        w += (size_t)snprintf(b + w, 65536 - w, "<indexer id=\"%s\" name=\"%s\" protocol=\"%s\" type=\"%s\"/>", ei, en, ep, idx[i].type);
    }
    w += (size_t)snprintf(b + w, 65536 - w, "</caps>\n");
    sr_reply(fd, 200, "OK", "application/xml; charset=utf-8", b, w);
    free(b);
    free(idx);
}

static void sr_handle(g_br_ctx_t *s, int fd) {
    char buf[8193]; size_t got = 0; bool done_hdr = false; size_t hlen = 0;
    while (got < sizeof(buf) - 1) {
        ssize_t n = recv(fd, buf + got, sizeof(buf) - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n; buf[got] = 0;
        char *he = strstr(buf, "\r\n\r\n"); if (he) { done_hdr = true; hlen = (size_t)(he - buf) + 4; break; }
        if (got > 7000) break;
    }
    if (!done_hdr) { sr_err(fd, 400, "Bad Request", 100, "bad_request"); return; }
    char method[10] = {0}, target[2400] = {0};
    if (sscanf(buf, "%9s %2399s HTTP/%*[^\r\n]", method, target) != 2) { sr_err(fd, 400, "Bad Request", 100, "bad_request"); return; }
    if (strcmp(method, "GET") != 0) { sr_err(fd, 405, "Method Not Allowed", 100, "method_not_allowed"); return; }
    const char *hd = memmem(buf, hlen, "Sec-Fetch-Mode:", 15);
    if (hd && hd < buf + hlen) { sr_err(fd, 403, "Forbidden", 910, "browser_origin_not_allowed"); return; }
    bool caps_route = !strncmp(target, "/api/v1/caps", 12) && (target[12] == 0 || target[12] == '?' || target[12] == '/');
    if (strncmp(target, "/api/v1/", 8) != 0 && strncmp(target, "/api.php?", 9) != 0) {
        if (!strcmp(target, "/")) sr_reply(fd, 200, "OK", "text/plain; charset=utf-8", "KorraOS Torznab API v1: /api/v1/caps and /api/v1/search\n", sizeof("KorraOS Torznab API v1: /api/v1/caps and /api/v1/search\n") - 1);
        else sr_err(fd, 404, "Not Found", 901, "no_such_route");
        return;
    }
    char *qs = strchr(target, '?'); if (!qs) { sr_err(fd, 400, "Bad Request", 100, "missing_query"); return; } *qs++ = 0;
    char key[160] = {0}, t[32] = {0}, q[400] = {0}, cat[180] = {0}, imdb[32] = {0}, season[16] = {0}, ep[16] = {0}, off[16] = {0}, lim[16] = {0}, indexer[64] = {0};
    sr_filters_t filters = {0};
    const char *p = qs;
    while (p && *p) {
        const char *amp = strchr(p, '&'); size_t ln = amp ? (size_t)(amp - p) : strlen(p);
        if (strchr(p, '&') == NULL) { /* last parameter */ }
        const char *eq = memchr(p, '=', ln); size_t kl = eq ? (size_t)(eq - p) : 0; size_t vl = eq ? (ln > kl + 1 ? ln - kl - 1 : 0) : 0; const char *vv = eq ? eq + 1 : "";
        if (kl == 6 && !memcmp(p, "apikey", 6)) sr_urldec(vv, vl, key, sizeof(key));
        else if (kl == 1 && p[0] == 't') sr_urldec(vv, vl, t, sizeof(t));
        else if (kl == 1 && p[0] == 'q') sr_urldec(vv, vl, q, sizeof(q));
        else if (kl == 3 && !memcmp(p, "cat", 3)) sr_urldec(vv, vl, cat, sizeof(cat)); /* numeric cats passed through to upstream */
        else if (kl == 6 && !memcmp(p, "imdbid", 6)) sr_urldec(vv, vl, imdb, sizeof(imdb));
        else if (kl == 6 && !memcmp(p, "season", 6)) sr_urldec(vv, vl, season, sizeof(season));
        else if (kl == 2 && !memcmp(p, "ep", 2)) sr_urldec(vv, vl, ep, sizeof(ep));
        else if (kl == 6 && !memcmp(p, "offset", 6)) sr_urldec(vv, vl, off, sizeof(off));
        else if (kl == 5 && !memcmp(p, "limit", 5)) sr_urldec(vv, vl, lim, sizeof(lim));
        else if (kl == 7 && !memcmp(p, "indexer", 7)) sr_urldec(vv, vl, indexer, sizeof(indexer));
        else if (kl == 8 && !memcmp(p, "protocol", 8)) sr_urldec(vv, vl, filters.protocol, sizeof(filters.protocol));
        else if (kl == 7 && !memcmp(p, "quality", 7)) sr_urldec(vv, vl, filters.quality, sizeof(filters.quality));
        else if (kl == 4 && !memcmp(p, "sort", 4)) sr_urldec(vv, vl, filters.sort, sizeof(filters.sort));
        else if (kl == 7 && !memcmp(p, "minsize", 7)) filters.minsize = sr_number(vv, vl);
        else if (kl == 7 && !memcmp(p, "maxsize", 7)) filters.maxsize = sr_number(vv, vl);
        else if (kl == 8 && !memcmp(p, "minseeds", 8)) filters.minseeds = sr_number(vv, vl);
        p = amp ? amp + 1 : NULL;
    }

    const char *hdr = strstr(buf, "\r\n");
    char xa[200] = {0}; const char *xa_hdr = strcasestr(hdr, "\r\nX-Api-Key:"); if (xa_hdr && xa_hdr < buf + hlen) { const char *v = xa_hdr + 11; while (*v == ' ' || *v == '\t') v++; size_t vn = strcspn(v, "\r\n"); if (vn < sizeof(xa)) { memcpy(xa, v, vn); xa[vn] = 0; } }
    if (!key[0]) snprintf(key, sizeof(key), "%.159s", xa);
    if (!sr_const_eq(key, s->key) || !key[0]) { sr_err(fd, 401, "Unauthorized", 100, "invalid_api_key"); return; }
    if (!t[0] && caps_route) snprintf(t, sizeof(t), "caps");
    else if (!t[0]) {
        if (!strncmp(target, "/api/v1/tvsearch", 16)) snprintf(t, sizeof(t), "tvsearch");
        else if (!strncmp(target, "/api/v1/movie", 13)) snprintf(t, sizeof(t), "movie");
        else if (!strncmp(target, "/api/v1/music", 13)) snprintf(t, sizeof(t), "music");
        else if (!strncmp(target, "/api/v1/book", 12)) snprintf(t, sizeof(t), "book");
        else snprintf(t, sizeof(t), "search");
    }
    for (char *c = t; *c; c++) *c = (char)tolower((unsigned char)*c);
    if (!strcmp(t, "caps")) { sr_caps(s, fd, NULL, key, indexer); return; }
    if (!strcmp(t, "getnzb") || !strcmp(t, "getnzburl")) { sr_err(fd, 400, "Bad Request", 100, "use_debrid_upload_queue"); return; }
    if (strcmp(t, "") && strcmp(t, "search") && strcmp(t, "tvsearch") && strcmp(t, "movie") && strcmp(t, "music") && strcmp(t, "book")) { sr_err(fd, 200, "OK", 202, "no_such_function"); return; }
    static const char *bad_chars = "\r\n\t&#;";
    if (t[0] == '\0') snprintf(t, sizeof(t), "search");
    if (off[0] && !isdigit((unsigned char)off[0])) { sr_err(fd, 400, "Bad Request", 100, "bad_offset"); return; }
    if (lim[0] && (!isdigit((unsigned char)lim[0]) || atoi(lim) < 1 || atoi(lim) > 100)) { sr_err(fd, 400, "Bad Request", 100, "bad_limit"); return; }
    if (off[0] && atoi(off) > 10000) { sr_err(fd, 400, "Bad Request", 100, "bad_offset"); return; }
    if (season[0] && (!isdigit((unsigned char)season[0]) || strlen(season) > 4)) { sr_err(fd, 400, "Bad Request", 100, "bad_season"); return; }
    if (ep[0] && (!isdigit((unsigned char)ep[0]) || strlen(ep) > 4)) { sr_err(fd, 400, "Bad Request", 100, "bad_ep"); return; }
    for (char *c = cat; *c; c++) if (!isdigit((unsigned char)*c) && *c != ',') { sr_err(fd, 400, "Bad Request", 100, "bad_cat"); return; }
    for (char *c = imdb; *c; c++) if (!isalnum((unsigned char)*c)) { sr_err(fd, 400, "Bad Request", 100, "bad_imdbid"); return; }
    for (char *c = indexer; *c; c++) if (!isalnum((unsigned char)*c) && *c != '_' && *c != '-') { sr_err(fd, 400, "Bad Request", 100, "bad_indexer"); return; }
    for (const char *c = q; *c; c++) if ((unsigned char)*c < 32) { sr_err(fd, 400, "Bad Request", 100, "bad_q"); return; }
    (void)bad_chars;
    if (filters.minsize < 0 || filters.maxsize < 0 || filters.minseeds < 0 ||
        (filters.maxsize && filters.minsize > filters.maxsize) ||
        (*filters.protocol && strcmp(filters.protocol,"torrent") && strcmp(filters.protocol,"usenet")) ||
        (*filters.quality && strcmp(filters.quality,"480p") && strcmp(filters.quality,"720p") &&
         strcmp(filters.quality,"1080p") && strcmp(filters.quality,"2160p")) ||
        (*filters.sort && strcmp(filters.sort,"smallest") && strcmp(filters.sort,"largest") &&
         strcmp(filters.sort,"seeds") && strcmp(filters.sort,"title"))) {
        sr_err(fd, 400, "Bad Request", 100, "invalid_filter"); return;
    }
    if (!q[0] && !strcmp(t, "search")) { sr_err(fd, 400, "Bad Request", 100, "missing_q"); return; }
    const char *ph = strstr(buf, "\r\nX-Korra-Probe: ");
    search_indexer_t draft = {0};
    if (ph) {
        ph += sizeof("\r\nX-Korra-Probe: ") - 1;
        char raw[840]; size_t len = strcspn(ph, "\r\n");
        if (len >= sizeof(raw)) return;
        memcpy(raw, ph, len); raw[len] = 0;
        char *cursor = raw, *type = strsep(&cursor, "|"), *url = strsep(&cursor, "|");
        if (!cursor || !url || !sr_url(url) || strlen(type) >= sizeof(draft.type) ||
            strlen(url) >= sizeof(draft.url) || strlen(cursor) >= sizeof(draft.key)) return;
        strcpy(draft.type, type); strcpy(draft.url, url); strcpy(draft.key, cursor);
    }
    sr_query(s, fd, t, q, cat, imdb, season, ep, off, lim, indexer, &filters, ph ? &draft : NULL);
}

void *sr_main(void *arg) {
    g_br_ctx_t *s = arg;
    while (!s->stop) {
        struct pollfd pf = { .fd = s->fd, .events = POLLIN };
        /* shutdown(s->fd, 2) in search_stop() wakes poll(-1) immediately -> 0 idle CPU wakeups */
        int rc = poll(&pf, 1, -1);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (s->stop || !(pf.revents & POLLIN)) continue;
        int cfd = accept(s->fd, NULL, NULL);
        if (cfd < 0) continue;
        struct timeval tv = { 8, 0 }; setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)); setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        sr_handle(s, cfd); close(cfd);
    }
    return NULL;
}

g_br_ctx_t *search_create(const char *cfg_path) {
    g_br_ctx_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->fd = -1;
    snprintf(s->cfg_path, sizeof(s->cfg_path), "%.500s", cfg_path ? cfg_path : "");
    snprintf(s->key_path, sizeof(s->key_path), "%.500s.search.key", s->cfg_path);
    strcpy(s->cache_db, RU_DIR "/search.db");
    strcpy(s->jac_db, JAC_DIR "/search.db");
    if (strcmp(s->cfg_path, RU_CONFIG)) {
        const char *slash = strrchr(s->cfg_path, '/');
        snprintf(s->jac_db,sizeof(s->jac_db),"%.*sjacred/search.db",
                 slash ? (int)(slash-s->cfg_path+1) : 0, s->cfg_path);
        snprintf(s->cache_db,sizeof(s->cache_db),"%.*srutracker/search.db",
                 slash ? (int)(slash-s->cfg_path+1) : 0, s->cfg_path);
    }
    pthread_mutex_init(&s->mu, NULL);
    sr_load(s);
    FILE *k = fopen(s->key_path, "r");
    if (k) { if (fgets(s->key, sizeof(s->key), k)) s->key[strcspn(s->key, "\r\n")] = 0; fclose(k); }
    if (!s->key[0]) {
        /* shortcut: kernel 3.10 on the device has no getrandom(); /dev/urandom is the portable source */
        uint8_t b[24];
#ifdef KORRA_TLS
        int gr = gnutls_rnd(GNUTLS_RND_KEY, b, sizeof(b));
#else
        int gr = -1, uf = open("/dev/urandom", O_RDONLY);
        if (uf >= 0) { gr = (read(uf, b, sizeof(b)) == (ssize_t)sizeof(b)) ? 0 : -1; close(uf); }
#endif
        if (gr == 0) {
            static const char hx[] = "0123456789abcdef";
            for (size_t i = 0; i < sizeof(b); i++) { s->key[i*2] = hx[b[i] >> 4]; s->key[i*2+1] = hx[b[i] & 15]; }
            s->key[sizeof(b)*2] = 0;
            char kdir[540];
            snprintf(kdir, sizeof(kdir), "%.500s", s->key_path);
            char *slash = strrchr(kdir, '/');
            if (slash) { *slash = 0; mkdir(kdir, 0700); }
            int fd = open(s->key_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
            if (fd >= 0) { (void)!write(fd, s->key, strlen(s->key)); (void)!write(fd, "\n", 1); close(fd); }
        }
    }
    return s;
}
int search_start(g_br_ctx_t *s) {
    if (!s || !s->key[0]) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (snprintf(a.sun_path, sizeof(a.sun_path), "%s.sock", s->cfg_path) >= (int)sizeof(a.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    unlink(a.sun_path);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) || chmod(a.sun_path, 0600) || listen(fd, 8)) {
        close(fd);
        return -1;
    }
    memcpy(s->socket_path, a.sun_path, sizeof(a.sun_path));
    {
        struct stat sst;
        if (lstat(a.sun_path, &sst) == 0) {
            s->sock_dev = sst.st_dev;
            s->sock_ino = sst.st_ino;
            s->sock_stat_ok = true;
        } else {
            s->sock_stat_ok = false;
        }
    }
    s->fd = fd;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    (void)pthread_attr_setstacksize(&attr, 512 * 1024);
    int prc = pthread_create(&s->thr, &attr, sr_main, s);
    pthread_attr_destroy(&attr);
    if (prc != 0) { close(fd); s->fd = -1; return -1; }
    return 0;
}
void search_stop(g_br_ctx_t *s) { if (s && s->thr) { s->stop = true; shutdown(s->fd, 2); pthread_join(s->thr, NULL); s->thr = 0; } }
void search_destroy(g_br_ctx_t *s) { if (!s) return; search_stop(s); if (s->fd >= 0) close(s->fd); if (s->socket_path[0]) { struct stat cur; if (!s->sock_stat_ok || (lstat(s->socket_path, &cur) == 0 && cur.st_dev == s->sock_dev && cur.st_ino == s->sock_ino)) unlink(s->socket_path); } pthread_mutex_destroy(&s->mu); free(s); }
void search_reload(g_br_ctx_t *s) { if (s) sr_load(s); }
bool search_authorize(g_br_ctx_t *s, const char *key, uint32_t ip) { (void)ip; if (!s || !key || !key[0]) return false; pthread_mutex_lock(&s->mu); bool ok = sr_const_eq(key, s->key); pthread_mutex_unlock(&s->mu); return ok; }
