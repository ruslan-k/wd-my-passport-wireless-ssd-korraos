CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lpthread

ifeq ($(shell pkg-config --exists libcurl 2>/dev/null && echo yes),yes)
CURL_CFLAGS ?= $(shell pkg-config --cflags libcurl)
CURL_LDFLAGS ?= $(shell pkg-config --libs libcurl)
else
CURL_CFLAGS ?= -DKORRA_TGD_HTTP_FALLBACK
CURL_LDFLAGS ?=
endif

all: korra-tgd

korra-tgd: korra-tgd.c
	$(CC) $(CFLAGS) $(CURL_CFLAGS) -o $@ korra-tgd.c $(LDFLAGS) $(CURL_LDFLAGS)

clean:
	rm -f korra-tgd

.PHONY: all clean
