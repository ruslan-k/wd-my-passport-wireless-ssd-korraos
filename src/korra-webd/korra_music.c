/*
 * korra_music.c — Ultra-lightweight native C Music Library, Tag Reader/Writer,
 * Online Metadata Lookup (MusicBrainz / Discogs / iTunes) & Tag-Based Renamer
 *
 * - Zero new Buildroot runtime dependencies (uses existing libgnutls + libc)
 * - Streaming on-disk binary index (/mnt/data/.korraos/music/music.idx)
 *   so 20,000+ track libraries run inside ~2-3 MiB RAM
 * - Strictly excludes all hidden files and folders (.*) and symlinks
 * - Native read/write tags for MP3 (ID3v2.4 UTF-8 + APIC) and FLAC (Vorbis Comments + PICTURE)
 *   plus tag reading for M4A/MP4 and OGG/OPUS
 */

#define _GNU_SOURCE
#include "korra_music.h"
#include "korra_books.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef KORRA_TLS
#include <gnutls/gnutls.h>
#include <gnutls/x509.h>
#endif
#include <limits.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MUSIC_IDX_MAGIC   0x4B4D5553U /* "KMUS" */
#define MUSIC_IDX_VERSION 2U
#define MAX_COVER_BYTES   (2 * 1024 * 1024)

typedef struct {
    uint32_t            magic;
    uint32_t            version;
    korra_music_stats_t stats;
} music_idx_hdr_t;

/* ---- Utility Helpers ---- */

static uint64_t fnv1a_64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

uint64_t korra_music_fnv1a(const void *data, size_t len) {
    return fnv1a_64(data, len);
}

static void trim_inplace(char *s);

static void append_tag_token(char *dst, size_t dsz, const char *val) {
    if (!dst || dsz < 2 || !val || !val[0]) return;
    char clean[64];
    snprintf(clean, sizeof(clean), "%s", val);
    trim_inplace(clean);
    if (!clean[0]) return;
    if (!dst[0]) {
        snprintf(dst, dsz, "%s", clean);
        return;
    }
    /* Avoid duplicate tokens (case-insensitive) */
    const char *p = dst;
    size_t clen = strlen(clean);
    while (*p) {
        while (*p == ' ' || *p == ';' || *p == ',' || *p == '/') p++;
        const char *e = p;
        while (*e && *e != ';' && *e != ',' && *e != '/') e++;
        size_t tlen = (size_t)(e - p);
        while (tlen > 0 && (unsigned char)p[tlen - 1] <= ' ') tlen--;
        if (tlen == clen && strncasecmp(p, clean, clen) == 0) return;
        p = e;
    }
    size_t cur = strlen(dst);
    if (cur + 2 + clen < dsz) {
        dst[cur++] = ';';
        dst[cur++] = ' ';
        memcpy(dst + cur, clean, clen + 1);
    }
}

static void make_hash_id(uint8_t root_idx, const char *path, char out[17]) {
    char key[600];
    int n = snprintf(key, sizeof(key), "%u:%s", (unsigned)root_idx, path ? path : "");
    if (n < 0) n = 0;
    uint64_t h = fnv1a_64(key, (size_t)n);
    snprintf(out, 17, "%016llx", (unsigned long long)h);
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint32_t be24(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t synchsafe32(const uint8_t *p) {
    return (((uint32_t)(p[0] & 0x7F)) << 21) | (((uint32_t)(p[1] & 0x7F)) << 14) |
           (((uint32_t)(p[2] & 0x7F)) << 7)  |  ((uint32_t)(p[3] & 0x7F));
}
static void put_synchsafe32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 21) & 0x7F);
    p[1] = (uint8_t)((v >> 14) & 0x7F);
    p[2] = (uint8_t)((v >> 7)  & 0x7F);
    p[3] = (uint8_t)(v & 0x7F);
}
static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void trim_inplace(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && ((unsigned char)s[n - 1] <= ' ')) s[--n] = '\0';
    size_t st = 0;
    while (s[st] && (unsigned char)s[st] <= ' ') st++;
    if (st > 0) memmove(s, s + st, n - st + 1);
}

static void mkdir_p(const char *path, mode_t mode) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = '\0'; mkdir(tmp, mode); *p = '/'; }
    }
    mkdir(tmp, mode);
}

static bool music_dir_shared_gid(const char *root, gid_t *out_gid, bool *out_setgid) {
    struct stat rst;
    if (!root || lstat(root, &rst) != 0 || !S_ISDIR(rst.st_mode)) return false;
    if (!(rst.st_mode & S_IWGRP)) return false;
    if (!(rst.st_mode & S_ISGID) && rst.st_gid == 0) return false;
    if (out_gid) *out_gid = rst.st_gid;
    if (out_setgid) *out_setgid = (rst.st_mode & S_ISGID) != 0;
    return true;
}

static void mkdir_p_shared(const char *root, const char *dir) {
    gid_t gid = 0;
    bool setgid = false;
    if (!music_dir_shared_gid(root, &gid, &setgid)) {
        mkdir_p(dir, 0755);
        return;
    }
    size_t rlen = strlen(root);
    if (strncmp(dir, root, rlen) != 0 || (dir[rlen] != '/' && dir[rlen] != '\0')) {
        mkdir_p(dir, 0755);
        return;
    }
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    mode_t old = umask(0007);
    mode_t dmode = setgid ? 02770 : 0770;
    for (char *p = tmp + rlen + 1; ; p++) {
        if (*p == '/' || *p == '\0') {
            char saved = *p;
            *p = '\0';
            if (mkdir(tmp, dmode) == 0) {
                if (chown(tmp, (uid_t)-1, gid) != 0) { /* best effort */ }
                if (setgid && chmod(tmp, dmode) != 0) { /* best effort */ }
            }
            *p = saved;
            if (!saved) break;
        }
    }
    umask(old);
}

static bool str_icontains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    return strcasestr(hay, needle) != NULL;
}

static bool is_skipped_entry(const char *name) {
    if (!name || !name[0] || name[0] == '.') return true;
    if (strcmp(name, "lost+found") == 0 || strcmp(name, "@eaDir") == 0 ||
        strcmp(name, "$RECYCLE.BIN") == 0 || strcmp(name, "System Volume Information") == 0 ||
        strcasecmp(name, "Thumbs.db") == 0 || strcasecmp(name, "desktop.ini") == 0)
        return true;
    return false;
}

bool korra_music_detect_fmt(const char *name, char out[8]) {
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return false;
    if (strcasecmp(dot, ".mp3") == 0)  { strcpy(out, "mp3");  return true; }
    if (strcasecmp(dot, ".flac") == 0) { strcpy(out, "flac"); return true; }
    if (strcasecmp(dot, ".m4a") == 0 || strcasecmp(dot, ".aac") == 0 || strcasecmp(dot, ".mp4") == 0)
                                       { strcpy(out, "m4a");  return true; }
    if (strcasecmp(dot, ".ogg") == 0)  { strcpy(out, "ogg");  return true; }
    if (strcasecmp(dot, ".opus") == 0) { strcpy(out, "opus"); return true; }
    if (strcasecmp(dot, ".wav") == 0)  { strcpy(out, "wav");  return true; }
    return false;
}

const char *korra_music_mime(const char *fmt) {
    if (!fmt) return "application/octet-stream";
    if (strcmp(fmt, "mp3") == 0)  return "audio/mpeg";
    if (strcmp(fmt, "flac") == 0) return "audio/flac";
    if (strcmp(fmt, "m4a") == 0)  return "audio/mp4";
    if (strcmp(fmt, "ogg") == 0)  return "audio/ogg";
    if (strcmp(fmt, "opus") == 0) return "audio/ogg";
    if (strcmp(fmt, "wav") == 0)  return "audio/wav";
    return "application/octet-stream";
}

/* ---- UTF-16 & CP1251/Latin-1 -> UTF-8 Decoding ---- */

static size_t utf8_append_cp(uint32_t cp, char *out, size_t pos, size_t osz) {
    if (cp == 0) return pos;
    if (cp < 0x80) {
        if (pos + 1 < osz) out[pos++] = (char)cp;
    } else if (cp < 0x800) {
        if (pos + 2 < osz) {
            out[pos++] = (char)(0xC0 | (cp >> 6));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (pos + 3 < osz) {
            out[pos++] = (char)(0xE0 | (cp >> 12));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp <= 0x10FFFF) {
        if (pos + 4 < osz) {
            out[pos++] = (char)(0xF0 | (cp >> 18));
            out[pos++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    return pos;
}

static bool is_valid_utf8(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        if (s[i] < 0x80) { i++; continue; }
        if ((s[i] & 0xE0) == 0xC0 && i + 1 < n && (s[i+1] & 0xC0) == 0x80) { i += 2; continue; }
        if ((s[i] & 0xF0) == 0xE0 && i + 2 < n && (s[i+1] & 0xC0) == 0x80 && (s[i+2] & 0xC0) == 0x80) { i += 3; continue; }
        if ((s[i] & 0xF8) == 0xF0 && i + 3 < n && (s[i+1] & 0xC0) == 0x80 && (s[i+2] & 0xC0) == 0x80 && (s[i+3] & 0xC0) == 0x80) { i += 4; continue; }
        return false;
    }
    return true;
}

/* Windows-1251 (0x80..0xFF) -> Unicode */
static const uint16_t k_music_cp1251[128] = {
    0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,
    0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
    0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
    0x0020,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
    0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,
    0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
    0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,
    0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
    0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,
    0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
    0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,
    0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
    0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,
    0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
    0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,
    0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F
};

/* Windows-1252 printable 0x80..0x9F -> Unicode (0xA0..0xFF are identical to ISO-8859-1) */
static const uint16_t k_music_cp1252_80_9f[32] = {
    0x20AC,0x0020,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,
    0x02C6,0x2030,0x0160,0x2039,0x0152,0x0020,0x017D,0x0020,
    0x0020,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
    0x02DC,0x2122,0x0161,0x203A,0x0153,0x0020,0x017E,0x0178
};

static bool is_ascii_alpha_byte(uint8_t b) {
    return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z');
}

static bool is_cp1251_alpha_byte(uint8_t b) {
    return b >= 0xC0 || b == 0xA8 || b == 0xB8;
}

/* Decode 8-bit text: valid UTF-8 passes through; distinguishes legacy CP1251 Russian
 * MP3 tags (whole high-byte Cyrillic words) from ISO-8859-1/Windows-1252 European
 * diacritics embedded inside Latin words (e.g. "Bäckahästen", "För Världarna", "Dauðra"). */
static void decode_8bit_smart(const uint8_t *src, size_t len, char *out, size_t osz) {
    while (len > 0 && src[len - 1] == 0) len--;
    if (len == 0) { out[0] = '\0'; return; }
    if (is_valid_utf8(src, len)) {
        size_t cp = len < osz - 1 ? len : osz - 1;
        memcpy(out, src, cp);
        out[cp] = '\0';
        trim_inplace(out);
        return;
    }
    size_t pure_hi_words2 = 0, pure_hi_words1 = 0, pure_hi_chars = 0;
    size_t mixed_words = 0, mixed_hi_chars = 0, pure_asc_words = 0;
    uint8_t single_hi_byte = 0;
    size_t i = 0;
    while (i < len) {
        if (!is_ascii_alpha_byte(src[i]) && !is_cp1251_alpha_byte(src[i])) {
            i++;
            continue;
        }
        size_t w_asc = 0, w_hi = 0;
        uint8_t last_hi = 0;
        while (i < len && (is_ascii_alpha_byte(src[i]) || is_cp1251_alpha_byte(src[i]))) {
            if (is_ascii_alpha_byte(src[i])) w_asc++;
            else { w_hi++; last_hi = src[i]; }
            i++;
        }
        if (w_hi > 0) {
            if (w_asc == 0) {
                if (w_hi >= 2) { pure_hi_words2++; pure_hi_chars += w_hi; }
                else { pure_hi_words1++; single_hi_byte = last_hi; }
            } else {
                mixed_words++;
                mixed_hi_chars += w_hi;
            }
        } else if (w_asc > 0) {
            pure_asc_words++;
        }
    }
    bool use_cp1251 = false;
    if (pure_hi_words2 > 0 && mixed_words == 0) {
        use_cp1251 = true;
    } else if (pure_hi_words2 > 0 && pure_hi_chars > mixed_hi_chars * 2) {
        use_cp1251 = true;
    } else if (pure_hi_words1 > 0 && mixed_words == 0 && pure_asc_words == 0 &&
               (single_hi_byte == 0xDF || single_hi_byte == 0xFF ||
                single_hi_byte == 0xA8 || single_hi_byte == 0xB8)) {
        use_cp1251 = true;
    }
    size_t pos = 0;
    for (i = 0; i < len && pos + 4 < osz; i++) {
        uint8_t b = src[i];
        uint32_t cp = b;
        if (b >= 0x80) {
            if (use_cp1251) cp = k_music_cp1251[b - 0x80];
            else if (b < 0xA0) cp = k_music_cp1252_80_9f[b - 0x80];
        }
        pos = utf8_append_cp(cp, out, pos, osz);
    }
    out[pos] = '\0';
    trim_inplace(out);
}

static void decode_id3_text(const uint8_t *buf, size_t len, char *out, size_t osz) {
    out[0] = '\0';
    if (!buf || len == 0 || osz < 2) return;
    uint8_t enc = buf[0];
    const uint8_t *p = buf + 1;
    size_t n = len - 1;
    if (enc == 0) {
        decode_8bit_smart(p, n, out, osz);
    } else if (enc == 3) {
        while (n > 0 && p[n - 1] == 0) n--;
        size_t cp = n < osz - 1 ? n : osz - 1;
        memcpy(out, p, cp);
        out[cp] = '\0';
        trim_inplace(out);
    } else if (enc == 1 || enc == 2) {
        bool le = (enc == 1);
        if (enc == 1 && n >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; n -= 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { le = false; p += 2; n -= 2; }
        }
        size_t pos = 0;
        for (size_t i = 0; i + 1 < n && pos + 4 < osz; i += 2) {
            uint16_t u = le ? (uint16_t)(p[i] | ((uint16_t)p[i+1] << 8))
                            : (uint16_t)(((uint16_t)p[i] << 8) | p[i+1]);
            if (u == 0) break;
            uint32_t cp = u;
            if (u >= 0xD800 && u <= 0xDBFF && i + 3 < n) {
                uint16_t u2 = le ? (uint16_t)(p[i+2] | ((uint16_t)p[i+3] << 8))
                                 : (uint16_t)(((uint16_t)p[i+2] << 8) | p[i+3]);
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    cp = 0x10000U + (((uint32_t)(u - 0xD800) << 10) | (uint32_t)(u2 - 0xDC00));
                    i += 2;
                }
            }
            pos = utf8_append_cp(cp, out, pos, osz);
        }
        out[pos] = '\0';
        trim_inplace(out);
    }
}

const char *korra_music_id3v1_genre(int idx) {
    static const char *const genres[] = {
        /* 0..79: Standard ID3v1 */
        "Blues","Classic Rock","Country","Dance","Disco","Funk","Grunge","Hip-Hop","Jazz","Metal",
        "New Age","Oldies","Other","Pop","R&B","Rap","Reggae","Rock","Techno","Industrial",
        "Alternative","Ska","Death Metal","Pranks","Soundtrack","Euro-Techno","Ambient","Trip-Hop",
        "Vocal","Jazz+Funk","Fusion","Trance","Classical","Instrumental","Acid","House","Game",
        "Sound Clip","Gospel","Noise","Alt. Rock","Bass","Soul","Punk","Space","Meditative",
        "Instrumental Pop","Instrumental Rock","Ethnic","Gothic","Darkwave","Techno-Industrial",
        "Electronic","Pop-Folk","Eurodance","Dream","Southern Rock","Comedy","Cult","Gangsta",
        "Top 40","Christian Rap","Pop/Funk","Jungle","Native American","Cabaret","New Wave",
        "Psychedelic","Rave","Showtunes","Trailer","Lo-Fi","Tribal","Acid Punk","Acid Jazz",
        "Polka","Retro","Musical","Rock & Roll","Hard Rock",
        /* 80..125: Winamp extensions */
        "Folk","Folk-Rock","National Folk","Swing","Fast Fusion","Bebop","Latin","Revival",
        "Celtic","Bluegrass","Avant-Garde","Gothic Rock","Progressive Rock","Psychedelic Rock",
        "Symphonic Rock","Slow Rock","Big Band","Chorus","Easy Listening","Acoustic","Humour",
        "Speech","Chanson","Opera","Chamber Music","Sonata","Symphony","Booty Bass","Primus",
        "Porn Groove","Satire","Slow Jam","Club","Tango","Samba","Folklore","Ballad",
        "Power Ballad","Rhythmic Soul","Freestyle","Duet","Punk Rock","Drum Solo","A Cappella",
        "Euro-House","Dance Hall",
        /* 126..147: Winamp 1.91 */
        "Goa","Drum & Bass","Club-House","Hardcore","Terror","Indie","BritPop","Punk",
        "Polsk Punk","Beat","Christian Gangsta Rap","Heavy Metal","Black Metal","Crossover",
        "Contemporary Christian","Christian Rock","Merengue","Salsa","Thrash Metal","Anime",
        "JPop","Synthpop",
        /* 148..191: Winamp 5.6 */
        "Abstract","Art Rock","Baroque","Bhangra","Big Beat","Breakbeat","Chillout","Downtempo",
        "Dub","EBM","Eclectic","Electro","Electroclash","Emo","Experimental","Garage","Global",
        "IDM","Illbient","Industro-Goth","Jam Band","Krautrock","Leftfield","Lounge","Math Rock",
        "New Romantic","Nu-Breakz","Post-Punk","Post-Rock","Psytrance","Shoegaze","Space Rock",
        "Trop Rock","World Music","Neoclassical","Audiobook","Audio Theatre","Neue Deutsche Welle",
        "Podcast","Indie Rock","G-Funk","Dubstep","Garage Rock","Psybient"
    };
    if (idx >= 0 && (size_t)idx < sizeof(genres) / sizeof(genres[0])) return genres[idx];
    return "";
}

static void clean_genre(char *g, size_t gsz) {
    trim_inplace(g);
    if (g[0] == '(' && isdigit((unsigned char)g[1])) {
        int id = atoi(g + 1);
        const char *rp = strchr(g, ')');
        if (rp && rp[1] != '\0') {
            memmove(g, rp + 1, strlen(rp + 1) + 1);
            trim_inplace(g);
        } else {
            const char *nm = korra_music_id3v1_genre(id);
            if (nm[0]) snprintf(g, gsz, "%s", nm);
        }
    } else if (isdigit((unsigned char)g[0])) {
        bool all_d = true;
        for (const char *p = g; *p; p++) {
            if (!isdigit((unsigned char)*p)) { all_d = false; break; }
        }
        if (all_d) {
            const char *nm = korra_music_id3v1_genre(atoi(g));
            if (nm[0]) snprintf(g, gsz, "%s", nm);
        }
    }
}

static void extract_year(const char *in, char out[8]) {
    out[0] = '\0';
    for (const char *p = in; p && *p; p++) {
        if (isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3])) {
            memcpy(out, p, 4);
            out[4] = '\0';
            return;
        }
    }
}

static void save_cover_file(const char *cache_dir, const char *cover_id,
                            const uint8_t *data, size_t len,
                            char cover_id_out[17], char cover_ext_out[8]) {
    if (!cache_dir || !cover_id || !data || len < 64 || len > MAX_COVER_BYTES) return;
    const char *ext = NULL;
    if (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) ext = "jpg";
    else if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') ext = "png";
    else return;

    char cdir[PATH_MAX], path[PATH_MAX];
    snprintf(cdir, sizeof(cdir), "%s/covers", cache_dir);
    mkdir_p(cdir, 0755);
    snprintf(path, sizeof(path), "%.3900s/%.16s.%.7s", cdir, cover_id, ext);
    struct stat st;
    if (stat(path, &st) != 0) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
        if (fd >= 0) {
            size_t w = 0;
            while (w < len) {
                ssize_t n = write(fd, data + w, len - w);
                if (n <= 0) break;
                w += (size_t)n;
            }
            close(fd);
        }
    }
    snprintf(cover_id_out, 17, "%s", cover_id);
    snprintf(cover_ext_out, 8, "%s", ext);
}

/* Exported text decoders (used by korra_audiometa.c) */
void korra_music_decode_8bit(const uint8_t *src, size_t len, char *out, size_t osz) {
    if (!out || osz == 0) return;
    out[0] = '\0';
    if (!src || len == 0) return;
    decode_8bit_smart(src, len, out, osz);
}

void korra_music_decode_id3_text(const uint8_t *buf, size_t len, char *out, size_t osz) {
    if (!out || osz == 0) return;
    decode_id3_text(buf, len, out, osz);
}

/* ---- MP3 Parser (ID3v2 + ID3v1 + MPEG Frame Header) ---- */

static void parse_mp3_meta(const char *full_path, korra_track_t *t, const char *cache_dir, bool want_cover) {
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;

    uint8_t hdr[10];
    off_t audio_off = 0;
    if (read(fd, hdr, 10) == 10 && memcmp(hdr, "ID3", 3) == 0) {
        uint8_t ver = hdr[3];
        uint32_t tag_sz = synchsafe32(hdr + 6);
        audio_off = 10 + (off_t)tag_sz;
        size_t to_read = tag_sz > (3 * 1024 * 1024) ? (3 * 1024 * 1024) : tag_sz;
        uint8_t *buf = malloc(to_read + 4);
        if (buf) {
            ssize_t got = read(fd, buf, to_read);
            if (got > 0) {
                size_t pos = 0, lim = (size_t)got;
                if ((hdr[5] & 0x40) && lim >= 4) { /* extended header */
                    uint32_t eh = 0;
                    if (ver == 4) {
                        eh = synchsafe32(buf);
                    } else {
                        uint32_t raw_eh = be32(buf);
                        eh = (raw_eh <= lim - 4) ? (raw_eh + 4) : (uint32_t)lim;
                    }
                    if (eh < lim) pos += eh;
                }
                size_t fhdr = (ver == 2) ? 6 : 10;
                while (lim - pos >= fhdr) {
                    if (buf[pos] == 0) break;
                    char fid[5] = {0};
                    uint32_t fsz = 0;
                    if (ver == 2) {
                        memcpy(fid, buf + pos, 3);
                        fsz = be24(buf + pos + 3);
                    } else {
                        memcpy(fid, buf + pos, 4);
                        fsz = (ver == 4) ? synchsafe32(buf + pos + 4) : be32(buf + pos + 4);
                    }
                    pos += fhdr;
                    if (fsz == 0 || fsz > lim - pos) break;
                    const uint8_t *fp = buf + pos;
                    char tmp[256];
                    if (strcmp(fid, "TIT2") == 0 || strcmp(fid, "TT2") == 0) {
                        decode_id3_text(fp, fsz, t->title, sizeof(t->title));
                    } else if (strcmp(fid, "TPE1") == 0 || strcmp(fid, "TP1") == 0) {
                        decode_id3_text(fp, fsz, t->artist, sizeof(t->artist));
                    } else if (strcmp(fid, "TPE2") == 0 || strcmp(fid, "TP2") == 0) {
                        decode_id3_text(fp, fsz, t->album_artist, sizeof(t->album_artist));
                    } else if (strcmp(fid, "TALB") == 0 || strcmp(fid, "TAL") == 0) {
                        decode_id3_text(fp, fsz, t->album, sizeof(t->album));
                    } else if (strcmp(fid, "TYER") == 0 || strcmp(fid, "TDRC") == 0 || strcmp(fid, "TYE") == 0) {
                        decode_id3_text(fp, fsz, tmp, sizeof(tmp));
                        if (!t->year[0]) extract_year(tmp, t->year);
                    } else if (strcmp(fid, "TRCK") == 0 || strcmp(fid, "TRK") == 0) {
                        decode_id3_text(fp, fsz, tmp, sizeof(tmp));
                        int tn = atoi(tmp);
                        if (tn > 0 && tn < 65535) t->track_no = (uint16_t)tn;
                    } else if (strcmp(fid, "TPOS") == 0 || strcmp(fid, "TPA") == 0) {
                        decode_id3_text(fp, fsz, tmp, sizeof(tmp));
                        int dn = atoi(tmp);
                        if (dn > 0 && dn < 65535) t->disc_no = (uint16_t)dn;
                    } else if (strcmp(fid, "TCON") == 0 || strcmp(fid, "TCO") == 0) {
                        char gtmp[64] = "";
                        decode_id3_text(fp, fsz, gtmp, sizeof(gtmp));
                        clean_genre(gtmp, sizeof(gtmp));
                        append_tag_token(t->genre, sizeof(t->genre), gtmp);
                    } else if (strcmp(fid, "TMOO") == 0) {
                        char mtmp[64] = "";
                        decode_id3_text(fp, fsz, mtmp, sizeof(mtmp));
                        append_tag_token(t->mood, sizeof(t->mood), mtmp);
                    } else if (strcmp(fid, "TBPM") == 0 || strcmp(fid, "TBP") == 0) {
                        decode_id3_text(fp, fsz, tmp, sizeof(tmp));
                        int bp = atoi(tmp);
                        if (bp >= 30 && bp <= 300) t->bpm = (uint16_t)bp;
                    } else if (strcmp(fid, "TXXX") == 0 && fsz > 2) {
                        uint8_t enc = fp[0];
                        size_t dsep = 1;
                        if (enc == 1 || enc == 2) {
                            while (dsep + 1 < fsz && !(fp[dsep] == 0 && fp[dsep + 1] == 0)) dsep += 2;
                            if (dsep + 2 < fsz) {
                                uint8_t dblk[66], vblk[66];
                                size_t dl = dsep - 1; if (dl > 64) dl = 64;
                                dblk[0] = enc; memcpy(dblk + 1, fp + 1, dl);
                                size_t vl = fsz - (dsep + 2); if (vl > 64) vl = 64;
                                vblk[0] = enc; memcpy(vblk + 1, fp + dsep + 2, vl);
                                char desc[64] = "", val[64] = "";
                                decode_id3_text(dblk, dl + 1, desc, sizeof(desc));
                                decode_id3_text(vblk, vl + 1, val, sizeof(val));
                                if (strcasecmp(desc, "MOOD") == 0)
                                    append_tag_token(t->mood, sizeof(t->mood), val);
                                else if (strcasecmp(desc, "STYLE") == 0)
                                    append_tag_token(t->genre, sizeof(t->genre), val);
                            }
                        } else {
                            while (dsep < fsz && fp[dsep] != 0) dsep++;
                            if (dsep + 1 < fsz) {
                                char desc[64] = "", val[64] = "";
                                size_t dl = dsep - 1; if (dl >= sizeof(desc)) dl = sizeof(desc) - 1;
                                memcpy(desc, fp + 1, dl); desc[dl] = '\0'; trim_inplace(desc);
                                size_t vl = fsz - (dsep + 1);
                                if (vl > 0) {
                                    uint8_t vblk[66];
                                    if (vl > 64) vl = 64;
                                    vblk[0] = enc; memcpy(vblk + 1, fp + dsep + 1, vl);
                                    decode_id3_text(vblk, vl + 1, val, sizeof(val));
                                    if (strcasecmp(desc, "MOOD") == 0)
                                        append_tag_token(t->mood, sizeof(t->mood), val);
                                    else if (strcasecmp(desc, "STYLE") == 0)
                                        append_tag_token(t->genre, sizeof(t->genre), val);
                                }
                            }
                        }
                    } else if (want_cover && !t->cover_ext[0] && (strcmp(fid, "APIC") == 0 || strcmp(fid, "PIC") == 0) && fsz > 16) {
                        uint8_t enc = fp[0];
                        size_t k = 1;
                        if (strcmp(fid, "PIC") == 0) { k += 3; }
                        else { while (k < fsz && fp[k] != 0) k++; k++; }
                        if (k < fsz) k++; /* picture type */
                        if (enc == 1 || enc == 2) {
                            while (k + 1 < fsz && !(fp[k] == 0 && fp[k+1] == 0)) k += 2;
                            k += 2;
                        } else {
                            while (k < fsz && fp[k] != 0) k++;
                            k++;
                        }
                        if (k < fsz) {
                            save_cover_file(cache_dir, t->folder_id, fp + k, fsz - k, t->cover_id, t->cover_ext);
                        }
                    }
                    pos += fsz;
                }
            }
            free(buf);
        }
    }

    /* ID3v1 fallback if title/artist still empty */
    if ((!t->title[0] || !t->artist[0]) && t->size > 128) {
        uint8_t v1[128];
        if (pread(fd, v1, 128, (off_t)(t->size - 128)) == 128 && memcmp(v1, "TAG", 3) == 0) {
            if (!t->title[0])  decode_8bit_smart(v1 + 3,  30, t->title,  sizeof(t->title));
            if (!t->artist[0]) decode_8bit_smart(v1 + 33, 30, t->artist, sizeof(t->artist));
            if (!t->album[0])  decode_8bit_smart(v1 + 63, 30, t->album,  sizeof(t->album));
            if (!t->year[0]) {
                char y[8] = {0}; memcpy(y, v1 + 93, 4); extract_year(y, t->year);
            }
            if (t->track_no == 0 && v1[125] == 0 && v1[126] > 0) t->track_no = v1[126];
            if (!t->genre[0]) {
                const char *gn = korra_music_id3v1_genre(v1[127]);
                if (gn[0]) snprintf(t->genre, sizeof(t->genre), "%s", gn);
            }
        }
    }

    /* Scan first MPEG frame header for bitrate, sample_rate, duration */
    uint8_t mpeg[4096];
    ssize_t mg = pread(fd, mpeg, sizeof(mpeg), audio_off);
    if (mg >= 4) {
        static const uint16_t br_v1_l3[16] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
        static const uint16_t br_v2_l3[16] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
        static const uint32_t sr_v1[4]     = {44100,48000,32000,0};
        static const uint32_t sr_v2[4]     = {22050,24000,16000,0};
        static const uint32_t sr_v25[4]    = {11025,12000,8000,0};
        for (ssize_t i = 0; i + 4 <= mg; i++) {
            if (mpeg[i] == 0xFF && (mpeg[i+1] & 0xE0) == 0xE0) {
                int ver_id = (mpeg[i+1] >> 3) & 3;
                int layer  = (mpeg[i+1] >> 1) & 3;
                int br_idx = (mpeg[i+2] >> 4) & 0xF;
                int sr_idx = (mpeg[i+2] >> 2) & 3;
                int ch_mod = (mpeg[i+3] >> 6) & 3;
                if (ver_id == 1 || layer == 0 || br_idx == 0 || br_idx == 15 || sr_idx == 3) continue;
                uint16_t br = (ver_id == 3) ? br_v1_l3[br_idx] : br_v2_l3[br_idx];
                uint32_t sr = (ver_id == 3) ? sr_v1[sr_idx] : (ver_id == 2 ? sr_v2[sr_idx] : sr_v25[sr_idx]);
                if (br == 0 || sr == 0) continue;
                t->bitrate_kbps = br;
                t->sample_rate = sr;
                /* Check Xing/Info VBR header */
                size_t xoff = (size_t)i + 4 + ((ver_id == 3) ? (ch_mod == 3 ? 17 : 32) : (ch_mod == 3 ? 9 : 17));
                if (xoff + 12 <= (size_t)mg && (memcmp(mpeg + xoff, "Xing", 4) == 0 || memcmp(mpeg + xoff, "Info", 4) == 0)) {
                    uint32_t flg = be32(mpeg + xoff + 4);
                    if (flg & 1) {
                        uint32_t frames = be32(mpeg + xoff + 8);
                        uint32_t spf = (ver_id == 3) ? 1152 : 576;
                        if (frames > 0 && sr > 0) {
                            t->duration_s = (uint32_t)(((uint64_t)frames * spf) / sr);
                            if (t->duration_s > 0 && t->size > (uint64_t)audio_off)
                                t->bitrate_kbps = (uint16_t)(((t->size - (uint64_t)audio_off) * 8ULL) / ((uint64_t)t->duration_s * 1000ULL));
                        }
                    }
                }
                if (t->duration_s == 0 && t->size > (uint64_t)audio_off && br > 0) {
                    t->duration_s = (uint32_t)(((t->size - (uint64_t)audio_off) * 8ULL) / ((uint64_t)br * 1000ULL));
                }
                break;
            }
        }
    }
    close(fd);
}

/* ---- FLAC Parser (STREAMINFO + VORBIS_COMMENT + PICTURE) ---- */

static void apply_vorbis_kv(const char *k, const char *v, korra_track_t *t) {
    if (strcasecmp(k, "TITLE") == 0)        snprintf(t->title, sizeof(t->title), "%s", v);
    else if (strcasecmp(k, "ARTIST") == 0)  snprintf(t->artist, sizeof(t->artist), "%s", v);
    else if (strcasecmp(k, "ALBUMARTIST") == 0 || strcasecmp(k, "ALBUM_ARTIST") == 0 || strcasecmp(k, "ALBUM ARTIST") == 0)
                                            snprintf(t->album_artist, sizeof(t->album_artist), "%s", v);
    else if (strcasecmp(k, "ALBUM") == 0)   snprintf(t->album, sizeof(t->album), "%s", v);
    else if (strcasecmp(k, "GENRE") == 0 || strcasecmp(k, "STYLE") == 0) {
        char gtmp[64] = "";
        snprintf(gtmp, sizeof(gtmp), "%.63s", v);
        clean_genre(gtmp, sizeof(gtmp));
        append_tag_token(t->genre, sizeof(t->genre), gtmp);
    } else if (strcasecmp(k, "MOOD") == 0)
                                            append_tag_token(t->mood, sizeof(t->mood), v);
    else if (strcasecmp(k, "BPM") == 0 || strcasecmp(k, "TEMPO") == 0) {
        int bp = atoi(v); if (bp >= 30 && bp <= 300) t->bpm = (uint16_t)bp;
    } else if (strcasecmp(k, "DATE") == 0 || strcasecmp(k, "YEAR") == 0) {
        if (!t->year[0]) extract_year(v, t->year);
    } else if (strcasecmp(k, "TRACKNUMBER") == 0) {
        int tn = atoi(v); if (tn > 0 && tn < 65535) t->track_no = (uint16_t)tn;
    } else if (strcasecmp(k, "DISCNUMBER") == 0) {
        int dn = atoi(v); if (dn > 0 && dn < 65535) t->disc_no = (uint16_t)dn;
    }
}

static void parse_vorbis_comments_buf(const uint8_t *buf, size_t len, korra_track_t *t) {
    if (len < 8) return;
    size_t pos = 0;
    uint32_t vlen = le32(buf + pos); pos += 4;
    if (vlen > len - pos || (len - pos - vlen) < 4) return;
    pos += vlen;
    uint32_t cnt = le32(buf + pos); pos += 4;
    for (uint32_t i = 0; i < cnt && i < 256 && len - pos >= 4; i++) {
        uint32_t clen = le32(buf + pos); pos += 4;
        if (clen > len - pos) break;
        if (clen > 0 && clen < 4096) {
            char *kv = malloc(clen + 1);
            if (kv) {
                memcpy(kv, buf + pos, clen); kv[clen] = '\0';
                char *eq = strchr(kv, '=');
                if (eq) {
                    *eq = '\0';
                    trim_inplace(eq + 1);
                    apply_vorbis_kv(kv, eq + 1, t);
                }
                free(kv);
            }
        }
        pos += clen;
    }
}

static void parse_flac_meta(const char *full_path, korra_track_t *t, const char *cache_dir, bool want_cover) {
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    uint8_t magic[4];
    if (read(fd, magic, 4) != 4 || memcmp(magic, "fLaC", 4) != 0) { close(fd); return; }

    for (int blk = 0; blk < 64; blk++) {
        uint8_t bh[4];
        if (read(fd, bh, 4) != 4) break;
        bool is_last = (bh[0] & 0x80) != 0;
        uint8_t btype = bh[0] & 0x7F;
        uint32_t blen = be24(bh + 1);

        if (btype == 0 && blen >= 34) { /* STREAMINFO */
            uint8_t si[34];
            if (read(fd, si, 34) == 34) {
                uint32_t sr = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | ((uint32_t)si[12] >> 4);
                uint64_t samples = (((uint64_t)(si[13] & 0x0F)) << 32) | ((uint64_t)si[14] << 24) |
                                   ((uint64_t)si[15] << 16) | ((uint64_t)si[16] << 8) | si[17];
                t->sample_rate = sr;
                if (sr > 0 && samples > 0) {
                    t->duration_s = (uint32_t)(samples / sr);
                    if (t->duration_s > 0)
                        t->bitrate_kbps = (uint16_t)((t->size * 8ULL) / ((uint64_t)t->duration_s * 1000ULL));
                }
            }
            if (blen > 34) lseek(fd, (off_t)(blen - 34), SEEK_CUR);
        } else if (btype == 4 && blen > 0 && blen <= 512 * 1024) { /* VORBIS_COMMENT */
            uint8_t *vc = malloc(blen);
            if (vc) {
                if (read(fd, vc, blen) == (ssize_t)blen) parse_vorbis_comments_buf(vc, blen, t);
                free(vc);
            }
        } else if (btype == 6 && want_cover && !t->cover_ext[0] && blen > 32 && blen <= MAX_COVER_BYTES + 4096) {
            uint8_t *pic = malloc(blen);
            if (pic) {
                if (read(fd, pic, blen) == (ssize_t)blen) {
                    size_t p = 4; /* picture type */
                    bool ok = true;
                    if (blen - p >= 4) {
                        uint32_t ml = be32(pic + p); p += 4;
                        if (ml > blen - p) ok = false; else p += ml;
                    } else ok = false;
                    if (ok && blen - p >= 4) {
                        uint32_t dl = be32(pic + p); p += 4;
                        if (dl > blen - p) ok = false; else p += dl;
                    } else ok = false;
                    if (ok && blen - p >= 20) {
                        p += 16; /* width, height, depth, colors */
                        uint32_t ilen = be32(pic + p); p += 4;
                        if (ilen > 0 && ilen <= blen - p)
                            save_cover_file(cache_dir, t->folder_id, pic + p, ilen, t->cover_id, t->cover_ext);
                    }
                }
                free(pic);
            }
        } else {
            lseek(fd, (off_t)blen, SEEK_CUR);
        }
        if (is_last) break;
    }
    close(fd);
}

/* ---- M4A/MP4 & OGG/OPUS Read-Only Parsers ---- */

static void parse_m4a_ilst(const uint8_t *buf, size_t len, korra_track_t *t, const char *cache_dir, bool want_cover) {
    size_t pos = 0;
    while (len - pos >= 8) {
        uint32_t asz = be32(buf + pos);
        if (asz < 8 || asz > len - pos) break;
        const uint8_t *nm = buf + pos + 4;
        /* Look for child 'data' atom */
        size_t dp = pos + 8;
        size_t end_a = pos + asz;
        while (end_a - dp >= 16) {
            uint32_t dsz = be32(buf + dp);
            if (dsz < 16 || dsz > end_a - dp) break;
            if (memcmp(buf + dp + 4, "data", 4) == 0) {
                const uint8_t *val = buf + dp + 16;
                size_t vlen = dsz - 16;
                if (memcmp(nm, "\xA9" "nam", 4) == 0) decode_8bit_smart(val, vlen, t->title, sizeof(t->title));
                else if (memcmp(nm, "\xA9" "ART", 4) == 0) decode_8bit_smart(val, vlen, t->artist, sizeof(t->artist));
                else if (memcmp(nm, "aART", 4) == 0) decode_8bit_smart(val, vlen, t->album_artist, sizeof(t->album_artist));
                else if (memcmp(nm, "\xA9" "alb", 4) == 0) decode_8bit_smart(val, vlen, t->album, sizeof(t->album));
                else if (memcmp(nm, "\xA9" "day", 4) == 0) {
                    char tmp[32]; decode_8bit_smart(val, vlen, tmp, sizeof(tmp)); extract_year(tmp, t->year);
                } else if (memcmp(nm, "\xA9" "gen", 4) == 0) {
                    char gtmp[64] = ""; decode_8bit_smart(val, vlen, gtmp, sizeof(gtmp));
                    clean_genre(gtmp, sizeof(gtmp));
                    append_tag_token(t->genre, sizeof(t->genre), gtmp);
                } else if (memcmp(nm, "tmpo", 4) == 0 && vlen >= 2) {
                    uint16_t bp = (uint16_t)((val[0] << 8) | val[1]);
                    if (bp >= 30 && bp <= 300) t->bpm = bp;
                } else if (memcmp(nm, "trkn", 4) == 0 && vlen >= 4) t->track_no = (uint16_t)((val[2] << 8) | val[3]);
                else if (memcmp(nm, "disk", 4) == 0 && vlen >= 4) t->disc_no = (uint16_t)((val[2] << 8) | val[3]);
                else if (want_cover && !t->cover_ext[0] && memcmp(nm, "covr", 4) == 0)
                    save_cover_file(cache_dir, t->folder_id, val, vlen, t->cover_id, t->cover_ext);
                break;
            }
            dp += dsz;
        }
        pos += asz;
    }
}

static void walk_mp4_atoms(const uint8_t *buf, size_t len, korra_track_t *t, const char *cache_dir, bool want_cover, int depth) {
    if (depth > 6) return;
    size_t pos = 0;
    while (len - pos >= 8) {
        uint32_t asz = be32(buf + pos);
        if (asz < 8 || asz > len - pos) break;
        const uint8_t *tp = buf + pos + 4;
        if (memcmp(tp, "mvhd", 4) == 0 && asz >= 28) {
            uint8_t ver = buf[pos + 8];
            if (ver == 0 && asz >= 28) {
                uint32_t ts = be32(buf + pos + 20), dur = be32(buf + pos + 24);
                if (ts > 0) t->duration_s = dur / ts;
            }
        } else if (memcmp(tp, "moov", 4) == 0 || memcmp(tp, "udta", 4) == 0) {
            walk_mp4_atoms(buf + pos + 8, asz - 8, t, cache_dir, want_cover, depth + 1);
        } else if (memcmp(tp, "meta", 4) == 0 && asz > 12) {
            walk_mp4_atoms(buf + pos + 12, asz - 12, t, cache_dir, want_cover, depth + 1);
        } else if (memcmp(tp, "ilst", 4) == 0) {
            parse_m4a_ilst(buf + pos + 8, asz - 8, t, cache_dir, want_cover);
        }
        pos += asz;
    }
}

static void parse_m4a_meta(const char *full_path, korra_track_t *t, const char *cache_dir, bool want_cover) {
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    /* Read top-level atoms to locate moov (can be at start or end of file) */
    off_t off = 0;
    for (int i = 0; i < 32 && (uint64_t)off <= t->size && t->size - (uint64_t)off >= 8; i++) {
        uint8_t ah[8];
        if (pread(fd, ah, 8, off) != 8) break;
        uint32_t asz = be32(ah);
        if (asz < 8 || (uint64_t)asz > t->size - (uint64_t)off) break;
        if (memcmp(ah + 4, "moov", 4) == 0 && asz <= 4 * 1024 * 1024) {
            uint8_t *mb = malloc(asz);
            if (mb) {
                if (pread(fd, mb, asz, off) == (ssize_t)asz)
                    walk_mp4_atoms(mb, asz, t, cache_dir, want_cover, 0);
                free(mb);
            }
            break;
        }
        off += (off_t)asz;
    }
    if (t->duration_s > 0 && t->bitrate_kbps == 0)
        t->bitrate_kbps = (uint16_t)((t->size * 8ULL) / ((uint64_t)t->duration_s * 1000ULL));
    close(fd);
}

static void parse_ogg_meta(const char *full_path, korra_track_t *t) {
    int fd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    uint8_t buf[32768];
    ssize_t got = read(fd, buf, sizeof(buf));
    close(fd);
    if (got < 64) return;
    const uint8_t *vc = memmem(buf, (size_t)got, "\x03vorbis", 7);
    if (vc) {
        size_t rem = (size_t)got - (size_t)(vc - buf) - 7;
        parse_vorbis_comments_buf(vc + 7, rem, t);
    } else {
        const uint8_t *ot = memmem(buf, (size_t)got, "OpusTags", 8);
        if (ot) {
            size_t rem = (size_t)got - (size_t)(ot - buf) - 8;
            parse_vorbis_comments_buf(ot + 8, rem, t);
        }
    }
}

static void fallback_filename_tags(korra_track_t *t) {
    const char *base = strrchr(t->rel_path, '/');
    base = base ? (base + 1) : t->rel_path;
    char stem[192];
    snprintf(stem, sizeof(stem), "%.191s", base);
    char *dot = strrchr(stem, '.');
    if (dot && dot > stem) *dot = '\0';

    if (!t->title[0]) {
        /* Try "01 - Title" or "01. Title" */
        const char *p = stem;
        if (isdigit((unsigned char)p[0])) {
            int tn = atoi(p);
            while (isdigit((unsigned char)*p)) p++;
            while (*p == ' ' || *p == '.' || *p == '-' || *p == '_') p++;
            if (tn > 0 && tn < 1000 && t->track_no == 0) t->track_no = (uint16_t)tn;
            if (*p) snprintf(t->title, sizeof(t->title), "%s", p);
        }
        if (!t->title[0]) snprintf(t->title, sizeof(t->title), "%s", stem);
    }
    if (!t->album[0] && t->folder[0]) {
        const char *leaf = strrchr(t->folder, '/');
        snprintf(t->album, sizeof(t->album), "%.159s", leaf ? (leaf + 1) : t->folder);
    }
    if (!t->artist[0] && t->album_artist[0]) {
        snprintf(t->artist, sizeof(t->artist), "%s", t->album_artist);
    }
    if (!t->album_artist[0] && t->artist[0]) {
        snprintf(t->album_artist, sizeof(t->album_artist), "%s", t->artist);
    }
}

static void try_folder_cover_file(const char *dir_full, const char *folder_id,
                                  const char *cache_dir, char cover_id_out[17], char cover_ext_out[8]) {
    static const char *cands[] = { "cover.jpg", "folder.jpg", "front.jpg", "Cover.jpg", "Folder.jpg",
                                   "cover.png", "folder.png", "front.png", "album.jpg", NULL };
    for (int i = 0; cands[i]; i++) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%.3900s/%s", dir_full, cands[i]);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 64 && st.st_size <= MAX_COVER_BYTES) {
            int fd = open(p, O_RDONLY | O_NOFOLLOW);
            if (fd >= 0) {
                uint8_t *buf = malloc((size_t)st.st_size);
                if (buf) {
                    if (read(fd, buf, (size_t)st.st_size) == st.st_size)
                        save_cover_file(cache_dir, folder_id, buf, (size_t)st.st_size, cover_id_out, cover_ext_out);
                    free(buf);
                }
                close(fd);
            }
            if (cover_ext_out[0]) return;
        }
    }
}

/* ---- Background Library Scanner ---- */

typedef struct {
    korra_track_t *arr;
    size_t         len;
    size_t         cap;
} track_vec_t;

typedef struct {
    char     id[17];
    uint32_t idx;
} scan_old_slot_t;

typedef struct {
    const korra_track_t *tracks;
    uint32_t             count;
    int64_t              built_at;
    scan_old_slot_t     *slots;
} scan_old_idx_t;

static int cmp_scan_old_slot(const void *a, const void *b) {
    return strcmp(((const scan_old_slot_t *)a)->id, ((const scan_old_slot_t *)b)->id);
}

static const korra_track_t *scan_old_find(const scan_old_idx_t *old, const char *id) {
    if (!old || !old->slots || old->count == 0) return NULL;
    scan_old_slot_t key;
    memcpy(key.id, id, 17);
    key.idx = 0;
    const scan_old_slot_t *hit = bsearch(&key, old->slots, old->count, sizeof(scan_old_slot_t), cmp_scan_old_slot);
    return hit ? &old->tracks[hit->idx] : NULL;
}

static void scan_dir_rec(uint8_t root_idx, const char *root_dir, const char *rel_dir,
                         const char *cache_dir, track_vec_t *vec,
                         const scan_old_idx_t *old, int depth) {
    if (depth > 12) return;
    char full_dir[PATH_MAX];
    if (rel_dir[0]) snprintf(full_dir, sizeof(full_dir), "%s/%s", root_dir, rel_dir);
    else snprintf(full_dir, sizeof(full_dir), "%s", root_dir);

    DIR *d = opendir(full_dir);
    if (!d) return;
    int dfd = dirfd(d);

    char folder_id[17];
    make_hash_id(root_idx, rel_dir, folder_id);
    char folder_cov_id[17] = "", folder_cov_ext[8] = "";
    char verified_cov_id[17] = "";
    bool checked_folder_cov = false;

    size_t start_idx = vec->len;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (is_skipped_entry(de->d_name)) continue;
        char full[PATH_MAX], rel[512];
        int rn = rel_dir[0]
            ? snprintf(rel, sizeof(rel), "%s/%s", rel_dir, de->d_name)
            : snprintf(rel, sizeof(rel), "%s", de->d_name);
        if (rn <= 0 || (size_t)rn >= sizeof(rel)) continue;

        struct stat st;
        if (fstatat(dfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_dir_rec(root_idx, root_dir, rel, cache_dir, vec, old, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_size < 1024) continue;

        char fmt[8];
        if (!korra_music_detect_fmt(de->d_name, fmt)) continue;

        if (vec->len >= vec->cap) {
            size_t nc = vec->cap ? vec->cap * 2 : 512;
            korra_track_t *na = realloc(vec->arr, nc * sizeof(korra_track_t));
            if (!na) break;
            vec->arr = na;
            vec->cap = nc;
        }
        korra_track_t *t = &vec->arr[vec->len++];
        char tid[17];
        make_hash_id(root_idx, rel, tid);

        /* Incremental fast-path: reuse parsed metadata when (id, size, mtime) unchanged */
        const korra_track_t *prev = scan_old_find(old, tid);
        if (prev &&
            prev->root_idx == root_idx &&
            prev->size == (uint64_t)st.st_size &&
            prev->mtime == (int64_t)st.st_mtime &&
            prev->mtime < old->built_at &&
            strcmp(prev->rel_path, rel) == 0) {
            *t = *prev;
            if (t->cover_ext[0]) {
                if (strcmp(verified_cov_id, t->cover_id) != 0) {
                    char cp[PATH_MAX];
                    snprintf(cp, sizeof(cp), "%s/covers/%s.%s", cache_dir, t->cover_id, t->cover_ext);
                    if (access(cp, R_OK) == 0) {
                        snprintf(verified_cov_id, sizeof(verified_cov_id), "%s", t->cover_id);
                    } else {
                        t->cover_id[0] = '\0';
                        t->cover_ext[0] = '\0';
                    }
                }
                if (t->cover_ext[0] && !folder_cov_ext[0]) {
                    snprintf(folder_cov_id, sizeof(folder_cov_id), "%s", t->cover_id);
                    snprintf(folder_cov_ext, sizeof(folder_cov_ext), "%s", t->cover_ext);
                }
            }
            continue;
        }

        snprintf(full, sizeof(full), "%.3800s/%.255s", full_dir, de->d_name);
        memset(t, 0, sizeof(*t));
        t->root_idx = root_idx;
        snprintf(t->rel_path, sizeof(t->rel_path), "%s", rel);
        snprintf(t->folder, sizeof(t->folder), "%s", rel_dir);
        snprintf(t->folder_id, sizeof(t->folder_id), "%s", folder_id);
        memcpy(t->id, tid, 17);
        snprintf(t->fmt, sizeof(t->fmt), "%s", fmt);
        t->size = (uint64_t)st.st_size;
        t->mtime = (int64_t)st.st_mtime;

        bool want_cov = !folder_cov_ext[0];
        if (strcmp(fmt, "mp3") == 0) parse_mp3_meta(full, t, cache_dir, want_cov);
        else if (strcmp(fmt, "flac") == 0) parse_flac_meta(full, t, cache_dir, want_cov);
        else if (strcmp(fmt, "m4a") == 0) parse_m4a_meta(full, t, cache_dir, want_cov);
        else if (strcmp(fmt, "ogg") == 0 || strcmp(fmt, "opus") == 0) parse_ogg_meta(full, t);

        if (t->cover_ext[0] && !folder_cov_ext[0]) {
            snprintf(folder_cov_id, sizeof(folder_cov_id), "%s", t->cover_id);
            snprintf(folder_cov_ext, sizeof(folder_cov_ext), "%s", t->cover_ext);
        }
        fallback_filename_tags(t);
    }
    closedir(d);

    /* Fallback to cover.jpg/folder.jpg in album directory if no embedded cover found */
    if (vec->len > start_idx && !folder_cov_ext[0] && !checked_folder_cov) {
        checked_folder_cov = true;
        try_folder_cover_file(full_dir, folder_id, cache_dir, folder_cov_id, folder_cov_ext);
    }
    if (folder_cov_ext[0]) {
        for (size_t i = start_idx; i < vec->len; i++) {
            if (!vec->arr[i].cover_ext[0]) {
                snprintf(vec->arr[i].cover_id, sizeof(vec->arr[i].cover_id), "%s", folder_cov_id);
                snprintf(vec->arr[i].cover_ext, sizeof(vec->arr[i].cover_ext), "%s", folder_cov_ext);
            }
        }
    }
}

static int cmp_tracks(const void *va, const void *vb) {
    const korra_track_t *a = (const korra_track_t *)va;
    const korra_track_t *b = (const korra_track_t *)vb;
    if (a->root_idx != b->root_idx) return (int)a->root_idx - (int)b->root_idx;
    int fc = strcasecmp(a->folder, b->folder);
    if (fc != 0) return fc;
    if (a->disc_no != b->disc_no) return (int)a->disc_no - (int)b->disc_no;
    if (a->track_no != b->track_no) {
        if (a->track_no == 0) return 1;
        if (b->track_no == 0) return -1;
        return (int)a->track_no - (int)b->track_no;
    }
    return strcasecmp(a->title, b->title);
}

bool korra_music_scan_build(const char *root0, const char *root1, const char *cache_dir) {
    mkdir_p(cache_dir, 0755);
    char cdir[PATH_MAX];
    snprintf(cdir, sizeof(cdir), "%s/covers", cache_dir);
    mkdir_p(cdir, 0755);

    char idx_path[PATH_MAX], tmp_path[PATH_MAX];
    snprintf(idx_path, sizeof(idx_path), "%s/music.idx", cache_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.music.idx.tmp.%d", cache_dir, (int)getpid());

    /* Load previous index via read-only mmap for fast incremental rescan */
    uint8_t *old_map = NULL;
    size_t old_map_sz = 0;
    scan_old_idx_t old = {0};
    {
        int ofd = open(idx_path, O_RDONLY | O_NOFOLLOW);
        if (ofd >= 0) {
            struct stat ost;
            if (fstat(ofd, &ost) == 0 && ost.st_size >= (off_t)sizeof(music_idx_hdr_t) && ost.st_size <= 256 * 1024 * 1024) {
                void *m = mmap(NULL, (size_t)ost.st_size, PROT_READ, MAP_PRIVATE, ofd, 0);
                if (m != MAP_FAILED) {
                    const music_idx_hdr_t *oh = (const music_idx_hdr_t *)m;
                    size_t payload = (size_t)ost.st_size - sizeof(music_idx_hdr_t);
                    if (oh->magic == MUSIC_IDX_MAGIC && oh->version == MUSIC_IDX_VERSION &&
                        payload % sizeof(korra_track_t) == 0 && oh->stats.total_tracks == payload / sizeof(korra_track_t)) {
                        old_map = (uint8_t *)m;
                        old_map_sz = (size_t)ost.st_size;
                        old.tracks = (const korra_track_t *)(old_map + sizeof(music_idx_hdr_t));
                        old.count = oh->stats.total_tracks;
                        old.built_at = oh->stats.built_at;
                        old.slots = old.count ? malloc(old.count * sizeof(scan_old_slot_t)) : NULL;
                        if (old.slots) {
                            for (uint32_t i = 0; i < old.count; i++) {
                                memcpy(old.slots[i].id, old.tracks[i].id, 17);
                                old.slots[i].idx = i;
                            }
                            qsort(old.slots, old.count, sizeof(scan_old_slot_t), cmp_scan_old_slot);
                        }
                    } else {
                        munmap(m, (size_t)ost.st_size);
                    }
                }
            }
            close(ofd);
        }
    }

    track_vec_t vec = {0};
    if (old.count > 0) {
        vec.cap = old.count + 64;
        vec.arr = malloc(vec.cap * sizeof(korra_track_t));
        if (!vec.arr) vec.cap = 0;
    }
    if (root0 && root0[0] == '/' && access(root0, R_OK) == 0)
        scan_dir_rec(0, root0, "", cache_dir, &vec, &old, 0);
    if (root1 && root1[0] == '/' && access(root1, R_OK) == 0 &&
        (!root0 || strcmp(root0, root1) != 0))
        scan_dir_rec(1, root1, "", cache_dir, &vec, &old, 0);

    free(old.slots);
    if (vec.len > 1) qsort(vec.arr, vec.len, sizeof(korra_track_t), cmp_tracks);
    if (old_map) {
        bool same = old.count == vec.len && (!vec.len ||
            memcmp(old.tracks, vec.arr, vec.len * sizeof(*vec.arr)) == 0);
        munmap(old_map, old_map_sz);
        if (same) { free(vec.arr); return true; }
    }

    music_idx_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = MUSIC_IDX_MAGIC;
    hdr.version = MUSIC_IDX_VERSION;
    hdr.stats.total_tracks = (uint32_t)vec.len;
    hdr.stats.built_at = (int64_t)time(NULL);

    char prev_fid[17] = "";
    for (size_t i = 0; i < vec.len; i++) {
        const korra_track_t *t = &vec.arr[i];
        hdr.stats.total_bytes += t->size;
        hdr.stats.total_duration_s += t->duration_s;
        if (strcmp(t->fmt, "mp3") == 0) hdr.stats.fmt_mp3++;
        else if (strcmp(t->fmt, "flac") == 0) hdr.stats.fmt_flac++;
        else hdr.stats.fmt_other++;
        if (strcmp(prev_fid, t->folder_id) != 0) {
            hdr.stats.total_folders++;
            snprintf(prev_fid, sizeof(prev_fid), "%s", t->folder_id);
        }
    }

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) { free(vec.arr); return false; }

    bool ok = (write(fd, &hdr, sizeof(hdr)) == (ssize_t)sizeof(hdr));
    if (ok && vec.len > 0) {
        size_t total_b = vec.len * sizeof(korra_track_t), sent = 0;
        const uint8_t *p = (const uint8_t *)vec.arr;
        while (sent < total_b) {
            ssize_t w = write(fd, p + sent, total_b - sent);
            if (w <= 0) { ok = false; break; }
            sent += (size_t)w;
        }
    }
    if (fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    free(vec.arr);

    if (!ok || rename(tmp_path, idx_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
}

/* ---- Index Querying & Shuffle (Cached Read-Only mmap + O(log N) ID Lookup) ---- */

typedef struct {
    char     id[17];
    uint32_t idx;
} music_id_slot_t;

typedef struct {
    char                 path[PATH_MAX];
    uint8_t             *base;
    size_t               map_sz;
    ino_t                ino;
    time_t               mtime_s;
    long                 mtime_ns;
    off_t                file_sz;
    music_idx_hdr_t      hdr;
    const korra_track_t *tracks;
    size_t               count;
    music_id_slot_t     *id_lut;
} music_mmap_t;

static music_mmap_t s_mmap = {0};

static int cmp_music_id_slot(const void *a, const void *b) {
    return strcmp(((const music_id_slot_t *)a)->id, ((const music_id_slot_t *)b)->id);
}

static void music_mmap_clear(void) {
    if (s_mmap.base && s_mmap.base != MAP_FAILED) {
        munmap(s_mmap.base, s_mmap.map_sz);
    }
    free(s_mmap.id_lut);
    memset(&s_mmap, 0, sizeof(s_mmap));
}

void korra_music_release_stale(void) {
    struct stat st;
    if (s_mmap.base && (stat(s_mmap.path, &st) || st.st_ino != s_mmap.ino))
        music_mmap_clear();
}

static const music_mmap_t *music_mmap_get(const char *cache_dir) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/music.idx", cache_dir);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)sizeof(music_idx_hdr_t) ||
        st.st_size > 256 * 1024 * 1024) {
        music_mmap_clear();
        return NULL;
    }
    if (s_mmap.base && strcmp(s_mmap.path, path) == 0 &&
        s_mmap.ino == st.st_ino && s_mmap.mtime_s == st.st_mtim.tv_sec &&
        s_mmap.mtime_ns == st.st_mtim.tv_nsec && s_mmap.file_sz == st.st_size) {
        return &s_mmap;
    }

    music_mmap_clear();
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(music_idx_hdr_t) || st.st_size > 256 * 1024 * 1024) {
        close(fd);
        return NULL;
    }
    uint8_t *base = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (base == MAP_FAILED) return NULL;

    music_idx_hdr_t hdr;
    memcpy(&hdr, base, sizeof(hdr));
    if (hdr.magic != MUSIC_IDX_MAGIC || hdr.version != MUSIC_IDX_VERSION) {
        munmap(base, (size_t)st.st_size);
        return NULL;
    }
    size_t count = ((size_t)st.st_size - sizeof(music_idx_hdr_t)) / sizeof(korra_track_t);
    const korra_track_t *tracks = count ? (const korra_track_t *)(base + sizeof(music_idx_hdr_t)) : NULL;

    music_id_slot_t *lut = NULL;
    if (count > 0) {
        lut = malloc(count * sizeof(music_id_slot_t));
        if (lut) {
            for (size_t i = 0; i < count; i++) {
                memcpy(lut[i].id, tracks[i].id, sizeof(lut[i].id));
                lut[i].id[16] = '\0';
                lut[i].idx = (uint32_t)i;
            }
            qsort(lut, count, sizeof(music_id_slot_t), cmp_music_id_slot);
        }
    }

    snprintf(s_mmap.path, sizeof(s_mmap.path), "%s", path);
    s_mmap.base = base;
    s_mmap.map_sz = (size_t)st.st_size;
    s_mmap.ino = st.st_ino;
    s_mmap.mtime_s = st.st_mtim.tv_sec;
    s_mmap.mtime_ns = st.st_mtim.tv_nsec;
    s_mmap.file_sz = st.st_size;
    s_mmap.hdr = hdr;
    s_mmap.tracks = tracks;
    s_mmap.count = count;
    s_mmap.id_lut = lut;
    return &s_mmap;
}

bool korra_music_get_stats(const char *cache_dir, korra_music_stats_t *st) {
    memset(st, 0, sizeof(*st));
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m) return false;
    *st = m->hdr.stats;
    return true;
}

const korra_track_t *korra_music_mmap_tracks(const char *cache_dir, size_t *count_out) {
    if (count_out) *count_out = 0;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m || !m->tracks) return NULL;
    if (count_out) *count_out = m->count;
    return m->tracks;
}

bool korra_music_get_by_id(const char *cache_dir, const char *id, korra_track_t *out) {
    if (!id || strlen(id) != 16) return false;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m || !m->tracks) return false;
    if (m->id_lut) {
        music_id_slot_t key;
        memset(&key, 0, sizeof(key));
        memcpy(key.id, id, 16);
        const music_id_slot_t *hit = bsearch(&key, m->id_lut, m->count, sizeof(music_id_slot_t), cmp_music_id_slot);
        if (hit && hit->idx < m->count) {
            *out = m->tracks[hit->idx];
            return true;
        }
        return false;
    }
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->tracks[i].id, id) == 0) { *out = m->tracks[i]; return true; }
    }
    return false;
}

static bool track_matches_q(const korra_track_t *t, const char *q) {
    if (!q || !q[0]) return true;
    return str_icontains(t->title, q) || str_icontains(t->artist, q) ||
           str_icontains(t->album_artist, q) || str_icontains(t->album, q) ||
           str_icontains(t->folder, q) || str_icontains(t->genre, q);
}

size_t korra_music_query(const char *cache_dir, int root_filter, const char *folder_id,
                         const char *q, size_t offset, size_t limit,
                         korra_track_t *out, size_t *total_matched) {
    if (total_matched) *total_matched = 0;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m) return 0;

    size_t matched = 0, written = 0;
    for (size_t i = 0; i < m->count; i++) {
        const korra_track_t *t = &m->tracks[i];
        if (root_filter >= 0 && (int)t->root_idx != root_filter) continue;
        if (folder_id && folder_id[0] && strcmp(t->folder_id, folder_id) != 0) continue;
        if (!track_matches_q(t, q)) continue;
        if (matched >= offset && written < limit) out[written++] = *t;
        matched++;
    }
    if (total_matched) *total_matched = matched;
    if (folder_id && folder_id[0] && offset == 0 && written > 1 && written == matched)
        qsort(out, written, sizeof(korra_track_t), cmp_tracks);
    return written;
}

size_t korra_music_list_folders(const char *cache_dir, int root_filter, const char *q,
                                size_t offset, size_t limit,
                                korra_music_folder_t *out, size_t *total_matched) {
    if (total_matched) *total_matched = 0;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m) return 0;

    korra_music_folder_t cur;
    bool has_cur = false;
    size_t matched = 0, written = 0;

    for (size_t i = 0; i < m->count; i++) {
        const korra_track_t *t = &m->tracks[i];
        if (root_filter >= 0 && (int)t->root_idx != root_filter) continue;
        if (has_cur && strcmp(cur.folder_id, t->folder_id) == 0) {
            cur.track_count++;
            cur.duration_s += t->duration_s;
            if (!cur.cover_ext[0] && t->cover_ext[0]) {
                snprintf(cur.cover_id, sizeof(cur.cover_id), "%s", t->cover_id);
                snprintf(cur.cover_ext, sizeof(cur.cover_ext), "%s", t->cover_ext);
            }
            continue;
        }
        if (has_cur) {
            bool ok_q = (!q || !q[0] || str_icontains(cur.title, q) || str_icontains(cur.artist, q) || str_icontains(cur.folder, q));
            if (ok_q) {
                if (matched >= offset && written < limit) out[written++] = cur;
                matched++;
            }
        }
        memset(&cur, 0, sizeof(cur));
        snprintf(cur.folder_id, sizeof(cur.folder_id), "%s", t->folder_id);
        cur.root_idx = t->root_idx;
        snprintf(cur.folder, sizeof(cur.folder), "%s", t->folder);
        if (t->album[0]) snprintf(cur.title, sizeof(cur.title), "%s", t->album);
        else if (t->folder[0]) {
            const char *leaf = strrchr(t->folder, '/');
            snprintf(cur.title, sizeof(cur.title), "%.159s", leaf ? (leaf + 1) : t->folder);
        } else {
            snprintf(cur.title, sizeof(cur.title), "%s", t->root_idx == 1 ? "Soulseek Root" : "Music Root");
        }
        snprintf(cur.artist, sizeof(cur.artist), "%s", t->album_artist[0] ? t->album_artist : t->artist);
        snprintf(cur.year, sizeof(cur.year), "%s", t->year);
        snprintf(cur.cover_id, sizeof(cur.cover_id), "%s", t->cover_id);
        snprintf(cur.cover_ext, sizeof(cur.cover_ext), "%s", t->cover_ext);
        cur.track_count = 1;
        cur.duration_s = t->duration_s;
        has_cur = true;
    }
    if (has_cur) {
        bool ok_q = (!q || !q[0] || str_icontains(cur.title, q) || str_icontains(cur.artist, q) || str_icontains(cur.folder, q));
        if (ok_q) {
            if (matched >= offset && written < limit) out[written++] = cur;
            matched++;
        }
    }
    if (total_matched) *total_matched = matched;
    return written;
}

static uint32_t rng_next(uint32_t *state) {
    uint32_t x = *state;
    if (x == 0) x = 0x9E3779B9U;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *state = x;
    return x;
}

size_t korra_music_shuffle(const char *cache_dir, bool mode_folders, int root_filter,
                           const char *folder_id, size_t limit, korra_track_t *out) {
    if (limit == 0) return 0;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m || m->count == 0) return 0;

    uint32_t seed = (uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16);
    {
        int ufd = open("/dev/urandom", O_RDONLY);
        if (ufd >= 0) { if (read(ufd, &seed, sizeof(seed)) != (ssize_t)sizeof(seed)) seed ^= (uint64_t)getpid(); close(ufd); }
    }

    if (!mode_folders) {
        /* Reservoir sampling + Fisher-Yates shuffle across entire library in O(limit) RAM */
        size_t seen = 0, got = 0;
        for (size_t i = 0; i < m->count; i++) {
            const korra_track_t *t = &m->tracks[i];
            if (root_filter >= 0 && (int)t->root_idx != root_filter) continue;
            if (folder_id && folder_id[0] && strcmp(t->folder_id, folder_id) != 0) continue;
            if (got < limit) {
                out[got++] = *t;
            } else {
                size_t j = (size_t)(rng_next(&seed) % (uint32_t)(seen + 1));
                if (j < limit) out[j] = *t;
            }
            seen++;
        }
        for (size_t i = got; i > 1; i--) {
            size_t j = (size_t)(rng_next(&seed) % (uint32_t)i);
            korra_track_t tmp = out[i - 1];
            out[i - 1] = out[j];
            out[j] = tmp;
        }
        return got;
    }

    /* Folder/Album shuffle: record (start_rec_idx, count) for every folder, shuffle folders,
       then emit each shuffled folder's tracks in track-number order up to limit! */
    typedef struct { uint32_t start; uint32_t count; } fspan_t;
    size_t fcap = 256, flen = 0;
    fspan_t *spans = malloc(fcap * sizeof(fspan_t));
    if (!spans) return 0;

    char prev_fid[17] = "";
    for (size_t rec_idx = 0; rec_idx < m->count; rec_idx++) {
        const korra_track_t *t = &m->tracks[rec_idx];
        bool match = (root_filter < 0 || (int)t->root_idx == root_filter) &&
                     (!folder_id || !folder_id[0] || strcmp(t->folder_id, folder_id) == 0);
        if (match) {
            if (flen > 0 && strcmp(prev_fid, t->folder_id) == 0 &&
                spans[flen - 1].start + spans[flen - 1].count == (uint32_t)rec_idx) {
                spans[flen - 1].count++;
            } else {
                if (flen >= fcap) {
                    fcap *= 2;
                    fspan_t *ns = realloc(spans, fcap * sizeof(fspan_t));
                    if (!ns) break;
                    spans = ns;
                }
                spans[flen].start = (uint32_t)rec_idx;
                spans[flen].count = 1;
                flen++;
                snprintf(prev_fid, sizeof(prev_fid), "%s", t->folder_id);
            }
        }
    }

    for (size_t i = flen; i > 1; i--) {
        size_t j = (size_t)(rng_next(&seed) % (uint32_t)i);
        fspan_t tmp = spans[i - 1];
        spans[i - 1] = spans[j];
        spans[j] = tmp;
    }

    size_t written = 0;
    for (size_t i = 0; i < flen && written < limit; i++) {
        for (uint32_t k = 0; k < spans[i].count && written < limit; k++) {
            size_t idx = (size_t)spans[i].start + k;
            if (idx < m->count) out[written++] = m->tracks[idx];
        }
    }
    free(spans);
    return written;
}

/* ---- In-Place Index Patch Helper ---- */

size_t korra_music_remove_folder(const char *cache_dir, uint8_t root_idx,
                                 const char *folder, const char *folder_id) {
    if (!cache_dir || !cache_dir[0] || !folder || !folder[0]) return 0;
    const music_mmap_t *m = music_mmap_get(cache_dir);
    if (!m || m->count == 0) return 0;

    size_t flen = strlen(folder);
    korra_track_t *kept = malloc(m->count * sizeof(*kept));
    if (!kept) return 0;

    size_t kcnt = 0, removed = 0;
    for (size_t i = 0; i < m->count; i++) {
        const korra_track_t *t = &m->tracks[i];
        bool match = (t->root_idx == root_idx) &&
                     (strcmp(t->folder, folder) == 0 ||
                      (strncmp(t->folder, folder, flen) == 0 && t->folder[flen] == '/'));
        if (match) {
            char cpath[PATH_MAX];
            if (t->cover_id[0]) {
                snprintf(cpath, sizeof(cpath), "%s/covers/%s.jpg", cache_dir, t->cover_id); unlink(cpath);
                snprintf(cpath, sizeof(cpath), "%s/covers/%s.png", cache_dir, t->cover_id); unlink(cpath);
            }
            if (t->id[0]) {
                snprintf(cpath, sizeof(cpath), "%s/covers/%s.jpg", cache_dir, t->id); unlink(cpath);
                snprintf(cpath, sizeof(cpath), "%s/covers/%s.png", cache_dir, t->id); unlink(cpath);
            }
            removed++;
        } else {
            kept[kcnt++] = *t;
        }
    }
    if (folder_id && folder_id[0]) {
        char cpath[PATH_MAX];
        snprintf(cpath, sizeof(cpath), "%s/covers/%s.jpg", cache_dir, folder_id); unlink(cpath);
        snprintf(cpath, sizeof(cpath), "%s/covers/%s.png", cache_dir, folder_id); unlink(cpath);
    }
    if (removed == 0) { free(kept); return 0; }

    music_idx_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = MUSIC_IDX_MAGIC;
    hdr.version = MUSIC_IDX_VERSION;
    hdr.stats.total_tracks = (uint32_t)kcnt;
    hdr.stats.built_at = (int64_t)time(NULL);
    char prev_fid[17] = "";
    for (size_t i = 0; i < kcnt; i++) {
        const korra_track_t *t = &kept[i];
        hdr.stats.total_bytes += t->size;
        hdr.stats.total_duration_s += t->duration_s;
        if (strcmp(t->fmt, "mp3") == 0) hdr.stats.fmt_mp3++;
        else if (strcmp(t->fmt, "flac") == 0) hdr.stats.fmt_flac++;
        else hdr.stats.fmt_other++;
        if (strcmp(prev_fid, t->folder_id) != 0) {
            hdr.stats.total_folders++;
            snprintf(prev_fid, sizeof(prev_fid), "%s", t->folder_id);
        }
    }

    char idx_path[PATH_MAX], tmp_path[PATH_MAX];
    snprintf(idx_path, sizeof(idx_path), "%s/music.idx", cache_dir);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.music.idx.tmp.%d", cache_dir, (int)getpid());
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) { free(kept); return 0; }
    bool ok = (write(fd, &hdr, sizeof(hdr)) == (ssize_t)sizeof(hdr));
    if (ok && kcnt > 0) {
        size_t total_b = kcnt * sizeof(*kept), sent = 0;
        const uint8_t *p = (const uint8_t *)kept;
        while (sent < total_b) {
            ssize_t w = write(fd, p + sent, total_b - sent);
            if (w <= 0) { ok = false; break; }
            sent += (size_t)w;
        }
    }
    if (fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    free(kept);
    if (!ok || rename(tmp_path, idx_path) != 0) {
        unlink(tmp_path);
        return 0;
    }
    music_mmap_clear();
    return removed;
}

static void patch_index_entry(const char *cache_dir, const char *old_id, const korra_track_t *updated) {
    music_mmap_clear();
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/music.idx", cache_dir);
    FILE *f = fopen(path, "r+b");
    if (!f) return;
    music_idx_hdr_t hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 || hdr.magic != MUSIC_IDX_MAGIC) { fclose(f); return; }
    korra_track_t t;
    long pos = (long)sizeof(hdr);
    while (fread(&t, sizeof(t), 1, f) == 1) {
        if (strcmp(t.id, old_id) == 0) {
            if (fseek(f, pos, SEEK_SET) == 0) {
                (void)fwrite(updated, sizeof(*updated), 1, f);
                fflush(f);
            }
            break;
        }
        pos += (long)sizeof(t);
    }
    fclose(f);
}

/* ---- Atomic Native Tag Writers (MP3 ID3v2.4 UTF-8 & FLAC Vorbis Comments) ---- */

static bool copy_fd_range(int src_fd, int dst_fd) {
    uint8_t *io = malloc(65536);
    if (!io) return false;
    bool ok = true;
    ssize_t n;
    while ((n = read(src_fd, io, 65536)) > 0) {
        size_t w = 0;
        while (w < (size_t)n) {
            ssize_t wn = write(dst_fd, io + w, (size_t)n - w);
            if (wn <= 0) { ok = false; break; }
            w += (size_t)wn;
        }
        if (!ok) break;
    }
    free(io);
    return ok && n == 0;
}

static void id3_append_text_frame(uint8_t **buf, size_t *len, size_t *cap, const char fid[4], const char *val) {
    if (!val || !val[0]) return;
    size_t vlen = strlen(val);
    size_t fsz = 1 + vlen; /* 0x03 (UTF-8) + text */
    size_t need = 10 + fsz;
    if (*len + need > *cap) {
        size_t nc = (*cap ? *cap * 2 : 4096);
        while (nc < *len + need) nc *= 2;
        uint8_t *nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb; *cap = nc;
    }
    uint8_t *p = *buf + *len;
    memcpy(p, fid, 4);
    put_synchsafe32(p + 4, (uint32_t)fsz);
    p[8] = 0; p[9] = 0;
    p[10] = 3; /* UTF-8 */
    memcpy(p + 11, val, vlen);
    *len += need;
}

static void id3_append_apic_frame(uint8_t **buf, size_t *len, size_t *cap,
                                  const uint8_t *img, size_t img_len, const char *mime) {
    if (!img || img_len == 0) return;
    const char *m = (mime && mime[0]) ? mime : ((img[0] == 0x89) ? "image/png" : "image/jpeg");
    size_t mlen = strlen(m);
    size_t fsz = 1 + mlen + 1 + 1 + 1 + img_len; /* enc + mime\0 + type(3) + desc\0 + data */
    size_t need = 10 + fsz;
    if (*len + need > *cap) {
        size_t nc = (*cap ? *cap * 2 : 8192);
        while (nc < *len + need) nc *= 2;
        uint8_t *nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb; *cap = nc;
    }
    uint8_t *p = *buf + *len;
    memcpy(p, "APIC", 4);
    put_synchsafe32(p + 4, (uint32_t)fsz);
    p[8] = 0; p[9] = 0;
    size_t k = 10;
    p[k++] = 0; /* ISO-8859-1 for ASCII mime/desc */
    memcpy(p + k, m, mlen); k += mlen;
    p[k++] = 0;
    p[k++] = 3; /* Front Cover */
    p[k++] = 0; /* empty description */
    memcpy(p + k, img, img_len);
    *len += need;
}

static bool write_mp3_tags(const char *full_path, const korra_track_t *t,
                           const uint8_t *new_cov, size_t new_cov_len, const char *new_cov_mime,
                           char *err, size_t esz) {
    struct stat st;
    if (stat(full_path, &st) != 0) { snprintf(err, esz, "stat_failed"); return false; }
    int sfd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (sfd < 0) { snprintf(err, esz, "open_failed"); return false; }

    /* Locate old ID3v2 size and extract existing APIC if no replacement cover given */
    uint8_t hdr[10];
    off_t audio_off = 0;
    uint8_t *kept_apic = NULL;
    size_t kept_apic_len = 0;
    char kept_mime[32] = "image/jpeg";

    if (read(sfd, hdr, 10) == 10 && memcmp(hdr, "ID3", 3) == 0) {
        uint8_t ver = hdr[3];
        uint32_t tag_sz = synchsafe32(hdr + 6);
        audio_off = 10 + (off_t)tag_sz;
        if (!new_cov && tag_sz > 16 && tag_sz <= 4 * 1024 * 1024) {
            uint8_t *old = malloc(tag_sz);
            if (old) {
                if (read(sfd, old, tag_sz) == (ssize_t)tag_sz) {
                    size_t pos = 0;
                    if ((hdr[5] & 0x40) && tag_sz >= 4) {
                        uint32_t eh = 0;
                        if (ver == 4) {
                            eh = synchsafe32(old);
                        } else {
                            uint32_t raw_eh = be32(old);
                            eh = (raw_eh <= tag_sz - 4) ? (raw_eh + 4) : tag_sz;
                        }
                        if (eh < tag_sz) pos += eh;
                    }
                    size_t fhdr = (ver == 2) ? 6 : 10;
                    while (tag_sz - pos >= fhdr) {
                        if (old[pos] == 0) break;
                        char fid[5] = {0};
                        uint32_t fsz = 0;
                        if (ver == 2) { memcpy(fid, old + pos, 3); fsz = be24(old + pos + 3); }
                        else { memcpy(fid, old + pos, 4); fsz = (ver == 4) ? synchsafe32(old + pos + 4) : be32(old + pos + 4); }
                        pos += fhdr;
                        if (fsz == 0 || fsz > tag_sz - pos) break;
                        if (strcmp(fid, "APIC") == 0 && fsz > 16) {
                            const uint8_t *fp = old + pos;
                            uint8_t enc = fp[0];
                            size_t k = 1, mstart = 1;
                            while (k < fsz && fp[k] != 0) k++;
                            if (k > mstart && k - mstart < sizeof(kept_mime)) {
                                memcpy(kept_mime, fp + mstart, k - mstart);
                                kept_mime[k - mstart] = '\0';
                            }
                            k++;
                            if (k < fsz) k++; /* pic type */
                            if (enc == 1 || enc == 2) { while (k + 1 < fsz && !(fp[k] == 0 && fp[k+1] == 0)) k += 2; k += 2; }
                            else { while (k < fsz && fp[k] != 0) k++; k++; }
                            if (k < fsz && fsz - k <= MAX_COVER_BYTES) {
                                kept_apic = malloc(fsz - k);
                                if (kept_apic) { memcpy(kept_apic, fp + k, fsz - k); kept_apic_len = fsz - k; }
                            }
                            break;
                        }
                        pos += fsz;
                    }
                }
                free(old);
            }
        }
    }

    uint8_t *frames = NULL;
    size_t flen = 0, fcap = 0;
    id3_append_text_frame(&frames, &flen, &fcap, "TIT2", t->title);
    id3_append_text_frame(&frames, &flen, &fcap, "TPE1", t->artist);
    id3_append_text_frame(&frames, &flen, &fcap, "TPE2", t->album_artist);
    id3_append_text_frame(&frames, &flen, &fcap, "TALB", t->album);
    id3_append_text_frame(&frames, &flen, &fcap, "TDRC", t->year);
    id3_append_text_frame(&frames, &flen, &fcap, "TCON", t->genre);
    if (t->mood[0]) id3_append_text_frame(&frames, &flen, &fcap, "TMOO", t->mood);
    if (t->bpm > 0) { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->bpm); id3_append_text_frame(&frames, &flen, &fcap, "TBPM", nb); }
    if (t->track_no > 0) { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->track_no); id3_append_text_frame(&frames, &flen, &fcap, "TRCK", nb); }
    if (t->disc_no > 0)  { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->disc_no);  id3_append_text_frame(&frames, &flen, &fcap, "TPOS", nb); }

    if (new_cov && new_cov_len > 0) id3_append_apic_frame(&frames, &flen, &fcap, new_cov, new_cov_len, new_cov_mime);
    else if (kept_apic && kept_apic_len > 0) id3_append_apic_frame(&frames, &flen, &fcap, kept_apic, kept_apic_len, kept_mime);
    free(kept_apic);

    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.3900s.korratag.%d", full_path, (int)getpid());
    int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, st.st_mode & 0777);
    if (dfd < 0) { free(frames); close(sfd); snprintf(err, esz, "tmp_open_failed"); return false; }

    uint8_t nhdr[10] = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0 };
    put_synchsafe32(nhdr + 6, (uint32_t)flen);
    bool ok = (write(dfd, nhdr, 10) == 10);
    if (ok && flen > 0) {
        size_t w = 0;
        while (w < flen) {
            ssize_t wn = write(dfd, frames + w, flen - w);
            if (wn <= 0) { ok = false; break; }
            w += (size_t)wn;
        }
    }
    free(frames);

    if (ok) ok = (lseek(sfd, audio_off, SEEK_SET) == audio_off) && copy_fd_range(sfd, dfd);
    if (ok) {
        if (fchown(dfd, st.st_uid, st.st_gid) != 0) { /* best effort */ }
        if (fchmod(dfd, st.st_mode & 0777) != 0) { /* best effort */ }
    }
    (void)fsync(dfd);
    close(dfd);
    close(sfd);
    if (!ok || rename(tmp, full_path) != 0) {
        unlink(tmp);
        snprintf(err, esz, "write_failed");
        return false;
    }
    return true;
}

static void vc_add(uint8_t **buf, size_t *len, size_t *cap, uint32_t *cnt, const char *k, const char *v) {
    if (!v || !v[0]) return;
    size_t kl = strlen(k), vl = strlen(v);
    size_t sl = kl + 1 + vl;
    if (*len + 4 + sl > *cap) {
        size_t nc = (*cap ? *cap * 2 : 1024);
        while (nc < *len + 4 + sl) nc *= 2;
        uint8_t *nb = realloc(*buf, nc);
        if (!nb) return;
        *buf = nb; *cap = nc;
    }
    put_le32(*buf + *len, (uint32_t)sl); *len += 4;
    memcpy(*buf + *len, k, kl); *len += kl;
    (*buf)[(*len)++] = '=';
    memcpy(*buf + *len, v, vl); *len += vl;
    (*cnt)++;
}

static bool write_flac_tags(const char *full_path, const korra_track_t *t,
                            const uint8_t *new_cov, size_t new_cov_len, const char *new_cov_mime,
                            char *err, size_t esz) {
    struct stat st;
    if (stat(full_path, &st) != 0) { snprintf(err, esz, "stat_failed"); return false; }
    int sfd = open(full_path, O_RDONLY | O_NOFOLLOW);
    if (sfd < 0) { snprintf(err, esz, "open_failed"); return false; }
    uint8_t magic[4];
    if (read(sfd, magic, 4) != 4 || memcmp(magic, "fLaC", 4) != 0) {
        close(sfd); snprintf(err, esz, "not_flac"); return false;
    }

    /* Collect all preserved non-comment metadata blocks */
    typedef struct { uint8_t type; uint8_t *data; uint32_t len; } fblk_t;
    fblk_t kept[32];
    int nkept = 0;
    for (int i = 0; i < 64; i++) {
        uint8_t bh[4];
        if (read(sfd, bh, 4) != 4) { close(sfd); snprintf(err, esz, "bad_flac_hdr"); return false; }
        bool is_last = (bh[0] & 0x80) != 0;
        uint8_t btype = bh[0] & 0x7F;
        uint32_t blen = be24(bh + 1);
        bool keep = (btype != 4 && btype != 1 && !(btype == 6 && new_cov && new_cov_len > 0));
        if (keep && nkept < 32 && blen <= 4 * 1024 * 1024) {
            uint8_t *bd = malloc(blen ? blen : 1);
            if (!bd || (blen > 0 && read(sfd, bd, blen) != (ssize_t)blen)) {
                free(bd);
                for (int k = 0; k < nkept; k++) free(kept[k].data);
                close(sfd); snprintf(err, esz, "read_flac_failed"); return false;
            }
            kept[nkept].type = btype; kept[nkept].data = bd; kept[nkept].len = blen;
            nkept++;
        } else {
            lseek(sfd, (off_t)blen, SEEK_CUR);
        }
        if (is_last) break;
    }

    /* Build fresh VORBIS_COMMENT block */
    const char *vendor = "KorraOS-Music/1.0";
    uint32_t vlen = (uint32_t)strlen(vendor);
    uint8_t *vc = malloc(1024);
    size_t vclen = 0, vccap = 1024;
    if (!vc) { for (int k = 0; k < nkept; k++) free(kept[k].data); close(sfd); snprintf(err, esz, "oom"); return false; }
    put_le32(vc, vlen); memcpy(vc + 4, vendor, vlen);
    size_t cnt_off = 4 + vlen;
    put_le32(vc + cnt_off, 0);
    vclen = cnt_off + 4;
    uint32_t vcnt = 0;
    vc_add(&vc, &vclen, &vccap, &vcnt, "TITLE", t->title);
    vc_add(&vc, &vclen, &vccap, &vcnt, "ARTIST", t->artist);
    vc_add(&vc, &vclen, &vccap, &vcnt, "ALBUMARTIST", t->album_artist);
    vc_add(&vc, &vclen, &vccap, &vcnt, "ALBUM", t->album);
    vc_add(&vc, &vclen, &vccap, &vcnt, "DATE", t->year);
    vc_add(&vc, &vclen, &vccap, &vcnt, "GENRE", t->genre);
    if (t->mood[0]) vc_add(&vc, &vclen, &vccap, &vcnt, "MOOD", t->mood);
    if (t->bpm > 0) { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->bpm); vc_add(&vc, &vclen, &vccap, &vcnt, "BPM", nb); }
    if (t->track_no > 0) { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->track_no); vc_add(&vc, &vclen, &vccap, &vcnt, "TRACKNUMBER", nb); }
    if (t->disc_no > 0)  { char nb[16]; snprintf(nb, sizeof(nb), "%u", t->disc_no);  vc_add(&vc, &vclen, &vccap, &vcnt, "DISCNUMBER", nb); }
    put_le32(vc + cnt_off, vcnt);

    /* Optional new PICTURE block */
    uint8_t *pic = NULL;
    size_t pic_len = 0;
    if (new_cov && new_cov_len > 0) {
        const char *m = (new_cov_mime && new_cov_mime[0]) ? new_cov_mime : ((new_cov[0] == 0x89) ? "image/png" : "image/jpeg");
        uint32_t ml = (uint32_t)strlen(m);
        pic_len = 4 + 4 + ml + 4 + 16 + 4 + new_cov_len;
        pic = calloc(1, pic_len);
        if (pic) {
            size_t p = 0;
            put_be32(pic + p, 3); p += 4; /* Front cover */
            put_be32(pic + p, ml); p += 4;
            memcpy(pic + p, m, ml); p += ml;
            put_be32(pic + p, 0); p += 4; /* desc len */
            p += 16; /* w,h,d,c */
            put_be32(pic + p, (uint32_t)new_cov_len); p += 4;
            memcpy(pic + p, new_cov, new_cov_len);
        }
    }

    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.3900s.korratag.%d", full_path, (int)getpid());
    int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, st.st_mode & 0777);
    if (dfd < 0) {
        free(vc); free(pic);
        for (int k = 0; k < nkept; k++) free(kept[k].data);
        close(sfd); snprintf(err, esz, "tmp_open_failed"); return false;
    }

    bool ok = (write(dfd, "fLaC", 4) == 4);
    for (int k = 0; k < nkept && ok; k++) {
        uint8_t bh[4] = { kept[k].type, (uint8_t)(kept[k].len >> 16), (uint8_t)(kept[k].len >> 8), (uint8_t)kept[k].len };
        ok = (write(dfd, bh, 4) == 4) && (kept[k].len == 0 || write(dfd, kept[k].data, kept[k].len) == (ssize_t)kept[k].len);
    }
    if (ok) {
        uint8_t bh[4] = { (uint8_t)(4 | (pic ? 0 : 0x80)), (uint8_t)(vclen >> 16), (uint8_t)(vclen >> 8), (uint8_t)vclen };
        ok = (write(dfd, bh, 4) == 4) && (write(dfd, vc, vclen) == (ssize_t)vclen);
    }
    if (ok && pic) {
        uint8_t bh[4] = { (uint8_t)(6 | 0x80), (uint8_t)(pic_len >> 16), (uint8_t)(pic_len >> 8), (uint8_t)pic_len };
        ok = (write(dfd, bh, 4) == 4);
        size_t w = 0;
        while (ok && w < pic_len) {
            ssize_t wn = write(dfd, pic + w, pic_len - w);
            if (wn <= 0) { ok = false; break; }
            w += (size_t)wn;
        }
    }
    if (ok) ok = copy_fd_range(sfd, dfd);

    free(vc); free(pic);
    for (int k = 0; k < nkept; k++) free(kept[k].data);
    if (ok) {
        if (fchown(dfd, st.st_uid, st.st_gid) != 0) { /* best effort */ }
        if (fchmod(dfd, st.st_mode & 0777) != 0) { /* best effort */ }
    }
    (void)fsync(dfd);
    close(dfd);
    close(sfd);
    if (!ok || rename(tmp, full_path) != 0) {
        unlink(tmp);
        snprintf(err, esz, "write_failed");
        return false;
    }
    return true;
}

bool korra_music_write_tags(const char *root0, const char *root1, const char *cache_dir,
                            const char *track_id, const korra_tag_edit_t *edit,
                            const uint8_t *cover_data, size_t cover_len, const char *cover_mime,
                            char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    korra_track_t t;
    if (!korra_music_get_by_id(cache_dir, track_id, &t)) {
        snprintf(err_out, esz, "track_not_found");
        return false;
    }
    const char *root = (t.root_idx == 1) ? root1 : root0;
    if (!root || !root[0]) { snprintf(err_out, esz, "root_missing"); return false; }

    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", root, t.rel_path);

    if (edit->set_title)        snprintf(t.title, sizeof(t.title), "%s", edit->title);
    if (edit->set_artist)       snprintf(t.artist, sizeof(t.artist), "%s", edit->artist);
    if (edit->set_album_artist) snprintf(t.album_artist, sizeof(t.album_artist), "%s", edit->album_artist);
    if (edit->set_album)        snprintf(t.album, sizeof(t.album), "%s", edit->album);
    if (edit->set_genre)        snprintf(t.genre, sizeof(t.genre), "%s", edit->genre);
    if (edit->set_year)         extract_year(edit->year, t.year);
    if (edit->track_no >= 0)    t.track_no = (uint16_t)edit->track_no;
    if (edit->disc_no >= 0)     t.disc_no  = (uint16_t)edit->disc_no;

    bool ok = false;
    if (strcmp(t.fmt, "mp3") == 0)
        ok = write_mp3_tags(full, &t, cover_data, cover_len, cover_mime, err_out, esz);
    else if (strcmp(t.fmt, "flac") == 0)
        ok = write_flac_tags(full, &t, cover_data, cover_len, cover_mime, err_out, esz);
    else {
        snprintf(err_out, esz, "tag_write_unsupported_for_%s", t.fmt);
        return false;
    }
    if (!ok) return false;

    if (cover_data && cover_len > 0) {
        /* Overwrite cached cover art for this folder so UI updates immediately */
        char cpath[PATH_MAX];
        snprintf(cpath, sizeof(cpath), "%s/covers/%s.jpg", cache_dir, t.folder_id); unlink(cpath);
        snprintf(cpath, sizeof(cpath), "%s/covers/%s.png", cache_dir, t.folder_id); unlink(cpath);
        save_cover_file(cache_dir, t.folder_id, cover_data, cover_len, t.cover_id, t.cover_ext);
    }
    struct stat st;
    if (stat(full, &st) == 0) { t.size = (uint64_t)st.st_size; t.mtime = (int64_t)st.st_mtime; }
    patch_index_entry(cache_dir, track_id, &t);
    return true;
}

/* ---- Tag-Based File & Folder Renamer ---- */

static void sanitize_fs_segment(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const char *p = in; p && *p && w + 1 < osz; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7F || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            if (w > 0 && out[w - 1] != ' ') out[w++] = ' ';
        } else {
            out[w++] = (char)c;
        }
    }
    out[w] = '\0';
    trim_inplace(out);
    while (out[0] == '.') memmove(out, out + 1, strlen(out));
    trim_inplace(out);
    /* Collapse empty leading/trailing " - " artifacts when e.g. {year} is blank */
    while (out[0] == '-' && out[1] == ' ') {
        size_t sl = strlen(out);
        memmove(out, out + 2, sl - 1);
        trim_inplace(out);
    }
    size_t n = strlen(out);
    while (n >= 2 && strcmp(out + n - 2, " -") == 0) { out[n - 2] = '\0'; trim_inplace(out); n = strlen(out); }
}

static void expand_template(const korra_track_t *t, const char *tpl, bool allow_slash, char *out, size_t osz) {
    char raw[512];
    size_t w = 0;
    const char *aa = t->album_artist[0] ? t->album_artist : (t->artist[0] ? t->artist : "Unknown Artist");
    const char *ar = t->artist[0] ? t->artist : aa;
    const char *al = t->album[0] ? t->album : "Unknown Album";
    const char *ti = t->title[0] ? t->title : "Untitled";
    const char *ge = t->genre[0] ? t->genre : "Music";

    for (const char *p = tpl; p && *p && w + 1 < sizeof(raw); ) {
        if (*p == '{') {
            const char *end = strchr(p, '}');
            if (end) {
                char key[32];
                size_t kl = (size_t)(end - p - 1);
                if (kl < sizeof(key)) {
                    memcpy(key, p + 1, kl); key[kl] = '\0';
                    char val[192] = "";
                    if (strcmp(key, "artist") == 0)            snprintf(val, sizeof(val), "%s", ar);
                    else if (strcmp(key, "album_artist") == 0) snprintf(val, sizeof(val), "%s", aa);
                    else if (strcmp(key, "album") == 0)        snprintf(val, sizeof(val), "%s", al);
                    else if (strcmp(key, "title") == 0)        snprintf(val, sizeof(val), "%s", ti);
                    else if (strcmp(key, "year") == 0)         snprintf(val, sizeof(val), "%s", t->year);
                    else if (strcmp(key, "genre") == 0)        snprintf(val, sizeof(val), "%s", ge);
                    else if (strcmp(key, "track:02d") == 0) {
                        if (t->track_no > 0) snprintf(val, sizeof(val), "%02u", t->track_no);
                    } else if (strcmp(key, "track") == 0) {
                        if (t->track_no > 0) snprintf(val, sizeof(val), "%u", t->track_no);
                    } else if (strcmp(key, "disc") == 0) {
                        if (t->disc_no > 0) snprintf(val, sizeof(val), "%u", t->disc_no);
                    }
                    char sval[192];
                    sanitize_fs_segment(val, sval, sizeof(sval));
                    size_t vl = strlen(sval);
                    if (w + vl >= sizeof(raw)) vl = sizeof(raw) - 1 - w;
                    memcpy(raw + w, sval, vl);
                    w += vl;
                    p = end + 1;
                    continue;
                }
            }
        }
        raw[w++] = *p++;
    }
    raw[w] = '\0';

    if (!allow_slash) {
        sanitize_fs_segment(raw, out, osz);
        return;
    }
    out[0] = '\0';
    size_t ow = 0;
    char *save = NULL;
    for (char *seg = strtok_r(raw, "/\\", &save); seg; seg = strtok_r(NULL, "/\\", &save)) {
        char clean[192];
        sanitize_fs_segment(seg, clean, sizeof(clean));
        if (!clean[0] || strcmp(clean, ".") == 0 || strcmp(clean, "..") == 0) continue;
        size_t cl = strlen(clean);
        if (ow + cl + 2 >= osz) break;
        if (ow > 0) out[ow++] = '/';
        memcpy(out + ow, clean, cl);
        ow += cl;
        out[ow] = '\0';
    }
}

void korra_music_format_relpath(const korra_track_t *t, const char *dir_fmt, const char *file_fmt,
                                char *out_rel, size_t osz) {
    char dir[340] = "", fn[180] = "";
    if (dir_fmt && dir_fmt[0]) expand_template(t, dir_fmt, true, dir, sizeof(dir));
    expand_template(t, (file_fmt && file_fmt[0]) ? file_fmt : "{track:02d} - {title}", false, fn, sizeof(fn));
    if (!fn[0]) snprintf(fn, sizeof(fn), "track");
    if (dir[0]) snprintf(out_rel, osz, "%.330s/%.160s.%.6s", dir, fn, t->fmt[0] ? t->fmt : "mp3");
    else snprintf(out_rel, osz, "%.160s.%.6s", fn, t->fmt[0] ? t->fmt : "mp3");
}

static void prune_empty_parents(const char *dir_path, const char *stop_root) {
    char cur[PATH_MAX];
    snprintf(cur, sizeof(cur), "%s", dir_path);
    size_t rlen = strlen(stop_root);
    while (rlen > 1 && stop_root[rlen - 1] == '/') rlen--;
    for (int i = 0; i < 8; i++) {
        if (strlen(cur) <= rlen || strncmp(cur, stop_root, rlen) != 0) break;
        if (rmdir(cur) != 0) break;
        char *sl = strrchr(cur, '/');
        if (!sl || sl == cur) break;
        *sl = '\0';
    }
}

bool korra_music_rename_track(const char *root0, const char *root1, const char *cache_dir,
                              const char *track_id, const char *dir_fmt, const char *file_fmt,
                              bool preview_only,
                              char *old_rel_out, size_t osz, char *new_rel_out, size_t nsz,
                              char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    korra_track_t t;
    if (!korra_music_get_by_id(cache_dir, track_id, &t)) {
        snprintf(err_out, esz, "track_not_found");
        return false;
    }
    const char *src_root = (t.root_idx == 1) ? root1 : root0;
    uint8_t dst_root_idx = t.root_idx;
    const char *dst_root = src_root;
    if (!src_root || !dst_root) { snprintf(err_out, esz, "root_missing"); return false; }

    char new_rel[512];
    korra_music_format_relpath(&t, dir_fmt, file_fmt, new_rel, sizeof(new_rel));
    if (old_rel_out && osz) snprintf(old_rel_out, osz, "%s", t.rel_path);
    if (new_rel_out && nsz) snprintf(new_rel_out, nsz, "%s", new_rel);

    if (preview_only) return true;
    if (dst_root_idx == t.root_idx && strcmp(t.rel_path, new_rel) == 0) return true;

    char src_full[PATH_MAX], dst_full[PATH_MAX], dst_dir[PATH_MAX], src_dir[PATH_MAX];
    snprintf(src_full, sizeof(src_full), "%s/%s", src_root, t.rel_path);
    snprintf(dst_full, sizeof(dst_full), "%s/%s", dst_root, new_rel);

    /* Avoid overwriting a different existing track */
    struct stat st;
    if (stat(dst_full, &st) == 0) {
        snprintf(err_out, esz, "target_exists");
        return false;
    }
    snprintf(dst_dir, sizeof(dst_dir), "%s", dst_full);
    char *sl = strrchr(dst_dir, '/');
    if (sl && sl > dst_dir) { *sl = '\0'; mkdir_p_shared(dst_root, dst_dir); }

    if (rename(src_full, dst_full) != 0) {
        /* Cross-device fallback */
        int sfd = open(src_full, O_RDONLY | O_NOFOLLOW);
        int dfd = open(dst_full, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
        if (sfd < 0 || dfd < 0) {
            if (sfd >= 0) close(sfd);
            if (dfd >= 0) { close(dfd); unlink(dst_full); }
            snprintf(err_out, esz, "move_failed");
            return false;
        }
        bool cok = copy_fd_range(sfd, dfd);
        (void)fsync(dfd);
        close(sfd); close(dfd);
        if (!cok) { unlink(dst_full); snprintf(err_out, esz, "copy_failed"); return false; }
        unlink(src_full);
    }
    gid_t sgid = 0;
    if (music_dir_shared_gid(dst_root, &sgid, NULL)) {
        int dfd = open(dst_full, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd >= 0) {
            struct stat fst;
            if (fstat(dfd, &fst) == 0 && S_ISREG(fst.st_mode)) {
                if (fst.st_gid != sgid && fchown(dfd, (uid_t)-1, sgid) != 0) { /* best effort */ }
                mode_t want = (fst.st_mode & 07777) | 0060;
                if ((fst.st_mode & 07777) != want && fchmod(dfd, want) != 0) { /* best effort */ }
            }
            close(dfd);
        }
    }

    snprintf(src_dir, sizeof(src_dir), "%s", src_full);
    sl = strrchr(src_dir, '/');
    if (sl && sl > src_dir) { *sl = '\0'; prune_empty_parents(src_dir, src_root); }

    /* Patch index entry with new id, root_idx, rel_path, folder, folder_id */
    char old_id[17];
    snprintf(old_id, sizeof(old_id), "%s", t.id);
    t.root_idx = dst_root_idx;
    snprintf(t.rel_path, sizeof(t.rel_path), "%s", new_rel);
    char *fsl = strrchr(new_rel, '/');
    if (fsl) { *fsl = '\0'; snprintf(t.folder, sizeof(t.folder), "%.383s", new_rel); }
    else t.folder[0] = '\0';
    make_hash_id(t.root_idx, t.rel_path, t.id);
    make_hash_id(t.root_idx, t.folder, t.folder_id);
    patch_index_entry(cache_dir, old_id, &t);
    return true;
}

/* ---- Lightweight Native GnuTLS HTTP/HTTPS Client for Metadata Lookup ---- */

static void url_encode_s(const char *in, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; p && *p && w + 4 < osz; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') out[w++] = (char)*p;
        else { out[w++] = '%'; out[w++] = hex[*p >> 4]; out[w++] = hex[*p & 0xF]; }
    }
    if (osz) out[w] = '\0';
}

static char g_music_allowed_test_base[256] = "";

void korra_music_set_test_api_base(const char *base) {
    if (!base || !base[0]) { g_music_allowed_test_base[0] = '\0'; return; }
    snprintf(g_music_allowed_test_base, sizeof(g_music_allowed_test_base), "%.255s", base);
    size_t l = strlen(g_music_allowed_test_base);
    while (l > 0 && g_music_allowed_test_base[l - 1] == '/') g_music_allowed_test_base[--l] = '\0';
}

static bool music_url_has_bad_chars(const char *url) {
    if (!url || !url[0]) return true;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p < 0x21 || *p >= 0x7f) return true;
    }
    return false;
}

static bool music_ipv4_is_private(uint32_t h) {
    return (h >> 24) == 0 ||                 /* 0.0.0.0/8 */
           (h >> 24) == 10 ||                /* 10.0.0.0/8 */
           (h >> 22) == (100u << 2 | 1u) ||  /* 100.64.0.0/10 (CGNAT / Tailscale) */
           (h >> 24) == 127 ||               /* 127.0.0.0/8 */
           (h >> 16) == 0xA9FEu ||           /* 169.254.0.0/16 (link-local / metadata) */
           (h >> 20) == 0xAC1u ||            /* 172.16.0.0/12 */
           (h >> 8)  == 0xC00000u ||         /* 192.0.0.0/24 */
           (h >> 8)  == 0xC00002u ||         /* 192.0.2.0/24 */
           (h >> 16) == 0xC0A8u ||           /* 192.168.0.0/16 */
           (h >> 17) == 0x6309u ||           /* 198.18.0.0/15 */
           (h >> 28) >= 14;                  /* 224.0.0.0/4 multicast + 240.0.0.0/4 reserved */
}

static bool music_sockaddr_is_private(const struct sockaddr *sa) {
    if (!sa) return true;
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
        return music_ipv4_is_private(ntohl(sin->sin_addr.s_addr));
    }
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
        const uint8_t *b = s6->sin6_addr.s6_addr;
        bool all_zero = true;
        for (int i = 0; i < 15; i++) if (b[i]) { all_zero = false; break; }
        if (all_zero && (b[15] == 0 || b[15] == 1)) return true; /* :: or ::1 */
        if ((b[0] & 0xFE) == 0xFC) return true;                  /* fc00::/7 ULA */
        if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return true;  /* fe80::/10 link-local */
        if (b[0] == 0xFF) return true;                           /* ff00::/8 multicast */
        /* IPv4-mapped IPv6 ::ffff:a.b.c.d */
        bool v4map = true;
        for (int i = 0; i < 10; i++) if (b[i]) { v4map = false; break; }
        if (v4map && b[10] == 0xFF && b[11] == 0xFF) {
            uint32_t v4 = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) |
                          ((uint32_t)b[14] << 8)  | (uint32_t)b[15];
            return music_ipv4_is_private(v4);
        }
        return false;
    }
    return true;
}

static bool music_ipv4_is_rfc1918(uint32_t h) {
    return (h >> 24) == 10 ||                /* 10.0.0.0/8 */
           (h >> 20) == 0xAC1u ||            /* 172.16.0.0/12 */
           (h >> 16) == 0xC0A8u;             /* 192.168.0.0/16 */
}

static bool music_sockaddr_is_blocked(const struct sockaddr *sa, bool allow_lan) {
    if (!allow_lan) return music_sockaddr_is_private(sa);
    if (!sa) return true;
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
        uint32_t h = ntohl(sin->sin_addr.s_addr);
        if (music_ipv4_is_rfc1918(h)) return false;
        return music_ipv4_is_private(h);
    }
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)sa;
        const uint8_t *b = s6->sin6_addr.s6_addr;
        bool v4map = true;
        for (int i = 0; i < 10; i++) if (b[i]) { v4map = false; break; }
        if (v4map && b[10] == 0xFF && b[11] == 0xFF) {
            uint32_t v4 = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) |
                          ((uint32_t)b[14] << 8)  | (uint32_t)b[15];
            if (music_ipv4_is_rfc1918(v4)) return false;
        }
        return music_sockaddr_is_private(sa);
    }
    return true;
}

static bool music_url_matches_test_base(const char *url) {
    if (!url) return false;
    if (g_music_allowed_test_base[0]) {
        size_t blen = strlen(g_music_allowed_test_base);
        if (strncmp(url, g_music_allowed_test_base, blen) == 0 &&
            (url[blen] == '/' || url[blen] == '\0'))
            return true;
    }
    const char *sb = getenv("KORRA_SUBS_API_BASE");
    if (sb && (strncmp(sb, "http://127.0.0.1:", 17) == 0 || strncmp(sb, "http://localhost:", 17) == 0)) {
        size_t slen = strlen(sb);
        if (strncmp(url, sb, slen) == 0 &&
            (url[slen] == '/' || url[slen] == '\0' || url[slen] == '?'))
            return true;
    }
    const char *ib = getenv("KORRA_IMDB_API_URL");
    if (ib && (strncmp(ib, "http://127.0.0.1:", 17) == 0 || strncmp(ib, "http://localhost:", 17) == 0)) {
        size_t ilen = strlen(ib);
        if (strncmp(url, ib, ilen) == 0 &&
            (url[ilen] == '/' || url[ilen] == '\0' || url[ilen] == '?'))
            return true;
    }
    const char *ab = getenv("KORRA_AI_API_URL");
    if (ab && (strncmp(ab, "http://127.0.0.1:", 17) == 0 || strncmp(ab, "http://localhost:", 17) == 0)) {
        size_t alen = strlen(ab);
        while (alen > 0 && ab[alen - 1] == '/') alen--;
        if (strncmp(url, ab, alen) == 0 &&
            (url[alen] == '/' || url[alen] == '\0' || url[alen] == '?'))
            return true;
    }
    return false;
}

static uint8_t *http_req_raw_timeout(const char *method, const char *url, const char *extra_hdr,
                                     const uint8_t *req_body, size_t req_body_len,
                                     size_t max_bytes, size_t *out_len, int *http_code_out,
                                     char *ctype_out, size_t csz, bool allow_err_body,
                                     bool (*url_validator)(const char *url),
                                     int timeout_sec, bool allow_lan,
                                     char *err, size_t esz) {
    if (timeout_sec <= 0) timeout_sec = 12;
    if (timeout_sec < 5) timeout_sec = 5;
    if (timeout_sec > 120) timeout_sec = 120;
    if (out_len) *out_len = 0;
    if (http_code_out) *http_code_out = 0;
    if (ctype_out && csz) ctype_out[0] = '\0';
    if (music_url_has_bad_chars(url)) { snprintf(err, esz, "bad_url"); return NULL; }
    bool is_get = (!method || strcmp(method, "GET") == 0);
    const char *meth = is_get ? "GET" : method;
    char cur[4096];
    snprintf(cur, sizeof(cur), "%.3900s", url);

#ifdef KORRA_TLS
    static bool s_tls_inited = false;
    static gnutls_certificate_credentials_t s_cred = NULL;
    if (!s_tls_inited) {
        (void)gnutls_global_init();
        s_tls_inited = true;
    }
    if (!s_cred) {
        if (gnutls_certificate_allocate_credentials(&s_cred) == GNUTLS_E_SUCCESS) {
            int n = 0;
            if (access("/etc/ssl/certs/ca-certificates.crt", R_OK) == 0)
                n = gnutls_certificate_set_x509_trust_file(s_cred, "/etc/ssl/certs/ca-certificates.crt", GNUTLS_X509_FMT_PEM);
            if (n <= 0) (void)gnutls_certificate_set_x509_system_trust(s_cred);
        }
    }
#endif

    for (int hop = 0; hop < 5; hop++) {
        if (music_url_has_bad_chars(cur)) { snprintf(err, esz, "bad_url"); return NULL; }
        if (url_validator && !url_validator(cur)) { snprintf(err, esz, "url_not_allowed"); return NULL; }
        bool is_test_origin = music_url_matches_test_base(cur);
        bool is_https = false;
        const char *p = cur;
        if (strncasecmp(p, "https://", 8) == 0) { is_https = true; p += 8; }
        else if (strncasecmp(p, "http://", 7) == 0) { p += 7; }
        else { snprintf(err, esz, "bad_url"); return NULL; }

        char host[256] = "", path[3584] = "/";
        uint16_t port = is_https ? 443 : 80;
        const char *sl = strchr(p, '/');
        const char *hp_end = sl ? sl : p + strlen(p);
        if (sl) snprintf(path, sizeof(path), "%.3500s", sl);
        const char *col = memchr(p, ':', (size_t)(hp_end - p));
        if (col) {
            size_t hl = (size_t)(col - p);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, p, hl); host[hl] = '\0';
            port = (uint16_t)atoi(col + 1);
        } else {
            size_t hl = (size_t)(hp_end - p);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, p, hl); host[hl] = '\0';
        }

        if (is_https && time(NULL) < 1735689600) {
            static time_t s_last_ts_mono = 0;
            struct timespec ts_m = {0, 0};
            (void)clock_gettime(CLOCK_MONOTONIC, &ts_m);
            if ((s_last_ts_mono == 0 || ts_m.tv_sec - s_last_ts_mono >= 300) &&
                access("/usr/sbin/korra-timesync", X_OK) == 0) {
                s_last_ts_mono = ts_m.tv_sec ? ts_m.tv_sec : 1;
                pid_t pid = fork();
                if (pid == 0) { execl("/usr/sbin/korra-timesync", "korra-timesync", (char *)NULL); _exit(127); }
                else if (pid > 0) (void)waitpid(pid, NULL, 0);
            }
        }

        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
        char ps[16]; snprintf(ps, sizeof(ps), "%u", port);
        if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) { snprintf(err, esz, "dns_failed"); return NULL; }
        int fd = -1;
        bool blocked_private = false;
        for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
            if (!is_test_origin && music_sockaddr_is_blocked(ai->ai_addr, allow_lan)) {
                blocked_private = true;
                continue;
            }
            fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
            if (fd < 0) continue;
            struct timeval ctv = { 10, 0 };
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &ctv, sizeof(ctv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &ctv, sizeof(ctv));
            if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
                struct timeval tv = { timeout_sec, 0 };
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                break;
            }
            close(fd); fd = -1;
        }
        freeaddrinfo(res);
        if (fd < 0) { snprintf(err, esz, "%s", blocked_private ? "ssrf_blocked" : "connect_failed"); return NULL; }

#ifdef KORRA_TLS
        gnutls_session_t tls = NULL;
        if (is_https) {
            if (!s_cred || gnutls_init(&tls, GNUTLS_CLIENT) != GNUTLS_E_SUCCESS) {
                close(fd); snprintf(err, esz, "tls_init_failed"); return NULL;
            }
            if (gnutls_priority_set_direct(tls, "NORMAL:+CHACHA20-POLY1305:%COMPAT", NULL) != GNUTLS_E_SUCCESS)
                gnutls_set_default_priority(tls);
            gnutls_credentials_set(tls, GNUTLS_CRD_CERTIFICATE, s_cred);
            gnutls_server_name_set(tls, GNUTLS_NAME_DNS, host, strlen(host));
            gnutls_session_set_verify_cert(tls, host, 0);
            gnutls_transport_set_int(tls, fd);
            gnutls_handshake_set_timeout(tls, 12000);
            gnutls_record_set_timeout(tls, (unsigned int)timeout_sec * 1000u);
            int rc;
            do { rc = gnutls_handshake(tls); } while (rc < 0 && gnutls_error_is_fatal(rc) == 0);
            if (rc < 0) {
                snprintf(err, esz, "tls_handshake: %.80s", gnutls_strerror(rc));
                gnutls_deinit(tls); close(fd); return NULL;
            }
        }
#else
        if (is_https) { close(fd); snprintf(err, esz, "tls_not_compiled"); return NULL; }
#endif

        char host_hdr[300];
        if ((is_https && port == 443) || (!is_https && port == 80)) snprintf(host_hdr, sizeof(host_hdr), "%s", host);
        else snprintf(host_hdr, sizeof(host_hdr), "%s:%u", host, port);

        char cl_hdr[64] = "";
        if (!is_get || req_body_len > 0)
            snprintf(cl_hdr, sizeof(cl_hdr), "Content-Length: %zu\r\n", req_body_len);

        bool has_ua = (extra_hdr && (strncasecmp(extra_hdr, "User-Agent:", 11) == 0 ||
                                     strcasestr(extra_hdr, "\r\nUser-Agent:") != NULL));
        char req[4608];
        int rlen = snprintf(req, sizeof(req),
            "%s %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "%s"
            "Accept: application/json, */*\r\n"
            "Accept-Encoding: identity\r\n"
            "Connection: close\r\n"
            "%s%s\r\n", meth, path, host_hdr,
            has_ua ? "" : "User-Agent: KorraOS-Music/1.0 (https://github.com/ruslan-k/wd-my-passport-wireless-ssd-korraos)\r\n",
            cl_hdr, extra_hdr ? extra_hdr : "");
        bool wok = (rlen > 0 && (size_t)rlen < sizeof(req));
        size_t sent = 0;
#ifdef KORRA_TLS
        time_t t0 = time(NULL);
#endif
        while (wok && sent < (size_t)rlen) {
            ssize_t w;
#ifdef KORRA_TLS
            if (is_https) {
                w = gnutls_record_send(tls, req + sent, (size_t)rlen - sent);
                if ((w == GNUTLS_E_INTERRUPTED || w == GNUTLS_E_AGAIN) && time(NULL) - t0 < timeout_sec) continue;
            } else
#endif
            {
                w = write(fd, req + sent, (size_t)rlen - sent);
                if (w < 0 && errno == EINTR) continue;
            }
            if (w <= 0) { wok = false; break; }
            sent += (size_t)w;
        }
        {
            volatile unsigned char *vp = (volatile unsigned char *)req;
            for (size_t zi = 0; zi < sizeof(req); zi++) vp[zi] = 0;
        }
        if (wok && req_body && req_body_len > 0) {
            size_t bsent = 0;
            while (bsent < req_body_len) {
                ssize_t w;
#ifdef KORRA_TLS
                if (is_https) {
                    w = gnutls_record_send(tls, req_body + bsent, req_body_len - bsent);
                    if ((w == GNUTLS_E_INTERRUPTED || w == GNUTLS_E_AGAIN) && time(NULL) - t0 < timeout_sec) continue;
                } else
#endif
                {
                    w = write(fd, req_body + bsent, req_body_len - bsent);
                    if (w < 0 && errno == EINTR) continue;
                }
                if (w <= 0) { wok = false; break; }
                bsent += (size_t)w;
            }
        }

        size_t cap = 16384, got = 0, hard = max_bytes + 16384;
        uint8_t *raw = wok ? malloc(cap) : NULL;
#ifdef KORRA_TLS
        int again_cnt = 0;
#endif
        while (raw) {
            if (got + 4096 > cap) {
                if (cap >= hard) break;
                size_t nc = cap * 2; if (nc > hard) nc = hard;
                uint8_t *nr = realloc(raw, nc); if (!nr) break;
                raw = nr; cap = nc;
            }
            ssize_t r;
#ifdef KORRA_TLS
            if (is_https) {
                r = gnutls_record_recv(tls, raw + got, cap - got - 1);
                if (r == GNUTLS_E_INTERRUPTED || r == GNUTLS_E_REHANDSHAKE) continue;
                if (r == GNUTLS_E_AGAIN && ++again_cnt < timeout_sec * 4 && time(NULL) - t0 < timeout_sec) continue;
            } else
#endif
            {
                r = read(fd, raw + got, cap - got - 1);
                if (r < 0 && errno == EINTR) continue;
            }
            if (r <= 0) break;
#ifdef KORRA_TLS
            again_cnt = 0;
#endif
            got += (size_t)r;
        }
#ifdef KORRA_TLS
        if (is_https) { (void)gnutls_bye(tls, GNUTLS_SHUT_WR); gnutls_deinit(tls); }
#endif
        close(fd);
        if (!raw) { snprintf(err, esz, "net_write_failed"); return NULL; }
        raw[got] = '\0';

        uint8_t *sep = memmem(raw, got, "\r\n\r\n", 4);
        if (!sep) { free(raw); snprintf(err, esz, "bad_http"); return NULL; }
        *sep = '\0';
        const char *rh = (const char *)raw;
        int code = 0; (void)sscanf(rh, "HTTP/%*d.%*d %d", &code);
        if (http_code_out) *http_code_out = code;

        if (is_get && (code == 301 || code == 302 || code == 303 || code == 307 || code == 308)) {
            const char *lp = strcasestr(rh, "\r\nLocation:");
            if (lp) {
                lp += 11; while (*lp == ' ' || *lp == '\t') lp++;
                const char *eol = strstr(lp, "\r\n");
                size_t ll = eol ? (size_t)(eol - lp) : strlen(lp);
                if (ll > 0 && ll < sizeof(cur) - 32) {
                    char loc[4096];
                    memcpy(loc, lp, ll); loc[ll] = '\0';
                    if (music_url_has_bad_chars(loc)) {
                        free(raw);
                        snprintf(err, esz, "bad_redirect");
                        return NULL;
                    }
                    if (strncmp(loc, "//", 2) == 0) {
                        snprintf(cur, sizeof(cur), "%s:%.3900s", is_https ? "https" : "http", loc);
                    } else if (loc[0] == '/') {
                        if ((is_https && port == 443) || (!is_https && port == 80))
                            snprintf(cur, sizeof(cur), "%s://%.255s%.3500s", is_https ? "https" : "http", host, loc);
                        else
                            snprintf(cur, sizeof(cur), "%s://%.255s:%u%.3500s", is_https ? "https" : "http", host, port, loc);
                    } else {
                        snprintf(cur, sizeof(cur), "%.3900s", loc);
                    }
                    extra_hdr = NULL; /* strip auth across redirects */
                    free(raw);
                    continue;
                }
            }
        }
        if (!allow_err_body && (code < 200 || code >= 300)) {
            snprintf(err, esz, "http_%d", code);
            free(raw);
            return NULL;
        }
        if (ctype_out && csz) {
            const char *cp = strcasestr(rh, "\r\nContent-Type:");
            if (cp) {
                cp += 15; while (*cp == ' ' || *cp == '\t') cp++;
                const char *eol = strstr(cp, "\r\n");
                size_t cl = eol ? (size_t)(eol - cp) : strlen(cp);
                if (cl >= csz) cl = csz - 1;
                memcpy(ctype_out, cp, cl); ctype_out[cl] = '\0';
            }
        }
        bool chunked = (strcasestr(rh, "Transfer-Encoding:") && strcasestr(rh, "chunked"));
        uint8_t *bp = sep + 4;
        size_t blen = got - (size_t)(bp - raw);
        uint8_t *out = malloc(blen + 1);
        if (!out) { free(raw); snprintf(err, esz, "oom"); return NULL; }
        if (chunked) {
            size_t pos = 0, w = 0;
            while (pos < blen) {
                uint8_t *eol = memmem(bp + pos, blen - pos, "\r\n", 2);
                if (!eol) break;
                char hb[24]; size_t hl = (size_t)(eol - (bp + pos));
                if (hl >= sizeof(hb)) hl = sizeof(hb) - 1;
                memcpy(hb, bp + pos, hl); hb[hl] = '\0';
                size_t csz2 = (size_t)strtoull(hb, NULL, 16);
                pos = (size_t)((eol - bp) + 2);
                if (csz2 == 0) break;
                if (pos + csz2 > blen) csz2 = blen - pos;
                memcpy(out + w, bp + pos, csz2); w += csz2; pos += csz2;
                if (pos + 2 <= blen && bp[pos] == '\r' && bp[pos+1] == '\n') pos += 2;
            }
            out[w] = '\0';
            if (out_len) *out_len = w;
        } else {
            memcpy(out, bp, blen);
            out[blen] = '\0';
            if (out_len) *out_len = blen;
        }
        free(raw);
        return out;
    }
    snprintf(err, esz, "too_many_redirects");
    return NULL;
}

static uint8_t *http_req_raw_ex(const char *method, const char *url, const char *extra_hdr,
                                const uint8_t *req_body, size_t req_body_len,
                                size_t max_bytes, size_t *out_len, int *http_code_out,
                                char *ctype_out, size_t csz, bool allow_err_body,
                                bool (*url_validator)(const char *url),
                                char *err, size_t esz) {
    return http_req_raw_timeout(method, url, extra_hdr, req_body, req_body_len,
                                max_bytes, out_len, http_code_out, ctype_out, csz,
                                allow_err_body, url_validator, 12, false, err, esz);
}

static uint8_t *http_req_raw(const char *method, const char *url, const char *extra_hdr,
                             const uint8_t *req_body, size_t req_body_len,
                             size_t max_bytes, size_t *out_len, int *http_code_out,
                             char *ctype_out, size_t csz, char *err, size_t esz) {
    return http_req_raw_ex(method, url, extra_hdr, req_body, req_body_len,
                           max_bytes, out_len, http_code_out, ctype_out, csz, false, NULL, err, esz);
}

static uint8_t *http_get_raw(const char *url, const char *extra_hdr, size_t max_bytes,
                             size_t *out_len, char *ctype_out, size_t csz, char *err, size_t esz) {
    return http_req_raw("GET", url, extra_hdr, NULL, 0, max_bytes, out_len, NULL, ctype_out, csz, err, esz);
}

uint8_t *korra_music_fetch_url_checked(const char *url, bool (*url_validator)(const char *url),
                                       size_t max_bytes, size_t *out_len, char *mime_out, size_t msz) {
    char err[64] = "";
    return http_req_raw_ex("GET", url, NULL, NULL, 0, max_bytes, out_len, NULL,
                           mime_out, msz, false, url_validator, err, sizeof(err));
}

uint8_t *korra_music_fetch_url(const char *url, size_t max_bytes, size_t *out_len, char *mime_out, size_t msz) {
    return korra_music_fetch_url_checked(url, NULL, max_bytes, out_len, mime_out, msz);
}

uint8_t *korra_http_req(const char *method, const char *url, const char *extra_hdr,
                        const uint8_t *req_body, size_t req_body_len,
                        size_t max_bytes, size_t *out_len, int *http_code_out,
                        char *ctype_out, size_t csz, bool allow_err_body,
                        bool (*url_validator)(const char *url),
                        char *err, size_t esz) {
    return http_req_raw_timeout(method, url, extra_hdr, req_body, req_body_len,
                                max_bytes, out_len, http_code_out, ctype_out, csz,
                                allow_err_body, url_validator, 12, false, err, esz);
}

uint8_t *korra_http_req_ex(const char *method, const char *url, const char *extra_hdr,
                           const uint8_t *req_body, size_t req_body_len,
                           size_t max_bytes, size_t *out_len, int *http_code_out,
                           char *ctype_out, size_t csz, bool allow_err_body,
                           bool (*url_validator)(const char *url),
                           int timeout_sec, bool allow_lan,
                           char *err, size_t esz) {
    return http_req_raw_timeout(method, url, extra_hdr, req_body, req_body_len,
                                max_bytes, out_len, http_code_out, ctype_out, csz,
                                allow_err_body, url_validator, timeout_sec, allow_lan, err, esz);
}

/* ---- Lightweight JSON Extraction for MusicBrainz / Discogs / iTunes ---- */

static bool j_str_in(const char *start, const char *end, const char *key, char *out, size_t osz) {
    out[0] = '\0';
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = start;
    while (p < end) {
        p = strstr(p, pat);
        if (!p || p >= end) return false;
        p += plen;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= end || *p != ':') continue;
        p++;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= end || *p != '"') return false;
        p++;
        size_t w = 0;
        while (p < end && *p && *p != '"' && w + 4 < osz) {
            if (*p == '\\' && p + 1 < end) {
                p++;
                if (*p == 'u' && p + 4 < end) {
                    char hx[5] = { p[1], p[2], p[3], p[4], 0 };
                    uint32_t cp = (uint32_t)strtoul(hx, NULL, 16);
                    w = utf8_append_cp(cp, out, w, osz);
                    p += 5;
                    continue;
                } else if (*p == 'n') out[w++] = ' ';
                else out[w++] = *p;
                p++;
            } else {
                out[w++] = *p++;
            }
        }
        out[w] = '\0';
        return true;
    }
    return false;
}

static bool j_int_in(const char *start, const char *end, const char *key, int *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = start;
    while (p < end) {
        p = strstr(p, pat);
        if (!p || p >= end) return false;
        p += plen;
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end || *p != ':') continue;
        p++;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '"')) p++;
        if (p >= end || (!isdigit((unsigned char)*p) && *p != '-')) return false;
        *out = atoi(p);
        return true;
    }
    return false;
}

static const char *find_matching_delim(const char *open, const char *limit, char open_ch, char close_ch) {
    if (!open || *open != open_ch) return NULL;
    int depth = 0;
    bool in_str = false, esc = false;
    for (const char *p = open; *p && (!limit || p < limit); p++) {
        if (in_str) {
            if (esc) esc = false;
            else if (*p == '\\') esc = true;
            else if (*p == '"') in_str = false;
        } else {
            if (*p == '"') in_str = true;
            else if (*p == open_ch) depth++;
            else if (*p == close_ch) {
                depth--;
                if (depth == 0) return p;
            }
        }
    }
    return NULL;
}

static const char *find_matching_brace(const char *open) {
    return find_matching_delim(open, NULL, '{', '}');
}

static const char *j_decode_str_at(const char *p, const char *end, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    if (!p || p >= end || *p != '"') return NULL;
    p++;
    size_t w = 0;
    while (p < end && *p && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            p++;
            if (*p == 'u' && p + 4 < end &&
                isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) &&
                isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                char hx[5] = { p[1], p[2], p[3], p[4], 0 };
                uint32_t cp = (uint32_t)strtoul(hx, NULL, 16);
                if (w + 4 < osz) w = utf8_append_cp(cp, out, w, osz);
                p += 5;
                continue;
            }
            if (w + 1 < osz) {
                if (*p == 'n') out[w++] = ' ';
                else if (*p == 't') out[w++] = ' ';
                else if (*p == 'r') { /* skip */ }
                else out[w++] = *p;
            }
            p++;
        } else {
            if (w + 1 < osz) out[w++] = *p;
            p++;
        }
    }
    if (osz) out[w] = '\0';
    return (p < end && *p == '"') ? p + 1 : p;
}

static const char *j_skip_val(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (p >= end) return end;
    if (*p == '"') {
        bool esc = false;
        for (p++; p < end; p++) {
            if (esc) esc = false;
            else if (*p == '\\') esc = true;
            else if (*p == '"') return p + 1;
        }
        return end;
    }
    if (*p == '{') {
        const char *ce = find_matching_delim(p, end, '{', '}');
        return ce ? ce + 1 : end;
    }
    if (*p == '[') {
        const char *ce = find_matching_delim(p, end, '[', ']');
        return ce ? ce + 1 : end;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

/* Locate a top-level (depth-1) key inside a JSON object [obj_start .. obj_end]. */
static const char *j_find_top_val(const char *obj_start, const char *obj_end, const char *key) {
    if (!obj_start || !obj_end || obj_start >= obj_end || *obj_start != '{') return NULL;
    size_t klen = strlen(key);
    const char *p = obj_start + 1;
    while (p < obj_end) {
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
        if (p >= obj_end || *p == '}') return NULL;
        if (*p != '"') return NULL;
        char kbuf[96];
        const char *after_k = j_decode_str_at(p, obj_end, kbuf, sizeof(kbuf));
        if (!after_k) return NULL;
        p = after_k;
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= obj_end || *p != ':') return NULL;
        p++;
        while (p < obj_end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p >= obj_end) return NULL;
        if (strlen(kbuf) == klen && strcmp(kbuf, key) == 0) return p;
        p = j_skip_val(p, obj_end);
    }
    return NULL;
}

static bool j_str_top_in(const char *obj_start, const char *obj_end, const char *key, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    const char *v = j_find_top_val(obj_start, obj_end, key);
    if (!v || *v != '"') return false;
    return j_decode_str_at(v, obj_end, out, osz) != NULL;
}

static bool j_int_top_in(const char *obj_start, const char *obj_end, const char *key, int *out) {
    const char *v = j_find_top_val(obj_start, obj_end, key);
    if (!v) return false;
    if (*v == '"') v++;
    if (v >= obj_end || (!isdigit((unsigned char)*v) && *v != '-')) return false;
    *out = atoi(v);
    return true;
}

static bool j_i64_top_in(const char *obj_start, const char *obj_end, const char *key, long long *out) {
    const char *v = j_find_top_val(obj_start, obj_end, key);
    if (!v) return false;
    if (*v == '"') v++;
    if (v >= obj_end || (!isdigit((unsigned char)*v) && *v != '-')) return false;
    *out = strtoll(v, NULL, 10);
    return true;
}

static bool j_double_top_in(const char *obj_start, const char *obj_end, const char *key, double *out) {
    const char *v = j_find_top_val(obj_start, obj_end, key);
    if (!v) return false;
    if (*v == '"') v++;
    if (v >= obj_end || (!isdigit((unsigned char)*v) && *v != '-')) return false;
    *out = strtod(v, NULL);
    return true;
}

static void clean_lookup_text(const char *in, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    if (!in) return;
    size_t w = 0;
    int paren = 0, brack = 0;
    bool prev_sp = true;
    for (const char *p = in; *p && w + 1 < osz; p++) {
        if (*p == '[') { brack++; continue; }
        if (*p == ']') { if (brack > 0) brack--; continue; }
        if (*p == '(') { paren++; continue; }
        if (*p == ')') { if (paren > 0) paren--; continue; }
        if (brack > 0 || paren > 0) continue;
        unsigned char c = (unsigned char)*p;
        if (c == '_' || c == '\t' || c == '\r' || c == '\n' || c == ' ') {
            if (!prev_sp) { out[w++] = ' '; prev_sp = true; }
        } else {
            out[w++] = *p;
            prev_sp = false;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    /* If stripping brackets emptied the string, fall back to simple underscore/space cleanup */
    if (!out[0] && in[0]) {
        w = 0; prev_sp = true;
        for (const char *p = in; *p && w + 1 < osz; p++) {
            char ch = (*p == '_' || *p == '[' || *p == ']' || *p == '(' || *p == ')') ? ' ' : *p;
            if (ch == ' ') { if (!prev_sp) { out[w++] = ' '; prev_sp = true; } }
            else { out[w++] = ch; prev_sp = false; }
        }
        while (w > 0 && out[w - 1] == ' ') w--;
        out[w] = '\0';
    }
}

static void lucene_escape(const char *in, char *out, size_t osz) {
    size_t w = 0;
    for (const char *p = in; p && *p && w + 2 < osz; p++) {
        if (*p == '"' || *p == '\\') out[w++] = '\\';
        out[w++] = *p;
    }
    if (osz) out[w] = '\0';
}

static bool ci_contains_tok(const char *hay, const char *tok) {
    if (!hay || !hay[0] || !tok || !tok[0]) return false;
    return strcasestr(hay, tok) != NULL;
}

typedef struct {
    korra_meta_match_t m;
    int score;
} scored_match_t;

static int score_candidate(const char *q_clean, const char *ar_q, const char *al_q, const char *ti_q,
                           bool album_mode, int expected_tracks, const korra_meta_match_t *m) {
    int score = 0;
    char combined[640];
    snprintf(combined, sizeof(combined), "%.127s %.159s %.191s", m->artist, m->album, m->title);

    /* Token coverage across artist + album + title */
    char qcopy[384];
    snprintf(qcopy, sizeof(qcopy), "%.383s", q_clean);
    char *save = NULL;
    int total_tok = 0, hit_tok = 0, hit_ar = 0, hit_main = 0;
    for (char *tok = strtok_r(qcopy, " \t-:/.,'\"&", &save); tok; tok = strtok_r(NULL, " \t-:/.,'\"&", &save)) {
        size_t tl = strlen(tok);
        if (tl < 2) continue;
        total_tok++;
        bool in_ar = ci_contains_tok(m->artist, tok);
        bool in_al = ci_contains_tok(m->album, tok);
        bool in_ti = ci_contains_tok(m->title, tok);
        if (in_ar || in_al || in_ti) {
            hit_tok++;
            score += 12;
            if (in_ar) hit_ar++;
            if (in_al || in_ti) hit_main++;
        } else {
            score -= 6;
        }
    }
    if (total_tok > 0 && hit_tok == total_tok) score += 45;
    if (hit_ar > 0 && hit_main > 0) score += 35; /* matched BOTH artist AND album/title! */

    /* Explicit structured field bonuses */
    if (ar_q && ar_q[0]) {
        if (strcasecmp(m->artist, ar_q) == 0) score += 60;
        else if (ci_contains_tok(m->artist, ar_q)) score += 30;
        else score -= 30;
    }
    if (al_q && al_q[0]) {
        if (strcasecmp(m->album, al_q) == 0) score += 60;
        else if (ci_contains_tok(m->album, al_q)) score += 30;
        else if (album_mode) score -= 20;
    }
    if (ti_q && ti_q[0] && !album_mode) {
        if (strcasecmp(m->title, ti_q) == 0) score += 60;
        else if (ci_contains_tok(m->title, ti_q)) score += 30;
    }
    if (album_mode && expected_tracks > 0 && m->track_count == expected_tracks) score += 10;
    if (m->cover_url[0]) score += 5;
    if (m->year[0]) score += 3;
    if (m->genre[0]) score += 2;
    (void)combined;
    return score;
}

static int cmp_scored_desc(const void *a, const void *b) {
    const scored_match_t *sa = (const scored_match_t *)a;
    const scored_match_t *sb = (const scored_match_t *)b;
    return sb->score - sa->score;
}

static bool match_is_dup(const scored_match_t *arr, size_t cnt, const korra_meta_match_t *m, bool album_mode) {
    for (size_t i = 0; i < cnt; i++) {
        if (strcasecmp(arr[i].m.artist, m->artist) == 0 &&
            strcasecmp(arr[i].m.album, m->album) == 0) {
            if (!album_mode) {
                if (strcasecmp(arr[i].m.title, m->title) == 0) return true;
                continue;
            }
            if (arr[i].m.track_count > 0 && m->track_count > 0 &&
                arr[i].m.track_count != m->track_count)
                continue;
            if (arr[i].m.year[0] && m->year[0] &&
                strcmp(arr[i].m.year, m->year) != 0)
                continue;
            return true;
        }
    }
    return false;
}

static uint8_t *http_get_mb_retry_cap(const char *url, size_t max_bytes, size_t *out_len, char *err, size_t esz) {
    for (int attempt = 0; attempt < 3; attempt++) {
        if (err && esz) err[0] = '\0';
        uint8_t *raw = http_get_raw(url, NULL, max_bytes, out_len, NULL, 0, err, esz);
        if (raw) return raw;
        if (strcmp(err, "http_503") != 0 || attempt == 2) break;
        struct timespec ts = { 1, 150000000L }; /* 1.15s MusicBrainz rate-limit backoff */
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static uint8_t *http_get_mb_retry(const char *url, size_t *out_len, char *err, size_t esz) {
    return http_get_mb_retry_cap(url, 512 * 1024, out_len, err, esz);
}

size_t korra_music_lookup(const char *source, const char *mode, const char *query,
                          const char *artist, const char *album, const char *title,
                          const char *discogs_token, const char *api_base_override,
                          int expected_tracks,
                          korra_meta_match_t *out, size_t max_out,
                          char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    if (!source || !max_out) return 0;

    bool album_mode = false;
    if (mode && strcasecmp(mode, "album") == 0) album_mode = true;
    else if (mode && strcasecmp(mode, "track") == 0) album_mode = false;
    else if ((!title || !title[0]) && album && album[0]) album_mode = true;

    char ar_clean[128] = "", al_clean[160] = "", ti_clean[192] = "";
    clean_lookup_text(artist, ar_clean, sizeof(ar_clean));
    clean_lookup_text(album, al_clean, sizeof(al_clean));
    clean_lookup_text(title, ti_clean, sizeof(ti_clean));

    char qbuf[384] = "";
    if (query && query[0]) {
        /* If user typed "Artist - Album/Title" into the query box, extract structured halves too */
        const char *dash = strstr(query, " - ");
        if (dash && (!ar_clean[0] || (!al_clean[0] && !ti_clean[0]))) {
            char left[160] = "", right[200] = "";
            size_t ll = (size_t)(dash - query);
            if (ll >= sizeof(left)) ll = sizeof(left) - 1;
            memcpy(left, query, ll); left[ll] = '\0';
            snprintf(right, sizeof(right), "%.199s", dash + 3);
            if (!ar_clean[0]) clean_lookup_text(left, ar_clean, sizeof(ar_clean));
            if (album_mode && !al_clean[0]) clean_lookup_text(right, al_clean, sizeof(al_clean));
            else if (!album_mode && !ti_clean[0]) clean_lookup_text(right, ti_clean, sizeof(ti_clean));
        }
        clean_lookup_text(query, qbuf, sizeof(qbuf));
    } else {
        snprintf(qbuf, sizeof(qbuf), "%.120s%s%.120s%s%.120s",
                 ar_clean, (ar_clean[0] && ti_clean[0]) ? " " : "",
                 ti_clean, ((ar_clean[0] || ti_clean[0]) && al_clean[0]) ? " " : "",
                 al_clean);
        trim_inplace(qbuf);
    }
    if (!qbuf[0]) { snprintf(err_out, esz, "empty_query"); return 0; }

    /* Discogs requires a personal access token (unauthenticated calls always return HTTP 401) */
    if (strcasecmp(source, "discogs") == 0 && (!discogs_token || !discogs_token[0]) &&
        (!api_base_override || !api_base_override[0])) {
        snprintf(err_out, esz, "discogs_token_required");
        return 0;
    }

    scored_match_t pool[32];
    size_t pcnt = 0;

    if (strcasecmp(source, "itunes") == 0) {
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://itunes.apple.com";
        char eq[768], url[1200];
        url_encode_s(qbuf, eq, sizeof(eq));
        /* Apple's entity=song reliably indexes albums where entity=album sometimes returns 0 results;
           we fetch up to 25 results, deduplicate albums in album_mode, and rank by relevance. */
        for (int pass = 0; pass < 2 && pcnt == 0; pass++) {
            const char *ent = (pass == 0) ? "song" : "album";
            snprintf(url, sizeof(url), "%s/search?term=%.760s&media=music&entity=%s&limit=25", base, eq, ent);
            size_t rlen = 0;
            uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
            if (!raw) return 0;
            const char *ap = strstr((const char *)raw, "\"results\"");
            if (ap) ap = strchr(ap, '[');
            if (ap) {
                const char *p = ap + 1;
                while (*p && *p != ']' && pcnt < 32) {
                    while (*p && *p != '{' && *p != ']') p++;
                    if (*p != '{') break;
                    const char *end = find_matching_brace(p);
                    if (!end) break;
                    korra_meta_match_t m;
                    memset(&m, 0, sizeof(m));
                    snprintf(m.source, sizeof(m.source), "itunes");
                    if (!album_mode) j_str_in(p, end, "trackName", m.title, sizeof(m.title));
                    j_str_in(p, end, "artistName", m.artist, sizeof(m.artist));
                    snprintf(m.album_artist, sizeof(m.album_artist), "%s", m.artist);
                    j_str_in(p, end, "collectionName", m.album, sizeof(m.album));
                    j_str_in(p, end, "primaryGenreName", m.genre, sizeof(m.genre));
                    long long cid = 0;
                    if (j_i64_top_in(p, end, "collectionId", &cid) && cid > 0)
                        snprintf(m.ref_id, sizeof(m.ref_id), "%lld", cid);
                    j_int_top_in(p, end, "trackCount", &m.track_count);
                    char rd[32] = "";
                    if (j_str_in(p, end, "releaseDate", rd, sizeof(rd))) extract_year(rd, m.year);
                    if (!album_mode) j_int_in(p, end, "trackNumber", &m.track_no);
                    char aw[512] = "";
                    if (j_str_in(p, end, "artworkUrl100", aw, sizeof(aw))) {
                        char *s100 = strstr(aw, "100x100");
                        if (s100) memcpy(s100, "600x600", 7);
                        snprintf(m.cover_url, sizeof(m.cover_url), "%s", aw);
                    }
                    if ((m.title[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, album_mode)) {
                        pool[pcnt].m = m;
                        pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, album_mode, expected_tracks, &m);
                        pcnt++;
                    }
                    p = end + 1;
                }
            }
            free(raw);
            if (api_base_override && api_base_override[0]) break;
        }
    } else if (strcasecmp(source, "deezer") == 0) {
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://api.deezer.com";
        char eq[768], url[1200];
        url_encode_s(qbuf, eq, sizeof(eq));
        snprintf(url, sizeof(url), "%s/search/%s?q=%.760s&limit=15", base, album_mode ? "album" : "track", eq);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;
        long long album_ids[32];
        memset(album_ids, 0, sizeof(album_ids));
        const char *ap = strstr((const char *)raw, "\"data\"");
        if (ap) ap = strchr(ap, '[');
        if (ap) {
            const char *p = ap + 1;
            while (*p && *p != ']' && pcnt < 32) {
                while (*p && *p != '{' && *p != ']') p++;
                if (*p != '{') break;
                const char *end = find_matching_brace(p);
                if (!end) break;
                korra_meta_match_t m;
                memset(&m, 0, sizeof(m));
                snprintf(m.source, sizeof(m.source), "deezer");
                long long aid = 0;
                const char *artp = j_find_top_val(p, end, "artist");
                if (artp && *artp == '{') {
                    const char *ae = find_matching_delim(artp, end, '{', '}');
                    if (ae) j_str_top_in(artp, ae, "name", m.artist, sizeof(m.artist));
                }
                snprintf(m.album_artist, sizeof(m.album_artist), "%s", m.artist);
                if (album_mode) {
                    j_i64_top_in(p, end, "id", &aid);
                    j_int_top_in(p, end, "nb_tracks", &m.track_count);
                    j_str_top_in(p, end, "title", m.album, sizeof(m.album));
                    if (!j_str_top_in(p, end, "cover_big", m.cover_url, sizeof(m.cover_url)))
                        j_str_top_in(p, end, "cover_medium", m.cover_url, sizeof(m.cover_url));
                } else {
                    j_str_top_in(p, end, "title", m.title, sizeof(m.title));
                    const char *albp = j_find_top_val(p, end, "album");
                    if (albp && *albp == '{') {
                        const char *le = find_matching_delim(albp, end, '{', '}');
                        if (le) {
                            j_i64_top_in(albp, le, "id", &aid);
                            j_int_top_in(albp, le, "nb_tracks", &m.track_count);
                            j_str_top_in(albp, le, "title", m.album, sizeof(m.album));
                            if (!j_str_top_in(albp, le, "cover_big", m.cover_url, sizeof(m.cover_url)))
                                j_str_top_in(albp, le, "cover_medium", m.cover_url, sizeof(m.cover_url));
                        }
                    }
                }
                if (aid > 0) snprintf(m.ref_id, sizeof(m.ref_id), "%lld", aid);
                if ((m.title[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, album_mode)) {
                    pool[pcnt].m = m;
                    pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, album_mode, expected_tracks, &m);
                    album_ids[pcnt] = aid;
                    pcnt++;
                }
                p = end + 1;
            }
        }
        free(raw);

        /* Sort before enriching top 3 matches with exact release_date (year), genre & nb_tracks from /album/{id} */
        /* Keep parallel album_ids aligned by simple insertion sort on small array (<=32) */
        for (size_t i = 1; i < pcnt; i++) {
            scored_match_t km = pool[i];
            long long ka = album_ids[i];
            size_t j = i;
            while (j > 0 && pool[j - 1].score < km.score) {
                pool[j] = pool[j - 1];
                album_ids[j] = album_ids[j - 1];
                j--;
            }
            pool[j] = km;
            album_ids[j] = ka;
        }
        for (size_t i = 0; i < pcnt && i < 3 && i < max_out; i++) {
            if (album_ids[i] <= 0) continue;
            char aurl[320], aerr[64] = "";
            snprintf(aurl, sizeof(aurl), "%s/album/%lld", base, album_ids[i]);
            size_t alen = 0;
            uint8_t *araw = http_get_raw(aurl, NULL, 128 * 1024, &alen, NULL, 0, aerr, sizeof(aerr));
            if (!araw) continue;
            const char *aj = (const char *)araw;
            const char *aend = aj + alen;
            const char *aobj = strchr(aj, '{');
            const char *aobj_end = aobj ? find_matching_delim(aobj, aend, '{', '}') : NULL;
            char rd[32] = "";
            if (j_str_in(aj, aend, "release_date", rd, sizeof(rd))) extract_year(rd, pool[i].m.year);
            if (aobj && aobj_end) {
                int nbt = 0;
                if (j_int_top_in(aobj, aobj_end, "nb_tracks", &nbt) && nbt > 0)
                    pool[i].m.track_count = nbt;
            }
            const char *gp = strstr(aj, "\"genres\"");
            if (gp && gp < aend) j_str_in(gp, aend, "name", pool[i].m.genre, sizeof(pool[i].m.genre));
            free(araw);
        }
        size_t ret = pcnt < max_out ? pcnt : max_out;
        for (size_t i = 0; i < ret; i++) out[i] = pool[i].m;
        return ret;
    } else if (strcasecmp(source, "musicbrainz") == 0) {
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://musicbrainz.org";
        const char *ep = album_mode ? "release" : "recording";
        const char *arr_key = album_mode ? "\"releases\"" : "\"recordings\"";

        /* Pass 0: Structured Lucene query if artist + album/title are known; otherwise clean plain query
           (avoiding chained multi-token AND clauses which MusicBrainz Solr rejects with HTTP 503).
           Local score_candidate() ranks exact artist+album/title matches first. */
        bool has_struct = (album_mode && ar_clean[0] && al_clean[0]) || (!album_mode && ar_clean[0] && ti_clean[0]);
        for (int pass = 0; pass < (has_struct ? 2 : 1) && pcnt == 0; pass++) {
            char mbq[512] = "";
            if (pass == 0 && has_struct) {
                if (album_mode) {
                    char ea[160], eb[200];
                    lucene_escape(ar_clean, ea, sizeof(ea));
                    lucene_escape(al_clean, eb, sizeof(eb));
                    snprintf(mbq, sizeof(mbq), "artist:\"%.150s\" AND release:\"%.190s\"", ea, eb);
                } else {
                    char ea[160], et[200];
                    lucene_escape(ar_clean, ea, sizeof(ea));
                    lucene_escape(ti_clean, et, sizeof(et));
                    snprintf(mbq, sizeof(mbq), "artist:\"%.150s\" AND recording:\"%.190s\"", ea, et);
                }
            } else {
                snprintf(mbq, sizeof(mbq), "%.383s", qbuf);
            }
            if (!mbq[0]) continue;

            char eq[900], url[1200];
            url_encode_s(mbq, eq, sizeof(eq));
            snprintf(url, sizeof(url), "%s/ws/2/%s?query=%.860s&fmt=json&limit=25", base, ep, eq);
            size_t rlen = 0;
            uint8_t *raw = http_get_mb_retry(url, &rlen, err_out, esz);
            if (!raw) return 0;

            const char *ap = strstr((const char *)raw, arr_key);
            if (ap) ap = strchr(ap, '[');
            if (ap) {
                const char *p = ap + 1;
                while (*p && *p != ']' && pcnt < 32) {
                    while (*p && *p != '{' && *p != ']') p++;
                    if (*p != '{') break;
                    const char *end = find_matching_brace(p);
                    if (!end) break;
                    korra_meta_match_t m;
                    memset(&m, 0, sizeof(m));
                    snprintf(m.source, sizeof(m.source), "musicbrainz");

                    if (album_mode) {
                        j_str_top_in(p, end, "title", m.album, sizeof(m.album));
                        const char *ac = j_find_top_val(p, end, "artist-credit");
                        if (ac && *ac == '[') {
                            const char *ace = find_matching_delim(ac, end, '[', ']');
                            if (ace) j_str_in(ac, ace, "name", m.artist, sizeof(m.artist));
                        }
                        snprintf(m.album_artist, sizeof(m.album_artist), "%s", m.artist);
                        char rd[32] = "";
                        if (j_str_top_in(p, end, "date", rd, sizeof(rd))) extract_year(rd, m.year);
                        char rid[64] = "";
                        if (j_str_top_in(p, end, "id", rid, sizeof(rid)) && rid[0]) {
                            snprintf(m.ref_id, sizeof(m.ref_id), "%.95s", rid);
                            snprintf(m.cover_url, sizeof(m.cover_url), "https://coverartarchive.org/release/%s/front-500", rid);
                        }
                        j_int_top_in(p, end, "track-count", &m.track_count);
                        if (m.track_count <= 0) {
                            const char *ma = j_find_top_val(p, end, "media");
                            if (ma && *ma == '[') {
                                const char *mae = find_matching_delim(ma, end, '[', ']');
                                int sum = 0;
                                for (const char *mp = ma + 1; mae && mp < mae; ) {
                                    while (mp < mae && *mp != '{' && *mp != ']') mp++;
                                    if (mp >= mae || *mp != '{') break;
                                    const char *me = find_matching_delim(mp, mae, '{', '}');
                                    if (!me) break;
                                    int mt = 0;
                                    if (j_int_top_in(mp, me, "track-count", &mt) && mt > 0) sum += mt;
                                    mp = me + 1;
                                }
                                if (sum > 0) m.track_count = sum;
                            }
                        }
                        const char *tgp = j_find_top_val(p, end, "tags");
                        if (tgp && *tgp == '[') {
                            const char *tge = find_matching_delim(tgp, end, '[', ']');
                            if (tge) j_str_in(tgp, tge, "name", m.genre, sizeof(m.genre));
                        }
                    } else {
                        j_str_top_in(p, end, "title", m.title, sizeof(m.title));
                        const char *ac = j_find_top_val(p, end, "artist-credit");
                        if (ac && *ac == '[') {
                            const char *ace = find_matching_delim(ac, end, '[', ']');
                            if (ace) j_str_in(ac, ace, "name", m.artist, sizeof(m.artist));
                        }
                        snprintf(m.album_artist, sizeof(m.album_artist), "%s", m.artist);
                        const char *rel = j_find_top_val(p, end, "releases");
                        if (rel && *rel == '[') {
                            const char *rele = find_matching_delim(rel, end, '[', ']');
                            const char *ro = rele ? strchr(rel, '{') : NULL;
                            const char *re = (ro && ro < rele) ? find_matching_delim(ro, rele, '{', '}') : NULL;
                            if (ro && re) {
                                j_str_top_in(ro, re, "title", m.album, sizeof(m.album));
                                char rd[32] = "";
                                if (j_str_top_in(ro, re, "date", rd, sizeof(rd))) extract_year(rd, m.year);
                                char rid[64] = "";
                                if (j_str_top_in(ro, re, "id", rid, sizeof(rid)) && rid[0]) {
                                    snprintf(m.ref_id, sizeof(m.ref_id), "%.95s", rid);
                                    snprintf(m.cover_url, sizeof(m.cover_url), "https://coverartarchive.org/release/%s/front-500", rid);
                                }
                                j_int_top_in(ro, re, "track-count", &m.track_count);
                                j_int_in(ro, re, "number", &m.track_no);
                            }
                        }
                        const char *tgp = j_find_top_val(p, end, "tags");
                        if (tgp && *tgp == '[') {
                            const char *tge = find_matching_delim(tgp, end, '[', ']');
                            if (tge) j_str_in(tgp, tge, "name", m.genre, sizeof(m.genre));
                        }
                    }
                    if ((m.title[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, album_mode)) {
                        pool[pcnt].m = m;
                        pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, album_mode, expected_tracks, &m);
                        pcnt++;
                    }
                    p = end + 1;
                }
            }
            free(raw);
            if (api_base_override && api_base_override[0]) break;
            if (pcnt == 0 && pass == 0) {
                struct timespec ts = { 1, 100000000L };
                nanosleep(&ts, NULL);
            }
        }
    } else if (strcasecmp(source, "bandcamp") == 0) {
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://bandcamp.com";
        char eq[768], url[1200];
        url_encode_s(qbuf, eq, sizeof(eq));
        snprintf(url, sizeof(url), "%s/api/fuzzysearch/2/app_autocomplete?q=%.760s", base, eq);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;

        long long band_ids[32], album_ids[32];
        memset(band_ids, 0, sizeof(band_ids));
        memset(album_ids, 0, sizeof(album_ids));

        const char *ap = strstr((const char *)raw, "\"results\"");
        if (ap) ap = strchr(ap, '[');
        if (ap) {
            const char *p = ap + 1;
            while (*p && *p != ']' && pcnt < 32) {
                while (*p && *p != '{' && *p != ']') p++;
                if (*p != '{') break;
                const char *end = find_matching_brace(p);
                if (!end) break;

                char rtype[8] = "";
                j_str_in(p, end, "type", rtype, sizeof(rtype));
                if (rtype[0] == 'a' || rtype[0] == 't') {
                    korra_meta_match_t m;
                    memset(&m, 0, sizeof(m));
                    snprintf(m.source, sizeof(m.source), "bandcamp");
                    char name[192] = "", bname[128] = "", aname[160] = "", img[512] = "";
                    j_str_in(p, end, "name", name, sizeof(name));
                    j_str_in(p, end, "band_name", bname, sizeof(bname));
                    j_str_in(p, end, "album_name", aname, sizeof(aname));
                    j_str_in(p, end, "img", img, sizeof(img));
                    long long bid = 0, aid = 0, iid = 0, art_id = 0;
                    const char *kp;
                    if ((kp = strstr(p, "\"band_id\"")) && kp < end && (kp = strchr(kp, ':'))) bid = strtoll(kp + 1, NULL, 10);
                    if ((kp = strstr(p, "\"album_id\"")) && kp < end && (kp = strchr(kp, ':'))) aid = strtoll(kp + 1, NULL, 10);
                    if ((kp = strstr(p, "\"id\"")) && kp < end && (kp = strchr(kp, ':'))) iid = strtoll(kp + 1, NULL, 10);
                    if ((kp = strstr(p, "\"art_id\"")) && kp < end && (kp = strchr(kp, ':'))) {
                        const char *vp = kp + 1;
                        while (*vp == ' ' || *vp == '\t') vp++;
                        if (isdigit((unsigned char)*vp)) art_id = strtoll(vp, NULL, 10);
                    }
                    /* Bandcamp fuzzysearch often omits the required 'a' prefix in img URLs (/img/<id>_3.jpg -> 404);
                       canonical album/track art always lives at https://f4.bcbits.com/img/a<art_id>_16.jpg */
                    if (art_id > 0 && (!img[0] || strstr(img, "bcbits.com/img/") != NULL)) {
                        snprintf(m.cover_url, sizeof(m.cover_url), "https://f4.bcbits.com/img/a%lld_16.jpg", art_id);
                    } else if (img[0]) {
                        char *s3 = strstr(img, "_3.jpg");
                        if (s3) snprintf(s3, sizeof(img) - (size_t)(s3 - img), "_16.jpg");
                        const char *bci = strstr(img, "bcbits.com/img/");
                        if (bci && isdigit((unsigned char)bci[15])) {
                            size_t pre = (size_t)(bci + 15 - img);
                            snprintf(m.cover_url, sizeof(m.cover_url), "%.*sa%s", (int)pre, img, bci + 15);
                        } else {
                            snprintf(m.cover_url, sizeof(m.cover_url), "%s", img);
                        }
                    }
                    snprintf(m.artist, sizeof(m.artist), "%s", bname);
                    snprintf(m.album_artist, sizeof(m.album_artist), "%s", bname);

                    if (rtype[0] == 'a') {
                        snprintf(m.album, sizeof(m.album), "%.159s", name);
                        aid = iid;
                    } else {
                        snprintf(m.album, sizeof(m.album), "%.159s", aname[0] ? aname : name);
                        if (!album_mode) snprintf(m.title, sizeof(m.title), "%.191s", name);
                    }
                    if (bid > 0 && aid > 0)
                        snprintf(m.ref_id, sizeof(m.ref_id), "%lld:%lld", bid, aid);

                    if ((m.title[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, album_mode)) {
                        pool[pcnt].m = m;
                        pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, album_mode, expected_tracks, &m);
                        if (album_mode && rtype[0] == 'a') pool[pcnt].score += 10;
                        if (!album_mode && rtype[0] == 't') pool[pcnt].score += 10;
                        band_ids[pcnt] = bid;
                        album_ids[pcnt] = aid;
                        pcnt++;
                    }
                }
                p = end + 1;
            }
        }
        free(raw);

        /* Sort while keeping band_ids & album_ids aligned */
        for (size_t i = 1; i < pcnt; i++) {
            scored_match_t km = pool[i];
            long long kb = band_ids[i], ka = album_ids[i];
            size_t j = i;
            while (j > 0 && pool[j - 1].score < km.score) {
                pool[j] = pool[j - 1];
                band_ids[j] = band_ids[j - 1];
                album_ids[j] = album_ids[j - 1];
                j--;
            }
            pool[j] = km;
            band_ids[j] = kb;
            album_ids[j] = ka;
        }

        /* Enrich top 3 Bandcamp albums with exact release year, genre tag & track number */
        for (size_t i = 0; i < pcnt && i < 3 && i < max_out; i++) {
            if (band_ids[i] <= 0 || album_ids[i] <= 0) continue;
            char durl[400], derr[64] = "";
            snprintf(durl, sizeof(durl), "%s/api/mobile/24/tralbum_details?band_id=%lld&tralbum_type=a&tralbum_id=%lld",
                     base, band_ids[i], album_ids[i]);
            size_t dlen = 0;
            uint8_t *draw = http_get_raw(durl, NULL, 256 * 1024, &dlen, NULL, 0, derr, sizeof(derr));
            if (!draw) continue;
            const char *dj = (const char *)draw;
            const char *dend = dj + dlen;
            const char *rdp = strstr(dj, "\"release_date\"");
            if (rdp && rdp < dend) {
                const char *col = strchr(rdp, ':');
                if (col) {
                    long long ts = strtoll(col + 1, NULL, 10);
                    if (ts > 0 && ts < 4102444800LL) {
                        time_t tt = (time_t)ts;
                        struct tm gtm;
                        if (gmtime_r(&tt, &gtm) && gtm.tm_year + 1900 >= 1900 && gtm.tm_year + 1900 <= 2100)
                            snprintf(pool[i].m.year, sizeof(pool[i].m.year), "%04d", gtm.tm_year + 1900);
                    }
                }
            }
            const char *tgp = strstr(dj, "\"tags\"");
            if (tgp && tgp < dend) {
                const char *ta = strchr(tgp, '[');
                if (ta && ta < dend) {
                    const char *tp = ta + 1;
                    while (tp < dend && *tp && *tp != ']') {
                        while (tp < dend && *tp && *tp != '{' && *tp != ']') tp++;
                        if (tp >= dend || *tp != '{') break;
                        const char *te = find_matching_brace(tp);
                        if (!te || te > dend) break;
                        bool is_loc = false;
                        const char *lp = strstr(tp, "\"isloc\"");
                        if (lp && lp < te) {
                            lp += 7;
                            while (lp < te && (*lp == ' ' || *lp == '\t' || *lp == ':')) lp++;
                            if (lp + 4 <= te && strncmp(lp, "true", 4) == 0) is_loc = true;
                        }
                        if (!is_loc) {
                            if (j_str_in(tp, te, "name", pool[i].m.genre, sizeof(pool[i].m.genre)) && pool[i].m.genre[0])
                                break;
                        }
                        tp = te + 1;
                    }
                }
            }
            const char *trp = strstr(dj, "\"tracks\"");
            if (trp && trp < dend) {
                const char *ta = strchr(trp, '[');
                const char *tae = (ta && ta < dend) ? find_matching_delim(ta, dend, '[', ']') : NULL;
                if (ta && tae) {
                    int tcnt = 0;
                    const char *tp = ta + 1;
                    while (tp < tae && *tp && *tp != ']') {
                        while (tp < tae && *tp && *tp != '{' && *tp != ']') tp++;
                        if (tp >= tae || *tp != '{') break;
                        const char *te = find_matching_delim(tp, tae, '{', '}');
                        if (!te) break;
                        tcnt++;
                        if (!album_mode && pool[i].m.title[0] && pool[i].m.track_no == 0) {
                            char tname[192] = "";
                            if (j_str_top_in(tp, te, "title", tname, sizeof(tname)) && strcasecmp(tname, pool[i].m.title) == 0)
                                j_int_top_in(tp, te, "track_num", &pool[i].m.track_no);
                        }
                        tp = te + 1;
                    }
                    if (tcnt > 0) pool[i].m.track_count = tcnt;
                }
            }
            free(draw);
        }
        size_t ret = pcnt < max_out ? pcnt : max_out;
        for (size_t i = 0; i < ret; i++) out[i] = pool[i].m;
        return ret;
    } else if (strcasecmp(source, "freedb") == 0 || strcasecmp(source, "gnudb") == 0) {
        /* GnuDB (official FreeDB CDDB successor): http://gnudb.gnudb.org/~cddb/cddb.cgi */
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "http://gnudb.gnudb.org";
        char ear[360] = "", eal[360] = "", url[1200];
        if (ar_clean[0] && (al_clean[0] || ti_clean[0])) {
            url_encode_s(ar_clean, ear, sizeof(ear));
            url_encode_s(al_clean[0] ? al_clean : ti_clean, eal, sizeof(eal));
        } else {
            url_encode_s(qbuf, ear, sizeof(ear));
        }
        snprintf(url, sizeof(url),
                 "%s/~cddb/cddb.cgi?cmd=search&artist=%.340s&album=%.340s&hello=korra+korraos.local+KorraOS+1.0&proto=6",
                 base, ear, eal);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;

        char cats[32][24], discids[32][24];
        memset(cats, 0, sizeof(cats));
        memset(discids, 0, sizeof(discids));

        char *save = NULL;
        bool in_list = false;
        for (char *line = strtok_r((char *)raw, "\r\n", &save); line && pcnt < 32; line = strtok_r(NULL, "\r\n", &save)) {
            if (!in_list) {
                int code = atoi(line);
                if (code == 200 || code == 210 || code == 211) {
                    in_list = true;
                    continue;
                }
                if (code == 202) break;
                continue;
            }
            if (strcmp(line, ".") == 0) break;
            char cat[24] = "", did[24] = "";
            int consumed = 0;
            if (sscanf(line, "%23s %23s %n", cat, did, &consumed) == 2 && consumed > 0) {
                const char *rest = line + consumed;
                while (*rest == ' ') rest++;
                korra_meta_match_t m;
                memset(&m, 0, sizeof(m));
                snprintf(m.source, sizeof(m.source), "freedb");
                const char *sl = strstr(rest, " / ");
                if (sl) {
                    size_t al = (size_t)(sl - rest);
                    if (al >= sizeof(m.artist)) al = sizeof(m.artist) - 1;
                    memcpy(m.artist, rest, al); m.artist[al] = '\0';
                    snprintf(m.album_artist, sizeof(m.album_artist), "%s", m.artist);
                    snprintf(m.album, sizeof(m.album), "%.159s", sl + 3);
                } else {
                    snprintf(m.album, sizeof(m.album), "%.159s", rest);
                }
                snprintf(m.genre, sizeof(m.genre), "%.63s", cat);
                snprintf(m.ref_id, sizeof(m.ref_id), "%.23s/%.23s", cat, did);
                if ((m.artist[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, true)) {
                    pool[pcnt].m = m;
                    pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, true, expected_tracks, &m);
                    snprintf(cats[pcnt], sizeof(cats[pcnt]), "%s", cat);
                    snprintf(discids[pcnt], sizeof(discids[pcnt]), "%s", did);
                    pcnt++;
                }
            }
        }
        free(raw);

        /* Sort keeping cats & discids aligned */
        for (size_t i = 1; i < pcnt; i++) {
            scored_match_t km = pool[i];
            char kc[24], kd[24];
            memcpy(kc, cats[i], sizeof(kc));
            memcpy(kd, discids[i], sizeof(kd));
            size_t j = i;
            while (j > 0 && pool[j - 1].score < km.score) {
                pool[j] = pool[j - 1];
                memcpy(cats[j], cats[j - 1], sizeof(kc));
                memcpy(discids[j], discids[j - 1], sizeof(kd));
                j--;
            }
            pool[j] = km;
            memcpy(cats[j], kc, sizeof(kc));
            memcpy(discids[j], kd, sizeof(kd));
        }

        /* Read full CDDB record for top 3 matches to get exact DYEAR, DGENRE, and matching track title */
        for (size_t i = 0; i < pcnt && i < 3 && i < max_out; i++) {
            if (!cats[i][0] || !discids[i][0]) continue;
            char rurl[400], rerr[64] = "";
            snprintf(rurl, sizeof(rurl),
                     "%.240s/~cddb/cddb.cgi?cmd=cddb+read+%.23s+%.23s&hello=korra+korraos.local+KorraOS+1.0&proto=6",
                     base, cats[i], discids[i]);
            size_t dlen = 0;
            uint8_t *draw = http_get_raw(rurl, NULL, 128 * 1024, &dlen, NULL, 0, rerr, sizeof(rerr));
            if (!draw) continue;
            char *lsave = NULL;
            int max_tt = -1;
            for (char *ln = strtok_r((char *)draw, "\r\n", &lsave); ln; ln = strtok_r(NULL, "\r\n", &lsave)) {
                if (strncmp(ln, "DYEAR=", 6) == 0) extract_year(ln + 6, pool[i].m.year);
                else if (strncmp(ln, "DGENRE=", 7) == 0 && ln[7]) snprintf(pool[i].m.genre, sizeof(pool[i].m.genre), "%.63s", ln + 7);
                else if (strncmp(ln, "TTITLE", 6) == 0 && isdigit((unsigned char)ln[6])) {
                    char *eqp = NULL;
                    long idx = strtol(ln + 6, &eqp, 10);
                    if (eqp && *eqp == '=' && idx >= 0 && idx < 500) {
                        if ((int)idx > max_tt) max_tt = (int)idx;
                        if (!album_mode && eqp[1] && ti_clean[0] && strcasestr(eqp + 1, ti_clean)) {
                            snprintf(pool[i].m.title, sizeof(pool[i].m.title), "%.191s", eqp + 1);
                            pool[i].m.track_no = (int)idx + 1;
                        }
                    }
                }
            }
            if (max_tt >= 0) pool[i].m.track_count = max_tt + 1;
            free(draw);
        }
        size_t ret = pcnt < max_out ? pcnt : max_out;
        for (size_t i = 0; i < ret; i++) out[i] = pool[i].m;
        return ret;
    } else if (strcasecmp(source, "discogs") == 0) {
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://api.discogs.com";
        char eq[768], url[1200], hdr[320] = "";
        if (ar_clean[0] && (al_clean[0] || ti_clean[0])) {
            char ear[300], erl[360];
            url_encode_s(ar_clean, ear, sizeof(ear));
            url_encode_s(al_clean[0] ? al_clean : ti_clean, erl, sizeof(erl));
            snprintf(url, sizeof(url), "%s/database/search?artist=%.280s&release_title=%.340s&type=release&per_page=15", base, ear, erl);
        } else {
            url_encode_s(qbuf, eq, sizeof(eq));
            snprintf(url, sizeof(url), "%s/database/search?q=%.760s&type=release&per_page=15", base, eq);
        }
        if (discogs_token && discogs_token[0])
            snprintf(hdr, sizeof(hdr), "Authorization: Discogs token=%s\r\n", discogs_token);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, hdr[0] ? hdr : NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) {
            if (strcmp(err_out, "http_401") == 0)
                snprintf(err_out, esz, "%s", (discogs_token && discogs_token[0]) ? "discogs_invalid_token" : "discogs_token_required");
            return 0;
        }
        const char *ap = strstr((const char *)raw, "\"results\"");
        if (ap) ap = strchr(ap, '[');
        if (ap) {
            const char *p = ap + 1;
            while (*p && *p != ']' && pcnt < 32) {
                while (*p && *p != '{' && *p != ']') p++;
                if (*p != '{') break;
                const char *end = find_matching_brace(p);
                if (!end) break;
                korra_meta_match_t m;
                memset(&m, 0, sizeof(m));
                snprintf(m.source, sizeof(m.source), "discogs");
                char full_t[256] = "";
                j_str_in(p, end, "title", full_t, sizeof(full_t));
                char *sep = strstr(full_t, " - ");
                if (sep) {
                    *sep = '\0';
                    snprintf(m.artist, sizeof(m.artist), "%.127s", full_t);
                    snprintf(m.album_artist, sizeof(m.album_artist), "%.127s", full_t);
                    snprintf(m.album, sizeof(m.album), "%.159s", sep + 3);
                } else {
                    snprintf(m.album, sizeof(m.album), "%.159s", full_t);
                }
                char yr[16] = "";
                if (j_str_in(p, end, "year", yr, sizeof(yr))) extract_year(yr, m.year);
                else {
                    int yi = 0;
                    if (j_int_in(p, end, "year", &yi) && yi > 1900 && yi < 2100) snprintf(m.year, sizeof(m.year), "%d", yi);
                }
                const char *gp = strstr(p, "\"genre\"");
                if (gp && gp < end) {
                    const char *q1 = strchr(gp + 7, '"');
                    const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                    if (q1 && q2 && q2 < end) {
                        size_t gl = (size_t)(q2 - q1 - 1);
                        if (gl >= sizeof(m.genre)) gl = sizeof(m.genre) - 1;
                        memcpy(m.genre, q1 + 1, gl); m.genre[gl] = '\0';
                    }
                }
                j_str_in(p, end, "cover_image", m.cover_url, sizeof(m.cover_url));
                long long drid = 0;
                if (j_i64_top_in(p, end, "id", &drid) && drid > 0)
                    snprintf(m.ref_id, sizeof(m.ref_id), "%lld", drid);
                if ((m.title[0] || m.album[0]) && !match_is_dup(pool, pcnt, &m, true)) {
                    pool[pcnt].m = m;
                    pool[pcnt].score = score_candidate(qbuf, ar_clean, al_clean, ti_clean, true, expected_tracks, &m);
                    pcnt++;
                }
                p = end + 1;
            }
        }
        free(raw);
    } else {
        snprintf(err_out, esz, "unknown_source");
        return 0;
    }

    if (pcnt > 1) qsort(pool, pcnt, sizeof(scored_match_t), cmp_scored_desc);
    size_t ret = pcnt < max_out ? pcnt : max_out;
    for (size_t i = 0; i < ret; i++) out[i] = pool[i].m;
    return ret;
}

static bool valid_digits_id(const char *s, size_t max_len) {
    if (!s || !s[0]) return false;
    size_t n = strlen(s);
    if (n > max_len) return false;
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
    }
    return strtoll(s, NULL, 10) > 0;
}

static bool valid_mbid(const char *s) {
    if (!s || !s[0]) return false;
    size_t n = strlen(s);
    if (n > 64) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isxdigit(c) && c != '-') return false;
    }
    return true;
}

static bool parse_bc_ref(const char *s, long long *bid_out, long long *aid_out) {
    if (!s || !s[0]) return false;
    const char *col = strchr(s, ':');
    if (!col || col == s || strchr(col + 1, ':') != NULL) return false;
    char a[24], b[24];
    size_t al = (size_t)(col - s), bl = strlen(col + 1);
    if (al == 0 || al >= sizeof(a) || bl == 0 || bl >= sizeof(b)) return false;
    memcpy(a, s, al); a[al] = '\0';
    memcpy(b, col + 1, bl + 1);
    if (!valid_digits_id(a, 20) || !valid_digits_id(b, 20)) return false;
    *bid_out = strtoll(a, NULL, 10);
    *aid_out = strtoll(b, NULL, 10);
    return *bid_out > 0 && *aid_out > 0;
}

static bool parse_freedb_ref(const char *s, char cat[24], char did[24]) {
    if (!s || !s[0]) return false;
    const char *sl = strchr(s, '/');
    if (!sl || sl == s || strchr(sl + 1, '/') != NULL) return false;
    size_t cl = (size_t)(sl - s), dl = strlen(sl + 1);
    if (cl == 0 || cl > 23 || dl == 0 || dl > 23) return false;
    for (size_t i = 0; i < cl; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '-') return false;
    }
    for (size_t i = 0; i < dl; i++) {
        if (!isxdigit((unsigned char)sl[1 + i])) return false;
    }
    memcpy(cat, s, cl); cat[cl] = '\0';
    memcpy(did, sl + 1, dl + 1);
    return true;
}

static void parse_mb_artist_credit(const char *arr, const char *arr_end, char *out, size_t osz) {
    out[0] = '\0';
    if (!arr || !arr_end || *arr != '[') return;
    size_t w = 0;
    const char *p = arr + 1;
    while (p < arr_end && *p != ']') {
        while (p < arr_end && *p != '{' && *p != ']') p++;
        if (p >= arr_end || *p != '{') break;
        const char *oe = find_matching_delim(p, arr_end, '{', '}');
        if (!oe) break;
        char nm[128] = "", jp[32] = "";
        if (!j_str_top_in(p, oe, "name", nm, sizeof(nm)) || !nm[0]) {
            const char *ao = j_find_top_val(p, oe, "artist");
            if (ao && *ao == '{') {
                const char *ae = find_matching_delim(ao, oe, '{', '}');
                if (ae) j_str_top_in(ao, ae, "name", nm, sizeof(nm));
            }
        }
        (void)j_str_top_in(p, oe, "joinphrase", jp, sizeof(jp));
        if (nm[0] && w + 1 < osz) {
            int n = snprintf(out + w, osz - w, "%s%s", nm, jp);
            if (n > 0) w = (w + (size_t)n < osz) ? w + (size_t)n : osz - 1;
        }
        p = oe + 1;
    }
}

static int parse_dur_mmss(const char *s) {
    if (!s || !s[0]) return 0;
    int a = 0, b = 0, c = 0;
    int n = sscanf(s, "%d:%d:%d", &a, &b, &c);
    if (n == 3 && a >= 0 && b >= 0 && c >= 0) return a * 3600 + b * 60 + c;
    if (n == 2 && a >= 0 && b >= 0) return a * 60 + b;
    return 0;
}

static void parse_discogs_pos(const char *pos, int *disc_out, int *track_out, int *seq_io) {
    int d = 1, t = 0;
    if (pos && pos[0]) {
        const char *p = pos;
        while (*p == ' ' || *p == '\t') p++;
        if (strncasecmp(p, "CD", 2) == 0 && isdigit((unsigned char)p[2])) p += 2;
        if (isdigit((unsigned char)*p)) {
            char *ep = NULL;
            long v1 = strtol(p, &ep, 10);
            if (ep && (*ep == '-' || *ep == '.') && isdigit((unsigned char)ep[1])) {
                long v2 = strtol(ep + 1, NULL, 10);
                if (v1 > 0 && v1 < 100 && v2 > 0 && v2 < 1000) {
                    *disc_out = (int)v1;
                    *track_out = (int)v2;
                    (*seq_io)++;
                    return;
                }
            } else if (ep && *ep == '\0' && v1 > 0 && v1 < 1000) {
                *disc_out = 1;
                *track_out = (int)v1;
                (*seq_io)++;
                return;
            }
        }
    }
    (*seq_io)++;
    t = *seq_io;
    *disc_out = d;
    *track_out = t;
}

static int cmp_meta_tracks(const void *va, const void *vb) {
    const korra_meta_track_t *a = (const korra_meta_track_t *)va;
    const korra_meta_track_t *b = (const korra_meta_track_t *)vb;
    int da = a->disc_no > 0 ? a->disc_no : 1;
    int db = b->disc_no > 0 ? b->disc_no : 1;
    if (da != db) return da - db;
    return a->track_no - b->track_no;
}

static void parse_discogs_track_obj(const char *obj, const char *end, korra_meta_track_t *t, int *seq_io) {
    memset(t, 0, sizeof(*t));
    char pos[24] = "", dur[24] = "";
    j_str_top_in(obj, end, "position", pos, sizeof(pos));
    parse_discogs_pos(pos, &t->disc_no, &t->track_no, seq_io);
    j_str_top_in(obj, end, "title", t->title, sizeof(t->title));
    if (j_str_top_in(obj, end, "duration", dur, sizeof(dur)))
        t->duration_s = parse_dur_mmss(dur);
    const char *ap = j_find_top_val(obj, end, "artists");
    if (ap && *ap == '[') {
        const char *ae = find_matching_delim(ap, end, '[', ']');
        if (ae) {
            size_t w = 0;
            for (const char *q = ap + 1; q < ae && *q != ']'; ) {
                while (q < ae && *q != '{' && *q != ']') q++;
                if (q >= ae || *q != '{') break;
                const char *qe = find_matching_delim(q, ae, '{', '}');
                if (!qe) break;
                char nm[128] = "", jn[24] = "";
                j_str_top_in(q, qe, "name", nm, sizeof(nm));
                j_str_top_in(q, qe, "join", jn, sizeof(jn));
                if (nm[0] && w + 1 < sizeof(t->artist)) {
                    int n = snprintf(t->artist + w, sizeof(t->artist) - w, "%s%s%s",
                                     nm, jn[0] ? " " : "", jn[0] ? jn : "");
                    if (n > 0) w = (w + (size_t)n < sizeof(t->artist)) ? w + (size_t)n : sizeof(t->artist) - 1;
                    if (jn[0] && w + 1 < sizeof(t->artist)) { t->artist[w++] = ' '; t->artist[w] = '\0'; }
                }
                q = qe + 1;
            }
            trim_inplace(t->artist);
        }
    }
}

size_t korra_music_lookup_tracks(const char *source, const char *ref_id,
                                 const char *discogs_token, const char *api_base_override,
                                 korra_meta_track_t *out, size_t max_out,
                                 char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    if (!source || !ref_id || !ref_id[0] || !out || max_out == 0) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_ref_id");
        return 0;
    }

    size_t cnt = 0;

    if (strcasecmp(source, "musicbrainz") == 0) {
        if (!valid_mbid(ref_id)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://musicbrainz.org";
        char url[512];
        snprintf(url, sizeof(url), "%s/ws/2/release/%s?inc=recordings+artist-credits&fmt=json", base, ref_id);
        size_t rlen = 0;
        uint8_t *raw = http_get_mb_retry_cap(url, 1024 * 1024, &rlen, err_out, esz);
        if (!raw) return 0;
        const char *js = (const char *)raw, *jend = js + rlen;
        const char *root = strchr(js, '{');
        const char *rend = root ? find_matching_delim(root, jend, '{', '}') : NULL;
        if (root && rend) {
            const char *ma = j_find_top_val(root, rend, "media");
            if (ma && *ma == '[') {
                const char *mae = find_matching_delim(ma, rend, '[', ']');
                int disc_idx = 0;
                for (const char *mp = ma + 1; mae && mp < mae && cnt < max_out; ) {
                    while (mp < mae && *mp != '{' && *mp != ']') mp++;
                    if (mp >= mae || *mp != '{') break;
                    const char *me = find_matching_delim(mp, mae, '{', '}');
                    if (!me) break;
                    disc_idx++;
                    int dno = disc_idx;
                    (void)j_int_top_in(mp, me, "position", &dno);
                    if (dno <= 0) dno = disc_idx;
                    const char *ta = j_find_top_val(mp, me, "tracks");
                    if (ta && *ta == '[') {
                        const char *tae = find_matching_delim(ta, me, '[', ']');
                        int seq = 0;
                        for (const char *tp = ta + 1; tae && tp < tae && cnt < max_out; ) {
                            while (tp < tae && *tp != '{' && *tp != ']') tp++;
                            if (tp >= tae || *tp != '{') break;
                            const char *te = find_matching_delim(tp, tae, '{', '}');
                            if (!te) break;
                            seq++;
                            korra_meta_track_t t;
                            memset(&t, 0, sizeof(t));
                            t.disc_no = dno;
                            if (!j_int_top_in(tp, te, "position", &t.track_no) || t.track_no <= 0) {
                                char nb[16] = "";
                                if (j_str_top_in(tp, te, "number", nb, sizeof(nb)) && atoi(nb) > 0)
                                    t.track_no = atoi(nb);
                                else
                                    t.track_no = seq;
                            }
                            const char *rec = j_find_top_val(tp, te, "recording");
                            const char *rece = (rec && *rec == '{') ? find_matching_delim(rec, te, '{', '}') : NULL;
                            if (!j_str_top_in(tp, te, "title", t.title, sizeof(t.title)) || !t.title[0]) {
                                if (rec && rece) j_str_top_in(rec, rece, "title", t.title, sizeof(t.title));
                            }
                            long long ms = 0;
                            if ((!j_i64_top_in(tp, te, "length", &ms) || ms <= 0) && rec && rece)
                                (void)j_i64_top_in(rec, rece, "length", &ms);
                            if (ms > 0) t.duration_s = (int)((ms + 500) / 1000);
                            const char *ac = j_find_top_val(tp, te, "artist-credit");
                            if (ac && *ac == '[') {
                                const char *ace = find_matching_delim(ac, te, '[', ']');
                                parse_mb_artist_credit(ac, ace, t.artist, sizeof(t.artist));
                            }
                            if (!t.artist[0] && rec && rece) {
                                const char *rac = j_find_top_val(rec, rece, "artist-credit");
                                if (rac && *rac == '[') {
                                    const char *race = find_matching_delim(rac, rece, '[', ']');
                                    parse_mb_artist_credit(rac, race, t.artist, sizeof(t.artist));
                                }
                            }
                            if (t.title[0]) out[cnt++] = t;
                            tp = te + 1;
                        }
                    }
                    mp = me + 1;
                }
            }
        }
        free(raw);
    } else if (strcasecmp(source, "deezer") == 0) {
        if (!valid_digits_id(ref_id, 20)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://api.deezer.com";
        char url[512];
        snprintf(url, sizeof(url), "%s/album/%s/tracks?limit=200", base, ref_id);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw && strcmp(err_out, "http_404") == 0) {
            err_out[0] = '\0';
            snprintf(url, sizeof(url), "%s/album/%s", base, ref_id);
            raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        }
        if (!raw) return 0;
        const char *js = (const char *)raw, *jend = js + rlen;
        const char *root = strchr(js, '{');
        const char *rend = root ? find_matching_delim(root, jend, '{', '}') : NULL;
        const char *da = NULL, *dae = NULL;
        if (root && rend) {
            da = j_find_top_val(root, rend, "data");
            if (!da || *da != '[') {
                const char *tr = j_find_top_val(root, rend, "tracks");
                if (tr && *tr == '{') {
                    const char *tre = find_matching_delim(tr, rend, '{', '}');
                    if (tre) da = j_find_top_val(tr, tre, "data");
                    if (da && *da == '[' && tre) dae = find_matching_delim(da, tre, '[', ']');
                }
            } else {
                dae = find_matching_delim(da, rend, '[', ']');
            }
        }
        int seq = 0;
        for (const char *p = da ? da + 1 : NULL; p && dae && p < dae && cnt < max_out; ) {
            while (p < dae && *p != '{' && *p != ']') p++;
            if (p >= dae || *p != '{') break;
            const char *oe = find_matching_delim(p, dae, '{', '}');
            if (!oe) break;
            seq++;
            korra_meta_track_t t;
            memset(&t, 0, sizeof(t));
            t.disc_no = 1;
            if (!j_int_top_in(p, oe, "track_position", &t.track_no) || t.track_no <= 0) t.track_no = seq;
            (void)j_int_top_in(p, oe, "disk_number", &t.disc_no);
            if (t.disc_no <= 0) t.disc_no = 1;
            j_str_top_in(p, oe, "title", t.title, sizeof(t.title));
            j_int_top_in(p, oe, "duration", &t.duration_s);
            if (t.duration_s < 0) t.duration_s = 0;
            const char *ao = j_find_top_val(p, oe, "artist");
            if (ao && *ao == '{') {
                const char *ae = find_matching_delim(ao, oe, '{', '}');
                if (ae) j_str_top_in(ao, ae, "name", t.artist, sizeof(t.artist));
            }
            if (t.title[0]) out[cnt++] = t;
            p = oe + 1;
        }
        free(raw);
    } else if (strcasecmp(source, "itunes") == 0) {
        if (!valid_digits_id(ref_id, 20)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://itunes.apple.com";
        char url[512];
        snprintf(url, sizeof(url), "%s/lookup?id=%s&entity=song&limit=200", base, ref_id);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;
        const char *js = (const char *)raw, *jend = js + rlen;
        const char *ap = strstr(js, "\"results\"");
        if (ap) ap = strchr(ap, '[');
        const char *ae = (ap && ap < jend) ? find_matching_delim(ap, jend, '[', ']') : NULL;
        int seq = 0;
        for (const char *p = ap ? ap + 1 : NULL; p && ae && p < ae && cnt < max_out; ) {
            while (p < ae && *p != '{' && *p != ']') p++;
            if (p >= ae || *p != '{') break;
            const char *oe = find_matching_delim(p, ae, '{', '}');
            if (!oe) break;
            char wt[24] = "";
            j_str_top_in(p, oe, "wrapperType", wt, sizeof(wt));
            if (strcmp(wt, "track") == 0) {
                seq++;
                korra_meta_track_t t;
                memset(&t, 0, sizeof(t));
                t.disc_no = 1;
                if (!j_int_top_in(p, oe, "trackNumber", &t.track_no) || t.track_no <= 0) t.track_no = seq;
                (void)j_int_top_in(p, oe, "discNumber", &t.disc_no);
                if (t.disc_no <= 0) t.disc_no = 1;
                j_str_top_in(p, oe, "trackName", t.title, sizeof(t.title));
                j_str_top_in(p, oe, "artistName", t.artist, sizeof(t.artist));
                long long ms = 0;
                if (j_i64_top_in(p, oe, "trackTimeMillis", &ms) && ms > 0)
                    t.duration_s = (int)((ms + 500) / 1000);
                if (t.title[0]) out[cnt++] = t;
            }
            p = oe + 1;
        }
        free(raw);
    } else if (strcasecmp(source, "bandcamp") == 0) {
        long long bid = 0, aid = 0;
        if (!parse_bc_ref(ref_id, &bid, &aid)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://bandcamp.com";
        char url[512];
        snprintf(url, sizeof(url), "%s/api/mobile/24/tralbum_details?band_id=%lld&tralbum_type=a&tralbum_id=%lld",
                 base, bid, aid);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;
        const char *js = (const char *)raw, *jend = js + rlen;
        const char *root = strchr(js, '{');
        const char *rend = root ? find_matching_delim(root, jend, '{', '}') : NULL;
        char alb_artist[128] = "";
        if (root && rend) {
            if (!j_str_top_in(root, rend, "tralbum_artist", alb_artist, sizeof(alb_artist)) || !alb_artist[0]) {
                const char *bo = j_find_top_val(root, rend, "band");
                if (bo && *bo == '{') {
                    const char *be = find_matching_delim(bo, rend, '{', '}');
                    if (be) j_str_top_in(bo, be, "name", alb_artist, sizeof(alb_artist));
                }
            }
            const char *ta = j_find_top_val(root, rend, "tracks");
            if (ta && *ta == '[') {
                const char *tae = find_matching_delim(ta, rend, '[', ']');
                int seq = 0;
                for (const char *p = ta + 1; tae && p < tae && cnt < max_out; ) {
                    while (p < tae && *p != '{' && *p != ']') p++;
                    if (p >= tae || *p != '{') break;
                    const char *oe = find_matching_delim(p, tae, '{', '}');
                    if (!oe) break;
                    seq++;
                    korra_meta_track_t t;
                    memset(&t, 0, sizeof(t));
                    t.disc_no = 1;
                    if (!j_int_top_in(p, oe, "track_num", &t.track_no) || t.track_no <= 0) t.track_no = seq;
                    j_str_top_in(p, oe, "title", t.title, sizeof(t.title));
                    if (!j_str_top_in(p, oe, "band_name", t.artist, sizeof(t.artist)) || !t.artist[0])
                        snprintf(t.artist, sizeof(t.artist), "%s", alb_artist);
                    double dur = 0.0;
                    if (j_double_top_in(p, oe, "duration", &dur) && dur > 0.0)
                        t.duration_s = (int)(dur + 0.5);
                    if (t.title[0]) out[cnt++] = t;
                    p = oe + 1;
                }
            }
        }
        free(raw);
    } else if (strcasecmp(source, "freedb") == 0 || strcasecmp(source, "gnudb") == 0) {
        char cat[24], did[24];
        if (!parse_freedb_ref(ref_id, cat, did)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "http://gnudb.gnudb.org";
        char url[512];
        snprintf(url, sizeof(url),
                 "%.240s/~cddb/cddb.cgi?cmd=cddb+read+%s+%s&hello=korra+korraos.local+KorraOS+1.0&proto=6",
                 base, cat, did);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, NULL, 256 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) return 0;
        long offsets[200];
        size_t off_cnt = 0;
        bool in_offsets = false;
        int disc_len_s = 0;
        int max_idx = -1;
        memset(out, 0, max_out * sizeof(*out));
        char *lsave = NULL;
        for (char *ln = strtok_r((char *)raw, "\r\n", &lsave); ln; ln = strtok_r(NULL, "\r\n", &lsave)) {
            if (strcmp(ln, ".") == 0) break;
            if (ln[0] == '#') {
                if (strstr(ln, "Track frame offsets")) { in_offsets = true; continue; }
                const char *dlp = strstr(ln, "Disc length:");
                if (dlp) {
                    in_offsets = false;
                    disc_len_s = atoi(dlp + 12);
                    continue;
                }
                if (in_offsets) {
                    const char *q = ln + 1;
                    while (*q == ' ' || *q == '\t') q++;
                    if (isdigit((unsigned char)*q) && off_cnt < 200) offsets[off_cnt++] = strtol(q, NULL, 10);
                    else if (*q != '\0') in_offsets = false;
                }
                continue;
            }
            if (strncmp(ln, "TTITLE", 6) == 0 && isdigit((unsigned char)ln[6])) {
                char *eqp = NULL;
                long idx = strtol(ln + 6, &eqp, 10);
                if (eqp && *eqp == '=' && idx >= 0 && (size_t)idx < max_out) {
                    size_t cur_l = strlen(out[idx].title);
                    snprintf(out[idx].title + cur_l, sizeof(out[idx].title) - cur_l, "%s", eqp + 1);
                    out[idx].track_no = (int)idx + 1;
                    out[idx].disc_no = 1;
                    if ((int)idx > max_idx) max_idx = (int)idx;
                }
            }
        }
        free(raw);
        if (max_idx >= 0) {
            size_t total_t = (size_t)max_idx + 1;
            for (size_t i = 0; i < total_t; i++) {
                int ds = 0;
                if (i < off_cnt) {
                    if (i + 1 < off_cnt && offsets[i + 1] > offsets[i])
                        ds = (int)((offsets[i + 1] - offsets[i] + 37) / 75);
                    else if (i + 1 == off_cnt && disc_len_s > 0)
                        ds = disc_len_s - (int)((offsets[i] + 37) / 75);
                    if (ds < 0 || ds > 36000) ds = 0;
                }
                out[i].duration_s = ds;
                if (out[i].track_no == 0) { out[i].track_no = (int)i + 1; out[i].disc_no = 1; }
                if (out[i].title[0]) {
                    if (cnt != i) out[cnt] = out[i];
                    cnt++;
                }
            }
        }
    } else if (strcasecmp(source, "discogs") == 0) {
        if (!valid_digits_id(ref_id, 20)) { snprintf(err_out, esz, "invalid_ref_id"); return 0; }
        if ((!discogs_token || !discogs_token[0]) && (!api_base_override || !api_base_override[0])) {
            snprintf(err_out, esz, "discogs_token_required");
            return 0;
        }
        const char *base = (api_base_override && api_base_override[0]) ? api_base_override : "https://api.discogs.com";
        char url[512], hdr[320] = "";
        snprintf(url, sizeof(url), "%s/releases/%s", base, ref_id);
        if (discogs_token && discogs_token[0])
            snprintf(hdr, sizeof(hdr), "Authorization: Discogs token=%s\r\n", discogs_token);
        size_t rlen = 0;
        uint8_t *raw = http_get_raw(url, hdr[0] ? hdr : NULL, 512 * 1024, &rlen, NULL, 0, err_out, esz);
        if (!raw) {
            if (strcmp(err_out, "http_401") == 0)
                snprintf(err_out, esz, "%s", (discogs_token && discogs_token[0]) ? "discogs_invalid_token" : "discogs_token_required");
            return 0;
        }
        const char *js = (const char *)raw, *jend = js + rlen;
        const char *root = strchr(js, '{');
        const char *rend = root ? find_matching_delim(root, jend, '{', '}') : NULL;
        int seq = 0;
        if (root && rend) {
            const char *tl = j_find_top_val(root, rend, "tracklist");
            if (tl && *tl == '[') {
                const char *tle = find_matching_delim(tl, rend, '[', ']');
                for (const char *p = tl + 1; tle && p < tle && cnt < max_out; ) {
                    while (p < tle && *p != '{' && *p != ']') p++;
                    if (p >= tle || *p != '{') break;
                    const char *oe = find_matching_delim(p, tle, '{', '}');
                    if (!oe) break;
                    char tp[24] = "";
                    j_str_top_in(p, oe, "type_", tp, sizeof(tp));
                    if (strcmp(tp, "heading") == 0) {
                        p = oe + 1;
                        continue;
                    }
                    if (strcmp(tp, "index") == 0) {
                        const char *st = j_find_top_val(p, oe, "sub_tracks");
                        if (st && *st == '[') {
                            const char *ste = find_matching_delim(st, oe, '[', ']');
                            for (const char *sp = st + 1; ste && sp < ste && cnt < max_out; ) {
                                while (sp < ste && *sp != '{' && *sp != ']') sp++;
                                if (sp >= ste || *sp != '{') break;
                                const char *soe = find_matching_delim(sp, ste, '{', '}');
                                if (!soe) break;
                                korra_meta_track_t t;
                                parse_discogs_track_obj(sp, soe, &t, &seq);
                                if (t.title[0]) out[cnt++] = t;
                                sp = soe + 1;
                            }
                            p = oe + 1;
                            continue;
                        }
                    }
                    korra_meta_track_t t;
                    parse_discogs_track_obj(p, oe, &t, &seq);
                    if (t.title[0]) out[cnt++] = t;
                    p = oe + 1;
                }
            }
        }
        free(raw);
    } else {
        snprintf(err_out, esz, "unknown_source");
        return 0;
    }

    if (cnt > 1) qsort(out, cnt, sizeof(korra_meta_track_t), cmp_meta_tracks);
    return cnt;
}

/* ---- ListenBrainz API v1 Native Scrobbling Client ---- */

static void lb_zero_mem(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static bool lb_json_bool_true(const char *js, const char *key) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return strncmp(p, "true", 4) == 0;
}

bool korra_lb_validate_token(const char *api_base_override, const char *token,
                             char *user_out, size_t usz, char *err_out, size_t esz) {
    if (user_out && usz) user_out[0] = '\0';
    if (err_out && esz) err_out[0] = '\0';
    if (!token || !token[0]) {
        if (err_out && esz) snprintf(err_out, esz, "empty_token");
        return false;
    }
    char url[640], hdr[320];
    if (api_base_override && api_base_override[0])
        snprintf(url, sizeof(url), "%.500s/lb-api/1/validate-token", api_base_override);
    else
        snprintf(url, sizeof(url), "https://api.listenbrainz.org/1/validate-token");
    snprintf(hdr, sizeof(hdr), "Authorization: Token %.191s\r\n", token);

    size_t rlen = 0;
    int code = 0;
    char lerr[96] = "";
    uint8_t *raw = http_req_raw("GET", url, hdr, NULL, 0, 16384, &rlen, &code, NULL, 0, lerr, sizeof(lerr));
    lb_zero_mem(hdr, sizeof(hdr));
    if (!raw) {
        if (code == 401 || code == 403) {
            if (err_out && esz) snprintf(err_out, esz, "invalid_token");
        } else if (err_out && esz) {
            snprintf(err_out, esz, "%s", lerr[0] ? lerr : "network_error");
        }
        return false;
    }
    const char *js = (const char *)raw;
    const char *end = js + rlen;
    bool valid = lb_json_bool_true(js, "valid");
    char uname[96] = "";
    if (valid) (void)j_str_in(js, end, "user_name", uname, sizeof(uname));
    free(raw);
    if (!valid || !uname[0]) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_token");
        return false;
    }
    if (user_out && usz) snprintf(user_out, usz, "%s", uname);
    return true;
}

int korra_lb_submit_json(const char *api_base_override, const char *token,
                         const char *json_body, size_t body_len,
                         char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    if (!token || !token[0] || !json_body || body_len == 0) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_args");
        return -1;
    }
    char url[640], hdr[384];
    if (api_base_override && api_base_override[0])
        snprintf(url, sizeof(url), "%.500s/lb-api/1/submit-listens", api_base_override);
    else
        snprintf(url, sizeof(url), "https://api.listenbrainz.org/1/submit-listens");
    snprintf(hdr, sizeof(hdr),
             "Authorization: Token %.191s\r\n"
             "Content-Type: application/json\r\n", token);

    size_t rlen = 0;
    int code = 0;
    char lerr[96] = "";
    uint8_t *raw = http_req_raw("POST", url, hdr, (const uint8_t *)json_body, body_len,
                                16384, &rlen, &code, NULL, 0, lerr, sizeof(lerr));
    lb_zero_mem(hdr, sizeof(hdr));
    free(raw);
    if (code > 0) {
        if (code < 200 || code >= 300) {
            if (err_out && esz) {
                if (code == 401 || code == 403) snprintf(err_out, esz, "invalid_token");
                else snprintf(err_out, esz, "http_%d", code);
            }
        }
        return code;
    }
    if (err_out && esz) snprintf(err_out, esz, "%s", lerr[0] ? lerr : "network_error");
    return -1;
}

/* ---- Last.fm API 2.0 Native Scrobbling Client ---- */

typedef struct {
    char  *b;
    size_t len;
    size_t cap;
    bool   oom;
} lfm_buf_t;

static void lfm_buf_append(lfm_buf_t *sb, const char *s, size_t n) {
    if (sb->oom || !s || n == 0) return;
    if (sb->len + n + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 512;
        while (nc < sb->len + n + 1) nc *= 2;
        char *nb = realloc(sb->b, nc);
        if (!nb) { sb->oom = true; return; }
        sb->b = nb;
        sb->cap = nc;
    }
    if (!sb->b) { sb->oom = true; return; }
    memcpy(sb->b + sb->len, s, n);
    sb->len += n;
    sb->b[sb->len] = '\0';
}

static void lfm_buf_puts(lfm_buf_t *sb, const char *s) {
    if (s) lfm_buf_append(sb, s, strlen(s));
}

static void lfm_buf_append_urlenc(lfm_buf_t *sb, const char *s) {
    static const char hx[] = "0123456789ABCDEF";
    if (!s || sb->oom) return;
    for (const unsigned char *p = (const unsigned char *)s; *p && !sb->oom; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            char c = (char)*p;
            lfm_buf_append(sb, &c, 1);
        } else {
            char enc[3] = { '%', hx[*p >> 4], hx[*p & 0xF] };
            lfm_buf_append(sb, enc, 3);
        }
    }
}

typedef struct {
    const char *k;
    const char *v;
} lfm_kv_t;

static int cmp_lfm_kv(const void *a, const void *b) {
    const lfm_kv_t *ka = (const lfm_kv_t *)a;
    const lfm_kv_t *kb = (const lfm_kv_t *)b;
    return strcmp(ka->k, kb->k);
}

static uint8_t *lfm_api_post(const char *api_base_override,
                             lfm_kv_t *params, size_t nparams,
                             const char *api_secret,
                             size_t *out_len, int *http_code_out,
                             char *err_out, size_t esz) {
    if (out_len) *out_len = 0;
    if (http_code_out) *http_code_out = 0;
    if (err_out && esz) err_out[0] = '\0';
    if (!params || nparams == 0 || !api_secret || !api_secret[0]) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_args");
        return NULL;
    }

    qsort(params, nparams, sizeof(lfm_kv_t), cmp_lfm_kv);

    /* Last.fm api_sig = md5(sorted(raw_k + raw_v) + api_secret) */
    lfm_buf_t sig_in = {0};
    lfm_buf_t form = {0};
    for (size_t i = 0; i < nparams; i++) {
        lfm_buf_puts(&sig_in, params[i].k);
        lfm_buf_puts(&sig_in, params[i].v);
        if (i > 0) lfm_buf_puts(&form, "&");
        lfm_buf_append_urlenc(&form, params[i].k);
        lfm_buf_puts(&form, "=");
        lfm_buf_append_urlenc(&form, params[i].v);
    }
    lfm_buf_puts(&sig_in, api_secret);
    if (sig_in.oom || form.oom || !sig_in.b || !form.b) {
        if (sig_in.b) { lb_zero_mem(sig_in.b, sig_in.cap); free(sig_in.b); }
        if (form.b) { lb_zero_mem(form.b, form.cap); free(form.b); }
        if (err_out && esz) snprintf(err_out, esz, "oom");
        return NULL;
    }
    char sig_hex[33];
    korra_md5_hex_digest(sig_in.b, sig_in.len, sig_hex);
    lb_zero_mem(sig_in.b, sig_in.cap);
    free(sig_in.b);

    lfm_buf_puts(&form, "&api_sig=");
    lfm_buf_puts(&form, sig_hex);
    lfm_buf_puts(&form, "&format=json");
    if (form.oom) {
        lb_zero_mem(form.b, form.cap);
        free(form.b);
        if (err_out && esz) snprintf(err_out, esz, "oom");
        return NULL;
    }

    char url[640];
    if (api_base_override && api_base_override[0])
        snprintf(url, sizeof(url), "%.500s/lfm-api/2.0/", api_base_override);
    else
        snprintf(url, sizeof(url), "https://ws.audioscrobbler.com/2.0/");

    const char *hdr = "Content-Type: application/x-www-form-urlencoded\r\n";
    uint8_t *raw = http_req_raw_ex("POST", url, hdr,
                                   (const uint8_t *)form.b, form.len,
                                   65536, out_len, http_code_out, NULL, 0, true, NULL, err_out, esz);
    lb_zero_mem(form.b, form.cap);
    free(form.b);
    return raw;
}

static int lfm_classify_api_error(int lfm_err, int http_code, const char *msg, char *err_out, size_t esz) {
    if (lfm_err == 9) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_session_key");
        return 401;
    }
    if (lfm_err == 10 || lfm_err == 26) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_api_key");
        return 401;
    }
    if (lfm_err == 13) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_signature");
        return 401;
    }
    if (lfm_err == 4) {
        if (err_out && esz) snprintf(err_out, esz, "auth_failed");
        return 401;
    }
    if (lfm_err == 6) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_params");
        return 400;
    }
    if (lfm_err == 29 || http_code == 429) {
        if (err_out && esz) snprintf(err_out, esz, "rate_limited");
        return 429;
    }
    if (lfm_err == 8 || lfm_err == 11 || lfm_err == 16 || http_code >= 500) {
        if (err_out && esz) snprintf(err_out, esz, "lastfm_temp_err_%d", lfm_err ? lfm_err : http_code);
        return 503;
    }
    if (lfm_err > 0) {
        if (err_out && esz) {
            if (msg && msg[0]) snprintf(err_out, esz, "lfm_%d: %.70s", lfm_err, msg);
            else snprintf(err_out, esz, "lfm_err_%d", lfm_err);
        }
        return (http_code >= 400 && http_code < 500) ? http_code : 400;
    }
    if (http_code >= 400) {
        if (err_out && esz) snprintf(err_out, esz, "http_%d", http_code);
        return http_code;
    }
    return 200;
}

bool korra_lfm_get_token(const char *api_base_override,
                         const char *api_key, const char *api_secret,
                         char *token_out, size_t tsz,
                         char *err_out, size_t esz) {
    if (token_out && tsz) token_out[0] = '\0';
    if (err_out && esz) err_out[0] = '\0';
    if (!api_key || !api_key[0] || !api_secret || !api_secret[0]) {
        if (err_out && esz) snprintf(err_out, esz, "missing_api_credentials");
        return false;
    }
    lfm_kv_t kv[2] = {
        { "api_key", api_key },
        { "method", "auth.getToken" }
    };
    size_t rlen = 0;
    int hcode = 0;
    uint8_t *raw = lfm_api_post(api_base_override, kv, 2, api_secret, &rlen, &hcode, err_out, esz);
    if (!raw) return false;

    const char *js = (const char *)raw;
    const char *end = js + rlen;
    int lerr = 0;
    if (j_int_in(js, end, "error", &lerr) && lerr != 0) {
        char msg[96] = "";
        (void)j_str_in(js, end, "message", msg, sizeof(msg));
        (void)lfm_classify_api_error(lerr, hcode, msg, err_out, esz);
        free(raw);
        return false;
    }
    char tok[96] = "";
    bool got = j_str_in(js, end, "token", tok, sizeof(tok)) && tok[0] != '\0';
    free(raw);
    if (!got) {
        if (err_out && esz) snprintf(err_out, esz, hcode >= 400 ? "http_error" : "missing_token");
        return false;
    }
    if (token_out && tsz) snprintf(token_out, tsz, "%s", tok);
    return true;
}

int korra_lfm_get_session(const char *api_base_override,
                          const char *api_key, const char *api_secret,
                          const char *token,
                          char *sk_out, size_t sksz,
                          char *user_out, size_t usz,
                          char *err_out, size_t esz) {
    if (sk_out && sksz) sk_out[0] = '\0';
    if (user_out && usz) user_out[0] = '\0';
    if (err_out && esz) err_out[0] = '\0';
    if (!api_key || !api_key[0] || !api_secret || !api_secret[0] || !token || !token[0]) {
        if (err_out && esz) snprintf(err_out, esz, "missing_params");
        return -1;
    }
    lfm_kv_t kv[3] = {
        { "api_key", api_key },
        { "method", "auth.getSession" },
        { "token", token }
    };
    size_t rlen = 0;
    int hcode = 0;
    uint8_t *raw = lfm_api_post(api_base_override, kv, 3, api_secret, &rlen, &hcode, err_out, esz);
    if (!raw) return -1;

    const char *js = (const char *)raw;
    const char *end = js + rlen;
    int lerr = 0;
    if (j_int_in(js, end, "error", &lerr) && lerr != 0) {
        if (lerr == 14) {
            /* Error 14: Token has not been authorized yet — keep polling */
            free(raw);
            return 0;
        }
        char msg[96] = "";
        (void)j_str_in(js, end, "message", msg, sizeof(msg));
        if (lerr == 15) {
            if (err_out && esz) snprintf(err_out, esz, "token_expired");
        } else {
            (void)lfm_classify_api_error(lerr, hcode, msg, err_out, esz);
        }
        free(raw);
        return -1;
    }
    const char *sp = strstr(js, "\"session\"");
    const char *scan = sp ? sp : js;
    char sk[96] = "", uname[96] = "";
    bool ok = j_str_in(scan, end, "key", sk, sizeof(sk)) && sk[0] != '\0';
    (void)j_str_in(scan, end, "name", uname, sizeof(uname));
    free(raw);
    if (!ok) {
        if (err_out && esz) snprintf(err_out, esz, "missing_session_key");
        return -1;
    }
    if (sk_out && sksz) snprintf(sk_out, sksz, "%s", sk);
    if (user_out && usz) snprintf(user_out, usz, "%s", uname);
    lb_zero_mem(sk, sizeof(sk));
    return 1;
}

int korra_lfm_update_now_playing(const char *api_base_override,
                                 const char *api_key, const char *api_secret, const char *sk,
                                 const korra_lfm_item_t *item,
                                 char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    if (!api_key || !api_key[0] || !api_secret || !api_secret[0] || !sk || !sk[0] ||
        !item || !item->artist[0] || !item->title[0]) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_args");
        return -1;
    }
    lfm_kv_t kv[8];
    size_t nk = 0;
    char dur_s[24] = "", trk_s[16] = "";
    kv[nk++] = (lfm_kv_t){ "api_key", api_key };
    kv[nk++] = (lfm_kv_t){ "artist", item->artist };
    kv[nk++] = (lfm_kv_t){ "method", "track.updateNowPlaying" };
    kv[nk++] = (lfm_kv_t){ "sk", sk };
    kv[nk++] = (lfm_kv_t){ "track", item->title };
    if (item->album[0]) kv[nk++] = (lfm_kv_t){ "album", item->album };
    if (item->dur_s > 0) {
        snprintf(dur_s, sizeof(dur_s), "%u", (unsigned)item->dur_s);
        kv[nk++] = (lfm_kv_t){ "duration", dur_s };
    }
    if (item->track_no > 0) {
        snprintf(trk_s, sizeof(trk_s), "%u", (unsigned)item->track_no);
        kv[nk++] = (lfm_kv_t){ "trackNumber", trk_s };
    }
    size_t rlen = 0;
    int hcode = 0;
    uint8_t *raw = lfm_api_post(api_base_override, kv, nk, api_secret, &rlen, &hcode, err_out, esz);
    if (!raw) return -1;
    const char *js = (const char *)raw;
    const char *end = js + rlen;
    int lerr = 0;
    char msg[96] = "";
    if (j_int_in(js, end, "error", &lerr) && lerr != 0)
        (void)j_str_in(js, end, "message", msg, sizeof(msg));
    free(raw);
    return lfm_classify_api_error(lerr, hcode, msg, err_out, esz);
}

int korra_lfm_scrobble_batch(const char *api_base_override,
                             const char *api_key, const char *api_secret, const char *sk,
                             const korra_lfm_item_t *items, size_t count,
                             char *err_out, size_t esz) {
    if (err_out && esz) err_out[0] = '\0';
    if (!api_key || !api_key[0] || !api_secret || !api_secret[0] || !sk || !sk[0] ||
        !items || count == 0 || count > 50) {
        if (err_out && esz) snprintf(err_out, esz, "invalid_args");
        return -1;
    }

    /* Up to 6 params per item (50 * 6 = 300) + 3 fixed params = 303 */
    lfm_kv_t *kv = calloc(count * 6 + 4, sizeof(lfm_kv_t));
    char (*kbuf)[32] = calloc(count * 6, sizeof(*kbuf));
    char (*vbuf)[32] = calloc(count * 3, sizeof(*vbuf)); /* timestamp, duration, trackNumber */
    if (!kv || !kbuf || !vbuf) {
        free(kv); free(kbuf); free(vbuf);
        if (err_out && esz) snprintf(err_out, esz, "oom");
        return -1;
    }

    size_t nk = 0, ki = 0, vi = 0;
    kv[nk++] = (lfm_kv_t){ "api_key", api_key };
    kv[nk++] = (lfm_kv_t){ "method", "track.scrobble" };
    kv[nk++] = (lfm_kv_t){ "sk", sk };

    for (size_t i = 0; i < count; i++) {
        snprintf(kbuf[ki], sizeof(kbuf[ki]), "artist[%zu]", i);
        kv[nk++] = (lfm_kv_t){ kbuf[ki++], items[i].artist };

        snprintf(kbuf[ki], sizeof(kbuf[ki]), "track[%zu]", i);
        kv[nk++] = (lfm_kv_t){ kbuf[ki++], items[i].title };

        snprintf(kbuf[ki], sizeof(kbuf[ki]), "timestamp[%zu]", i);
        snprintf(vbuf[vi], sizeof(vbuf[vi]), "%lld", (long long)items[i].listened_at);
        kv[nk++] = (lfm_kv_t){ kbuf[ki++], vbuf[vi++] };

        if (items[i].album[0]) {
            snprintf(kbuf[ki], sizeof(kbuf[ki]), "album[%zu]", i);
            kv[nk++] = (lfm_kv_t){ kbuf[ki++], items[i].album };
        }
        if (items[i].dur_s > 0) {
            snprintf(kbuf[ki], sizeof(kbuf[ki]), "duration[%zu]", i);
            snprintf(vbuf[vi], sizeof(vbuf[vi]), "%u", (unsigned)items[i].dur_s);
            kv[nk++] = (lfm_kv_t){ kbuf[ki++], vbuf[vi++] };
        }
        if (items[i].track_no > 0) {
            snprintf(kbuf[ki], sizeof(kbuf[ki]), "trackNumber[%zu]", i);
            snprintf(vbuf[vi], sizeof(vbuf[vi]), "%u", (unsigned)items[i].track_no);
            kv[nk++] = (lfm_kv_t){ kbuf[ki++], vbuf[vi++] };
        }
    }

    size_t rlen = 0;
    int hcode = 0;
    uint8_t *raw = lfm_api_post(api_base_override, kv, nk, api_secret, &rlen, &hcode, err_out, esz);
    free(kv); free(kbuf); free(vbuf);
    if (!raw) return -1;

    const char *js = (const char *)raw;
    const char *end = js + rlen;
    int lerr = 0;
    char msg[96] = "";
    if (j_int_in(js, end, "error", &lerr) && lerr != 0)
        (void)j_str_in(js, end, "message", msg, sizeof(msg));
    free(raw);
    return lfm_classify_api_error(lerr, hcode, msg, err_out, esz);
}

#include "korra_music_enrich.inc"
