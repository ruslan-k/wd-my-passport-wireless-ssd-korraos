CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lcrypt -lz -lm

ifeq ($(shell pkg-config --exists gnutls 2>/dev/null && echo yes),yes)
TLS_CFLAGS ?= -DKORRA_TLS $(shell pkg-config --cflags gnutls)
TLS_LDFLAGS ?= $(shell pkg-config --libs gnutls)
endif

ifeq ($(shell pkg-config --exists libzstd 2>/dev/null && echo yes),yes)
ZSTD_CFLAGS ?= -DKORRA_ZSTD $(shell pkg-config --cflags libzstd)
ZSTD_LDFLAGS ?= $(shell pkg-config --libs libzstd)
endif

ifeq ($(shell pkg-config --exists liblzma 2>/dev/null && echo yes),yes)
LZMA_CFLAGS ?= -DKORRA_LZMA $(shell pkg-config --cflags liblzma)
LZMA_LDFLAGS ?= $(shell pkg-config --libs liblzma)
endif

ifeq ($(shell pkg-config --exists sqlite3 2>/dev/null && echo yes),yes)
SQLITE_CFLAGS ?= -DKORRA_SQLITE $(shell pkg-config --cflags sqlite3)
SQLITE_LDFLAGS ?= $(shell pkg-config --libs sqlite3)
endif

KNOWLEDGE_CFLAGS := $(ZSTD_CFLAGS) $(LZMA_CFLAGS) $(SQLITE_CFLAGS)
KNOWLEDGE_LDFLAGS := $(ZSTD_LDFLAGS) $(LZMA_LDFLAGS) $(SQLITE_LDFLAGS)

all: korra-webd

korra-webd: korra-webd.c korra_books.c korra_books.h korra_music.c korra_music.h korra_music_enrich.inc korra_syncthing.c korra_syncthing.h korra_zim.c korra_zim.h korra_knowledge.c korra_knowledge.h korra_photos.c korra_photos.h korra_photos.inc korra_exif.h korra_audiometa.c korra_audiometa.h korra_abs.inc korra_vault.inc korra_komga.inc korra_diskusage.inc korra_radio.inc korra_subsonic.inc korra_remote.inc korra_cloud.inc korra_video.inc korra_video_subs.inc korra_video_sync.inc korra_slsk_recs.inc korra_debrid_imdb.inc korra_debrid_recs.inc
	$(CC) $(CFLAGS) $(TLS_CFLAGS) $(KNOWLEDGE_CFLAGS) -o $@ korra-webd.c korra_books.c korra_music.c korra_syncthing.c korra_zim.c korra_knowledge.c korra_photos.c korra_audiometa.c $(LDFLAGS) $(TLS_LDFLAGS) $(KNOWLEDGE_LDFLAGS)

clean:
	rm -f korra-webd

.PHONY: all clean
