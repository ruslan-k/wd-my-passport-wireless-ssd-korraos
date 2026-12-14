CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?=

all: korra-ota-verify

korra-ota-verify: korra-ota-verify.c
	$(CC) $(CFLAGS) -o $@ korra-ota-verify.c $(LDFLAGS)

test: korra-ota-verify
	./korra-ota-verify --self-test

clean:
	rm -f korra-ota-verify

.PHONY: all test clean
