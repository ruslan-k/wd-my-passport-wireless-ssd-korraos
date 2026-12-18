#include "slsk_proto.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static bool wbuf_grow(slsk_wbuf_t *b, size_t add) {
    if (b->err) return false;
    if (b->len + add <= b->cap) return true;
    size_t ncap = b->cap ? b->cap * 2 : 256;
    while (ncap < b->len + add) {
        if (ncap > (64U * 1024U * 1024U)) { b->err = true; return false; }
        ncap *= 2;
    }
    uint8_t *np = realloc(b->data, ncap);
    if (!np) { b->err = true; return false; }
    b->data = np;
    b->cap = ncap;
    return true;
}

void slsk_wbuf_init(slsk_wbuf_t *b, size_t initial_cap) {
    memset(b, 0, sizeof(*b));
    if (initial_cap > 0) (void)wbuf_grow(b, initial_cap);
}

void slsk_wbuf_free(slsk_wbuf_t *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

void slsk_wbuf_put_u8(slsk_wbuf_t *b, uint8_t v) {
    if (!wbuf_grow(b, 1)) return;
    b->data[b->len++] = v;
}

void slsk_wbuf_put_u16(slsk_wbuf_t *b, uint16_t v) {
    if (!wbuf_grow(b, 2)) return;
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFF);
}

void slsk_wbuf_put_u32(slsk_wbuf_t *b, uint32_t v) {
    if (!wbuf_grow(b, 4)) return;
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 16) & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 24) & 0xFF);
}

void slsk_wbuf_put_u64(slsk_wbuf_t *b, uint64_t v) {
    if (!wbuf_grow(b, 8)) return;
    for (int i = 0; i < 8; i++)
        b->data[b->len++] = (uint8_t)((v >> (8 * i)) & 0xFF);
}

void slsk_wbuf_put_bytes(slsk_wbuf_t *b, const void *p, size_t n) {
    if (n == 0) return;
    if (!wbuf_grow(b, n)) return;
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

void slsk_wbuf_put_str(slsk_wbuf_t *b, const char *s) {
    size_t n = s ? strlen(s) : 0;
    slsk_wbuf_put_u32(b, (uint32_t)n);
    if (n > 0) slsk_wbuf_put_bytes(b, s, n);
}

size_t slsk_msg_begin_u32(slsk_wbuf_t *b, uint32_t code) {
    size_t start = b->len;
    slsk_wbuf_put_u32(b, 0);
    slsk_wbuf_put_u32(b, code);
    return start;
}

size_t slsk_msg_begin_u8(slsk_wbuf_t *b, uint8_t code) {
    size_t start = b->len;
    slsk_wbuf_put_u32(b, 0);
    slsk_wbuf_put_u8(b, code);
    return start;
}

void slsk_msg_end(slsk_wbuf_t *b, size_t start_off) {
    if (b->err || b->len < start_off + 4) return;
    uint32_t payload_len = (uint32_t)(b->len - start_off - 4);
    b->data[start_off + 0] = (uint8_t)(payload_len & 0xFF);
    b->data[start_off + 1] = (uint8_t)((payload_len >> 8) & 0xFF);
    b->data[start_off + 2] = (uint8_t)((payload_len >> 16) & 0xFF);
    b->data[start_off + 3] = (uint8_t)((payload_len >> 24) & 0xFF);
}

void slsk_rbuf_init(slsk_rbuf_t *r, const uint8_t *data, size_t len) {
    r->data = data;
    r->len = len;
    r->pos = 0;
    r->err = false;
}

uint8_t slsk_rbuf_get_u8(slsk_rbuf_t *r) {
    if (r->err || r->pos + 1 > r->len) { r->err = true; return 0; }
    return r->data[r->pos++];
}

uint32_t slsk_rbuf_get_u32(slsk_rbuf_t *r) {
    if (r->err || r->pos + 4 > r->len) { r->err = true; return 0; }
    const uint8_t *p = r->data + r->pos;
    r->pos += 4;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t slsk_rbuf_get_u64(slsk_rbuf_t *r) {
    if (r->err || r->pos + 8 > r->len) { r->err = true; return 0; }
    const uint8_t *p = r->data + r->pos;
    r->pos += 8;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)p[i] << (8 * i));
    return v;
}

bool slsk_rbuf_get_str(slsk_rbuf_t *r, char *out, size_t out_sz) {
    uint32_t slen = slsk_rbuf_get_u32(r);
    if (r->err || slen > r->len - r->pos) { r->err = true; if (out && out_sz) out[0] = '\0'; return false; }
    if (out && out_sz > 0) {
        size_t copy = slen < out_sz - 1 ? slen : out_sz - 1;
        memcpy(out, r->data + r->pos, copy);
        out[copy] = '\0';
    }
    r->pos += slen;
    return true;
}

bool slsk_rbuf_skip(slsk_rbuf_t *r, size_t n) {
    if (r->err || n > r->len - r->pos) { r->err = true; return false; }
    r->pos += n;
    return true;
}

bool slsk_zlib_compress(const uint8_t *in, size_t in_len, uint8_t **out, size_t *out_len) {
    uLongf bound = compressBound((uLong)in_len);
    uint8_t *buf = malloc(bound + 16);
    if (!buf) return false;
    uLongf dlen = bound + 16;
    if (compress2(buf, &dlen, in, (uLong)in_len, 6) != Z_OK) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_len = (size_t)dlen;
    return true;
}

bool slsk_zlib_decompress(const uint8_t *in, size_t in_len, size_t max_out, uint8_t **out, size_t *out_len) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) return false;

    size_t cap = (in_len <= max_out / 4) ? (in_len * 4) : max_out;
    if (cap < 4096) cap = 4096;
    if (cap > max_out) cap = max_out;
    uint8_t *buf = malloc(cap);
    if (!buf) { inflateEnd(&zs); return false; }

    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)in_len;
    size_t total = 0;

    int rc = Z_OK;
    for (;;) {
        if (total >= cap) {
            if (cap >= max_out) { free(buf); inflateEnd(&zs); return false; }
            size_t ncap = (cap <= max_out / 2) ? (cap * 2) : max_out;
            uint8_t *nb = realloc(buf, ncap);
            if (!nb) { free(buf); inflateEnd(&zs); return false; }
            buf = nb;
            cap = ncap;
        }
        zs.next_out = buf + total;
        zs.avail_out = (uInt)(cap - total);
        rc = inflate(&zs, Z_NO_FLUSH);
        total = zs.total_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK && rc != Z_BUF_ERROR) {
            free(buf);
            inflateEnd(&zs);
            return false;
        }
        if (zs.avail_in == 0 && zs.avail_out > 0) break;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        free(buf);
        return false;
    }
    *out = buf;
    *out_len = total;
    return true;
}
