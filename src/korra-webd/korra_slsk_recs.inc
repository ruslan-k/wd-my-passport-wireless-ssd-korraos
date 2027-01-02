/* KorraOS Soulseek Last.fm Recommendations Engine
 *
 * Uses official Last.fm API 2.0 (user.getTopAlbums, user.getTopArtists,
 * artist.getTopAlbums, artist.getSimilar) to build two recommendation feeds:
 *   1. "familiar": top releases by artists you already scrobble, excluding
 *      anything scrobbled or already present in ~/Music, ~/Downloads/Soulseek,
 *      or Soulseek .incomplete.
 *   2. "similar": top releases by artists similar to your top artists.
 *
 * Deduplication uses Unicode NFD/combining-mark stripping, Latin diacritic &
 * ligature folding, Greek/stylized & archaic Cyrillic folding, per-word
 * mixed-script homoglyph repair, canonical Cyrillic->Latin transliteration,
 * edition/format/year stripping, bilingual parenthetical alt-titles,
 * collaboration splitting, bounded Levenshtein fuzzy matching, and a
 * self-titled-safe folder-path fallback.
 */

#ifndef KORRA_SLSK_RECS_INC
#define KORRA_SLSK_RECS_INC

#define SREC_MAX_OWNED       32768
#define SREC_MAX_SCROBBLED   2048
#define SREC_F_FOLDER_ONLY   0x01
#define SREC_F_SLSK_DIR      0x02
#define SREC_MAX_ARTISTS     32
#define SREC_MAX_SIMILAR     128
#define SREC_MAX_ITEMS       60
#define SREC_MAX_DISMISSED   512
#define SREC_STATUS_PATH     "/run/korra-slsk-recs.status"

static pid_t g_slsk_recs_pid = -1;

static void srec_trim(char *s) {
    if (!s) return;
    size_t l = strlen(s);
    while (l > 0 && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '\r' || s[l - 1] == '\n')) s[--l] = '\0';
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') i++;
    if (i > 0) memmove(s, s + i, l - i + 1);
}

/* ---- UTF-8 & JSON String Helpers ---- */

static size_t srec_utf8_decode(const char *s, size_t len, uint32_t *cp_out) {
    if (!len) { *cp_out = 0; return 0; }
    unsigned char b0 = (unsigned char)s[0];
    if (b0 < 0x80) { *cp_out = b0; return 1; }
    if ((b0 & 0xE0) == 0xC0 && len >= 2) {
        unsigned char b1 = (unsigned char)s[1];
        if ((b1 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(b0 & 0x1F) << 6) | (uint32_t)(b1 & 0x3F);
            if (cp >= 0x80) { *cp_out = cp; return 2; }
        }
    } else if ((b0 & 0xF0) == 0xE0 && len >= 3) {
        unsigned char b1 = (unsigned char)s[1], b2 = (unsigned char)s[2];
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)(b1 & 0x3F) << 6) | (uint32_t)(b2 & 0x3F);
            if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) { *cp_out = cp; return 3; }
        }
    } else if ((b0 & 0xF8) == 0xF0 && len >= 4) {
        unsigned char b1 = (unsigned char)s[1], b2 = (unsigned char)s[2], b3 = (unsigned char)s[3];
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 && (b3 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(b0 & 0x07) << 18) | ((uint32_t)(b1 & 0x3F) << 12) |
                          ((uint32_t)(b2 & 0x3F) << 6) | (uint32_t)(b3 & 0x3F);
            if (cp >= 0x10000 && cp <= 0x10FFFF) { *cp_out = cp; return 4; }
        }
    }
    *cp_out = b0;
    return 1;
}

static size_t srec_utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static int srec_hex4(const char *p, const char *end, uint32_t *val) {
    if (p + 4 > end) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
        else return 0;
    }
    *val = v;
    return 1;
}

/* Decode a JSON string value (unescaping \uXXXX including surrogate pairs) */
static const char *srec_j_read_str(const char *p, const char *end, char *out, size_t osz) {
    if (!p || p >= end || *p != '"') return NULL;
    p++;
    size_t w = 0;
    while (p < end && *p != '"') {
        if (*p == '\\' && p + 1 < end) {
            p++;
            char c = *p++;
            if (c == 'u') {
                uint32_t cp = 0;
                if (srec_hex4(p, end, &cp)) {
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                        uint32_t lo = 0;
                        if (srec_hex4(p + 2, end, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                            p += 6;
                        }
                    }
                    char u[4];
                    size_t ul = srec_utf8_encode(cp, u);
                    if (osz && w + ul < osz) { memcpy(out + w, u, ul); w += ul; }
                }
                continue;
            }
            char ch = c;
            if (c == 'n') ch = '\n';
            else if (c == 'r') ch = '\r';
            else if (c == 't') ch = '\t';
            else if (c == 'b') ch = '\b';
            else if (c == 'f') ch = '\f';
            if (osz && w + 1 < osz) out[w++] = ch;
        } else {
            if (osz && w + 1 < osz) out[w++] = *p;
            p++;
        }
    }
    if (osz) out[w < osz ? w : osz - 1] = '\0';
    return (p < end && *p == '"') ? p + 1 : NULL;
}

static bool srec_j_str(const char *obj, const char *obj_end, const char *key, char *out, size_t osz) {
    if (osz) out[0] = '\0';
    if (!obj || !obj_end || obj >= obj_end || !key) return false;
    const char *p = vj_skip_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return false;
    p = vj_skip_ws(p + 1, obj_end);
    while (p < obj_end && *p != '}') {
        char k[96];
        const char *kp = srec_j_read_str(p, obj_end, k, sizeof(k));
        if (!kp) return false;
        p = vj_skip_ws(kp, obj_end);
        if (p >= obj_end || *p != ':') return false;
        p = vj_skip_ws(p + 1, obj_end);
        const char *ve = vj_skip_val(p, obj_end);
        if (!ve) return false;
        if (strcmp(k, key) == 0) {
            if (*p == '"') return srec_j_read_str(p, obj_end, out, osz) != NULL;
            if (osz) {
                size_t l = (size_t)(ve - p);
                if (l >= osz) l = osz - 1;
                memcpy(out, p, l);
                out[l] = '\0';
            }
            return true;
        }
        p = vj_skip_ws(ve, obj_end);
        if (p < obj_end && *p == ',') p = vj_skip_ws(p + 1, obj_end);
        else break;
    }
    return false;
}

static bool srec_j_num(const char *obj, const char *obj_end, const char *key, double *val_out) {
    char buf[48] = "";
    if (!srec_j_str(obj, obj_end, key, buf, sizeof(buf)) || !buf[0]) return false;
    *val_out = strtod(buf, NULL);
    return true;
}

static const char *srec_j_find_val(const char *obj, const char *obj_end, const char *key, const char **ve_out) {
    if (!obj || !obj_end || obj >= obj_end) return NULL;
    const char *p = vj_skip_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return NULL;
    p = vj_skip_ws(p + 1, obj_end);
    while (p < obj_end && *p != '}') {
        char k[96];
        const char *kp = srec_j_read_str(p, obj_end, k, sizeof(k));
        if (!kp) return NULL;
        p = vj_skip_ws(kp, obj_end);
        if (p >= obj_end || *p != ':') return NULL;
        p = vj_skip_ws(p + 1, obj_end);
        const char *ve = vj_skip_val(p, obj_end);
        if (!ve) return NULL;
        if (strcmp(k, key) == 0) {
            if (ve_out) *ve_out = ve;
            return p;
        }
        p = vj_skip_ws(ve, obj_end);
        if (p < obj_end && *p == ',') p = vj_skip_ws(p + 1, obj_end);
        else break;
    }
    return NULL;
}

/* ---- Unicode Folding, Homoglyph Repair & Canonical Transliteration ---- */

static bool srec_is_combining_or_zw(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1AB0 && cp <= 0x1AFF) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp >= 0xFE20 && cp <= 0xFE2F) ||
           (cp >= 0x200B && cp <= 0x200F) ||
           cp == 0xFEFF || cp == 0x00AD;
}

/* Map non-ASCII Latin, Greek/math homoglyphs, and archaic Cyrillic to base chars.
 * Returns static ASCII/UTF-8 replacement string, or NULL if unhandled. */
static const char *srec_fold_cp(uint32_t cp, uint32_t *cyr_out) {
    if (cyr_out) *cyr_out = 0;

    /* Latin-1 Supplement + Latin Extended-A/B */
    switch (cp) {
        case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5:
        case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5:
        case 0x0100: case 0x0101: case 0x0102: case 0x0103: case 0x0104: case 0x0105:
        case 0x01CD: case 0x01CE: case 0x01DE: case 0x01DF: case 0x01FA: case 0x01FB:
            return "a";
        case 0x00C6: case 0x00E6: case 0x01E2: case 0x01E3: case 0x01FC: case 0x01FD:
            return "ae";
        case 0x00C7: case 0x00E7: case 0x0106: case 0x0107: case 0x0108: case 0x0109:
        case 0x010A: case 0x010B: case 0x010C: case 0x010D:
            return "c";
        case 0x00D0: case 0x00F0: case 0x010E: case 0x010F: case 0x0110: case 0x0111:
            return "d";
        case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB:
        case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB:
        case 0x0112: case 0x0113: case 0x0114: case 0x0115: case 0x0116: case 0x0117:
        case 0x0118: case 0x0119: case 0x011A: case 0x011B:
            return "e";
        case 0x011C: case 0x011D: case 0x011E: case 0x011F: case 0x0120: case 0x0121:
        case 0x0122: case 0x0123:
            return "g";
        case 0x0124: case 0x0125: case 0x0126: case 0x0127:
            return "h";
        case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF:
        case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF:
        case 0x0128: case 0x0129: case 0x012A: case 0x012B: case 0x012C: case 0x012D:
        case 0x012E: case 0x012F: case 0x0130: case 0x0131: case 0x01CF: case 0x01D0:
            return "i";
        case 0x0132: case 0x0133:
            return "ij";
        case 0x0134: case 0x0135:
            return "j";
        case 0x0136: case 0x0137: case 0x0138:
            return "k";
        case 0x0139: case 0x013A: case 0x013B: case 0x013C: case 0x013D: case 0x013E:
        case 0x013F: case 0x0140: case 0x0141: case 0x0142:
            return "l";
        case 0x00D1: case 0x00F1: case 0x0143: case 0x0144: case 0x0145: case 0x0146:
        case 0x0147: case 0x0148: case 0x0149:
            return "n";
        case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: case 0x00D6: case 0x00D8:
        case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: case 0x00F6: case 0x00F8:
        case 0x014C: case 0x014D: case 0x014E: case 0x014F: case 0x0150: case 0x0151:
        case 0x01D1: case 0x01D2: case 0x01FE: case 0x01FF:
            return "o";
        case 0x0152: case 0x0153:
            return "oe";
        case 0x0154: case 0x0155: case 0x0156: case 0x0157: case 0x0158: case 0x0159:
            return "r";
        case 0x015A: case 0x015B: case 0x015C: case 0x015D: case 0x015E: case 0x015F:
        case 0x0160: case 0x0161: case 0x0218: case 0x0219:
            return "s";
        case 0x00DF: case 0x1E9E:
            return "ss";
        case 0x0162: case 0x0163: case 0x0164: case 0x0165: case 0x0166: case 0x0167:
        case 0x021A: case 0x021B:
            return "t";
        case 0x00DE: case 0x00FE:
            return "th";
        case 0x00D9: case 0x00DA: case 0x00DB: case 0x00DC:
        case 0x00F9: case 0x00FA: case 0x00FB: case 0x00FC:
        case 0x0168: case 0x0169: case 0x016A: case 0x016B: case 0x016C: case 0x016D:
        case 0x016E: case 0x016F: case 0x0170: case 0x0171: case 0x0172: case 0x0173:
        case 0x01D3: case 0x01D4:
            return "u";
        case 0x0174: case 0x0175:
            return "w";
        case 0x00DD: case 0x00FD: case 0x00FF: case 0x0176: case 0x0177: case 0x0178:
            return "y";
        case 0x0179: case 0x017A: case 0x017B: case 0x017C: case 0x017D: case 0x017E:
            return "z";
        /* Greek & stylized math homoglyphs (SΛRIN -> SARIN, Δ -> A, etc.) */
        case 0x0391: case 0x03B1: case 0x039B: case 0x03BB:
        case 0x0394: case 0x03B4: case 0x2206: case 0x0386: case 0x03AC:
            return "a";
        case 0x0392: case 0x03B2: return "b";
        case 0x0395: case 0x03B5: case 0x0388: case 0x03AD: return "e";
        case 0x0396: case 0x03B6: return "z";
        case 0x0397: case 0x03B7: case 0x0389: case 0x03AE: return "h";
        case 0x0399: case 0x03B9: case 0x038A: case 0x03AF: case 0x0390: case 0x03AA: case 0x03CA:
            return "i";
        case 0x039A: case 0x03BA: return "k";
        case 0x039C: case 0x03BC: return "m";
        case 0x039D: case 0x03BD: return "n";
        case 0x039F: case 0x03BF: case 0x03A9: case 0x03C9: case 0x0398: case 0x03B8:
        case 0x03A6: case 0x03C6: case 0x038C: case 0x03CC: case 0x038F: case 0x03CE:
            return "o";
        case 0x03A0: case 0x03C0: case 0x03A1: case 0x03C1: return "p";
        case 0x03A3: case 0x03C3: case 0x03C2: return "s";
        case 0x03A4: case 0x03C4: return "t";
        case 0x03A5: case 0x03C5: case 0x03A8: case 0x03C8: case 0x038E: case 0x03CD: case 0x03AB: case 0x03CB:
            return "y";
        case 0x03A7: case 0x03C7: return "x";
        /* Cyrillic special / archaic / extended */
        case 0x0401: case 0x0451: /* Ё/ё -> е */
        case 0x0462: case 0x0463: /* Ѣ/ѣ -> е */
        case 0x0404: case 0x0454: /* Є/є -> е */
            if (cyr_out) *cyr_out = 0x0435;
            return "";
        case 0x0419: case 0x0439: /* Й/й -> и */
        case 0x0406: case 0x0456: /* І/і -> и */
        case 0x0407: case 0x0457: /* Ї/ї -> и */
        case 0x0474: case 0x0475: /* Ѵ/ѵ -> и */
            if (cyr_out) *cyr_out = 0x0438;
            return "";
        case 0x04F0: case 0x04F1: /* Ӱ/ӱ -> у */
        case 0x040E: case 0x045E: /* Ў/ў -> у */
            if (cyr_out) *cyr_out = 0x0443;
            return "";
        case 0x0490: case 0x0491: /* Ґ/ґ -> г */
            if (cyr_out) *cyr_out = 0x0433;
            return "";
        case 0x0472: case 0x0473: /* Ѳ/ѳ -> ф */
            if (cyr_out) *cyr_out = 0x0444;
            return "";
        case 0x042A: case 0x044A: /* Ъ/ъ drop */
        case 0x042C: case 0x044C: /* Ь/ь drop */
            return "";
        default:
            break;
    }
    if (cp >= 0x0410 && cp <= 0x042F) {
        if (cyr_out) *cyr_out = cp + 0x20;
        return "";
    }
    if (cp >= 0x0430 && cp <= 0x044F) {
        if (cyr_out) *cyr_out = cp;
        return "";
    }
    return NULL;
}

static uint32_t srec_cyr_to_lat_lookalike(uint32_t cp) {
    switch (cp) {
        case 0x0430: return 'a';
        case 0x0432: return 'b';
        case 0x0435: return 'e';
        case 0x043A: return 'k';
        case 0x043C: return 'm';
        case 0x043D: return 'h';
        case 0x043E: return 'o';
        case 0x0440: return 'p';
        case 0x0441: return 'c';
        case 0x0442: return 't';
        case 0x0443: return 'y';
        case 0x0445: return 'x';
        default: return 0;
    }
}

static uint32_t srec_lat_to_cyr_lookalike(uint32_t cp) {
    switch (cp) {
        case 'a': return 0x0430;
        case 'c': return 0x0441;
        case 'e': return 0x0435;
        case 'k': return 0x043A;
        case 'm': return 0x043C;
        case 'o': return 0x043E;
        case 'p': return 0x0440;
        case 't': return 0x0442;
        case 'x': return 0x0445;
        case 'y': return 0x0443;
        default: return 0;
    }
}

/* Fold UTF-8 string into normalized lowercase base with per-word mixed-script repair. */
static void srec_norm_base(const char *src, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    if (!src || !src[0]) return;

    /* First pass: decode into words of folded codepoints (0x20 separator). */
    uint32_t cps[256];
    size_t ncp = 0;
    size_t slen = strlen(src);
    size_t i = 0;
    bool prev_sp = true;
    while (i < slen && ncp < 255) {
        uint32_t cp = 0;
        size_t adv = srec_utf8_decode(src + i, slen - i, &cp);
        i += adv;
        if (srec_is_combining_or_zw(cp)) continue;
        if (cp >= 0xFF01 && cp <= 0xFF5E) cp -= 0xFEE0;
        if (cp >= 'A' && cp <= 'Z') cp += ('a' - 'A');
        if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) {
            cps[ncp++] = cp;
            prev_sp = false;
            continue;
        }
        uint32_t cyr = 0;
        const char *rep = srec_fold_cp(cp, &cyr);
        if (rep) {
            if (cyr) {
                cps[ncp++] = cyr;
                prev_sp = false;
            } else if (rep[0]) {
                for (size_t k = 0; rep[k] && ncp < 255; k++)
                    cps[ncp++] = (unsigned char)rep[k];
                prev_sp = false;
            }
            /* empty rep with cyr==0 means dropped char (ъ/ь) */
            continue;
        }
        if (!prev_sp) {
            cps[ncp++] = ' ';
            prev_sp = true;
        }
    }
    while (ncp > 0 && cps[ncp - 1] == ' ') ncp--;

    /* Second pass: per-word mixed-script homoglyph repair */
    size_t pos = 0;
    while (pos < ncp) {
        if (cps[pos] == ' ') { pos++; continue; }
        size_t end = pos;
        int lat = 0, cyr = 0;
        while (end < ncp && cps[end] != ' ') {
            if (cps[end] >= 'a' && cps[end] <= 'z') lat++;
            else if (cps[end] >= 0x0430 && cps[end] <= 0x044F) cyr++;
            end++;
        }
        if (lat > 0 && cyr > 0) {
            if (lat >= cyr) {
                for (size_t k = pos; k < end; k++) {
                    uint32_t m = srec_cyr_to_lat_lookalike(cps[k]);
                    if (m) cps[k] = m;
                }
            } else {
                for (size_t k = pos; k < end; k++) {
                    uint32_t m = srec_lat_to_cyr_lookalike(cps[k]);
                    if (m) cps[k] = m;
                }
            }
        }
        pos = end;
    }

    size_t w = 0;
    for (size_t k = 0; k < ncp; k++) {
        char u[4];
        size_t ul = srec_utf8_encode(cps[k], u);
        if (w + ul >= osz) break;
        memcpy(out + w, u, ul);
        w += ul;
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
}

static const char *srec_cyr_translit(uint32_t cp) {
    switch (cp) {
        case 0x0430: return "a";  case 0x0431: return "b";  case 0x0432: return "v";
        case 0x0433: return "g";  case 0x0434: return "d";  case 0x0435: return "e";
        case 0x0436: return "zh"; case 0x0437: return "z";  case 0x0438: return "i";
        case 0x0439: return "i";  case 0x043A: return "k";  case 0x043B: return "l";
        case 0x043C: return "m";  case 0x043D: return "n";  case 0x043E: return "o";
        case 0x043F: return "p";  case 0x0440: return "r";  case 0x0441: return "s";
        case 0x0442: return "t";  case 0x0443: return "u";  case 0x0444: return "f";
        case 0x0445: return "h";  case 0x0446: return "c";  case 0x0447: return "ch";
        case 0x0448: return "sh"; case 0x0449: return "sh"; case 0x044B: return "i";
        case 0x044D: return "e";  case 0x044E: return "u";  case 0x044F: return "a";
        default: return NULL;
    }
}

static uint32_t srec_char_mask(const char *s, size_t max_len) {
    uint32_t m = 0;
    if (!s) return 0;
    for (size_t i = 0; i < max_len && s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'a' && c <= 'z') m |= (1u << (c - 'a'));
        else if (c >= '0' && c <= '9') m |= (1u << (26 + ((c - '0') % 6)));
    }
    return m;
}

static int srec_word_count(const char *s) {
    int wc = 0;
    bool in_w = false;
    for (const char *p = s; p && *p; p++) {
        if (*p == ' ') in_w = false;
        else if (!in_w) { in_w = true; wc++; }
    }
    return wc;
}

/* Produce canonical ASCII transliterated key from already-normalized base UTF-8 string. */
static void srec_norm_translit_from_base(const char *base, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    if (!base || !base[0]) return;

    char raw_tr[320];
    size_t blen = strlen(base), w = 0, i = 0;
    while (i < blen && w + 4 < sizeof(raw_tr)) {
        uint32_t cp = 0;
        i += srec_utf8_decode(base + i, blen - i, &cp);
        if (cp < 0x80) {
            raw_tr[w++] = (char)cp;
        } else {
            const char *tr = srec_cyr_translit(cp);
            if (tr) {
                for (size_t k = 0; tr[k] && w + 1 < sizeof(raw_tr); k++)
                    raw_tr[w++] = tr[k];
            }
        }
    }
    raw_tr[w] = '\0';

    /* Apply canonical spelling equivalence + collapse repeated adjacent letters */
    size_t ow = 0;
    char prev = 0;
    for (size_t k = 0; k < w && ow + 1 < osz; ) {
        if (k + 4 <= w && memcmp(raw_tr + k, "shch", 4) == 0) {
            if (ow + 2 < osz) { out[ow++] = 's'; out[ow++] = 'h'; }
            prev = 'h'; k += 4; continue;
        }
        if (k + 3 <= w && memcmp(raw_tr + k, "sch", 3) == 0) {
            if (ow + 2 < osz) { out[ow++] = 's'; out[ow++] = 'h'; }
            prev = 'h'; k += 3; continue;
        }
        if (k + 2 <= w) {
            const char *s2 = raw_tr + k;
            if (memcmp(s2, "kh", 2) == 0) { if (prev != 'h') out[ow++] = 'h'; prev = 'h'; k += 2; continue; }
            if (memcmp(s2, "ph", 2) == 0) { if (prev != 'f') out[ow++] = 'f'; prev = 'f'; k += 2; continue; }
            if (memcmp(s2, "ae", 2) == 0) { if (prev != 'a') out[ow++] = 'a'; prev = 'a'; k += 2; continue; }
            if (memcmp(s2, "oe", 2) == 0) { if (prev != 'o') out[ow++] = 'o'; prev = 'o'; k += 2; continue; }
            if (memcmp(s2, "ue", 2) == 0) { if (prev != 'u') out[ow++] = 'u'; prev = 'u'; k += 2; continue; }
            if (memcmp(s2, "ju", 2) == 0 || memcmp(s2, "iu", 2) == 0 || memcmp(s2, "yu", 2) == 0) {
                if (prev != 'u') { out[ow++] = 'u'; }
                prev = 'u'; k += 2; continue;
            }
            if (memcmp(s2, "ja", 2) == 0 || memcmp(s2, "ia", 2) == 0 || memcmp(s2, "ya", 2) == 0) {
                if (prev != 'a') { out[ow++] = 'a'; }
                prev = 'a'; k += 2; continue;
            }
            if (memcmp(s2, "ts", 2) == 0 || memcmp(s2, "tz", 2) == 0 || memcmp(s2, "tc", 2) == 0) {
                if (prev != 'c') { out[ow++] = 'c'; }
                prev = 'c'; k += 2; continue;
            }
        }
        char c = raw_tr[k++];
        if (c == 'y') c = 'i';
        if (c == ' ') {
            if (ow > 0 && out[ow - 1] != ' ') out[ow++] = ' ';
            prev = ' ';
            continue;
        }
        if (c == prev && c >= 'a' && c <= 'z') continue;
        out[ow++] = c;
        prev = c;
    }
    while (ow > 0 && out[ow - 1] == ' ') ow--;
    out[ow] = '\0';
}

/* Produce canonical ASCII transliterated key from raw UTF-8 string. */
static void srec_norm_translit(const char *raw, char *out, size_t osz) {
    if (!osz) return;
    out[0] = '\0';
    char base[320];
    srec_norm_base(raw, base, sizeof(base));
    srec_norm_translit_from_base(base, out, osz);
}

static size_t srec_levenshtein_lim(const char *a, size_t la, const char *b, size_t lb, size_t max_d) {
    if (la > 96) la = 96;
    if (lb > 96) lb = 96;
    size_t diff = la > lb ? la - lb : lb - la;
    if (diff > max_d) return max_d + 1;
    if (!la) return lb;
    if (!lb) return la;
    uint8_t prev[97], cur[97];
    for (size_t j = 0; j <= lb; j++) prev[j] = (uint8_t)j;
    for (size_t i = 1; i <= la; i++) {
        cur[0] = (uint8_t)i;
        uint8_t rmin = cur[0];
        for (size_t j = 1; j <= lb; j++) {
            uint8_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            uint8_t d1 = (uint8_t)(prev[j] + 1);
            uint8_t d2 = (uint8_t)(cur[j - 1] + 1);
            uint8_t d3 = (uint8_t)(prev[j - 1] + cost);
            uint8_t m = d1 < d2 ? d1 : d2;
            if (d3 < m) m = d3;
            cur[j] = m;
            if (m < rmin) rmin = m;
        }
        if (rmin > max_d) return max_d + 1;
        memcpy(prev, cur, lb + 1);
    }
    return prev[lb];
}

static size_t srec_split_words(const char *s, char words[][32], size_t max_w) {
    size_t cnt = 0;
    const char *p = s;
    while (*p && cnt < max_w) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ' ') e++;
        size_t l = (size_t)(e - p);
        if (l >= 32) l = 31;
        memcpy(words[cnt], p, l);
        words[cnt][l] = '\0';
        cnt++;
        p = e;
    }
    return cnt;
}

static bool srec_words_contain(const char *hay, const char *needle) {
    if (!hay || !needle || !hay[0] || !needle[0]) return false;
    size_t nlen = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        bool left_ok = (p == hay || p[-1] == ' ');
        bool right_ok = (p[nlen] == '\0' || p[nlen] == ' ');
        if (left_ok && right_ok) return true;
        p++;
    }
    return false;
}

static double srec_token_sim_presplit(const char wa[][32], const uint8_t wla[],
                                      const uint32_t wma[], size_t ca,
                                      const char *b, double min_sim) {
    char wb[16][32];
    size_t cb = srec_split_words(b, wb, 16);
    if (!ca || !cb) return 0.0;
    size_t mn = ca < cb ? ca : cb;
    size_t mx = ca > cb ? ca : cb;
    if (0.55 + 0.45 * ((double)mn / (double)mx) + 1e-9 < min_sim) return 0.0;
    uint8_t wlb[16];
    uint32_t wmb[16];
    for (size_t j = 0; j < cb; j++) {
        wlb[j] = (uint8_t)strlen(wb[j]);
        wmb[j] = srec_char_mask(wb[j], 32);
    }
    size_t hit = 0;
    for (size_t i = 0; i < ca; i++) {
        size_t li = wla[i];
        uint32_t mi = wma[i];
        for (size_t j = 0; j < cb; j++) {
            size_t lj = wlb[j];
            if (li == lj && wa[i][0] == wb[j][0] && memcmp(wa[i], wb[j], li) == 0) {
                hit++; break;
            }
            size_t ml = li < lj ? li : lj;
            if (ml >= 4) {
                size_t md = (ml >= 7) ? 2 : 1;
                size_t diff = li > lj ? li - lj : lj - li;
                if (diff > md) continue;
                uint32_t mj = wmb[j];
                if ((size_t)__builtin_popcount(mi & ~mj) > md ||
                    (size_t)__builtin_popcount(mj & ~mi) > md) continue;
                if (srec_levenshtein_lim(wa[i], li, wb[j], lj, md) <= md) {
                    hit++; break;
                }
            }
        }
    }
    double cov = (double)hit / (double)mn;
    double jac = (double)hit / (double)(ca + cb - hit);
    return 0.55 * cov + 0.45 * jac;
}

static double srec_token_sim(const char *a, const char *b) {
    char wa[16][32];
    uint8_t wla[16];
    uint32_t wma[16];
    size_t ca = srec_split_words(a, wa, 16);
    for (size_t i = 0; i < ca; i++) {
        wla[i] = (uint8_t)strlen(wa[i]);
        wma[i] = srec_char_mask(wa[i], 32);
    }
    return srec_token_sim_presplit((const char (*)[32])wa, wla, wma, ca, b, 0.0);
}

static double srec_str_sim_min(const char *a, size_t la, uint32_t ma,
                               const char *b, size_t lb, uint32_t mb, double min_sim) {
    if (!la || !lb) return 0.0;
    size_t mx = la > lb ? la : lb;
    size_t max_d = (min_sim > 0.0) ? (size_t)((1.0 - min_sim) * (double)mx + 1e-6) : mx;
    size_t diff = la > lb ? la - lb : lb - la;
    if (diff > max_d) return 0.0;
    if (la <= 96 && lb <= 96) {
        if ((size_t)__builtin_popcount(ma & ~mb) > max_d ||
            (size_t)__builtin_popcount(mb & ~ma) > max_d) return 0.0;
    }
    size_t d = srec_levenshtein_lim(a, la, b, lb, max_d);
    if (d > max_d || d >= mx) return 0.0;
    return 1.0 - ((double)d / (double)mx);
}

static const char *srec_strip_article(const char *s) {
    if (strncmp(s, "the ", 4) == 0) return s + 4;
    if (strncmp(s, "an ", 3) == 0) return s + 3;
    if (strncmp(s, "a ", 2) == 0) return s + 2;
    return s;
}

/* ---- Edition / Format / Year Stripping & Bilingual Alt Extraction ---- */

static bool srec_is_edition_paren(const char *seg) {
    static const char *const kw[] = {
        "deluxe", "remaster", "edition", "bonus", "expanded", "explicit",
        "clean", "special", "anniversary", "reissue", "version", "mix",
        "disc", "cd", "vinyl", "lp", "ep", "single", "live", "demo",
        "ost", "soundtrack", "complete", "collector", "import", "japan",
        "24bit", "24 bit", "flac", "mp3", "web", "digital", "mono",
        "stereo", "promo", "box", "anthology", "compilation", "limited",
        "instrumental", "acoustic", "extended", "original", "super",
        NULL
    };
    size_t len = strlen(seg);
    /* Pure 4-digit year (e.g. "2019", "1994") */
    if (len == 4 && isdigit((unsigned char)seg[0]) && isdigit((unsigned char)seg[1]) &&
        isdigit((unsigned char)seg[2]) && isdigit((unsigned char)seg[3])) {
        return true;
    }
    for (int i = 0; kw[i]; i++) {
        if (strcasestr(seg, kw[i]) != NULL) return true;
    }
    return false;
}

static void srec_strip_leading_year(char *s) {
    srec_trim(s);
    /* "(2019) ..." or "[2019] ..." */
    if ((s[0] == '(' || s[0] == '[') &&
        isdigit((unsigned char)s[1]) && isdigit((unsigned char)s[2]) &&
        isdigit((unsigned char)s[3]) && isdigit((unsigned char)s[4]) &&
        (s[5] == ')' || s[5] == ']')) {
        const char *p = s + 6;
        while (*p == ' ' || *p == '-' || *p == '_' || *p == '.') p++;
        if (*p) memmove(s, p, strlen(p) + 1);
        return;
    }
    /* "2019 - ..." or "2019. ..." */
    if (isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) &&
        isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) &&
        (s[4] == ' ' || s[4] == '-' || s[4] == '_' || s[4] == '.')) {
        const char *p = s + 4;
        bool had_sep = false;
        while (*p == ' ' || *p == '-' || *p == '_' || *p == '.') {
            if (*p == '-' || *p == '.') had_sep = true;
            p++;
        }
        if (had_sep && *p) memmove(s, p, strlen(p) + 1);
    }
}

static void srec_prep_album(const char *raw, char *main_out, size_t msz, char *alt_out, size_t asz) {
    if (msz) main_out[0] = '\0';
    if (asz) alt_out[0] = '\0';
    if (!raw || !raw[0]) return;

    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%.319s", raw);
    srec_strip_leading_year(tmp);

    /* Strip [...] bracket tags unless stripping empties the title */
    char nobrk[320];
    size_t w = 0;
    for (size_t i = 0; tmp[i] && w + 1 < sizeof(nobrk); ) {
        if (tmp[i] == '[') {
            const char *cl = strchr(tmp + i + 1, ']');
            if (cl) {
                i = (size_t)(cl - tmp + 1);
                continue;
            }
        }
        nobrk[w++] = tmp[i++];
    }
    nobrk[w] = '\0';
    srec_trim(nobrk);
    if (!nobrk[0]) snprintf(nobrk, sizeof(nobrk), "%s", tmp);

    /* Process (...) parentheticals: strip edition/year, else extract bilingual alt title */
    char main_raw[320];
    w = 0;
    char alt_raw[200] = "";
    for (size_t i = 0; nobrk[i] && w + 1 < sizeof(main_raw); ) {
        if (nobrk[i] == '(') {
            const char *cl = strchr(nobrk + i + 1, ')');
            if (cl) {
                size_t sl = (size_t)(cl - (nobrk + i + 1));
                char seg[200];
                if (sl >= sizeof(seg)) sl = sizeof(seg) - 1;
                memcpy(seg, nobrk + i + 1, sl);
                seg[sl] = '\0';
                srec_trim(seg);
                if (srec_is_edition_paren(seg)) {
                    i = (size_t)(cl - nobrk + 1);
                    continue;
                }
                if (seg[0] && !alt_raw[0] && i > 0) {
                    snprintf(alt_raw, sizeof(alt_raw), "%s", seg);
                    i = (size_t)(cl - nobrk + 1);
                    continue;
                }
            }
        }
        main_raw[w++] = nobrk[i++];
    }
    main_raw[w] = '\0';
    srec_trim(main_raw);
    if (!main_raw[0]) snprintf(main_raw, sizeof(main_raw), "%s", nobrk);

    /* Strip trailing unbracketed edition suffixes */
    static const char *const tsfx[] = {
        " - deluxe edition", " - expanded edition", " - special edition",
        " - remastered edition", " - remastered", " - reissue",
        " - bonus track version", " - collector's edition",
        " deluxe edition", " expanded edition", " remastered",
        " disc 1", " disc 2", " cd1", " cd2", " cd 1", " cd 2", " ep",
        NULL
    };
    size_t ml = strlen(main_raw);
    for (int k = 0; tsfx[k]; k++) {
        size_t sl = strlen(tsfx[k]);
        if (ml > sl + 2 && strcasecmp(main_raw + ml - sl, tsfx[k]) == 0) {
            main_raw[ml - sl] = '\0';
            srec_trim(main_raw);
            ml = strlen(main_raw);
        }
    }

    if (msz) snprintf(main_out, msz, "%s", main_raw);
    if (asz && alt_raw[0]) snprintf(alt_out, asz, "%s", alt_raw);
}

static bool srec_is_noise_album(const char *raw_album) {
    if (!raw_album || !raw_album[0]) return true;
    char norm[200];
    srec_norm_base(raw_album, norm, sizeof(norm));
    if (!norm[0]) return true;
    if (strcmp(norm, "null") == 0 || strcmp(norm, "unknown") == 0 ||
        strcmp(norm, "unknown album") == 0 || strcmp(norm, "untitled") == 0 ||
        strcmp(norm, "greatest hits") == 0 || strcmp(norm, "best of") == 0 ||
        strcmp(norm, "singles") == 0 || strcmp(norm, "various artists") == 0 ||
        strcmp(norm, "va") == 0) {
        return true;
    }
    return false;
}

/* Split collaboration artist string into full + individual participant artists. */
static size_t srec_split_artists(const char *raw, char out[][128], size_t max_n) {
    size_t cnt = 0;
    if (!raw || !raw[0] || !max_n) return 0;
    char full[256];
    snprintf(full, sizeof(full), "%.255s", raw);
    srec_trim(full);
    if (!full[0]) return 0;
    snprintf(out[cnt++], 128, "%.127s", full);

    /* Tokenize on common collaboration delimiters */
    const char *p = full;
    char seg[128];
    size_t sw = 0;
    while (*p && cnt < max_n) {
        static const char *const delims[] = {
            " feat. ", " ft. ", " featuring ", " with ", " w/ ", " vs. ", " vs ", " and ", " & ", " + ", " / ", ", ", " \xD0\xB8 ", NULL
        };
        size_t dlen = 0;
        for (int i = 0; delims[i]; i++) {
            size_t l = strlen(delims[i]);
            if (strncasecmp(p, delims[i], l) == 0) { dlen = l; break; }
        }
        if (dlen == 0 && (p[0] == '&' || p[0] == '/')) dlen = 1;
        if (dlen) {
            seg[sw] = '\0';
            srec_trim(seg);
            if (seg[0] && strcmp(seg, full) != 0) {
                bool dup = false;
                for (size_t k = 0; k < cnt; k++) if (strcmp(out[k], seg) == 0) dup = true;
                if (!dup && cnt < max_n) snprintf(out[cnt++], 128, "%.127s", seg);
            }
            sw = 0;
            p += dlen;
            continue;
        }
        if (sw + 1 < sizeof(seg)) seg[sw++] = *p;
        p++;
    }
    seg[sw] = '\0';
    srec_trim(seg);
    if (seg[0] && strcmp(seg, full) != 0 && cnt < max_n) {
        bool dup = false;
        for (size_t k = 0; k < cnt; k++) if (strcmp(out[k], seg) == 0) dup = true;
        if (!dup) snprintf(out[cnt++], 128, "%.127s", seg);
    }
    return cnt;
}

static bool srec_artist_matches_keys(const char *a_base, const char *a_tr,
                                     const char *b_base, const char *b_tr) {
    if ((!a_base[0] && !a_tr[0]) || (!b_base[0] && !b_tr[0])) return false;
    const char *ab = srec_strip_article(a_base);
    const char *bb = srec_strip_article(b_base);
    const char *at = srec_strip_article(a_tr);
    const char *bt = srec_strip_article(b_tr);
    if (ab[0] && bb[0] && ab[0] == bb[0] && strcmp(ab, bb) == 0) return true;
    if (at[0] && bt[0] && at[0] == bt[0] && strcmp(at, bt) == 0) return true;
    if (at[0] && bt[0]) {
        uint32_t ma = srec_char_mask(at, 96), mb = srec_char_mask(bt, 96);
        if ((ma & mb) == 0) return false;
        if (srec_token_sim(at, bt) >= 0.80) return true;
        size_t la = strlen(at), lb = strlen(bt);
        if (la >= 4 && lb >= 4 && srec_str_sim_min(at, la, ma, bt, lb, mb, 0.85) >= 0.85) return true;
    }
    return false;
}

static bool srec_album_matches_keys(const char *a_base, const char *a_tr,
                                    const char *b_base, const char *b_tr) {
    if ((!a_base[0] && !a_tr[0]) || (!b_base[0] && !b_tr[0])) return false;
    if (a_base[0] && b_base[0] && a_base[0] == b_base[0] && strcmp(a_base, b_base) == 0) return true;
    if (a_tr[0] && b_tr[0] && a_tr[0] == b_tr[0] && strcmp(a_tr, b_tr) == 0) return true;
    if (a_tr[0] && b_tr[0]) {
        size_t la = strlen(a_tr), lb = strlen(b_tr);
        uint32_t ma = srec_char_mask(a_tr, 96), mb = srec_char_mask(b_tr, 96);
        if (la >= 4 && lb >= 4 &&
            (((mb & ~ma) == 0 && srec_words_contain(a_tr, b_tr)) ||
             ((ma & ~mb) == 0 && srec_words_contain(b_tr, a_tr))))
            return true;
        if (srec_token_sim(a_tr, b_tr) >= 0.75) return true;
        if (la >= 5 && lb >= 5 && srec_str_sim_min(a_tr, la, ma, b_tr, lb, mb, 0.84) >= 0.84) return true;
    }
    return false;
}

/* ---- 4-Tier Local Owned Index (Compact String Arena) ---- */

typedef struct {
    uint32_t ar_base;
    uint32_t ar_tr;
    uint32_t al_base;
    uint32_t al_tr;
    uint32_t alt_base;
    uint32_t alt_tr;
    uint32_t path_tr;
    uint32_t leaf_tr;
    uint32_t ar_mask;
    uint32_t path_mask;
    uint32_t leaf_mask;
    uint8_t  ar_len;
    uint8_t  ar_wc;
    uint8_t  flags;
} srec_entry_t;

typedef struct {
    srec_entry_t *items;
    size_t        count;
    size_t        cap;
    char         *arena;
    size_t        arena_len;
    size_t        arena_cap;
} srec_list_t;

static const char *srec_str(const srec_list_t *l, uint32_t off) {
    if (!l || !l->arena || off == 0 || off >= l->arena_len) return "";
    return l->arena + off;
}

static uint32_t srec_intern(srec_list_t *l, const char *s) {
    if (!s || !s[0]) return 0;
    size_t slen = strlen(s) + 1;
    if (!l->arena) {
        size_t ic = 16384;
        if (ic < slen + 1) ic = slen + 1;
        l->arena = malloc(ic);
        if (!l->arena) return 0;
        l->arena[0] = '\0';
        l->arena_len = 1;
        l->arena_cap = ic;
    }
    if (l->arena_len + slen > l->arena_cap) {
        size_t nc = l->arena_cap * 2;
        while (nc < l->arena_len + slen) nc *= 2;
        if (nc > 32 * 1024 * 1024) return 0;
        char *na = realloc(l->arena, nc);
        if (!na) return 0;
        l->arena = na;
        l->arena_cap = nc;
    }
    uint32_t off = (uint32_t)l->arena_len;
    memcpy(l->arena + off, s, slen);
    l->arena_len += slen;
    return off;
}

static void srec_list_free(srec_list_t *l) {
    free(l->items);
    free(l->arena);
    memset(l, 0, sizeof(*l));
}

static void srec_list_push(srec_list_t *l, const srec_entry_t *e, size_t max_n) {
    if (l->count >= max_n) return;
    if (l->count == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 256;
        if (nc > max_n) nc = max_n;
        srec_entry_t *ni = realloc(l->items, nc * sizeof(srec_entry_t));
        if (!ni) return;
        l->items = ni;
        l->cap = nc;
    }
    srec_entry_t tmp = *e;
    const char *ar_t = srec_strip_article(srec_str(l, tmp.ar_tr));
    size_t al = strlen(ar_t);
    int wc = srec_word_count(ar_t);
    tmp.ar_mask   = srec_char_mask(ar_t, 96);
    tmp.ar_len    = (uint8_t)(al > 255 ? 255 : al);
    tmp.ar_wc     = (uint8_t)(wc > 255 ? 255 : wc);
    tmp.path_mask = srec_char_mask(srec_str(l, tmp.path_tr), 512);
    tmp.leaf_mask = srec_char_mask(srec_str(l, tmp.leaf_tr), 512);
    l->items[l->count++] = tmp;
}

static void srec_add_owned_meta_f(srec_list_t *owned, const char *raw_ar, const char *raw_al,
                                  const char *raw_path, uint8_t extra_flags) {
    char al_main[220], al_alt[200];
    srec_prep_album(raw_al, al_main, sizeof(al_main), al_alt, sizeof(al_alt));
    char al_base[160], al_tr[160], alt_base[160] = "", alt_tr[160] = "";
    srec_norm_base(al_main, al_base, sizeof(al_base));
    srec_norm_translit_from_base(al_base, al_tr, sizeof(al_tr));
    if (al_alt[0]) {
        srec_norm_base(al_alt, alt_base, sizeof(alt_base));
        srec_norm_translit_from_base(alt_base, alt_tr, sizeof(alt_tr));
    }

    char path_tr[280] = "", leaf_tr[160] = "";
    if (raw_path && raw_path[0]) {
        srec_norm_translit(raw_path, path_tr, sizeof(path_tr));
        const char *slash = strrchr(raw_path, '/');
        const char *leaf = slash ? slash + 1 : raw_path;
        char lm[220], la[200];
        srec_prep_album(leaf, lm, sizeof(lm), la, sizeof(la));
        srec_norm_translit(lm, leaf_tr, sizeof(leaf_tr));
    }

    uint32_t o_alb = srec_intern(owned, al_base);
    uint32_t o_alt = srec_intern(owned, al_tr);
    uint32_t o_ab  = srec_intern(owned, alt_base);
    uint32_t o_at  = srec_intern(owned, alt_tr);
    uint32_t o_ptr = srec_intern(owned, path_tr);
    uint32_t o_ltr = srec_intern(owned, leaf_tr);

    char ars[6][128];
    size_t nar = srec_split_artists(raw_ar, ars, 6);
    if (!nar) {
        if (o_ptr) {
            srec_entry_t e;
            memset(&e, 0, sizeof(e));
            e.path_tr = o_ptr;
            e.leaf_tr = o_ltr;
            e.flags = (uint8_t)(SREC_F_FOLDER_ONLY | extra_flags);
            srec_list_push(owned, &e, SREC_MAX_OWNED);
        }
        return;
    }

    for (size_t i = 0; i < nar; i++) {
        char arb[128], art[128];
        srec_norm_base(ars[i], arb, sizeof(arb));
        srec_norm_translit_from_base(arb, art, sizeof(art));
        srec_entry_t e;
        memset(&e, 0, sizeof(e));
        e.ar_base = srec_intern(owned, arb);
        e.ar_tr   = srec_intern(owned, art);
        e.al_base = o_alb;
        e.al_tr   = o_alt;
        e.alt_base = o_ab;
        e.alt_tr   = o_at;
        e.path_tr  = o_ptr;
        e.leaf_tr  = o_ltr;
        e.flags    = extra_flags;
        srec_list_push(owned, &e, SREC_MAX_OWNED);
    }
}

static void srec_add_owned_meta(srec_list_t *owned, const char *raw_ar, const char *raw_al,
                                const char *raw_path) {
    srec_add_owned_meta_f(owned, raw_ar, raw_al, raw_path, 0);
}

/* Parse "YYYY - Artist - Album [FLAC]" style folder names into owned entries. */
static void srec_add_owned_folder(srec_list_t *owned, const char *rel_path, uint8_t extra_flags) {
    if (!rel_path || !rel_path[0]) return;
    char path_tr[280], leaf_tr[160];
    srec_norm_translit(rel_path, path_tr, sizeof(path_tr));
    const char *slash = strrchr(rel_path, '/');
    const char *leaf = slash ? slash + 1 : rel_path;
    char lm[220], la[200];
    srec_prep_album(leaf, lm, sizeof(lm), la, sizeof(la));
    srec_norm_translit(lm, leaf_tr, sizeof(leaf_tr));
    srec_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path_tr = srec_intern(owned, path_tr);
    e.leaf_tr = srec_intern(owned, leaf_tr);
    e.flags   = (uint8_t)(SREC_F_FOLDER_ONLY | extra_flags);
    srec_list_push(owned, &e, SREC_MAX_OWNED);

    /* Also try extracting explicit "Artist - Album" from the leaf folder */
    char clean[256];
    snprintf(clean, sizeof(clean), "%.255s", leaf);
    srec_strip_leading_year(clean);
    char *sep = strstr(clean, " - ");
    if (sep && sep > clean + 1 && sep[3]) {
        *sep = '\0';
        srec_add_owned_meta_f(owned, clean, sep + 3, rel_path, extra_flags);
    }
    /* Or "<parent_artist>/<album_leaf>" when nested depth == 2 */
    if (slash && slash > rel_path) {
        char par[160];
        size_t pl = (size_t)(slash - rel_path);
        if (pl >= sizeof(par)) pl = sizeof(par) - 1;
        memcpy(par, rel_path, pl);
        par[pl] = '\0';
        const char *p_leaf = strrchr(par, '/');
        p_leaf = p_leaf ? p_leaf + 1 : par;
        if (p_leaf[0] && strcasecmp(p_leaf, "Albums") != 0 &&
            strcasecmp(p_leaf, "Various") != 0 &&
            strcasecmp(p_leaf, "Collaborations") != 0 &&
            strcasecmp(p_leaf, ".incomplete") != 0) {
            srec_add_owned_meta_f(owned, p_leaf, leaf, rel_path, extra_flags);
        }
    }
}

static void srec_scan_fs_dir(srec_list_t *owned, const char *root, const char *prefix,
                             int depth, uint8_t extra_flags) {
    if (!root || !root[0] || depth <= 0) return;
    DIR *dp = opendir(root);
    if (!dp) return;
    struct dirent *de;
    int seen = 0;
    while ((de = readdir(dp)) != NULL && seen < 1500 && owned->count < SREC_MAX_OWNED) {
        if (de->d_name[0] == '.') continue;
        char full[PATH_MAX], rel[320];
        int fn = snprintf(full, sizeof(full), "%s/%s", root, de->d_name);
        if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
        struct stat st;
        if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (prefix && prefix[0])
            snprintf(rel, sizeof(rel), "%.150s/%.150s", prefix, de->d_name);
        else
            snprintf(rel, sizeof(rel), "%.300s", de->d_name);
        srec_add_owned_folder(owned, rel, extra_flags);
        if (depth > 1) srec_scan_fs_dir(owned, full, rel, depth - 1, extra_flags);
        seen++;
    }
    closedir(dp);
}

static void srec_build_owned(srec_list_t *owned) {
    memset(owned, 0, sizeof(*owned));

    /* Tier 1 & 2 FIRST: live Soulseek download_dir + incomplete_dir so recent/active
       downloads are guaranteed to be indexed before the large Music archive. */
    web_slsk_cfg_t sc;
    web_slsk_cfg_load(&sc);
    if (sc.download_dir[0]) srec_scan_fs_dir(owned, sc.download_dir, "", 2, SREC_F_SLSK_DIR);
    if (sc.incomplete_dir[0]) srec_scan_fs_dir(owned, sc.incomplete_dir, "", 2, SREC_F_SLSK_DIR);

    /* Tier 3 & 4: deduplicate music.idx across BOTH root_idx 0 (Music) and 1 (Soulseek) */
    char cache_dir[540];
    web_music_cache_dir(cache_dir, sizeof(cache_dir));
    size_t ntr = 0;
    const korra_track_t *tracks = korra_music_mmap_tracks(cache_dir, &ntr);
    if (tracks && ntr > 0) {
        const size_t hcap = 16384;
        uint64_t *seen = calloc(hcap, sizeof(uint64_t));
        for (size_t i = 0; i < ntr && owned->count < SREC_MAX_OWNED; i++) {
            const korra_track_t *t = &tracks[i];
            if (!t->folder_id[0]) continue;
            uint64_t h = korra_music_fnv1a(t->folder_id, strlen(t->folder_id)) ^ ((uint64_t)(t->root_idx + 1) * 0x9e3779b97f4a7c15ULL);
            if (h == 0) h = 1;
            bool dup = false;
            if (seen) {
                size_t idx = (size_t)(h & (hcap - 1));
                for (size_t p = 0; p < 64; p++) {
                    size_t s = (idx + p) & (hcap - 1);
                    if (seen[s] == h) { dup = true; break; }
                    if (seen[s] == 0) { seen[s] = h; break; }
                }
            }
            if (dup) continue;
            const char *ar = t->album_artist[0] ? t->album_artist : t->artist;
            srec_add_owned_meta(owned, ar, t->album, t->folder);
            if (t->album_artist[0] && t->artist[0] && strcmp(t->album_artist, t->artist) != 0) {
                srec_add_owned_meta(owned, t->artist, t->album, t->folder);
            }
            if (t->folder[0]) srec_add_owned_folder(owned, t->folder, (t->root_idx == 1) ? SREC_F_SLSK_DIR : 0);
        }
        free(seen);
    }
}

static size_t srec_count_word_occ(const char *hay, const char *needle) {
    if (!hay || !needle || !hay[0] || !needle[0]) return 0;
    size_t nlen = strlen(needle), cnt = 0;
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        bool left_ok = (p == hay || p[-1] == ' ');
        bool right_ok = (p[nlen] == '\0' || p[nlen] == ' ');
        if (left_ok && right_ok) {
            cnt++;
            p += nlen;
        } else {
            p++;
        }
    }
    return cnt;
}

typedef struct {
    char     ar_b[128];
    const char *ar_bs;
    char     ar_t[128];
    const char *ar_ts;
    size_t   ar_ts_len;
    uint32_t ar_ts_mask;
    char     w[16][32];
    uint8_t  wl[16];
    uint32_t wm[16];
    size_t   wc;
} srec_cand_ar_t;

typedef struct {
    char           al_b[160];
    char           al_t[160];
    char           aa_b[160];
    char           aa_t[160];
    size_t         al_t_len;
    int            al_t_wc;
    uint32_t       al_t_mask;
    size_t         n_car;
    srec_cand_ar_t ar[6];
} srec_cand_t;

static void srec_prep_cand(srec_cand_t *c, const char *cand_ar, const char *cand_al) {
    memset(c, 0, sizeof(*c));
    char al_m[220], al_a[200];
    srec_prep_album(cand_al, al_m, sizeof(al_m), al_a, sizeof(al_a));
    srec_norm_base(al_m, c->al_b, sizeof(c->al_b));
    srec_norm_translit_from_base(c->al_b, c->al_t, sizeof(c->al_t));
    c->al_t_len = strlen(c->al_t);
    c->al_t_wc = srec_word_count(c->al_t);
    c->al_t_mask = srec_char_mask(c->al_t, 512);
    if (al_a[0]) {
        srec_norm_base(al_a, c->aa_b, sizeof(c->aa_b));
        srec_norm_translit_from_base(c->aa_b, c->aa_t, sizeof(c->aa_t));
    }

    char c_ars[6][128];
    size_t n_car = srec_split_artists(cand_ar, c_ars, 6);
    if (!n_car) { snprintf(c_ars[0], 128, "%.127s", cand_ar ? cand_ar : ""); n_car = 1; }
    c->n_car = n_car;
    for (size_t ci = 0; ci < n_car; ci++) {
        srec_cand_ar_t *ca = &c->ar[ci];
        srec_norm_base(c_ars[ci], ca->ar_b, sizeof(ca->ar_b));
        srec_norm_translit_from_base(ca->ar_b, ca->ar_t, sizeof(ca->ar_t));
        ca->ar_bs = srec_strip_article(ca->ar_b);
        ca->ar_ts = srec_strip_article(ca->ar_t);
        ca->ar_ts_len = strlen(ca->ar_ts);
        ca->ar_ts_mask = srec_char_mask(ca->ar_ts, 96);
        ca->wc = srec_split_words(ca->ar_ts, ca->w, 16);
        for (size_t i = 0; i < ca->wc; i++) {
            ca->wl[i] = (uint8_t)strlen(ca->w[i]);
            ca->wm[i] = srec_char_mask(ca->w[i], 32);
        }
    }
}

static bool srec_cand_ar_matches_entry(const srec_cand_ar_t *ca, const srec_entry_t *e,
                                       const char *bb, const char *bt) {
    if (ca->ar_bs[0] && bb[0] && ca->ar_bs[0] == bb[0] && strcmp(ca->ar_bs, bb) == 0) return true;
    size_t at_len = ca->ar_ts_len;
    if (at_len && at_len == e->ar_len && ca->ar_ts[0] == bt[0] && strcmp(ca->ar_ts, bt) == 0) return true;
    if (at_len && e->ar_len && (ca->ar_ts_mask & e->ar_mask) != 0) {
        if (ca->wc && e->ar_wc) {
            size_t mn = ca->wc < e->ar_wc ? ca->wc : e->ar_wc;
            size_t mx = ca->wc > e->ar_wc ? ca->wc : e->ar_wc;
            if (mn * 9 >= mx * 5) {
                if (ca->wc == 1 && e->ar_wc == 1 && ca->wl[0] <= 31 && e->ar_len <= 31) {
                    size_t li = ca->wl[0], lj = e->ar_len;
                    size_t ml = li < lj ? li : lj;
                    if (ml >= 4) {
                        size_t md = (ml >= 7) ? 2 : 1;
                        size_t diff = li > lj ? li - lj : lj - li;
                        if (diff <= md &&
                            (size_t)__builtin_popcount(ca->wm[0] & ~e->ar_mask) <= md &&
                            (size_t)__builtin_popcount(e->ar_mask & ~ca->wm[0]) <= md &&
                            srec_levenshtein_lim(ca->w[0], li, bt, lj, md) <= md) {
                            return true;
                        }
                    }
                } else if (srec_token_sim_presplit((const char (*)[32])ca->w, ca->wl, ca->wm, ca->wc, bt, 0.80) >= 0.80) {
                    return true;
                }
            }
        }
        if (at_len >= 4 && e->ar_len >= 4 &&
            srec_str_sim_min(ca->ar_ts, at_len, ca->ar_ts_mask, bt, e->ar_len, e->ar_mask, 0.85) >= 0.85) {
            return true;
        }
    }
    return false;
}

static bool srec_matches_entry_cand(const srec_list_t *list, const srec_cand_t *c,
                                    const srec_entry_t *e) {
    bool check_ar = !(e->flags & SREC_F_FOLDER_ONLY) && (e->ar_tr || e->ar_base);
    bool check_path = (e->path_tr && c->al_t_len >= 4);

    if (check_ar || check_path) {
        const char *e_ar_b = check_ar ? srec_str(list, e->ar_base) : "";
        const char *e_ar_t = check_ar ? srec_strip_article(srec_str(list, e->ar_tr)) : "";
        const char *e_ar_bb = check_ar ? srec_strip_article(e_ar_b) : "";
        const char *e_ptr = check_path ? srec_str(list, e->path_tr) : "";

        for (size_t ci = 0; ci < c->n_car; ci++) {
            const srec_cand_ar_t *ca = &c->ar[ci];
            if (check_ar && srec_cand_ar_matches_entry(ca, e, e_ar_bb, e_ar_t)) {
                const char *e_al_b  = srec_str(list, e->al_base);
                const char *e_al_t  = srec_str(list, e->al_tr);
                const char *e_alt_b = srec_str(list, e->alt_base);
                const char *e_alt_t = srec_str(list, e->alt_tr);
                if (srec_album_matches_keys(c->al_b, c->al_t, e_al_b, e_al_t)) return true;
                if (e_alt_t[0] && srec_album_matches_keys(c->al_b, c->al_t, e_alt_b, e_alt_t)) return true;
                if (c->aa_t[0] && srec_album_matches_keys(c->aa_b, c->aa_t, e_al_b, e_al_t)) return true;
                if (c->aa_t[0] && e_alt_t[0] && srec_album_matches_keys(c->aa_b, c->aa_t, e_alt_b, e_alt_t)) return true;
            }

            /* Rule 2: folder-path fallback for untagged Soulseek downloads */
            if (check_path && ca->ar_ts_len && (ca->ar_ts_mask & ~e->path_mask) == 0) {
                bool st = (strcmp(c->al_t, ca->ar_ts) == 0 || strcmp(c->al_t, ca->ar_t) == 0);
                if (st) {
                    if (srec_words_contain(e_ptr, ca->ar_ts)) {
                        const char *e_ltr = srec_str(list, e->leaf_tr);
                        if ((e_ltr[0] && strcmp(e_ltr, c->al_t) == 0) ||
                            srec_count_word_occ(e_ptr, ca->ar_ts) >= 2) {
                            return true;
                        }
                    }
                } else if ((c->al_t_mask & ~e->path_mask) == 0 &&
                           srec_words_contain(e_ptr, ca->ar_ts) &&
                           srec_words_contain(e_ptr, c->al_t)) {
                    return true;
                }
            }
        }
    }

    /* Rule 3: artistless Soulseek / .incomplete folder fallback (long multi-word titles only) */
    if ((e->flags & SREC_F_SLSK_DIR) && e->leaf_tr && c->al_t_len >= 12 && c->al_t_wc >= 3 &&
        (c->al_t_mask & ~e->leaf_mask) == 0) {
        const char *e_ltr = srec_str(list, e->leaf_tr);
        if (strcmp(e_ltr, c->al_t) == 0 ||
            (srec_words_contain(e_ltr, c->al_t) && strlen(e_ltr) <= c->al_t_len + 12)) {
            return true;
        }
    }
    return false;
}

static bool srec_matches_any(const srec_list_t *list, const char *cand_ar, const char *cand_al) {
    if (!list || !list->count) return false;
    srec_cand_t c;
    srec_prep_cand(&c, cand_ar, cand_al);
    for (size_t i = 0; i < list->count; i++) {
        if (srec_matches_entry_cand(list, &c, &list->items[i])) return true;
    }
    return false;
}

/* ---- URL & File Helpers ---- */

static void srec_url_enc(const char *src, char *out, size_t osz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && w + 4 < osz; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out[w++] = (char)c;
        } else if (c == ' ') {
            out[w++] = '+';
        } else {
            out[w++] = '%';
            out[w++] = hex[c >> 4];
            out[w++] = hex[c & 0xF];
        }
    }
    if (osz) out[w] = '\0';
}

static void srec_clean_period(const char *in, char out[16]) {
    static const char *const allowed[] = { "1month", "3month", "6month", "12month", "overall", NULL };
    if (in) {
        for (int i = 0; allowed[i]; i++) {
            if (strcmp(in, allowed[i]) == 0) {
                snprintf(out, 16, "%s", allowed[i]);
                return;
            }
        }
    }
    snprintf(out, 16, "6month");
}

static void srec_dir(char *out, size_t osz) {
    snprintf(out, osz, "%.480s/.korraos/slsk", g_data_root);
}

static void srec_cache_path(const char *period, char *out, size_t osz) {
    char dir[520];
    srec_dir(dir, sizeof(dir));
    snprintf(out, osz, "%s/recs-%s.json", dir, period);
}

static void srec_dismissed_path(char *out, size_t osz) {
    char dir[520];
    srec_dir(dir, sizeof(dir));
    snprintf(out, osz, "%s/recs-dismissed.tsv", dir);
}

static void srec_write_status(bool running, const char *period, int done, int total, const char *err) {
    char buf[384], eerr[128];
    json_escape(err ? err : "", eerr, sizeof(eerr));
    int n = snprintf(buf, sizeof(buf),
                     "{\"running\":%s,\"period\":\"%s\",\"done\":%d,\"total\":%d,\"error\":\"%s\",\"ts\":%lld}",
                     running ? "true" : "false", period ? period : "6month", done, total, eerr,
                     (long long)time(NULL));
    if (n <= 0) return;
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", SREC_STATUS_PATH, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd >= 0) {
        (void)write_all(fd, buf, (size_t)n);
        close(fd);
        (void)rename(tmp, SREC_STATUS_PATH);
    }
}

static void srec_read_status(bool *running, char period[16], int *done, int *total, char err[96]) {
    *running = false; *done = 0; *total = 0; err[0] = '\0';
    snprintf(period, 16, "6month");
    if (g_slsk_recs_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_slsk_recs_pid, &st, WNOHANG);
        if (r == g_slsk_recs_pid || (r < 0 && errno == ECHILD)) g_slsk_recs_pid = -1;
        else *running = true;
    }
    int fd = open(SREC_STATUS_PATH, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return;
    char buf[512];
    ssize_t nr = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (nr <= 0) return;
    buf[nr] = '\0';
    const char *end = buf + nr;
    double dv = 0;
    char tmp[96];
    if (srec_j_str(buf, end, "period", tmp, sizeof(tmp))) srec_clean_period(tmp, period);
    if (srec_j_num(buf, end, "done", &dv)) *done = (int)dv;
    if (srec_j_num(buf, end, "total", &dv)) *total = (int)dv;
    if (srec_j_str(buf, end, "error", tmp, sizeof(tmp))) snprintf(err, 96, "%.95s", tmp);
}

static void slsk_recs_reap(void) {
    if (g_slsk_recs_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_slsk_recs_pid, &st, WNOHANG);
        if (r == g_slsk_recs_pid || (r < 0 && errno == ECHILD)) g_slsk_recs_pid = -1;
    }
}

static bool srec_lfm_authorized(const web_music_cfg_t *c) {
    return c && c->lfm_api_key[0] && c->lfm_api_secret[0] && c->lfm_sk[0] && c->lfm_user[0];
}

/* ---- Dismissed List ---- */

static size_t srec_load_dismissed(srec_list_t *out) {
    memset(out, 0, sizeof(*out));
    char path[600];
    srec_dismissed_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof(line), f) && out->count < SREC_MAX_DISMISSED) {
        char *t1 = strchr(line, '\t');
        if (!t1) continue;
        *t1++ = '\0';
        char *t2 = strchr(t1, '\t');
        if (t2) *t2 = '\0';
        srec_trim(line);
        srec_trim(t1);
        if (!line[0] || !t1[0]) continue;
        srec_entry_t e;
        memset(&e, 0, sizeof(e));
        uint32_t o_ar = srec_intern(out, line);
        uint32_t o_al = srec_intern(out, t1);
        e.ar_base = o_ar;
        e.ar_tr   = o_ar;
        e.al_base = o_al;
        e.al_tr   = o_al;
        srec_list_push(out, &e, SREC_MAX_DISMISSED);
    }
    fclose(f);
    return out->count;
}

static bool srec_add_dismissed(const char *artist, const char *album) {
    char ar_tr[128], al_m[220], al_a[200], al_tr[160];
    srec_norm_translit(artist, ar_tr, sizeof(ar_tr));
    srec_prep_album(album, al_m, sizeof(al_m), al_a, sizeof(al_a));
    srec_norm_translit(al_m, al_tr, sizeof(al_tr));
    if (!ar_tr[0] || !al_tr[0]) return false;

    srec_list_t cur;
    srec_load_dismissed(&cur);
    bool exists = srec_matches_any(&cur, artist, album);
    srec_list_free(&cur);
    if (exists) return true;

    char dir[520], path[600];
    srec_dir(dir, sizeof(dir));
    mkdir_p_simple(dir, 0700);
    srec_dismissed_path(path, sizeof(path));
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    char ra[128], rb[160];
    snprintf(ra, sizeof(ra), "%.127s", artist);
    snprintf(rb, sizeof(rb), "%.159s", album);
    for (char *p = ra; *p; p++) if (*p == '\t' || *p == '\r' || *p == '\n') *p = ' ';
    for (char *p = rb; *p; p++) if (*p == '\t' || *p == '\r' || *p == '\n') *p = ' ';
    char line[768];
    int n = snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\n", ar_tr, al_tr, ra, rb);
    bool ok = (n > 0 && write_all(fd, line, (size_t)n) == (ssize_t)n);
    close(fd);
    return ok;
}

/* ---- Background Last.fm Fetch Worker ---- */

typedef struct {
    char artist[128];
    char ar_tr[128];
    double score;
    char because[3][96];
    int n_because;
} srec_sim_artist_t;

typedef struct {
    char artist[128];
    char album[160];
    char kind[16];     /* "familiar" or "similar" */
    char reason[224];
    int  playcount;
    int  listeners;
    double score;
} srec_item_t;

static uint8_t *srec_lfm_get(const char *api_key, const char *method, const char *params, size_t max_bytes) {
    char url[1024];
    if (g_music_api_base[0]) {
        snprintf(url, sizeof(url), "%.400s/lfm-api/2.0/?method=%s&api_key=%s&format=json%s",
                 g_music_api_base, method, api_key, params ? params : "");
    } else {
        snprintf(url, sizeof(url), "https://ws.audioscrobbler.com/2.0/?method=%s&api_key=%s&format=json%s",
                 method, api_key, params ? params : "");
        usleep(80000);
    }
    size_t rlen = 0;
    uint8_t *raw = korra_music_fetch_url(url, max_bytes, &rlen, NULL, 0);
    return raw;
}

static int srec_cmp_sim(const void *a, const void *b) {
    const srec_sim_artist_t *x = (const srec_sim_artist_t *)a;
    const srec_sim_artist_t *y = (const srec_sim_artist_t *)b;
    if (x->score > y->score) return -1;
    if (x->score < y->score) return 1;
    return 0;
}

static int srec_cmp_item(const void *a, const void *b) {
    const srec_item_t *x = (const srec_item_t *)a;
    const srec_item_t *y = (const srec_item_t *)b;
    if (x->score > y->score) return -1;
    if (x->score < y->score) return 1;
    return 0;
}

static void srec_add_cand(srec_item_t *arr, size_t *cnt, const srec_item_t *cand) {
    /* Deduplicate against already-added recommendations using same fuzzy matcher */
    for (size_t i = 0; i < *cnt; i++) {
        char ab1[128], at1[128], ab2[128], at2[128];
        srec_norm_base(arr[i].artist, ab1, sizeof(ab1));
        srec_norm_translit(arr[i].artist, at1, sizeof(at1));
        srec_norm_base(cand->artist, ab2, sizeof(ab2));
        srec_norm_translit(cand->artist, at2, sizeof(at2));
        if (!srec_artist_matches_keys(ab1, at1, ab2, at2)) continue;
        char am1[220], aa1[200], am2[220], aa2[200];
        char mb1[160], mt1[160], mb2[160], mt2[160];
        srec_prep_album(arr[i].album, am1, sizeof(am1), aa1, sizeof(aa1));
        srec_prep_album(cand->album, am2, sizeof(am2), aa2, sizeof(aa2));
        srec_norm_base(am1, mb1, sizeof(mb1));
        srec_norm_translit(am1, mt1, sizeof(mt1));
        srec_norm_base(am2, mb2, sizeof(mb2));
        srec_norm_translit(am2, mt2, sizeof(mt2));
        if (srec_album_matches_keys(mb1, mt1, mb2, mt2)) return;
    }
    if (*cnt < 256) arr[(*cnt)++] = *cand;
}

static void srec_run_worker(const char *period, const char *api_key, const char *user) {
    srec_write_status(true, period, 0, 36, "");

    srec_list_t owned, scrobbled;
    srec_build_owned(&owned);
    memset(&scrobbled, 0, sizeof(scrobbled));

    char eu[192], prm[512];
    srec_url_enc(user, eu, sizeof(eu));

    /* 1. User's top scrobbled albums (playcount >= 3) */
    snprintf(prm, sizeof(prm), "&user=%s&period=overall&limit=500", eu);
    uint8_t *raw = srec_lfm_get(api_key, "user.getTopAlbums", prm, 2 * 1024 * 1024);
    if (raw) {
        const char *end = (const char *)raw + strlen((const char *)raw);
        const char *ta_e = NULL, *ta = srec_j_find_val((const char *)raw, end, "topalbums", &ta_e);
        const char *al_e = NULL, *al = ta ? srec_j_find_val(ta, ta_e, "album", &al_e) : NULL;
        const char *ee = NULL;
        for (const char *el = al ? vj_arr_first(al, al_e, &ee) : NULL; el; el = vj_arr_next(ee, al_e, &ee)) {
            char aname[160] = "", arname[128] = "";
            double pc = 0;
            (void)srec_j_str(el, ee, "name", aname, sizeof(aname));
            (void)srec_j_num(el, ee, "playcount", &pc);
            const char *ao_e = NULL, *ao = srec_j_find_val(el, ee, "artist", &ao_e);
            if (ao && *ao == '{') (void)srec_j_str(ao, ao_e, "name", arname, sizeof(arname));
            if (pc >= 3 && arname[0] && aname[0]) {
                srec_add_owned_meta(&scrobbled, arname, aname, NULL);
            }
        }
        free(raw);
    }
    srec_write_status(true, period, 1, 36, "");

    /* 2. User's top artists for selected period (fallback to overall if < 5) */
    char top_ar[SREC_MAX_ARTISTS][128];
    char top_tr[SREC_MAX_ARTISTS][128];
    int n_top = 0;
    for (int attempt = 0; attempt < 2 && n_top < 5; attempt++) {
        const char *use_p = (attempt == 0) ? period : "overall";
        if (attempt == 1 && strcmp(period, "overall") == 0) break;
        snprintf(prm, sizeof(prm), "&user=%s&period=%s&limit=18", eu, use_p);
        raw = srec_lfm_get(api_key, "user.getTopArtists", prm, 512 * 1024);
        if (!raw) {
            if (attempt == 0 && n_top == 0) continue;
            break;
        }
        const char *end = (const char *)raw + strlen((const char *)raw);
        const char *ta_e = NULL, *ta = srec_j_find_val((const char *)raw, end, "topartists", &ta_e);
        const char *ar_e = NULL, *ar = ta ? srec_j_find_val(ta, ta_e, "artist", &ar_e) : NULL;
        const char *ee = NULL;
        n_top = 0;
        for (const char *el = ar ? vj_arr_first(ar, ar_e, &ee) : NULL; el && n_top < 18; el = vj_arr_next(ee, ar_e, &ee)) {
            char nm[128] = "";
            if (srec_j_str(el, ee, "name", nm, sizeof(nm)) && nm[0]) {
                snprintf(top_ar[n_top], sizeof(top_ar[n_top]), "%s", nm);
                srec_norm_translit(nm, top_tr[n_top], sizeof(top_tr[n_top]));
                n_top++;
            }
        }
        free(raw);
    }
    if (n_top == 0) {
        srec_list_free(&owned);
        srec_list_free(&scrobbled);
        srec_write_status(false, period, 1, 1, "lastfm_no_top_artists");
        return;
    }

    int fam_lim = n_top < 12 ? n_top : 12;
    int sim_src_lim = n_top < 10 ? n_top : 10;
    int est_total = 2 + fam_lim + sim_src_lim + 16;
    int done_steps = 2;
    srec_write_status(true, period, done_steps, est_total, "");

    srec_item_t *fam = calloc(256, sizeof(srec_item_t));
    srec_item_t *sim = calloc(256, sizeof(srec_item_t));
    size_t n_fam = 0, n_sim = 0;
    int filt_owned = 0, filt_scrob = 0;

    /* 3. Familiar: top releases by user's top artists */
    for (int i = 0; i < fam_lim && fam; i++) {
        char ea[256];
        srec_url_enc(top_ar[i], ea, sizeof(ea));
        snprintf(prm, sizeof(prm), "&artist=%s&limit=8&autocorrect=1", ea);
        raw = srec_lfm_get(api_key, "artist.getTopAlbums", prm, 512 * 1024);
        if (raw) {
            const char *end = (const char *)raw + strlen((const char *)raw);
            const char *ta_e = NULL, *ta = srec_j_find_val((const char *)raw, end, "topalbums", &ta_e);
            const char *al_e = NULL, *al = ta ? srec_j_find_val(ta, ta_e, "album", &al_e) : NULL;
            const char *ee = NULL;
            int kept = 0;
            for (const char *el = al ? vj_arr_first(al, al_e, &ee) : NULL; el && kept < 2; el = vj_arr_next(ee, al_e, &ee)) {
                char aname[160] = "", arname[128] = "";
                double pc = 0, ls = 0;
                (void)srec_j_str(el, ee, "name", aname, sizeof(aname));
                (void)srec_j_num(el, ee, "playcount", &pc);
                (void)srec_j_num(el, ee, "listeners", &ls);
                const char *ao_e = NULL, *ao = srec_j_find_val(el, ee, "artist", &ao_e);
                if (ao && *ao == '{') (void)srec_j_str(ao, ao_e, "name", arname, sizeof(arname));
                if (!arname[0]) snprintf(arname, sizeof(arname), "%.127s", top_ar[i]);
                if (srec_is_noise_album(aname)) continue;
                if (srec_matches_any(&owned, arname, aname)) { filt_owned++; continue; }
                if (srec_matches_any(&scrobbled, arname, aname)) { filt_scrob++; continue; }
                srec_item_t it;
                memset(&it, 0, sizeof(it));
                snprintf(it.artist, sizeof(it.artist), "%.127s", arname);
                snprintf(it.album, sizeof(it.album), "%.159s", aname);
                snprintf(it.kind, sizeof(it.kind), "familiar");
                snprintf(it.reason, sizeof(it.reason), "%.127s", top_ar[i]);
                it.playcount = (int)pc;
                it.listeners = (int)ls;
                it.score = (double)(fam_lim - i) * 10.0 + (kept == 0 ? 5.0 : 0.0);
                size_t before = n_fam;
                srec_add_cand(fam, &n_fam, &it);
                if (n_fam > before) kept++;
            }
            free(raw);
        }
        srec_write_status(true, period, ++done_steps, est_total, "");
    }

    /* 4. Similar: discover artists similar to user's top artists */
    srec_sim_artist_t sims[SREC_MAX_SIMILAR];
    int n_sims = 0;
    for (int i = 0; i < sim_src_lim; i++) {
        char ea[256];
        srec_url_enc(top_ar[i], ea, sizeof(ea));
        snprintf(prm, sizeof(prm), "&artist=%s&limit=12&autocorrect=1", ea);
        raw = srec_lfm_get(api_key, "artist.getSimilar", prm, 512 * 1024);
        if (raw) {
            const char *end = (const char *)raw + strlen((const char *)raw);
            const char *sa_e = NULL, *sa = srec_j_find_val((const char *)raw, end, "similarartists", &sa_e);
            const char *ar_e = NULL, *ar = sa ? srec_j_find_val(sa, sa_e, "artist", &ar_e) : NULL;
            const char *ee = NULL;
            for (const char *el = ar ? vj_arr_first(ar, ar_e, &ee) : NULL; el; el = vj_arr_next(ee, ar_e, &ee)) {
                char nm[128] = "", tr[128];
                double match = 0.0;
                if (!srec_j_str(el, ee, "name", nm, sizeof(nm)) || !nm[0]) continue;
                (void)srec_j_num(el, ee, "match", &match);
                if (match <= 0.0) match = 0.3;
                srec_norm_translit(nm, tr, sizeof(tr));
                if (!tr[0]) continue;
                /* Skip user's own top artists */
                bool is_top = false;
                for (int k = 0; k < n_top; k++) {
                    if (strcmp(tr, top_tr[k]) == 0) { is_top = true; break; }
                }
                if (is_top) continue;
                int found = -1;
                for (int k = 0; k < n_sims; k++) {
                    if (strcmp(tr, sims[k].ar_tr) == 0) { found = k; break; }
                }
                double w_add = match * (1.0 + 0.05 * (double)(sim_src_lim - i));
                if (found >= 0) {
                    sims[found].score += w_add + 0.35; /* boost multi-artist overlap */
                    if (sims[found].n_because < 3) {
                        bool bdup = false;
                        for (int b = 0; b < sims[found].n_because; b++)
                            if (strcmp(sims[found].because[b], top_ar[i]) == 0) bdup = true;
                        if (!bdup) snprintf(sims[found].because[sims[found].n_because++], 96, "%.95s", top_ar[i]);
                    }
                } else if (n_sims < SREC_MAX_SIMILAR) {
                    memset(&sims[n_sims], 0, sizeof(sims[n_sims]));
                    snprintf(sims[n_sims].artist, sizeof(sims[n_sims].artist), "%s", nm);
                    snprintf(sims[n_sims].ar_tr, sizeof(sims[n_sims].ar_tr), "%s", tr);
                    sims[n_sims].score = w_add;
                    snprintf(sims[n_sims].because[0], 96, "%.95s", top_ar[i]);
                    sims[n_sims].n_because = 1;
                    n_sims++;
                }
            }
            free(raw);
        }
        srec_write_status(true, period, ++done_steps, est_total, "");
    }

    if (n_sims > 1) qsort(sims, (size_t)n_sims, sizeof(sims[0]), srec_cmp_sim);
    int sim_fetch = n_sims < 16 ? n_sims : 16;
    for (int i = 0; i < sim_fetch && sim; i++) {
        char ea[256];
        srec_url_enc(sims[i].artist, ea, sizeof(ea));
        snprintf(prm, sizeof(prm), "&artist=%s&limit=4&autocorrect=1", ea);
        raw = srec_lfm_get(api_key, "artist.getTopAlbums", prm, 512 * 1024);
        if (raw) {
            const char *end = (const char *)raw + strlen((const char *)raw);
            const char *ta_e = NULL, *ta = srec_j_find_val((const char *)raw, end, "topalbums", &ta_e);
            const char *al_e = NULL, *al = ta ? srec_j_find_val(ta, ta_e, "album", &al_e) : NULL;
            const char *ee = NULL;
            int kept = 0;
            char reason[224] = "";
            for (int b = 0; b < sims[i].n_because; b++) {
                size_t rl = strlen(reason);
                snprintf(reason + rl, sizeof(reason) - rl, "%s%s", b ? ", " : "", sims[i].because[b]);
            }
            for (const char *el = al ? vj_arr_first(al, al_e, &ee) : NULL; el && kept < 2; el = vj_arr_next(ee, al_e, &ee)) {
                char aname[160] = "", arname[128] = "";
                double pc = 0, ls = 0;
                (void)srec_j_str(el, ee, "name", aname, sizeof(aname));
                (void)srec_j_num(el, ee, "playcount", &pc);
                (void)srec_j_num(el, ee, "listeners", &ls);
                const char *ao_e = NULL, *ao = srec_j_find_val(el, ee, "artist", &ao_e);
                if (ao && *ao == '{') (void)srec_j_str(ao, ao_e, "name", arname, sizeof(arname));
                if (!arname[0]) snprintf(arname, sizeof(arname), "%.127s", sims[i].artist);
                if (srec_is_noise_album(aname)) continue;
                if (srec_matches_any(&owned, arname, aname)) { filt_owned++; continue; }
                if (srec_matches_any(&scrobbled, arname, aname)) { filt_scrob++; continue; }
                srec_item_t it;
                memset(&it, 0, sizeof(it));
                snprintf(it.artist, sizeof(it.artist), "%.127s", arname);
                snprintf(it.album, sizeof(it.album), "%.159s", aname);
                snprintf(it.kind, sizeof(it.kind), "similar");
                snprintf(it.reason, sizeof(it.reason), "%.223s", reason);
                it.playcount = (int)pc;
                it.listeners = (int)ls;
                it.score = sims[i].score * 10.0 + (kept == 0 ? 3.0 : 0.0);
                size_t before = n_sim;
                srec_add_cand(sim, &n_sim, &it);
                if (n_sim > before) kept++;
            }
            free(raw);
        }
        srec_write_status(true, period, ++done_steps, est_total, "");
    }

    /* 5. Merge with balanced interleaving + final cross-dedup, keep up to SREC_MAX_ITEMS */
    if (fam && n_fam > 1) qsort(fam, n_fam, sizeof(fam[0]), srec_cmp_item);
    if (sim && n_sim > 1) qsort(sim, n_sim, sizeof(sim[0]), srec_cmp_item);
    srec_item_t merged[SREC_MAX_ITEMS];
    size_t n_merged = 0, fi = 0, si = 0;
    while (n_merged < SREC_MAX_ITEMS && ((fam && fi < n_fam) || (sim && si < n_sim))) {
        if (fam && fi < n_fam) {
            /* Check dup against merged */
            bool dup = false;
            for (size_t k = 0; k < n_merged; k++) {
                char a1[128], b1[128], a2[128], b2[128];
                srec_norm_base(merged[k].artist, a1, sizeof(a1));
                srec_norm_translit(merged[k].artist, b1, sizeof(b1));
                srec_norm_base(fam[fi].artist, a2, sizeof(a2));
                srec_norm_translit(fam[fi].artist, b2, sizeof(b2));
                if (!srec_artist_matches_keys(a1, b1, a2, b2)) continue;
                char m1[220], x1[200], m2[220], x2[200], mb1[160], mt1[160], mb2[160], mt2[160];
                srec_prep_album(merged[k].album, m1, sizeof(m1), x1, sizeof(x1));
                srec_prep_album(fam[fi].album, m2, sizeof(m2), x2, sizeof(x2));
                srec_norm_base(m1, mb1, sizeof(mb1)); srec_norm_translit(m1, mt1, sizeof(mt1));
                srec_norm_base(m2, mb2, sizeof(mb2)); srec_norm_translit(m2, mt2, sizeof(mt2));
                if (srec_album_matches_keys(mb1, mt1, mb2, mt2)) { dup = true; break; }
            }
            if (!dup && n_merged < SREC_MAX_ITEMS) merged[n_merged++] = fam[fi];
            fi++;
        }
        if (n_merged < SREC_MAX_ITEMS && sim && si < n_sim) {
            bool dup = false;
            for (size_t k = 0; k < n_merged; k++) {
                char a1[128], b1[128], a2[128], b2[128];
                srec_norm_base(merged[k].artist, a1, sizeof(a1));
                srec_norm_translit(merged[k].artist, b1, sizeof(b1));
                srec_norm_base(sim[si].artist, a2, sizeof(a2));
                srec_norm_translit(sim[si].artist, b2, sizeof(b2));
                if (!srec_artist_matches_keys(a1, b1, a2, b2)) continue;
                char m1[220], x1[200], m2[220], x2[200], mb1[160], mt1[160], mb2[160], mt2[160];
                srec_prep_album(merged[k].album, m1, sizeof(m1), x1, sizeof(x1));
                srec_prep_album(sim[si].album, m2, sizeof(m2), x2, sizeof(x2));
                srec_norm_base(m1, mb1, sizeof(mb1)); srec_norm_translit(m1, mt1, sizeof(mt1));
                srec_norm_base(m2, mb2, sizeof(mb2)); srec_norm_translit(m2, mt2, sizeof(mt2));
                if (srec_album_matches_keys(mb1, mt1, mb2, mt2)) { dup = true; break; }
            }
            if (!dup && n_merged < SREC_MAX_ITEMS) merged[n_merged++] = sim[si];
            si++;
        }
    }

    free(fam);
    free(sim);
    srec_list_free(&owned);
    srec_list_free(&scrobbled);

    /* Save cache atomically (0600, no secrets!) */
    char dir[520], fin[600], tmp[640];
    srec_dir(dir, sizeof(dir));
    mkdir_p_simple(dir, 0700);
    srec_cache_path(period, fin, sizeof(fin));
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", fin, (int)getpid());

    size_t cap = 512 + n_merged * 900;
    char *json = malloc(cap);
    if (json) {
        size_t off = (size_t)snprintf(json, cap,
            "{\"period\":\"%s\",\"updated_at\":%lld,\"filtered_owned\":%d,\"filtered_scrobbled\":%d,\"items\":[",
            period, (long long)time(NULL), filt_owned, filt_scrob);
        for (size_t i = 0; i < n_merged && off + 800 < cap; i++) {
            char ea[256], eb[320], er[450];
            json_escape(merged[i].artist, ea, sizeof(ea));
            json_escape(merged[i].album, eb, sizeof(eb));
            json_escape(merged[i].reason, er, sizeof(er));
            off += (size_t)snprintf(json + off, cap - off,
                "%s{\"artist\":\"%s\",\"album\":\"%s\",\"kind\":\"%s\",\"reason\":\"%s\",\"listeners\":%d,\"playcount\":%d}",
                i ? "," : "", ea, eb, merged[i].kind, er, merged[i].listeners, merged[i].playcount);
        }
        off += (size_t)snprintf(json + off, cap - off, "]}");
        int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (fd >= 0) {
            bool ok = (write_all(fd, json, off) == (ssize_t)off);
            if (close(fd) != 0) ok = false;
            if (ok) (void)rename(tmp, fin);
            else (void)unlink(tmp);
        }
        free(json);
    }
    srec_write_status(false, period, est_total, est_total, "");
}

static bool srec_spawn_refresh(const char *period, const web_music_cfg_t *cfg) {
    slsk_recs_reap();
    if (g_slsk_recs_pid > 0) return false;
    char ak[64], usr[96], per[16];
    snprintf(ak, sizeof(ak), "%.63s", cfg->lfm_api_key);
    snprintf(usr, sizeof(usr), "%.95s", cfg->lfm_user);
    srec_clean_period(period, per);
    srec_write_status(true, per, 0, 36, "");
    pid_t pid = fork();
    if (pid == 0) {
        (void)setsid();
        srec_run_worker(per, ak, usr);
        secure_zero(ak, sizeof(ak));
        _exit(0);
    }
    secure_zero(ak, sizeof(ak));
    if (pid > 0) {
        g_slsk_recs_pid = pid;
        return true;
    }
    srec_write_status(false, per, 0, 0, "fork_failed");
    return false;
}

/* ---- HTTP Handlers ---- */

static void handle_slsk_recs_get(int fd, const char *qs) {
    char per_raw[24] = "", period[16] = "6month", probe_s[8] = "", status_s[8] = "";
    if (qs) {
        (void)query_param(qs, "period", per_raw, sizeof(per_raw));
        (void)query_param(qs, "probe", probe_s, sizeof(probe_s));
        (void)query_param(qs, "status", status_s, sizeof(status_s));
    }
    srec_clean_period(per_raw, period);
    bool is_probe = (strcmp(probe_s, "1") == 0);
    bool is_status = (strcmp(status_s, "1") == 0);

    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    bool auth = srec_lfm_authorized(&cfg);
    char lfm_user[96];
    snprintf(lfm_user, sizeof(lfm_user), "%.95s", cfg.lfm_user);

    bool running = false;
    char st_per[16] = "6month", st_err[96] = "";
    int st_done = 0, st_total = 0;
    srec_read_status(&running, st_per, &st_done, &st_total, st_err);

    if (!auth) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 200, "OK", "{\"ok\":true,\"authorized\":false,\"running\":false,\"items\":[]}");
        return;
    }

    if (is_probe) {
        secure_zero(&cfg, sizeof(cfg));
        char eu[192], out[384];
        json_escape(lfm_user, eu, sizeof(eu));
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"authorized\":true,\"user\":\"%s\",\"running\":%s}",
                 eu, running ? "true" : "false");
        send_json(fd, 200, "OK", out);
        return;
    }

    if (is_status) {
        secure_zero(&cfg, sizeof(cfg));
        char eu[192], eerr[192], out[640];
        json_escape(lfm_user, eu, sizeof(eu));
        json_escape(st_err, eerr, sizeof(eerr));
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"authorized\":true,\"user\":\"%s\",\"period\":\"%s\","
                 "\"running\":%s,\"done\":%d,\"total\":%d,\"error\":\"%s\"}",
                 eu, period, running ? "true" : "false", st_done, st_total, eerr);
        send_json(fd, 200, "OK", out);
        return;
    }

    char cpath[600];
    srec_cache_path(period, cpath, sizeof(cpath));
    struct stat st;
    bool has_cache = (stat(cpath, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 2);
    if (!has_cache && !running) {
        if (srec_spawn_refresh(period, &cfg)) {
            running = true;
            snprintf(st_per, sizeof(st_per), "%s", period);
            st_done = 0; st_total = 36; st_err[0] = '\0';
        }
    }
    secure_zero(&cfg, sizeof(cfg));

    srec_list_t owned, dismissed;
    memset(&owned, 0, sizeof(owned));
    if (has_cache) srec_build_owned(&owned);
    size_t n_dis = srec_load_dismissed(&dismissed);

    long long updated_at = 0;
    int filt_owned = 0, filt_scrob = 0;
    char *items_json = NULL;
    size_t items_cap = 16384, items_len = 0;
    items_json = malloc(items_cap);
    if (!items_json) {
        srec_list_free(&owned); srec_list_free(&dismissed);
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}");
        return;
    }
    items_json[0] = '\0';
    int out_cnt = 0;

    if (has_cache && st.st_size <= 2 * 1024 * 1024) {
        int cfd = open(cpath, O_RDONLY | O_NOFOLLOW);
        if (cfd >= 0) {
            char *buf = malloc((size_t)st.st_size + 1);
            if (buf) {
                ssize_t nr = read(cfd, buf, (size_t)st.st_size);
                if (nr > 0) {
                    buf[nr] = '\0';
                    const char *end = buf + nr;
                    double dv = 0;
                    if (srec_j_num(buf, end, "updated_at", &dv)) updated_at = (long long)dv;
                    if (srec_j_num(buf, end, "filtered_owned", &dv)) filt_owned = (int)dv;
                    if (srec_j_num(buf, end, "filtered_scrobbled", &dv)) filt_scrob = (int)dv;
                    const char *ae = NULL, *arr = srec_j_find_val(buf, end, "items", &ae);
                    const char *ee = NULL;
                    for (const char *el = arr ? vj_arr_first(arr, ae, &ee) : NULL; el; el = vj_arr_next(ee, ae, &ee)) {
                        char ar[128] = "", al[160] = "", kd[16] = "", rs[224] = "";
                        double ls = 0, pc = 0;
                        if (!srec_j_str(el, ee, "artist", ar, sizeof(ar)) ||
                            !srec_j_str(el, ee, "album", al, sizeof(al))) continue;
                        (void)srec_j_str(el, ee, "kind", kd, sizeof(kd));
                        (void)srec_j_str(el, ee, "reason", rs, sizeof(rs));
                        (void)srec_j_num(el, ee, "listeners", &ls);
                        (void)srec_j_num(el, ee, "playcount", &pc);
                        if (srec_matches_any(&owned, ar, al)) { filt_owned++; continue; }
                        if (srec_matches_any(&dismissed, ar, al)) continue;
                        char ea[256], eb[320], er[450], ek[32];
                        json_escape(ar, ea, sizeof(ea));
                        json_escape(al, eb, sizeof(eb));
                        json_escape(rs, er, sizeof(er));
                        json_escape(kd, ek, sizeof(ek));
                        if (items_len + 1200 >= items_cap) {
                            size_t nc = items_cap * 2;
                            char *ni = realloc(items_json, nc);
                            if (!ni) break;
                            items_json = ni; items_cap = nc;
                        }
                        items_len += (size_t)snprintf(items_json + items_len, items_cap - items_len,
                            "%s{\"artist\":\"%s\",\"album\":\"%s\",\"kind\":\"%s\",\"reason\":\"%s\",\"listeners\":%d,\"playcount\":%d}",
                            out_cnt ? "," : "", ea, eb, ek, er, (int)ls, (int)pc);
                        out_cnt++;
                    }
                }
                free(buf);
            }
            close(cfd);
        }
    }

    srec_list_free(&owned);
    srec_list_free(&dismissed);

    char eu[192], eerr[192];
    json_escape(lfm_user, eu, sizeof(eu));
    json_escape(st_err, eerr, sizeof(eerr));
    size_t out_cap = items_len + 768;
    char *out = malloc(out_cap);
    if (!out) { free(items_json); send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"oom\"}"); return; }
    snprintf(out, out_cap,
             "{\"ok\":true,\"authorized\":true,\"user\":\"%s\",\"period\":\"%s\","
             "\"running\":%s,\"done\":%d,\"total\":%d,\"error\":\"%s\","
             "\"updated_at\":%lld,\"filtered_owned\":%d,\"filtered_scrobbled\":%d,"
             "\"dismissed_count\":%zu,\"items\":[%s]}",
             eu, period, running ? "true" : "false", st_done, st_total, eerr,
             updated_at, filt_owned, filt_scrob, n_dis, items_json);
    send_json(fd, 200, "OK", out);
    free(out);
    free(items_json);
}

static void handle_slsk_recs_refresh(int fd, const char *body) {
    char per_raw[24] = "", period[16] = "6month";
    if (body) (void)json_get_str(body, "period", per_raw, sizeof(per_raw));
    srec_clean_period(per_raw, period);

    web_music_cfg_t cfg;
    web_music_cfg_load(&cfg);
    if (!srec_lfm_authorized(&cfg)) {
        secure_zero(&cfg, sizeof(cfg));
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"lastfm_not_authorized\"}");
        return;
    }
    bool started = srec_spawn_refresh(period, &cfg);
    secure_zero(&cfg, sizeof(cfg));
    char out[128];
    snprintf(out, sizeof(out), "{\"ok\":true,\"running\":true,\"started\":%s,\"period\":\"%s\"}",
             started ? "true" : "false", period);
    send_json(fd, 200, "OK", out);
}

static void handle_slsk_recs_dismiss(int fd, const char *body) {
    if (!body) { send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad_json\"}"); return; }
    char clr_s[16] = "";
    (void)srec_j_str(body, body + strlen(body), "clear", clr_s, sizeof(clr_s));
    if (strcmp(clr_s, "true") == 0 || strcmp(clr_s, "1") == 0) {
        char path[600];
        srec_dismissed_path(path, sizeof(path));
        (void)unlink(path);
        send_json(fd, 200, "OK", "{\"ok\":true,\"dismissed_count\":0}");
        return;
    }
    char ar[128] = "", al[160] = "";
    if (!json_get_str(body, "artist", ar, sizeof(ar)) || !json_get_str(body, "album", al, sizeof(al)) ||
        !ar[0] || !al[0]) {
        send_json(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"missing_artist_or_album\"}");
        return;
    }
    if (!srec_add_dismissed(ar, al)) {
        send_json(fd, 500, "Error", "{\"ok\":false,\"error\":\"save_failed\"}");
        return;
    }
    srec_list_t dis;
    size_t cnt = srec_load_dismissed(&dis);
    srec_list_free(&dis);
    char out[96];
    snprintf(out, sizeof(out), "{\"ok\":true,\"dismissed_count\":%zu}", cnt);
    send_json(fd, 200, "OK", out);
}

#endif /* KORRA_SLSK_RECS_INC */
