CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11
LDFLAGS ?=

all: korra-mdnsd

korra-mdnsd: korra-mdnsd.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f korra-mdnsd

.PHONY: all clean
