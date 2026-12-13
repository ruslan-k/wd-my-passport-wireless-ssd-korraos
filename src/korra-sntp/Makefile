CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11
LDFLAGS ?=

all: korra-sntp

korra-sntp: korra-sntp.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f korra-sntp

.PHONY: all clean
