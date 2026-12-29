CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?=

ifeq ($(shell pkg-config --exists libcurl 2>/dev/null && echo yes),yes)
CURL_CFLAGS ?= $(shell pkg-config --cflags libcurl)
CURL_LDFLAGS ?= $(shell pkg-config --libs libcurl)
else
CURL_CFLAGS ?= -DKORRA_CLOUD_HTTP_FALLBACK
CURL_LDFLAGS ?=
endif

ifeq ($(shell pkg-config --exists sqlite3 2>/dev/null && echo yes),yes)
SQLITE_CFLAGS ?= $(shell pkg-config --cflags sqlite3)
SQLITE_LDFLAGS ?= $(shell pkg-config --libs sqlite3)
else
SQLITE_CFLAGS ?=
SQLITE_LDFLAGS ?= -lsqlite3
endif

all: korra-cloudd

korra-cloudd: korra-cloudd.c cloud_crypt.c cloud_crypt.h provider_gdrive.c cloud_provider.h
	$(CC) $(CFLAGS) $(CURL_CFLAGS) $(SQLITE_CFLAGS) -o $@ korra-cloudd.c cloud_crypt.c provider_gdrive.c $(LDFLAGS) $(CURL_LDFLAGS) $(SQLITE_LDFLAGS) -lpthread

clean:
	rm -f korra-cloudd

.PHONY: all clean
