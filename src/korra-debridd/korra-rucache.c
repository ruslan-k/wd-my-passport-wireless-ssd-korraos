/* One-shot, low priority cache builder. Runs as korra, never in the search thread. */
#define _GNU_SOURCE
#include <archive.h>
#include <archive_entry.h>
#include <curl/curl.h>
#include <gnutls/crypto.h>
#include <sqlite3.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define LIST_URL "https://cloud-api.yandex.net/v1/disk/public/resources?public_key=https%3A%2F%2Fdisk.yandex.ru%2Fd%2FEPd4aUMWzv2aSQ&limit=100&sort=-name&fields=_embedded.items.name,_embedded.items.size,_embedded.items.sha256,_embedded.items.file"
#define MAX_ARCHIVE (512LL << 20)
#ifndef MIN_ROWS
#define MIN_ROWS 2000000
#endif
struct version { char name[32], digest[65], url[4096]; long long bytes; };
static int rows, skipped;

static int fetch(const char *url, FILE *fp, long long cap) {
    CURL *h = curl_easy_init();
    if (!h) return -1;
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 256L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 3600L);
    curl_easy_setopt(h, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)cap);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
    int rc = curl_easy_perform(h);
    long status = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(h);
    if (rc || status != 200) fprintf(stderr, "RuTracker fetch: curl %d, HTTP %ld\n", rc, status);
    return rc || status != 200 || fflush(fp);
}

static int latest(struct version *v) {
    char *json = NULL;
    size_t n = 0;
    FILE *f = open_memstream(&json, &n);
    if (!f) return -1;
    int rc = fetch(LIST_URL, f, 256*1024);
    if (fclose(f) || rc || !n || n > 256*1024) { free(json); return -1; }
    sqlite3 *db = NULL;
    sqlite3_stmt *q = NULL;
    const char *sql = "SELECT json_extract(value,'$.name') AS name,json_extract(value,'$.sha256'),"
        "json_extract(value,'$.file'),json_extract(value,'$.size') FROM json_each(?1,'$._embedded.items') "
        "WHERE name GLOB 'csv_20[0-9][0-9][01][0-9][0-3][0-9].7z' ORDER BY name DESC LIMIT 1";
    rc = -1;
    if (!sqlite3_open(":memory:", &db) && !sqlite3_prepare_v2(db, sql, -1, &q, NULL) &&
        !sqlite3_bind_text(q, 1, json, (int)n, SQLITE_STATIC) && sqlite3_step(q) == SQLITE_ROW &&
        sqlite3_column_bytes(q,1) == 64 && sqlite3_column_bytes(q,2) > 0 && sqlite3_column_bytes(q,2) < (int)sizeof(v->url)) {
        snprintf(v->name,sizeof(v->name),"%s",sqlite3_column_text(q,0));
        snprintf(v->digest,sizeof(v->digest),"%s",sqlite3_column_text(q,1));
        snprintf(v->url,sizeof(v->url),"%s",sqlite3_column_text(q,2));
        v->bytes = sqlite3_column_int64(q,3);
        if (v->bytes > 0 && v->bytes <= MAX_ARCHIVE && strspn(v->digest,"0123456789abcdefABCDEF") == 64 &&
            (strstr(v->url,"https://downloader.disk.yandex.ru/") == v->url ||
             strstr(v->url,"https://downloader.disk.yandex.com/") == v->url)) rc = 0;
    }
    sqlite3_finalize(q); sqlite3_close(db); free(json);
    return rc;
}

static int verified(const struct version *v) {
    struct stat st;
    if (lstat("source.7z",&st) || !S_ISREG(st.st_mode) || st.st_size != v->bytes) return 0;
    FILE *fp = fopen("source.7z","rb");
    if (!fp) return 0;
    gnutls_hash_hd_t sha;
    if (gnutls_hash_init(&sha, GNUTLS_DIG_SHA256)) { fclose(fp); return 0; }
    unsigned char buf[65536], digest[32]; size_t n; char text[65];
    while ((n = fread(buf,1,sizeof(buf),fp))) gnutls_hash(sha,buf,n);
    int ok = !ferror(fp); fclose(fp); gnutls_hash_deinit(sha,digest);
    for (int i=0;i<32;i++) snprintf(text+2*i,3,"%02x",digest[i]);
    return ok && !strcasecmp(text,v->digest);
}

/* Quoted, semicolon-separated UTF-8 export, one record per line. */
static int record(sqlite3_stmt *ins, char *s) {
    char *col[7];
    for (int i=0;i<7;i++) {
        if (*s != '"') return 1;
        char *out = col[i] = ++s;
        while (*s) {
            if (*s == '"') { if (s[1] != '"') break; s++; }
            *out++ = *s++;
        }
        if (*s != '"') return 1;
        s++; *out = 0;
        if (i < 6 && *s++ != ';') return 1;
    }
    if ((*s && strcmp(s,"\r")) || !*col[4] || strlen(col[3]) != 40 ||
        strspn(col[3],"abcdefABCDEF0123456789") != 40 || strspn(col[3],"0") == 40) return 1;
    char *end; errno = 0;
    long long size = strtoll(col[5], &end, 10);
    if (errno || *end || size < 1) return 1;
    for (char *c = col[4]; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
    if (sqlite3_bind_text(ins,1,col[4],-1,SQLITE_TRANSIENT) || sqlite3_bind_text(ins,2,col[3],40,SQLITE_TRANSIENT) ||
        sqlite3_bind_int64(ins,3,size) || sqlite3_step(ins) != SQLITE_DONE || sqlite3_reset(ins)) return -1;
    rows++;
    return 0;
}

static int unpack(sqlite3_stmt *ins) {
    struct archive *a = archive_read_new();
    if (!a) return -1;
    struct archive_entry *e;
    char buf[65536], line[4096];
    int rc = -1, code;
    int64_t total = 0;
    archive_read_support_format_7zip(a);
    if (archive_read_open_filename(a,"source.7z",65536) != ARCHIVE_OK) goto done;
    while ((code = archive_read_next_header(a,&e)) == ARCHIVE_OK) {
        const char *name = archive_entry_pathname(e);
        if (!name || strncmp(name,"category_",9) || !isdigit((unsigned char)name[9]) ||
            strcmp(name+9+strspn(name+9,"0123456789"),".csv")) continue;
        size_t used = 0;
        la_ssize_t n;
        while ((n = archive_read_data(a,buf,sizeof(buf))) > 0) {
            if ((total += n) > (3LL<<30) || memchr(buf,0,n)) goto done;
            char *p = buf, *end = buf+n;
            while (p < end) {
                char *nl = memchr(p,'\n',end-p);
                size_t len = (size_t)((nl ? nl : end)-p);
                if (used + len >= sizeof(line)) goto done;
                memcpy(line+used,p,len); used += len;
                if (!nl) break;
                line[used]=0; used=0; p=nl+1;
                int result = record(ins,line);
                if (result < 0) goto done;
                skipped += result;
            }
        }
        if (n < 0 || used) goto done;
    }
    if (code == ARCHIVE_EOF && rows >= MIN_ROWS && skipped <= rows/1000) rc = 0;
done:
    if (rc) fprintf(stderr,"RuTracker invalid export: %d accepted, %d skipped\n",rows,skipped);
    archive_read_free(a);
    return rc;
}

static int build(const struct version *v, int old_rows) {
    sqlite3 *db = NULL; sqlite3_stmt *ins = NULL, *meta = NULL;
    int rc = -1;
    unlink("building.db");
    if (sqlite3_open_v2("building.db", &db, SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOFOLLOW,NULL)) goto done;
    if (sqlite3_exec(db,"PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF; PRAGMA cache_size=-8192;"
        "PRAGMA max_page_count=1048576; BEGIN; CREATE TABLE version(name TEXT,digest TEXT,rows INTEGER);"
        "CREATE VIRTUAL TABLE topics USING fts5(title,hash UNINDEXED,bytes UNINDEXED,detail=none,columnsize=0);",NULL,NULL,NULL) ||
        sqlite3_prepare_v2(db,"INSERT INTO topics VALUES(?,?,?)",-1,&ins,NULL) || unpack(ins) || rows < old_rows*0.9 ||
        sqlite3_prepare_v2(db,"INSERT INTO version VALUES(?,?,?)",-1,&meta,NULL) ||
        sqlite3_bind_text(meta,1,v->name,-1,SQLITE_STATIC) || sqlite3_bind_text(meta,2,v->digest,-1,SQLITE_STATIC) ||
        sqlite3_bind_int(meta,3,rows) || sqlite3_step(meta) != SQLITE_DONE || sqlite3_exec(db,"COMMIT",NULL,NULL,NULL)) goto done;
    sqlite3_finalize(meta); meta = NULL;
    if (sqlite3_prepare_v2(db,"SELECT 1 FROM topics WHERE topics MATCH 'ubuntu' LIMIT 1",-1,&meta,NULL) ||
        sqlite3_step(meta) != SQLITE_ROW) goto done;
    rc = 0;
done:
    if (rc) fprintf(stderr,"RuTracker import rejected: %s\n",sqlite3_errmsg(db));
    sqlite3_finalize(ins); sqlite3_finalize(meta);
    if (sqlite3_close(db) || rc) return -1;
    int fd = open("building.db",O_RDONLY);
    if (fd < 0) return -1;
    rc = fsync(fd); close(fd);
    if (rc || rename("building.db","search.db")) return -1;
    fd = open(".",O_DIRECTORY|O_RDONLY);
    if (fd >= 0) { (void)fsync(fd); close(fd); }
    fprintf(stderr,"RuTracker: published %s, %d records, %d skipped\n",v->name,rows,skipped);
    return 0;
}

int main(int argc, char **argv) {
    umask(0077);
    if (argc != 2 || (mkdir(argv[1],0700) && errno != EEXIST)) return 1;
    int dir = open(argv[1], O_DIRECTORY|O_NOFOLLOW|O_RDONLY);
    struct stat ds;
    if (dir < 0 || fstat(dir,&ds) || ds.st_uid != geteuid() || (ds.st_mode & 0022) || fchdir(dir) || flock(dir,LOCK_EX|LOCK_NB)) return 1;
    (void)setpriority(PRIO_PROCESS,0,15);
    struct rlimit lim = {192UL<<20,192UL<<20};
#ifndef __SANITIZE_ADDRESS__
    if (setrlimit(RLIMIT_AS,&lim)) return 1;
#else
    (void)lim;
#endif
    struct version v = {0};
    if (curl_global_init(CURL_GLOBAL_DEFAULT) || latest(&v)) { fprintf(stderr,"RuTracker: listing unavailable\n"); return 1; }
    sqlite3 *db = NULL; sqlite3_stmt *q = NULL; int current = 0, old_rows = 0;
    if (!sqlite3_open_v2("search.db",&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL) &&
        !sqlite3_prepare_v2(db,"SELECT name,digest,rows FROM version WHERE EXISTS(SELECT 1 FROM topics WHERE topics MATCH 'ubuntu')",-1,&q,NULL) &&
        sqlite3_step(q) == SQLITE_ROW && sqlite3_column_text(q,0) && sqlite3_column_text(q,1)) {
        int cmp = strcmp((const char *)sqlite3_column_text(q,0),v.name);
        current = cmp > 0 || (!cmp && !strcmp((const char *)sqlite3_column_text(q,1),v.digest));
        old_rows = sqlite3_column_int(q,2);
    }
    sqlite3_finalize(q); sqlite3_close(db);
    unlink("building.db");
    if (current) { fprintf(stderr,"RuTracker: cache current, %d records\n",old_rows); return 0; }
    struct statvfs st;
    if (statvfs(".",&st) || (uint64_t)st.f_bavail*st.f_frsize < (3ULL<<30)) return 1;
    if (!verified(&v)) {
        unlink("source.7z");
        FILE *fp = fopen("source.7z","wbx");
        if (!fp) return 1;
        int err = fetch(v.url, fp, v.bytes);
        if (fclose(fp) || err || !verified(&v)) { unlink("source.7z"); return 1; }
    }
    fprintf(stderr,"RuTracker: verified %s, building FTS5\n",v.name);
    int rc = build(&v,old_rows);
    unlink("building.db");
    if (!rc) unlink("source.7z");
    return rc ? 1 : 0;
}
