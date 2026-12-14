#ifndef KORRA_EXIF_H
#define KORRA_EXIF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint16_t exif_u16(const uint8_t *p, bool le) {
    return le ? (uint16_t)(p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t exif_u32(const uint8_t *p, bool le) {
    return le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
              : (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
}

/* Extract embedded EXIF IFD1 JPEG thumbnail from first 128 KiB without full image decode (32-bit overflow safe) */
static inline bool extract_jpeg_exif_thumb(const uint8_t *buf, size_t len, size_t *t_off, size_t *t_len) {
    if (len < 32 || buf[0] != 0xFF || buf[1] != 0xD8) return false;
    size_t pos = 2;
    while (len - pos >= 4) {
        if (buf[pos] != 0xFF) break;
        while (pos < len && buf[pos] == 0xFF) pos++;
        if (pos >= len) break;
        uint8_t marker = buf[pos++];
        if (marker == 0xDA || marker == 0xD9) break; /* SOS / EOI */
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (len - pos < 2) break;
        uint16_t seglen = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]);
        if (seglen < 2 || (size_t)seglen > len - pos) break;
        if (marker == 0xE1 && seglen > 16 && memcmp(buf + pos + 2, "Exif\0\0", 6) == 0) {
            const uint8_t *tiff = buf + pos + 8;
            size_t tsz = (size_t)seglen - 8;
            if (tsz < 16) return false;
            bool le = (tiff[0] == 'I' && tiff[1] == 'I');
            if (!le && !(tiff[0] == 'M' && tiff[1] == 'M')) return false;
            if (exif_u16(tiff + 2, le) != 42) return false;
            uint32_t ifd0 = exif_u32(tiff + 4, le);
            if (ifd0 > tsz || tsz - ifd0 < 2) return false;
            uint16_t n0 = exif_u16(tiff + ifd0, le);
            if ((size_t)n0 > (tsz - ifd0 - 2) / 12) return false;
            size_t next_ptr = (size_t)ifd0 + 2 + (size_t)n0 * 12;
            if (tsz - next_ptr < 4) return false;
            uint32_t ifd1 = exif_u32(tiff + next_ptr, le);
            if (ifd1 == 0 || ifd1 > tsz || tsz - ifd1 < 2) return false;
            uint16_t n1 = exif_u16(tiff + ifd1, le);
            if ((size_t)n1 > (tsz - ifd1 - 2) / 12) return false;
            uint32_t th_off = 0, th_len = 0;
            for (uint16_t i = 0; i < n1; i++) {
                const uint8_t *ent = tiff + ifd1 + 2 + (size_t)i * 12;
                uint16_t tag = exif_u16(ent, le);
                uint16_t typ = exif_u16(ent + 2, le);
                uint32_t val = (typ == 3) ? exif_u16(ent + 8, le) : exif_u32(ent + 8, le);
                if (tag == 0x0201) th_off = val;
                else if (tag == 0x0202) th_len = val;
            }
            if (th_len >= 512 && th_len <= 131072 &&
                th_off <= tsz && th_len <= tsz - th_off &&
                tiff[th_off] == 0xFF && tiff[th_off + 1] == 0xD8) {
                *t_off = (size_t)((tiff + th_off) - buf);
                *t_len = th_len;
                return true;
            }
            return false;
        }
        pos += seglen;
    }
    return false;
}

#endif /* KORRA_EXIF_H */
