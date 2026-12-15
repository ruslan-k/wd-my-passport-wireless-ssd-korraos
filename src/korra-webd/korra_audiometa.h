#ifndef KORRA_AUDIOMETA_H
#define KORRA_AUDIOMETA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Precise audio duration / codec / embedded chapter + tag probe for audiobook files.
   Supports MP3 (ID3v2 CHAP, Xing/Info/VBRI/CBR), MP4/M4B/M4A (mvhd, Nero chpl, ilst,
   64-bit atoms), FLAC (STREAMINFO, Vorbis CHAPTERxxx), Ogg Vorbis/Opus (granule, tags),
   WAV (fmt/data) and raw AAC ADTS (frame-averaged estimate). Reads only headers/tails. */

#define KORRA_AM_MAX_CHAPTERS 1024

typedef struct {
    double start;
    double end;
    char   title[160];
} korra_am_chapter_t;

typedef struct {
    double   duration;        /* seconds (0 = unknown) */
    uint32_t bit_rate;        /* bits per second */
    uint32_t sample_rate;
    uint8_t  channels;
    char     codec[12];       /* mp3, aac, alac, opus, vorbis, flac, pcm_s16le, ... */
    char     title[192];
    char     artist[128];
    char     album_artist[128];
    char     album[192];
    char     composer[128];
    char     genre[64];
    char     year[8];
    char     description[768];
    uint16_t track_no;
    uint16_t disc_no;
    korra_am_chapter_t *chapters;   /* malloc'd, NULL if none */
    size_t   nchapters;
} korra_am_info_t;

/* fmt: lowercase extension hint (mp3, m4b, m4a, aac, ogg, opus, flac, wav, webm) */
bool korra_am_probe(const char *path, const char *fmt, korra_am_info_t *out);
void korra_am_free(korra_am_info_t *info);

/* Extract embedded front cover (ID3 APIC/PIC, MP4 covr, FLAC PICTURE). Caller frees *out.
   mime receives image/jpeg, image/png or image/webp. Max 10 MiB. */
bool korra_am_extract_cover(const char *path, uint8_t **out, size_t *olen, char mime[24]);

#endif
