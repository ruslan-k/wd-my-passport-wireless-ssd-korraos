CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lcrypt

all: korra-webd

korra-webd: korra-webd.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f korra-webd

.PHONY: all clean
