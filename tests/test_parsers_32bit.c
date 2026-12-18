/*
 * KorraOS 32-bit / ARMv7 Integer-Overflow & Malformed Binary Parser Regression Tests
 *
 * Tests EXIF JPEG, MP3 ID3v2.3, FLAC (VORBIS_COMMENT + PICTURE), OGG/OPUS,
 * M4A/MP4 atoms, and (optionally with -DTEST_WITH_BOOKS) ZIP/EPUB parsers
 * against adversarial 32-bit wrap-around offsets (0xFFFFFFFE, 0xFFFFFE00, etc.).
 *
 * Build on host with ASan/UBSan:
 *   cc -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror -std=gnu11 \
 *      -D_FILE_OFFSET_BITS=64 -DTEST_WITH_BOOKS -Isrc/korra-webd \
 *      tests/test_parsers_32bit.c src/korra-webd/korra_music.c src/korra-webd/korra_books.c -lz -o test_parsers
 *
 * Cross-compile for 32-bit ARMv7 + QEMU:
 *   arm-linux-gnueabihf-gcc -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64 -static \
 *      -Isrc/korra-webd tests/test_parsers_32bit.c src/korra-webd/korra_music.c -o test_parsers_arm32
 *   qemu-arm-static ./test_parsers_arm32
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "korra_exif.h"
#include "korra_music.h"
#ifdef TEST_WITH_BOOKS
#include "korra_books.h"
#endif
#ifdef TEST_WITH_KNOWLEDGE
#include "korra_zim.h"
#include "korra_knowledge.h"
#include "korra_photos.h"
#endif

static void wr_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF); }
static void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)(v & 0xFF);
}
static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);  p[3] = (uint8_t)(v >> 24);
}
static void wr_synch32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 21) & 0x7F);
    p[1] = (uint8_t)((v >> 14) & 0x7F);
    p[2] = (uint8_t)((v >> 7) & 0x7F);
    p[3] = (uint8_t)(v & 0x7F);
}

static void write_file(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(data, 1, len, f) == len);
    fclose(f);
}

static void test_exif_overflows(void) {
    size_t toff = 0, tlen = 0;

    /* 1. ifd0 = 0xFFFFFFFE (wraps (size_t)ifd0 + 2 == 0 on 32-bit ARMv7!) */
    uint8_t j1[64];
    memset(j1, 0, sizeof(j1));
    j1[0] = 0xFF; j1[1] = 0xD8; j1[2] = 0xFF; j1[3] = 0xE1;
    wr_be16(j1 + 4, 48);
    memcpy(j1 + 6, "Exif\0\0", 6);
    j1[12] = 'I'; j1[13] = 'I'; wr_le16(j1 + 14, 42);
    wr_le32(j1 + 16, 0xFFFFFFFEU);
    assert(!extract_jpeg_exif_thumb(j1, sizeof(j1), &toff, &tlen));

    /* 2. ifd1 = 0xFFFFFFFE */
    uint8_t j2[80];
    memset(j2, 0, sizeof(j2));
    j2[0] = 0xFF; j2[1] = 0xD8; j2[2] = 0xFF; j2[3] = 0xE1;
    wr_be16(j2 + 4, 60);
    memcpy(j2 + 6, "Exif\0\0", 6);
    j2[12] = 'I'; j2[13] = 'I'; wr_le16(j2 + 14, 42);
    wr_le32(j2 + 16, 8);          /* ifd0 = 8 */
    wr_le16(j2 + 20, 0);          /* n0 = 0 */
    wr_le32(j2 + 22, 0xFFFFFFFEU);/* ifd1 wraps! */
    assert(!extract_jpeg_exif_thumb(j2, sizeof(j2), &toff, &tlen));

    /* 3. th_off = 0xFFFFFE00, th_len = 512 (wraps th_off + th_len == 0 on 32-bit!) */
    uint8_t j3[128];
    memset(j3, 0, sizeof(j3));
    j3[0] = 0xFF; j3[1] = 0xD8; j3[2] = 0xFF; j3[3] = 0xE1;
    wr_be16(j3 + 4, 100);
    memcpy(j3 + 6, "Exif\0\0", 6);
    uint8_t *tiff = j3 + 12;
    tiff[0] = 'I'; tiff[1] = 'I'; wr_le16(tiff + 2, 42);
    wr_le32(tiff + 4, 8);         /* ifd0 = 8 */
    wr_le16(tiff + 8, 0);         /* n0 = 0 */
    wr_le32(tiff + 10, 16);       /* ifd1 = 16 */
    wr_le16(tiff + 16, 2);        /* n1 = 2 */
    /* tag 0x0201 = th_off = 0xFFFFFE00 */
    wr_le16(tiff + 18, 0x0201); wr_le16(tiff + 20, 4); wr_le32(tiff + 22, 1); wr_le32(tiff + 26, 0xFFFFFE00U);
    /* tag 0x0202 = th_len = 512 */
    wr_le16(tiff + 30, 0x0202); wr_le16(tiff + 32, 4); wr_le32(tiff + 34, 1); wr_le32(tiff + 38, 512);
    assert(!extract_jpeg_exif_thumb(j3, sizeof(j3), &toff, &tlen));

    /* 4. Valid EXIF thumbnail positive test */
    uint8_t j4[1024];
    memset(j4, 0, sizeof(j4));
    j4[0] = 0xFF; j4[1] = 0xD8; j4[2] = 0xFF; j4[3] = 0xE1;
    wr_be16(j4 + 4, 700);
    memcpy(j4 + 6, "Exif\0\0", 6);
    uint8_t *t4 = j4 + 12;
    t4[0] = 'I'; t4[1] = 'I'; wr_le16(t4 + 2, 42);
    wr_le32(t4 + 4, 8);
    wr_le16(t4 + 8, 0);
    wr_le32(t4 + 10, 16);
    wr_le16(t4 + 16, 2);
    wr_le16(t4 + 18, 0x0201); wr_le16(t4 + 20, 4); wr_le32(t4 + 22, 1); wr_le32(t4 + 26, 64);
    wr_le16(t4 + 30, 0x0202); wr_le16(t4 + 32, 4); wr_le32(t4 + 34, 1); wr_le32(t4 + 38, 600);
    t4[64] = 0xFF; t4[65] = 0xD8; t4[66] = 0xFF; t4[67] = 0xE0;
    assert(extract_jpeg_exif_thumb(j4, sizeof(j4), &toff, &tlen));
    assert(toff == 12 + 64 && tlen == 600);

    printf("  [PASS] EXIF JPEG 32-bit overflow & valid thumbnail checks (sizeof(size_t)=%zu)\n", sizeof(size_t));
}

static void test_music_parsers_overflow(void) {
    char tmp[] = "/tmp/korra_parse32_XXXXXX";
    assert(mkdtemp(tmp) != NULL);

    char mdir[256], cdir[256], p[320];
    snprintf(mdir, sizeof(mdir), "%s/music", tmp);
    snprintf(cdir, sizeof(cdir), "%s/cache", tmp);
    assert(mkdir(mdir, 0755) == 0);
    assert(mkdir(cdir, 0755) == 0);

    /* 1. MP3 ID3v2.3 with extended header wrap (0xFFFFFFFC) + frame size wrap (0xFFFFFFF6) */
    uint8_t mp3_eh[1536];
    memset(mp3_eh, 0, sizeof(mp3_eh));
    memcpy(mp3_eh, "ID3", 3);
    mp3_eh[3] = 3; mp3_eh[4] = 0; mp3_eh[5] = 0x40; /* extended header flag */
    wr_synch32(mp3_eh + 6, 40);
    wr_be32(mp3_eh + 10, 0xFFFFFFFCU); /* raw_eh + 4 wraps to 0 on 32-bit! */
    snprintf(p, sizeof(p), "%s/bad_id3_eh.mp3", mdir);
    write_file(p, mp3_eh, sizeof(mp3_eh));

    uint8_t mp3_fsz[1536];
    memset(mp3_fsz, 0, sizeof(mp3_fsz));
    memcpy(mp3_fsz, "ID3", 3);
    mp3_fsz[3] = 3; mp3_fsz[4] = 0; mp3_fsz[5] = 0;
    wr_synch32(mp3_fsz + 6, 40);
    memcpy(mp3_fsz + 10, "TIT2", 4);
    wr_be32(mp3_fsz + 14, 0xFFFFFFF6U); /* pos(10) + fsz wraps to 0 on 32-bit! */
    snprintf(p, sizeof(p), "%s/bad_id3_fsz.mp3", mdir);
    write_file(p, mp3_fsz, sizeof(mp3_fsz));

    /* 2. FLAC with VORBIS_COMMENT vlen/clen wrap + PICTURE ml/dl/ilen wrap */
    uint8_t flac[1536];
    memset(flac, 0, sizeof(flac));
    size_t fp = 0;
    memcpy(flac + fp, "fLaC", 4); fp += 4;
    /* Block 4: VORBIS_COMMENT (blen = 32) */
    flac[fp++] = 4; flac[fp++] = 0; flac[fp++] = 0; flac[fp++] = 32;
    wr_le32(flac + fp, 0xFFFFFFFCU); /* vlen wraps pos + vlen + 4! */
    fp += 32;
    /* Block 4 again: valid vlen=0, cnt=1, clen=0xFFFFFFF4 */
    flac[fp++] = 4; flac[fp++] = 0; flac[fp++] = 0; flac[fp++] = 32;
    wr_le32(flac + fp, 0);
    wr_le32(flac + fp + 4, 1);
    wr_le32(flac + fp + 8, 0xFFFFFFF4U);
    fp += 32;
    /* Block 6 (last): PICTURE (blen = 48) with ml = 0xFFFFFFFC */
    flac[fp++] = 0x80 | 6; flac[fp++] = 0; flac[fp++] = 0; flac[fp++] = 48;
    wr_be32(flac + fp, 3); /* picture type */
    wr_be32(flac + fp + 4, 0xFFFFFFFCU); /* ml wraps p += 4 + ml! */
    snprintf(p, sizeof(p), "%s/bad_flac.flac", mdir);
    write_file(p, flac, sizeof(flac));

    /* 3. OGG with Vorbis comment vlen wrap */
    uint8_t ogg[1536];
    memset(ogg, 0, sizeof(ogg));
    memcpy(ogg + 8, "\x03vorbis", 7);
    wr_le32(ogg + 15, 0xFFFFFFF8U);
    snprintf(p, sizeof(p), "%s/bad_ogg.ogg", mdir);
    write_file(p, ogg, sizeof(ogg));

    /* 4. M4A with moov -> ilst -> atom size wrap (0xFFFFFFF8) */
    uint8_t m4a[1536];
    memset(m4a, 0, sizeof(m4a));
    wr_be32(m4a + 0, 96); memcpy(m4a + 4, "moov", 4);
    wr_be32(m4a + 8, 88); memcpy(m4a + 12, "ilst", 4);
    wr_be32(m4a + 16, 40); memcpy(m4a + 20, "\xA9" "nam", 4);
    wr_be32(m4a + 24, 0xFFFFFFF0U); memcpy(m4a + 28, "data", 4); /* dsz wraps! */
    wr_be32(m4a + 56, 0xFFFFFFC8U); memcpy(m4a + 60, "\xA9" "ART", 4); /* asz wraps! */
    snprintf(p, sizeof(p), "%s/bad_m4a.m4a", mdir);
    write_file(p, m4a, sizeof(m4a));

    assert(korra_music_scan_build(mdir, NULL, cdir));
    korra_music_stats_t st;
    assert(korra_music_get_stats(cdir, &st));
    assert(st.total_tracks == 5);

    /* Also exercise ID3v2.3 rewrite path on bad_id3_fsz.mp3 */
    korra_track_t tracks[8];
    size_t matched = 0;
    size_t got = korra_music_query(cdir, -1, NULL, "bad_id3_fsz", 0, 8, tracks, &matched);
    assert(got == 1);
    korra_tag_edit_t edit;
    memset(&edit, 0, sizeof(edit));
    edit.set_title = true;
    snprintf(edit.title, sizeof(edit.title), "Safe Title");
    char err[128] = "";
    assert(korra_music_write_tags(mdir, NULL, cdir, tracks[0].id, &edit, NULL, 0, NULL, err, sizeof(err)));

    /* Clean up */
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp);
    assert(system(cmd) == 0);
    printf("  [PASS] Music parsers (ID3v2.3 / FLAC / Vorbis / OGG / MP4) 32-bit overflow checks\n");
}

#ifdef TEST_WITH_BOOKS
static void test_books_zip_overflow(void) {
    char tmp[] = "/tmp/korra_books32_XXXXXX";
    assert(mkdtemp(tmp) != NULL);
    char bdir[256], cdir[256], p[320];
    snprintf(bdir, sizeof(bdir), "%s/books", tmp);
    snprintf(cdir, sizeof(cdir), "%s/cache", tmp);
    assert(mkdir(bdir, 0755) == 0);
    assert(mkdir(cdir, 0755) == 0);

    /* Crafted EPUB (ZIP) with EOCD cd_off=0xFFFFFFF0, cd_size=0x20 */
    uint8_t epub[1024];
    memset(epub, 0, sizeof(epub));
    wr_le32(epub + 1002, 0x06054b50U);
    wr_le16(epub + 1012, 1);
    wr_le32(epub + 1014, 0x20U);
    wr_le32(epub + 1018, 0xFFFFFFF0U);
    snprintf(p, sizeof(p), "%s/bad.epub", bdir);
    write_file(p, epub, sizeof(epub));

    assert(korra_books_scan_build(bdir, cdir));
    korra_books_stats_t st;
    assert(korra_books_get_stats(cdir, &st));
    assert(st.total_books == 1);

    /* Crafted MOBI with 32-bit overflow fields (full_name_off=0xFFFFFFFE, exth_len=0xFFFFFFFF) */
    uint8_t mobi[512];
    memset(mobi, 0, sizeof(mobi));
    memcpy(mobi, "BadMobi", 7);
    memcpy(mobi + 60, "BOOKMOBI", 8);
    wr_be16(mobi + 76, 2);           /* 2 records */
    wr_be32(mobi + 78, 96);          /* rec 0 at 96 */
    wr_be32(mobi + 86, 400);         /* rec 1 at 400 */
    wr_be16(mobi + 96 + 0, 2);       /* PalmDOC LZ77 */
    wr_be32(mobi + 96 + 4, 100);
    wr_be16(mobi + 96 + 8, 1);
    memcpy(mobi + 96 + 16, "MOBI", 4);
    wr_be32(mobi + 96 + 20, 232);    /* mobi_hdr_len */
    wr_be32(mobi + 96 + 28, 65001);  /* UTF-8 */
    wr_be32(mobi + 96 + 84, 0xFFFFFFFEU); /* full_name_offset wraps! */
    wr_be32(mobi + 96 + 88, 32);
    wr_be32(mobi + 96 + 108, 0xFFFFFFFEU); /* first_img_idx wraps! */
    wr_be32(mobi + 96 + 128, 0x40U); /* EXTH present */
    memcpy(mobi + 96 + 16 + 232, "EXTH", 4);
    wr_be32(mobi + 96 + 16 + 232 + 8, 1);
    wr_be32(mobi + 96 + 16 + 232 + 12, 100);
    wr_be32(mobi + 96 + 16 + 232 + 16, 0xFFFFFFFFU); /* wraps! */
    /* Rec 1: adversarial LZ77 back-reference with huge distance */
    mobi[400] = 0x80; mobi[401] = 0xFF; mobi[402] = 'A';
    snprintf(p, sizeof(p), "%s/bad.mobi", bdir);
    write_file(p, mobi, sizeof(mobi));

    assert(korra_books_scan_build(bdir, cdir));
    char *mhtml = NULL;
    size_t mlen = 0;
    (void)korra_books_mobi_content(p, &mhtml, &mlen);
    free(mhtml);
    uint8_t *mimg = NULL;
    size_t milen = 0;
    char mmime[64];
    assert(!korra_books_mobi_image(p, 1, &mimg, &milen, mmime, sizeof(mmime)));

    /* Path traversal check on EPUB asset extractor */
    snprintf(p, sizeof(p), "%s/bad.epub", bdir);
    uint8_t *asset = NULL;
    size_t alen = 0;
    assert(!korra_books_epub_asset(p, "../etc/passwd", &asset, &alen, mmime, sizeof(mmime)));

    char cmd[512];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp);
    assert(system(cmd) == 0);
    printf("  [PASS] Books ZIP/EPUB & MOBI boundary & 32-bit overflow checks\n");
}
#endif

#ifdef TEST_WITH_KNOWLEDGE
static void wr_le64(uint8_t *p, uint64_t v) {
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static void test_knowledge_overflow(void) {
    char tmp[] = "/tmp/korra-kn-32-XXXXXX";
    assert(mkdtemp(tmp) != NULL);

    /* 1. Crafted ZIM header with overflowing articleCount & urlPtrPos */
    uint8_t zbad[256];
    memset(zbad, 0, sizeof(zbad));
    wr_le32(zbad + 0, 0x044D495AU);   /* ZIM\x04 */
    wr_le16(zbad + 4, 6);             /* major 6 */
    wr_le16(zbad + 6, 1);             /* minor 1 */
    wr_le32(zbad + 24, 0xFFFFFFFFU);  /* articleCount huge -> wraps 32-bit! */
    wr_le32(zbad + 28, 1);
    wr_le64(zbad + 32, 0xFFFFFFFFFFFFFFF0ULL); /* urlPtrPos wraps 64-bit! */
    wr_le64(zbad + 48, 80);
    wr_le64(zbad + 56, 80);
    uint16_t maj = 0, min = 0;
    uint32_t ac = 0, cc = 0;
    assert(korra_zim_parse_header_buf(zbad, sizeof(zbad), &maj, &min, &ac, &cc));
    assert(maj == 6 && min == 1 && ac == 0xFFFFFFFFU);

    char zp[320];
    snprintf(zp, sizeof(zp), "%s/bad.zim", tmp);
    write_file(zp, zbad, sizeof(zbad));
    assert(korra_zim_open(zp) == NULL); /* Must cleanly reject out-of-bounds table */

    /* 2. Crafted ZIM with valid header but malicious cluster blob offsets wrapping 32/64-bit */
    uint8_t zc[512];
    memset(zc, 0, sizeof(zc));
    wr_le32(zc + 0, 0x044D495AU);
    wr_le16(zc + 4, 6);
    wr_le16(zc + 6, 0);
    wr_le32(zc + 24, 1);    /* 1 article */
    wr_le32(zc + 28, 1);    /* 1 cluster */
    wr_le64(zc + 32, 100);  /* urlPtrPos */
    wr_le64(zc + 40, 0);
    wr_le64(zc + 48, 108);  /* clusterPtrPos */
    wr_le64(zc + 56, 80);   /* mimeListPos */
    wr_le32(zc + 64, 0);    /* mainPage */
    memcpy(zc + 80, "text/html\0\0", 11);
    wr_le64(zc + 100, 128); /* urlPtr[0] -> 128 */
    wr_le64(zc + 108, 200); /* clusterPtr[0] -> 200 */
    /* dirent at 128 */
    wr_le16(zc + 128, 0);   /* mime 0 */
    zc[130] = 0;            /* paramLen */
    zc[131] = 'C';          /* ns */
    wr_le32(zc + 132, 0);   /* rev */
    wr_le32(zc + 136, 0);   /* cluster 0 */
    wr_le32(zc + 140, 0);   /* blob 0 */
    memcpy(zc + 144, "idx\0Idx\0", 8);
    /* uncompressed extended cluster at 200 with wrapping 64-bit offsets */
    zc[200] = 0x11; /* extended=1, comp=1 */
    wr_le64(zc + 201, 16);
    wr_le64(zc + 209, 0xFFFFFFFFFFFFFFFEULL); /* wraps! */
    snprintf(zp, sizeof(zp), "%s/badcluster.zim", tmp);
    write_file(zp, zc, sizeof(zc));
    korra_zim_t *zh = korra_zim_open(zp);
    assert(zh != NULL);
    uint8_t *out = NULL;
    size_t olen = 0;
    char mime[64], redir[256];
    assert(korra_zim_get_content(zh, "idx", true, &out, &olen, mime, sizeof(mime), redir, sizeof(redir)) == -1);
    assert(out == NULL);
    korra_zim_close(zh);

    /* 3. Crafted PMTiles v3 header with overflowing metadata offset/length */
    uint8_t pm[256];
    memset(pm, 0, sizeof(pm));
    memcpy(pm, "PMTiles", 7);
    pm[7] = 3;
    wr_le64(pm + 24, 0xFFFFFFFFFFFFFFF0ULL); /* meta_off wraps! */
    wr_le64(pm + 32, 64);                    /* meta_len */
    pm[97] = 2; /* gzip */
    pm[99] = 1; /* MVT */
    pm[100] = 0; pm[101] = 15;
    korra_pmtiles_info_t pinfo;
    memset(&pinfo, 0, sizeof(pinfo));
    assert(korra_pmtiles_parse_header_buf(pm, sizeof(pm), &pinfo));
    assert(pinfo.version == 3 && pinfo.max_zoom == 15);
    snprintf(zp, sizeof(zp), "%s/bad.pmtiles", tmp);
    write_file(zp, pm, sizeof(pm));
    assert(korra_pmtiles_inspect(zp, &pinfo)); /* header valid, malformed metadata safely ignored */

    /* 4. Validators reject traversal / non-HTTPS */
    assert(!korra_knowledge_valid_filename("zim", "../evil.zim"));
    assert(!korra_knowledge_valid_filename("zim", "evil.sh"));
    assert(!korra_knowledge_valid_filename("maps", "world.zim"));
    assert(korra_knowledge_valid_filename("maps", "world-planet.pmtiles"));
    assert(!korra_knowledge_valid_url("http://example.com/a.zim"));
    assert(!korra_knowledge_valid_url("file:///etc/passwd"));
    assert(korra_knowledge_valid_url("https://build.protomaps.com/20261214.pmtiles"));

    /* 5. Native ZIP/ZIP64 extractor: wrapping offsets, Zip-Slip & symlink rejection */
    char zerr[128] = "", zout[512];
    snprintf(zout, sizeof(zout), "%s/zout", tmp);

    /* 5a. 32-bit EOCD with wrapping cd_off + cd_size */
    uint8_t badzip[64];
    memset(badzip, 0, sizeof(badzip));
    memcpy(badzip + 42, "PK\x05\x06", 4);
    wr_le16(badzip + 42 + 10, 1);
    wr_le32(badzip + 42 + 12, 0x100);
    wr_le32(badzip + 42 + 16, 0xFFFFFFFEU); /* wraps 32-bit! */
    snprintf(zp, sizeof(zp), "%s/wrap32.zip", tmp);
    write_file(zp, badzip, sizeof(badzip));
    assert(!korra_knowledge_extract_zip(zp, zout, zerr, sizeof(zerr)));

    /* 5b. ZIP64 EOCD Locator pointing to wrapping 64-bit eocd64_off */
    uint8_t badz64[96];
    memset(badz64, 0, sizeof(badz64));
    memcpy(badz64 + 54, "PK\x06\x07", 4);
    wr_le64(badz64 + 54 + 8, 0xFFFFFFFFFFFFFFF0ULL);
    memcpy(badz64 + 74, "PK\x05\x06", 4);
    wr_le16(badz64 + 74 + 10, 0xFFFF);
    wr_le32(badz64 + 74 + 12, 0xFFFFFFFFU);
    wr_le32(badz64 + 74 + 16, 0xFFFFFFFFU);
    snprintf(zp, sizeof(zp), "%s/wrap64.zip", tmp);
    write_file(zp, badz64, sizeof(badz64));
    assert(!korra_knowledge_extract_zip(zp, zout, zerr, sizeof(zerr)));

    /* 5c. Zip-Slip ("../escape.txt") and Unix symlink CD entry must be rejected */
    for (int mode = 0; mode < 2; mode++) {
        const char *ename = (mode == 0) ? "../escape.txt" : "link.txt";
        size_t nlen = strlen(ename);
        uint8_t slip[256];
        memset(slip, 0, sizeof(slip));
        memcpy(slip, "PK\x03\x04", 4);
        wr_le16(slip + 26, (uint16_t)nlen);
        memcpy(slip + 30, ename, nlen);
        size_t cd_pos = 30 + nlen;
        memcpy(slip + cd_pos, "PK\x01\x02", 4);
        wr_le16(slip + cd_pos + 4, (3U << 8) | 20U); /* Unix */
        wr_le16(slip + cd_pos + 28, (uint16_t)nlen);
        if (mode == 1) wr_le32(slip + cd_pos + 38, (uint32_t)(0120777U << 16)); /* S_IFLNK */
        memcpy(slip + cd_pos + 46, ename, nlen);
        size_t eocd_pos = cd_pos + 46 + nlen;
        memcpy(slip + eocd_pos, "PK\x05\x06", 4);
        wr_le16(slip + eocd_pos + 8, 1);
        wr_le16(slip + eocd_pos + 10, 1);
        wr_le32(slip + eocd_pos + 12, (uint32_t)(46 + nlen));
        wr_le32(slip + eocd_pos + 16, (uint32_t)cd_pos);
        snprintf(zp, sizeof(zp), "%s/slip_%d.zip", tmp, mode);
        write_file(zp, slip, eocd_pos + 22);
        assert(!korra_knowledge_extract_zip(zp, zout, zerr, sizeof(zerr)));
        assert(strcmp(zerr, mode == 0 ? "zip_unsafe_path" : "zip_symlink_rejected") == 0);
    }

    /* 6. Photos / RAW parser: cyclic NextIFD & wrapping 32/64-bit offsets must never hang or OOB */
    uint8_t cyc[64];
    memset(cyc, 0, sizeof(cyc));
    cyc[0] = 'I'; cyc[1] = 'I';
    wr_le16(cyc + 2, 42);
    wr_le32(cyc + 4, 8);
    wr_le16(cyc + 8, 1); /* 1 entry */
    wr_le16(cyc + 10, 0x0201); wr_le16(cyc + 12, 4); wr_le32(cyc + 14, 1); wr_le32(cyc + 18, 0xFFFFFFFEU);
    wr_le32(cyc + 22, 8); /* NextIFD points straight back to offset 8 (infinite loop if unguarded!) */
    snprintf(zp, sizeof(zp), "%s/cyclic.arw", tmp);
    write_file(zp, cyc, sizeof(cyc));
    korra_photo_meta_t pm_raw;
    assert(korra_photos_probe_file(zp, "cyclic.arw", &pm_raw));
    assert(pm_raw.is_raw && pm_raw.prev_len == 0 && pm_raw.thumb_len == 0);

    char cmd[512];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp);
    assert(system(cmd) == 0);
    printf("  [PASS] OpenZIM v5/v6, PMTiles v3 & ZIP64 32/64-bit overflow & validator checks\n");
}
#endif

int main(void) {
    printf("Running KorraOS 32-bit/ARMv7 parser security tests (sizeof(size_t)=%zu)...\n", sizeof(size_t));
    test_exif_overflows();
    test_music_parsers_overflow();
#ifdef TEST_WITH_BOOKS
    test_books_zip_overflow();
#endif
#ifdef TEST_WITH_KNOWLEDGE
    test_knowledge_overflow();
#endif
    printf("ALL 32-BIT PARSER SECURITY TESTS PASSED!\n");
    return 0;
}
