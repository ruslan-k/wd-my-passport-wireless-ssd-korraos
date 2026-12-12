CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64
LDFLAGS ?= -lz

SRCS = korra-slskd.c slsk_proto.c slsk_index.c md5.c

all: korra-slskd

korra-slskd: $(SRCS) slsk_proto.h slsk_index.h md5.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

clean:
	rm -f korra-slskd

.PHONY: all clean
