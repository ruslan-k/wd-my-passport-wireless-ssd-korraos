CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11
LDFLAGS ?=

all: korra-hwd

korra-hwd: korra-hwd.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

test:
	$(CC) $(CFLAGS) -DKORRA_HWD_UNIT_TEST -I. -o test_korra_hwd ../../tests/test_korra_hwd.c
	./test_korra_hwd
	rm -f test_korra_hwd

clean:
	rm -f korra-hwd test_korra_hwd

.PHONY: all test clean
