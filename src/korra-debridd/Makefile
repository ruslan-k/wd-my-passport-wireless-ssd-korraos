CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lpthread

ifeq ($(shell pkg-config --exists gnutls 2>/dev/null && echo yes),yes)
TLS_CFLAGS ?= -DKORRA_TLS $(shell pkg-config --cflags gnutls)
TLS_LDFLAGS ?= $(shell pkg-config --libs gnutls)
endif

all: korra-debridd korra-rucache

korra-rucache: korra-rucache.c
	$(CC) $(CFLAGS) $(TLS_CFLAGS) -o $@ $< $(LDFLAGS) $(TLS_LDFLAGS) -larchive -lcurl -lsqlite3 -lz

korra-debridd: korra-debridd.c debrid_http.c search.inc korra_search.h debrid_http.h
	$(CC) $(CFLAGS) $(TLS_CFLAGS) -o $@ korra-debridd.c debrid_http.c $(LDFLAGS) $(TLS_LDFLAGS) -lsqlite3

clean:
	rm -f korra-debridd korra-rucache

.PHONY: all clean
