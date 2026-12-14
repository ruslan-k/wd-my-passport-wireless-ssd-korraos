CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lcrypt -lz

ifeq ($(shell pkg-config --exists gnutls 2>/dev/null && echo yes),yes)
TLS_CFLAGS ?= -DKORRA_TLS $(shell pkg-config --cflags gnutls)
TLS_LDFLAGS ?= $(shell pkg-config --libs gnutls)
endif

all: korra-webd

korra-webd: korra-webd.c korra_books.c korra_books.h korra_music.c korra_music.h korra_syncthing.c korra_syncthing.h korra_exif.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) -o $@ korra-webd.c korra_books.c korra_music.c korra_syncthing.c $(LDFLAGS) $(TLS_LDFLAGS)

clean:
	rm -f korra-webd

.PHONY: all clean
