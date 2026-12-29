#define _GNU_SOURCE
#include "cloud_crypt.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- Utility ---- */

void cloud_secure_zero(void *p, size_t n) {
    if (!p || n == 0) return;
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) *vp++ = 0;
}

static bool ct_eq(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

bool cloud_csprng(uint8_t *out, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, out + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (r == 0) { close(fd); return false; }
        got += (size_t)r;
    }
    close(fd);
    return true;
}

static inline uint32_t load_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}
static inline uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | ((uint32_t)p[3]);
}
static inline void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xff);
    p[1] = (uint8_t)((v >> 16) & 0xff);
    p[2] = (uint8_t)((v >> 8) & 0xff);
    p[3] = (uint8_t)(v & 0xff);
}
static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t rotl32(uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); }

/* ---- SHA-256 ---- */

static const uint32_t K256[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t  buf[64];
    size_t   buf_len;
} sha256_ctx_t;

static void sha256_init(sha256_ctx_t *c) {
    c->h[0] = 0x6a09e667U; c->h[1] = 0xbb67ae85U; c->h[2] = 0x3c6ef372U; c->h[3] = 0xa54ff53aU;
    c->h[4] = 0x510e527fU; c->h[5] = 0x9b05688cU; c->h[6] = 0x1f83d9abU; c->h[7] = 0x5be0cd19U;
    c->total = 0;
    c->buf_len = 0;
}

static void sha256_compress(sha256_ctx_t *c, const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = load_be32(blk + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g;  c->h[7] += h;
}

static void sha256_update(sha256_ctx_t *c, const uint8_t *in, size_t len) {
    c->total += (uint64_t)len;
    while (len > 0) {
        size_t take = 64 - c->buf_len;
        if (take > len) take = len;
        memcpy(c->buf + c->buf_len, in, take);
        c->buf_len += take;
        in += take;
        len -= take;
        if (c->buf_len == 64) {
            sha256_compress(c, c->buf);
            c->buf_len = 0;
        }
    }
}

static void sha256_final(sha256_ctx_t *c, uint8_t out[32]) {
    uint64_t bits = c->total * 8ULL;
    uint8_t pad = 0x80;
    sha256_update(c, &pad, 1);
    uint8_t z = 0;
    while (c->buf_len != 56) sha256_update(c, &z, 1);
    uint8_t lenb[8];
    store_be32(lenb, (uint32_t)(bits >> 32));
    store_be32(lenb + 4, (uint32_t)(bits & 0xffffffffU));
    sha256_update(c, lenb, 8);
    for (int i = 0; i < 8; i++) store_be32(out + i * 4, c->h[i]);
}

void cloud_sha256(const uint8_t *in, size_t len, uint8_t out[32]) {
    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, in, len);
    sha256_final(&c, out);
}

void cloud_sha256_hex(const uint8_t *in, size_t len, char out[65]) {
    static const char hx[] = "0123456789abcdef";
    uint8_t d[32];
    cloud_sha256(in, len, d);
    for (int i = 0; i < 32; i++) {
        out[i * 2]     = hx[d[i] >> 4];
        out[i * 2 + 1] = hx[d[i] & 0xf];
    }
    out[64] = '\0';
}

void cloud_hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen, uint8_t out[32]) {
    uint8_t kblk[64];
    memset(kblk, 0, sizeof(kblk));
    if (klen > 64) cloud_sha256(key, klen, kblk);
    else if (klen > 0) memcpy(kblk, key, klen);

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(kblk[i] ^ 0x36);
        opad[i] = (uint8_t)(kblk[i] ^ 0x5c);
    }
    uint8_t inner[32];
    sha256_ctx_t c;
    sha256_init(&c);
    sha256_update(&c, ipad, 64);
    sha256_update(&c, msg, mlen);
    sha256_final(&c, inner);

    sha256_init(&c);
    sha256_update(&c, opad, 64);
    sha256_update(&c, inner, 32);
    sha256_final(&c, out);
    cloud_secure_zero(kblk, sizeof(kblk));
    cloud_secure_zero(ipad, sizeof(ipad));
    cloud_secure_zero(opad, sizeof(opad));
    cloud_secure_zero(inner, sizeof(inner));
}

void cloud_pbkdf2_sha256(const uint8_t *pw, size_t pw_len, const uint8_t *salt, size_t salt_len,
                         uint32_t iters, uint8_t *dk, size_t dk_len) {
    uint32_t blk_cnt = (uint32_t)((dk_len + 31) / 32);
    uint8_t *sb = malloc(salt_len + 4);
    if (!sb) return;
    if (salt_len > 0) memcpy(sb, salt, salt_len);

    for (uint32_t bi = 1; bi <= blk_cnt; bi++) {
        store_be32(sb + salt_len, bi);
        uint8_t u[32], t[32];
        cloud_hmac_sha256(pw, pw_len, sb, salt_len + 4, u);
        memcpy(t, u, 32);
        for (uint32_t j = 1; j < iters; j++) {
            uint8_t u2[32];
            cloud_hmac_sha256(pw, pw_len, u, 32, u2);
            memcpy(u, u2, 32);
            for (int k = 0; k < 32; k++) t[k] ^= u[k];
        }
        size_t off = (size_t)(bi - 1) * 32;
        size_t take = dk_len - off;
        if (take > 32) take = 32;
        memcpy(dk + off, t, take);
    }
    cloud_secure_zero(sb, salt_len + 4);
    free(sb);
}

/* ---- Base64url & Base32hex (RFC 4648, no padding) ---- */

bool cloud_base64url_encode(const uint8_t *in, size_t in_len, char *out, size_t out_sz) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t j = 0;
    for (size_t i = 0; i < in_len; i += 3) {
        uint32_t a = in[i];
        uint32_t b = (i + 1 < in_len) ? in[i + 1] : 0;
        uint32_t c = (i + 2 < in_len) ? in[i + 2] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;
        if (j + 5 > out_sz) return false;
        out[j++] = tbl[(triple >> 18) & 0x3f];
        out[j++] = tbl[(triple >> 12) & 0x3f];
        if (i + 1 < in_len) out[j++] = tbl[(triple >> 6) & 0x3f];
        if (i + 2 < in_len) out[j++] = tbl[triple & 0x3f];
    }
    if (j >= out_sz) return false;
    out[j] = '\0';
    return true;
}

bool cloud_base32hex_encode_lower(const uint8_t *in, size_t in_len, char *out, size_t out_sz) {
    static const char tbl[] = "0123456789abcdefghijklmnopqrstuv";
    size_t j = 0;
    uint32_t buf = 0;
    int bits = 0;
    for (size_t i = 0; i < in_len; i++) {
        buf = (buf << 8) | in[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            if (j + 2 > out_sz) return false;
            out[j++] = tbl[(buf >> bits) & 0x1f];
        }
    }
    if (bits > 0) {
        if (j + 2 > out_sz) return false;
        out[j++] = tbl[(buf << (5 - bits)) & 0x1f];
    }
    if (j >= out_sz) return false;
    out[j] = '\0';
    return true;
}

bool cloud_base32hex_decode_lower(const char *in, uint8_t *out, size_t out_cap, size_t *out_len) {
    uint32_t buf = 0;
    int bits = 0;
    size_t j = 0;
    for (size_t i = 0; in[i]; i++) {
        unsigned char c = (unsigned char)tolower((unsigned char)in[i]);
        if (c == '=') break;
        int val;
        if (c >= '0' && c <= '9') val = c - '0';
        else if (c >= 'a' && c <= 'v') val = 10 + (c - 'a');
        else return false;
        buf = (buf << 5) | (uint32_t)val;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            if (j >= out_cap) return false;
            out[j++] = (uint8_t)((buf >> bits) & 0xff);
        }
    }
    *out_len = j;
    return true;
}

/* ---- Salsa20 / HSalsa20 / Poly1305 (XSalsa20-Poly1305 NaCl secretbox) ---- */

static inline void qround(uint32_t x[16], int a, int b, int c, int d) {
    x[b] ^= rotl32(x[a] + x[d], 7);
    x[c] ^= rotl32(x[b] + x[a], 9);
    x[d] ^= rotl32(x[c] + x[b], 13);
    x[a] ^= rotl32(x[d] + x[c], 18);
}

static void salsa20_core(uint32_t out[16], const uint32_t in[16], bool add_in) {
    uint32_t x[16];
    memcpy(x, in, sizeof(x));
    for (int i = 0; i < 10; i++) {
        qround(x, 0, 4, 8, 12); qround(x, 5, 9, 13, 1); qround(x, 10, 14, 2, 6); qround(x, 15, 3, 7, 11);
        qround(x, 0, 1, 2, 3);  qround(x, 5, 6, 7, 4);  qround(x, 10, 11, 8, 9); qround(x, 15, 12, 13, 14);
    }
    if (add_in) {
        for (int i = 0; i < 16; i++) out[i] = x[i] + in[i];
    } else {
        memcpy(out, x, sizeof(x));
    }
}

static void hsalsa20(const uint8_t key[32], const uint8_t nonce16[16], uint8_t out[32]) {
    uint32_t st[16] = {
        0x61707865U, load_le32(key), load_le32(key + 4), load_le32(key + 8),
        load_le32(key + 12), 0x3320646eU, load_le32(nonce16), load_le32(nonce16 + 4),
        load_le32(nonce16 + 8), load_le32(nonce16 + 12), 0x79622d32U, load_le32(key + 16),
        load_le32(key + 20), load_le32(key + 24), load_le32(key + 28), 0x6b206574U
    };
    uint32_t x[16];
    salsa20_core(x, st, false);
    store_le32(out,      x[0]);  store_le32(out + 4,  x[5]);
    store_le32(out + 8,  x[10]); store_le32(out + 12, x[15]);
    store_le32(out + 16, x[6]);  store_le32(out + 20, x[7]);
    store_le32(out + 24, x[8]);  store_le32(out + 28, x[9]);
}

static void salsa20_block(const uint8_t subkey[32], const uint8_t nonce8[8], uint64_t ctr, uint8_t out[64]) {
    uint32_t st[16] = {
        0x61707865U, load_le32(subkey), load_le32(subkey + 4), load_le32(subkey + 8),
        load_le32(subkey + 12), 0x3320646eU, load_le32(nonce8), load_le32(nonce8 + 4),
        (uint32_t)(ctr & 0xffffffffU), (uint32_t)(ctr >> 32), 0x79622d32U, load_le32(subkey + 16),
        load_le32(subkey + 20), load_le32(subkey + 24), load_le32(subkey + 28), 0x6b206574U
    };
    uint32_t x[16];
    salsa20_core(x, st, true);
    for (int i = 0; i < 16; i++) store_le32(out + i * 4, x[i]);
}

/* Poly1305 (5x26-bit limbs, portable across 32-bit ARMv7 and 64-bit x86_64) */
static void poly1305_mac(const uint8_t *m, size_t bytes, const uint8_t key[32], uint8_t mac[16]) {
    uint32_t r0 = (load_le32(key)) & 0x3ffffffU;
    uint32_t r1 = (load_le32(key + 3) >> 2) & 0x3ffff03U;
    uint32_t r2 = (load_le32(key + 6) >> 4) & 0x3ffc0ffU;
    uint32_t r3 = (load_le32(key + 9) >> 6) & 0x3f03fffU;
    uint32_t r4 = (load_le32(key + 12) >> 8) & 0x00fffffU;
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;

    while (bytes > 0) {
        uint8_t blk[16];
        uint32_t hibit = (1U << 24);
        size_t take = bytes >= 16 ? 16 : bytes;
        memset(blk, 0, sizeof(blk));
        memcpy(blk, m, take);
        if (take < 16) { blk[take] = 1; hibit = 0; }
        m += take;
        bytes -= take;

        h0 += load_le32(blk) & 0x3ffffffU;
        h1 += (load_le32(blk + 3) >> 2) & 0x3ffffffU;
        h2 += (load_le32(blk + 6) >> 4) & 0x3ffffffU;
        h3 += (load_le32(blk + 9) >> 6) & 0x3ffffffU;
        h4 += (load_le32(blk + 12) >> 8) | hibit;

        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

        uint32_t c;
        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffffU; d1 += c;
        c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffffU; d2 += c;
        c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffffU; d3 += c;
        c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffffU; d4 += c;
        c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffffU; h0 += c * 5;
        c = h0 >> 26;             h0 &= 0x3ffffffU;               h1 += c;
    }

    uint32_t c = h1 >> 26; h1 &= 0x3ffffffU; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffffU; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffffU; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffffU; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffffU; h1 += c;

    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffffU;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffffU;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffffU;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffffU;
    uint32_t g4 = h4 + c - (1U << 26);

    uint32_t mask = (g4 >> 31) - 1U;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;

    uint32_t f0 = (h0) | (h1 << 26);
    uint32_t f1 = (h1 >> 6) | (h2 << 20);
    uint32_t f2 = (h2 >> 12) | (h3 << 14);
    uint32_t f3 = (h3 >> 18) | (h4 << 8);

    uint64_t f;
    f = (uint64_t)f0 + load_le32(key + 16); store_le32(mac,      (uint32_t)f);
    f = (uint64_t)f1 + load_le32(key + 20) + (f >> 32); store_le32(mac + 4,  (uint32_t)f);
    f = (uint64_t)f2 + load_le32(key + 24) + (f >> 32); store_le32(mac + 8,  (uint32_t)f);
    f = (uint64_t)f3 + load_le32(key + 28) + (f >> 32); store_le32(mac + 12, (uint32_t)f);
}

void cloud_crypt_nonce_add64(const uint8_t base[24], uint64_t add, uint8_t out[24]) {
    memcpy(out, base, 24);
    uint64_t carry = add;
    for (int i = 0; i < 24 && carry > 0; i++) {
        uint64_t s = (uint64_t)out[i] + (carry & 0xffU);
        out[i] = (uint8_t)(s & 0xffU);
        carry = (carry >> 8) + (s >> 8);
    }
}

void cloud_crypt_seal_block(const uint8_t key[32], const uint8_t nonce[24],
                            const uint8_t *pt, size_t pt_len, uint8_t *ct_out) {
    uint8_t subkey[32], ks0[64];
    hsalsa20(key, nonce, subkey);
    salsa20_block(subkey, nonce + 16, 0, ks0);
    uint8_t otk[32];
    memcpy(otk, ks0, 32);

    uint8_t *ct = ct_out + 16;
    size_t i = 0;
    size_t first = pt_len < 32 ? pt_len : 32;
    for (; i < first; i++) ct[i] = (uint8_t)(pt[i] ^ ks0[32 + i]);

    uint64_t ctr = 1;
    while (i < pt_len) {
        uint8_t ks[64];
        salsa20_block(subkey, nonce + 16, ctr++, ks);
        size_t take = pt_len - i;
        if (take > 64) take = 64;
        for (size_t j = 0; j < take; j++) ct[i + j] = (uint8_t)(pt[i + j] ^ ks[j]);
        i += take;
    }
    poly1305_mac(ct, pt_len, otk, ct_out);
    cloud_secure_zero(subkey, sizeof(subkey));
    cloud_secure_zero(ks0, sizeof(ks0));
    cloud_secure_zero(otk, sizeof(otk));
}

bool cloud_crypt_open_block(const uint8_t key[32], const uint8_t nonce[24],
                            const uint8_t *ct, size_t ct_len, uint8_t *pt_out) {
    if (ct_len < 16) return false;
    uint8_t subkey[32], ks0[64], otk[32], tag[16];
    hsalsa20(key, nonce, subkey);
    salsa20_block(subkey, nonce + 16, 0, ks0);
    memcpy(otk, ks0, 32);

    const uint8_t *body = ct + 16;
    size_t pt_len = ct_len - 16;
    poly1305_mac(body, pt_len, otk, tag);
    if (!ct_eq(tag, ct, 16)) {
        cloud_secure_zero(subkey, sizeof(subkey));
        cloud_secure_zero(ks0, sizeof(ks0));
        cloud_secure_zero(otk, sizeof(otk));
        return false;
    }
    size_t i = 0;
    size_t first = pt_len < 32 ? pt_len : 32;
    for (; i < first; i++) pt_out[i] = (uint8_t)(body[i] ^ ks0[32 + i]);
    uint64_t ctr = 1;
    while (i < pt_len) {
        uint8_t ks[64];
        salsa20_block(subkey, nonce + 16, ctr++, ks);
        size_t take = pt_len - i;
        if (take > 64) take = 64;
        for (size_t j = 0; j < take; j++) pt_out[i + j] = (uint8_t)(body[i + j] ^ ks[j]);
        i += take;
    }
    cloud_secure_zero(subkey, sizeof(subkey));
    cloud_secure_zero(ks0, sizeof(ks0));
    cloud_secure_zero(otk, sizeof(otk));
    return true;
}

/* ---- scrypt (N=16384, r=8, p=1) ---- */

static void salsa20_8(uint32_t B[16]) {
    uint32_t x[16];
    memcpy(x, B, sizeof(x));
    for (int i = 0; i < 4; i++) {
        qround(x, 0, 4, 8, 12); qround(x, 5, 9, 13, 1); qround(x, 10, 14, 2, 6); qround(x, 15, 3, 7, 11);
        qround(x, 0, 1, 2, 3);  qround(x, 5, 6, 7, 4);  qround(x, 10, 11, 8, 9); qround(x, 15, 12, 13, 14);
    }
    for (int i = 0; i < 16; i++) B[i] += x[i];
}

static void scrypt_block_mix(uint32_t *B, uint32_t *Y, size_t r) {
    uint32_t X[16];
    memcpy(X, B + (2 * r - 1) * 16, sizeof(X));
    for (size_t i = 0; i < 2 * r; i++) {
        uint32_t *bi = B + i * 16;
        for (int j = 0; j < 16; j++) X[j] ^= bi[j];
        salsa20_8(X);
        size_t dst = (i & 1) ? (r + i / 2) : (i / 2);
        memcpy(Y + dst * 16, X, sizeof(X));
    }
    memcpy(B, Y, 2 * r * 16 * sizeof(uint32_t));
}

static bool scrypt_rclone(const char *pw, const uint8_t *salt, size_t salt_len, uint8_t out[80]) {
    const uint32_t N = 16384;
    const size_t r = 8;
    const size_t words = 32 * r; /* 256 uint32_t = 1024 bytes */
    const size_t block_bytes = words * 4;

    uint8_t *B = malloc(block_bytes);
    uint32_t *W = malloc(block_bytes);
    uint32_t *Y = malloc(block_bytes);
    uint32_t *V = malloc((size_t)N * block_bytes);
    if (!B || !W || !Y || !V) {
        free(B); free(W); free(Y); free(V);
        return false;
    }

    cloud_pbkdf2_sha256((const uint8_t *)pw, strlen(pw), salt, salt_len, 1, B, block_bytes);
    for (size_t i = 0; i < words; i++) W[i] = load_le32(B + i * 4);

    for (uint32_t i = 0; i < N; i++) {
        memcpy(V + (size_t)i * words, W, block_bytes);
        scrypt_block_mix(W, Y, r);
    }
    for (uint32_t i = 0; i < N; i++) {
        uint32_t j = W[(2 * r - 1) * 16] & (N - 1);
        uint32_t *vj = V + (size_t)j * words;
        for (size_t k = 0; k < words; k++) W[k] ^= vj[k];
        scrypt_block_mix(W, Y, r);
    }
    for (size_t i = 0; i < words; i++) store_le32(B + i * 4, W[i]);
    cloud_pbkdf2_sha256((const uint8_t *)pw, strlen(pw), B, block_bytes, 1, out, 80);

    cloud_secure_zero(B, block_bytes);
    cloud_secure_zero(W, block_bytes);
    cloud_secure_zero(Y, block_bytes);
    cloud_secure_zero(V, (size_t)N * block_bytes);
    free(B); free(W); free(Y); free(V);
    return true;
}

bool cloud_crypt_derive(cloud_crypt_ctx_t *ctx, const char *password, const char *salt) {
    static const uint8_t DEFAULT_SALT[16] = {
        0xA8, 0x0D, 0xF4, 0x3A, 0x8F, 0xBD, 0x03, 0x08,
        0xA7, 0xCA, 0xB8, 0x3E, 0x58, 0x1F, 0x86, 0xB1
    };
    memset(ctx, 0, sizeof(*ctx));
    if (!password || !password[0]) return false;
    const uint8_t *sb = (salt && salt[0]) ? (const uint8_t *)salt : DEFAULT_SALT;
    size_t sl = (salt && salt[0]) ? strlen(salt) : sizeof(DEFAULT_SALT);
    uint8_t dk[80];
    if (!scrypt_rclone(password, sb, sl, dk)) return false;
    memcpy(ctx->data_key,   dk,      32);
    memcpy(ctx->name_key,   dk + 32, 32);
    memcpy(ctx->name_tweak, dk + 64, 16);
    ctx->initialized = true;
    cloud_secure_zero(dk, sizeof(dk));
    return true;
}

uint64_t cloud_crypt_enc_size(uint64_t plain_size) {
    if (plain_size == 0) return RCLONE_CRYPT_HEADER_LEN;
    uint64_t blocks = (plain_size + RCLONE_CRYPT_BLOCK_PT - 1) / RCLONE_CRYPT_BLOCK_PT;
    return RCLONE_CRYPT_HEADER_LEN + plain_size + blocks * RCLONE_CRYPT_BLOCK_MAC;
}

/* ---- AES-256 (Compact FIPS-197 ECB + CTR for EME & rclone obscure) ---- */

static const uint8_t AES_SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t AES_RSBOX[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
};

static inline uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ (((x >> 7) & 1) * 0x1b)); }
static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) p ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return p;
}

static void aes256_key_expand(const uint8_t key[32], uint8_t rk[240]) {
    static const uint8_t rcon[8] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 };
    memcpy(rk, key, 32);
    int bytes = 32, r = 0;
    while (bytes < 240) {
        uint8_t t[4];
        memcpy(t, rk + bytes - 4, 4);
        if (bytes % 32 == 0) {
            uint8_t u = t[0];
            t[0] = (uint8_t)(AES_SBOX[t[1]] ^ rcon[r++]);
            t[1] = AES_SBOX[t[2]];
            t[2] = AES_SBOX[t[3]];
            t[3] = AES_SBOX[u];
        } else if (bytes % 32 == 16) {
            for (int i = 0; i < 4; i++) t[i] = AES_SBOX[t[i]];
        }
        for (int i = 0; i < 4; i++) rk[bytes + i] = (uint8_t)(rk[bytes - 32 + i] ^ t[i]);
        bytes += 4;
    }
}

static void aes256_enc_block(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ rk[i]);
    for (int rnd = 1; rnd <= 14; rnd++) {
        for (int i = 0; i < 16; i++) s[i] = AES_SBOX[s[i]];
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        if (rnd < 14) {
            for (int c = 0; c < 4; c++) {
                uint8_t a0 = s[c * 4], a1 = s[c * 4 + 1], a2 = s[c * 4 + 2], a3 = s[c * 4 + 3];
                uint8_t xr = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
                s[c * 4]     ^= (uint8_t)(xr ^ xtime((uint8_t)(a0 ^ a1)));
                s[c * 4 + 1] ^= (uint8_t)(xr ^ xtime((uint8_t)(a1 ^ a2)));
                s[c * 4 + 2] ^= (uint8_t)(xr ^ xtime((uint8_t)(a2 ^ a3)));
                s[c * 4 + 3] ^= (uint8_t)(xr ^ xtime((uint8_t)(a3 ^ a0)));
            }
        }
        const uint8_t *k = rk + rnd * 16;
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
    }
    memcpy(out, s, 16);
}

static void aes256_dec_block(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    const uint8_t *k = rk + 14 * 16;
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ k[i]);
    for (int rnd = 13; rnd >= 0; rnd--) {
        uint8_t t;
        t = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[3]; s[3] = s[7]; s[7] = s[11]; s[11] = s[15]; s[15] = t;
        for (int i = 0; i < 16; i++) s[i] = AES_RSBOX[s[i]];
        k = rk + rnd * 16;
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
        if (rnd > 0) {
            for (int c = 0; c < 4; c++) {
                uint8_t a0 = s[c * 4], a1 = s[c * 4 + 1], a2 = s[c * 4 + 2], a3 = s[c * 4 + 3];
                s[c * 4]     = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                s[c * 4 + 1] = (uint8_t)(gmul(a0, 9)  ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                s[c * 4 + 2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9)  ^ gmul(a2, 14) ^ gmul(a3, 11));
                s[c * 4 + 3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9)  ^ gmul(a3, 14));
            }
        }
    }
    memcpy(out, s, 16);
}

/* ---- AES-256-EME (rfjakob/eme for rclone crypt filenames) ---- */

static void eme_mul2(const uint8_t in[16], uint8_t out[16]) {
    uint8_t carry = (uint8_t)((in[15] >> 7) & 1);
    uint8_t b0 = (uint8_t)(((in[0] << 1) & 0xff) ^ (carry ? 0x87 : 0));
    for (int j = 15; j >= 1; j--) {
        out[j] = (uint8_t)(((in[j] << 1) & 0xff) | ((in[j - 1] >> 7) & 1));
    }
    out[0] = b0;
}

static bool eme_transform(const uint8_t key[32], const uint8_t tweak[16],
                          const uint8_t *in, size_t len, bool encrypt, uint8_t *out) {
    if (len < 16 || len > 16 * 128 || (len % 16) != 0) return false;
    size_t m = len / 16;
    uint8_t rk[240];
    aes256_key_expand(key, rk);

    uint8_t zero[16] = {0};
    uint8_t Li[16];
    aes256_enc_block(rk, zero, Li); /* L0 ALWAYS uses AES_enc */

    uint8_t *L = malloc(m * 16);
    uint8_t *PPP = malloc(m * 16);
    uint8_t *CCC = malloc(m * 16);
    if (!L || !PPP || !CCC) { free(L); free(PPP); free(CCC); cloud_secure_zero(rk, sizeof(rk)); return false; }

    for (size_t j = 0; j < m; j++) {
        eme_mul2(Li, L + j * 16);
        memcpy(Li, L + j * 16, 16);
    }
    for (size_t j = 0; j < m; j++) {
        uint8_t pp[16];
        for (int i = 0; i < 16; i++) pp[i] = (uint8_t)(in[j * 16 + i] ^ L[j * 16 + i]);
        if (encrypt) aes256_enc_block(rk, pp, PPP + j * 16);
        else         aes256_dec_block(rk, pp, PPP + j * 16);
    }
    uint8_t MP[16], MC[16], M[16];
    for (int i = 0; i < 16; i++) MP[i] = (uint8_t)(PPP[i] ^ tweak[i]);
    for (size_t j = 1; j < m; j++) {
        for (int i = 0; i < 16; i++) MP[i] ^= PPP[j * 16 + i];
    }
    if (encrypt) aes256_enc_block(rk, MP, MC);
    else         aes256_dec_block(rk, MP, MC);
    for (int i = 0; i < 16; i++) M[i] = (uint8_t)(MP[i] ^ MC[i]);

    for (size_t j = 1; j < m; j++) {
        eme_mul2(M, M);
        for (int i = 0; i < 16; i++) CCC[j * 16 + i] = (uint8_t)(PPP[j * 16 + i] ^ M[i]);
    }
    for (int i = 0; i < 16; i++) CCC[i] = (uint8_t)(MC[i] ^ tweak[i]);
    for (size_t j = 1; j < m; j++) {
        for (int i = 0; i < 16; i++) CCC[i] ^= CCC[j * 16 + i];
    }
    for (size_t j = 0; j < m; j++) {
        uint8_t cc[16];
        if (encrypt) aes256_enc_block(rk, CCC + j * 16, cc);
        else         aes256_dec_block(rk, CCC + j * 16, cc);
        for (int i = 0; i < 16; i++) out[j * 16 + i] = (uint8_t)(cc[i] ^ L[j * 16 + i]);
    }

    cloud_secure_zero(rk, sizeof(rk));
    free(L); free(PPP); free(CCC);
    return true;
}

bool cloud_crypt_enc_segment(const cloud_crypt_ctx_t *ctx, const char *plain, char *out, size_t out_sz) {
    if (!ctx || !ctx->initialized || !plain || !plain[0]) return false;
    size_t len = strlen(plain);
    if (len > 1024) return false;
    size_t pad = 16 - (len % 16);
    size_t plen = len + pad;
    uint8_t pt[1056], ct[1056];
    memcpy(pt, plain, len);
    memset(pt + len, (int)pad, pad);
    if (!eme_transform(ctx->name_key, ctx->name_tweak, pt, plen, true, ct)) return false;
    return cloud_base32hex_encode_lower(ct, plen, out, out_sz);
}

bool cloud_crypt_dec_segment(const cloud_crypt_ctx_t *ctx, const char *enc, char *out, size_t out_sz) {
    if (!ctx || !ctx->initialized || !enc || !enc[0]) return false;
    uint8_t ct[1056], pt[1056];
    size_t clen = 0;
    if (!cloud_base32hex_decode_lower(enc, ct, sizeof(ct), &clen)) return false;
    if (clen < 16 || (clen % 16) != 0) return false;
    if (!eme_transform(ctx->name_key, ctx->name_tweak, ct, clen, false, pt)) return false;
    uint8_t pad = pt[clen - 1];
    if (pad == 0 || pad > 16 || pad > clen) return false;
    for (size_t i = clen - pad; i < clen; i++) {
        if (pt[i] != pad) return false;
    }
    size_t len = clen - pad;
    if (len == 0 || len + 1 > out_sz) return false;
    memcpy(out, pt, len);
    out[len] = '\0';
    return true;
}

/* ---- rclone obscure (AES-256-CTR with fixed key) ---- */

bool cloud_rclone_obscure(const char *plain, char *out, size_t out_sz) {
    static const uint8_t OBS_KEY[32] = {
        0x9c,0x93,0x5b,0x48,0x73,0x0a,0x55,0x4d,0x6b,0xfd,0x7c,0x63,0xc8,0x86,0xa9,0x2b,
        0xd3,0x90,0x19,0x8e,0xb8,0x12,0x8a,0xfb,0xf4,0xde,0x16,0x2b,0x8b,0x95,0xf6,0x38
    };
    if (!plain) plain = "";
    size_t plen = strlen(plain);
    if (plen > 512) return false;
    uint8_t buf[528];
    if (!cloud_csprng(buf, 16)) return false;
    uint8_t iv[16];
    memcpy(iv, buf, 16);
    uint8_t rk[240];
    aes256_key_expand(OBS_KEY, rk);

    size_t off = 0;
    while (off < plen) {
        uint8_t ks[16];
        aes256_enc_block(rk, iv, ks);
        size_t take = plen - off;
        if (take > 16) take = 16;
        for (size_t i = 0; i < take; i++) buf[16 + off + i] = (uint8_t)(plain[off + i] ^ ks[i]);
        /* Big-endian IV increment for AES-CTR */
        for (int j = 15; j >= 0; j--) {
            if (++iv[j] != 0) break;
        }
        off += take;
    }
    cloud_secure_zero(rk, sizeof(rk));
    bool ok = cloud_base64url_encode(buf, 16 + plen, out, out_sz);
    cloud_secure_zero(buf, sizeof(buf));
    return ok;
}

/* ---- Built-in Self-Test (rclone v1.74.4 Golden Vectors) ---- */

bool cloud_crypt_self_test(void) {
    cloud_crypt_ctx_t ctx;
    if (!cloud_crypt_derive(&ctx, "MyMasterPass123", "MySalt456")) {
        fprintf(stderr, "self-test: scrypt derive failed\n");
        return false;
    }
    char enc[256], dec[256];
    const struct { const char *pt; const char *ct; } vecs[] = {
        { "hello.txt", "4j30kg349c1pocuqr9hqvq6o4s" },
        { "SubFolder", "fgaga36eqecd9p2r0ko42s1j2o" },
        { "\xd0\x9a\xd0\xb8\xd1\x80\xd0\xb8\xd0\xbb\xd0\xbb\xd0\xb8\xd1\x86\xd0\xb0.txt",
          "g2gojhamoko7japlg7m81pu43l4igfbs0lhld8euc1mr1rc6e2bg" },
    };
    for (size_t i = 0; i < sizeof(vecs) / sizeof(vecs[0]); i++) {
        if (!cloud_crypt_enc_segment(&ctx, vecs[i].pt, enc, sizeof(enc)) || strcmp(enc, vecs[i].ct) != 0) {
            fprintf(stderr, "self-test: EME encrypt mismatch for %s: got %s want %s\n", vecs[i].pt, enc, vecs[i].ct);
            return false;
        }
        if (!cloud_crypt_dec_segment(&ctx, vecs[i].ct, dec, sizeof(dec)) || strcmp(dec, vecs[i].pt) != 0) {
            fprintf(stderr, "self-test: EME decrypt mismatch for %s: got %s\n", vecs[i].ct, dec);
            return false;
        }
    }

    /* Multi-block 150 KiB XSalsa20-Poly1305 round-trip + seek + tamper detection */
    const size_t tlen = 150000;
    uint8_t *pt = malloc(tlen);
    uint8_t *ct = malloc(tlen + 3 * RCLONE_CRYPT_BLOCK_MAC);
    uint8_t *rt = malloc(tlen);
    if (!pt || !ct || !rt) { free(pt); free(ct); free(rt); return false; }
    for (size_t i = 0; i < tlen; i++) pt[i] = (uint8_t)((i * 37 + 13) & 0xff);

    uint8_t base_nonce[24];
    for (int i = 0; i < 24; i++) base_nonce[i] = (uint8_t)(i + 1);

    size_t ct_off = 0, pt_off = 0;
    uint64_t blk_idx = 0;
    while (pt_off < tlen) {
        uint8_t bn[24];
        cloud_crypt_nonce_add64(base_nonce, blk_idx++, bn);
        size_t take = tlen - pt_off;
        if (take > RCLONE_CRYPT_BLOCK_PT) take = RCLONE_CRYPT_BLOCK_PT;
        cloud_crypt_seal_block(ctx.data_key, bn, pt + pt_off, take, ct + ct_off);
        pt_off += take;
        ct_off += take + RCLONE_CRYPT_BLOCK_MAC;
    }

    if (cloud_crypt_enc_size(tlen) != RCLONE_CRYPT_HEADER_LEN + ct_off) {
        fprintf(stderr, "self-test: enc_size mismatch\n");
        free(pt); free(ct); free(rt);
        return false;
    }

    /* Open blocks out-of-order starting at block 2 (tests deterministic resume seek) */
    uint8_t bn2[24];
    cloud_crypt_nonce_add64(base_nonce, 2, bn2);
    size_t b2_pt_off = 2 * RCLONE_CRYPT_BLOCK_PT;
    size_t b2_ct_off = 2 * RCLONE_CRYPT_BLOCK_CT;
    size_t b2_ct_len = ct_off - b2_ct_off;
    if (!cloud_crypt_open_block(ctx.data_key, bn2, ct + b2_ct_off, b2_ct_len, rt + b2_pt_off) ||
        memcmp(rt + b2_pt_off, pt + b2_pt_off, tlen - b2_pt_off) != 0) {
        fprintf(stderr, "self-test: block 2 seek open failed\n");
        free(pt); free(ct); free(rt);
        return false;
    }

    /* Tamper check must fail */
    ct[b2_ct_off + 20] ^= 0x01;
    if (cloud_crypt_open_block(ctx.data_key, bn2, ct + b2_ct_off, b2_ct_len, rt + b2_pt_off)) {
        fprintf(stderr, "self-test: Poly1305 failed to reject tampered ciphertext!\n");
        free(pt); free(ct); free(rt);
        return false;
    }

    /* Verify rclone obscure produces valid non-empty base64url string */
    char obs[128];
    if (!cloud_rclone_obscure("MyMasterPass123", obs, sizeof(obs)) || strlen(obs) < 24) {
        fprintf(stderr, "self-test: obscure failed\n");
        free(pt); free(ct); free(rt);
        return false;
    }

    cloud_secure_zero(&ctx, sizeof(ctx));
    free(pt); free(ct); free(rt);
    return true;
}
