/* Exercise the real FileDB importer offline and protect the last good index. */
#define MIN_ROWS 1
#define main cache_main
#include "../src/korra-debridd/korra-rucache.c"
#undef main
#include <assert.h>

int main(void) {
    char dir[]="jacred-test.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    jacred=1; source="source.tar.zst";
    struct version v={.name="fdb_20260101"};
    const char data[]="{\"a\":{\"title\":\"Тест\",\"trackerName\":\"RuTracker\",\"pir\":5,"
        "\"types\":[\"movie\"],\"size\":5000000000,\"magnet\":\"magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567\"}}";
    unsigned char gz[512];
    z_stream z={.next_in=(Bytef *)data,.avail_in=sizeof(data)-1,.next_out=gz,.avail_out=sizeof(gz)};
    assert(deflateInit2(&z,1,Z_DEFLATED,31,8,Z_DEFAULT_STRATEGY)==Z_OK);
    assert(deflate(&z,Z_FINISH)==Z_STREAM_END && deflateEnd(&z)==Z_OK);
    for (int corrupt=0;corrupt<=1;corrupt++) {
        struct archive *a=archive_write_new(); struct archive_entry *e=archive_entry_new();
        assert(!archive_write_add_filter_zstd(a) && !archive_write_set_format_ustar(a));
        assert(!archive_write_open_filename(a,source));
        archive_entry_set_pathname(e,"fdb/42/test"); archive_entry_set_filetype(e,AE_IFREG);
        archive_entry_set_size(e,z.total_out); gz[z.total_out-8]^=corrupt;
        assert(!archive_write_header(a,e) && archive_write_data(a,gz,z.total_out)==(ssize_t)z.total_out);
        archive_entry_free(e); assert(!archive_write_free(a));
        rows=skipped=0;
        assert(build(&v,0)==-corrupt);
    }
    sqlite3 *db; sqlite3_stmt *s;
    assert(!sqlite3_open_v2("search.db",&db,SQLITE_OPEN_READONLY,NULL));
    assert(!sqlite3_prepare_v2(db,"SELECT 1 FROM topics WHERE topics MATCH 'jrrutracker тест' AND bytes=5000000000 AND sid=-1 AND peers=5 AND cat=2000",-1,&s,NULL));
    assert(sqlite3_step(s)==SQLITE_ROW); sqlite3_finalize(s); sqlite3_close(db);
    unlink(source); unlink("building.db"); unlink("search.db");
    assert(!chdir("..") && !rmdir(dir));
    puts("JacRed import + rejected CRC rollback PASS");
}
