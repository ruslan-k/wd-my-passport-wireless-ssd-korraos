#ifndef SLSK_PROTO_H
#define SLSK_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Server message codes */
#define SLSK_SRV_LOGIN                1
#define SLSK_SRV_SET_WAIT_PORT        2
#define SLSK_SRV_GET_PEER_ADDR        3
#define SLSK_SRV_CONNECT_TO_PEER      18
#define SLSK_SRV_MESSAGE_USER         22
#define SLSK_SRV_MESSAGE_ACKED        23
#define SLSK_SRV_FILE_SEARCH          26
#define SLSK_SRV_SET_STATUS           28
#define SLSK_SRV_PING                 32
#define SLSK_SRV_SHARED_FOLDERS_FILES 35
#define SLSK_SRV_HAVE_NO_PARENT       71
#define SLSK_SRV_EMBEDDED_MSG         93
#define SLSK_SRV_ACCEPT_CHILDREN      100
#define SLSK_SRV_POSSIBLE_PARENTS     102
#define SLSK_SRV_WISHLIST_SEARCH      103
#define SLSK_SRV_WISHLIST_INTERVAL    104
#define SLSK_SRV_SEND_UPLOAD_SPEED    121
#define SLSK_SRV_BRANCH_LEVEL         126
#define SLSK_SRV_BRANCH_ROOT          127
#define SLSK_SRV_CANT_CONNECT_PEER    1001

/* Peer init codes (uint8) */
#define SLSK_PINIT_PIERCE_FW          0
#define SLSK_PINIT_PEER_INIT          1

/* Peer message codes (uint32) */
#define SLSK_PEER_SHARES_REQ          4
#define SLSK_PEER_SHARES_RESP         5
#define SLSK_PEER_SEARCH_RESP         9
#define SLSK_PEER_USER_INFO_REQ       15
#define SLSK_PEER_USER_INFO_RESP      16
#define SLSK_PEER_TRANSFER_REQ        40
#define SLSK_PEER_TRANSFER_RESP       41
#define SLSK_PEER_QUEUE_UPLOAD        43
#define SLSK_PEER_PLACE_IN_QUEUE_RESP 44
#define SLSK_PEER_UPLOAD_FAILED       46
#define SLSK_PEER_UPLOAD_DENIED       50
#define SLSK_PEER_PLACE_IN_QUEUE_REQ  51

/* Distributed message codes (uint8) */
#define SLSK_DIST_PING                0
#define SLSK_DIST_SEARCH              3
#define SLSK_DIST_BRANCH_LEVEL        4
#define SLSK_DIST_BRANCH_ROOT         5

/* File attribute codes */
#define SLSK_ATTR_BITRATE             0
#define SLSK_ATTR_DURATION            1
#define SLSK_ATTR_VBR                 2
#define SLSK_ATTR_SAMPLE_RATE         4
#define SLSK_ATTR_BIT_DEPTH           5

/* Dynamic write buffer */
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool err;
} slsk_wbuf_t;

/* Safe read cursor */
typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    bool err;
} slsk_rbuf_t;

void slsk_wbuf_init(slsk_wbuf_t *b, size_t initial_cap);
void slsk_wbuf_free(slsk_wbuf_t *b);
void slsk_wbuf_put_u8(slsk_wbuf_t *b, uint8_t v);
void slsk_wbuf_put_u16(slsk_wbuf_t *b, uint16_t v);
void slsk_wbuf_put_u32(slsk_wbuf_t *b, uint32_t v);
void slsk_wbuf_put_u64(slsk_wbuf_t *b, uint64_t v);
void slsk_wbuf_put_bytes(slsk_wbuf_t *b, const void *p, size_t n);
void slsk_wbuf_put_str(slsk_wbuf_t *b, const char *s);

/* Begin framed message (reserves 4-byte length header), finish patches length */
size_t slsk_msg_begin_u32(slsk_wbuf_t *b, uint32_t code);
size_t slsk_msg_begin_u8(slsk_wbuf_t *b, uint8_t code);
void   slsk_msg_end(slsk_wbuf_t *b, size_t start_off);

void     slsk_rbuf_init(slsk_rbuf_t *r, const uint8_t *data, size_t len);
uint8_t  slsk_rbuf_get_u8(slsk_rbuf_t *r);
uint32_t slsk_rbuf_get_u32(slsk_rbuf_t *r);
uint64_t slsk_rbuf_get_u64(slsk_rbuf_t *r);
bool     slsk_rbuf_get_str(slsk_rbuf_t *r, char *out, size_t out_sz);
bool     slsk_rbuf_skip(slsk_rbuf_t *r, size_t n);

/* Bounded zlib inflate/deflate helpers */
bool slsk_zlib_compress(const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len);
bool slsk_zlib_decompress(const uint8_t *in, size_t in_len, size_t max_out, uint8_t **out, size_t *out_len);

#endif
