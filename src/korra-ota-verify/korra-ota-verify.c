/*
 * korra-ota-verify — Zero-dependency RFC 8032 Ed25519 + SHA-256 OTA manifest verifier
 *
 * Verifies KorraOS signed firmware manifests (KORRAOS-OTA-V1) before any destructive
 * staging or Slot B partition write. Designed to pass ASan/UBSan cleanly and build
 * for both 64-bit host and 32-bit ARMv7 Cortex-A7 (including static Slot A builds).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Built-in KorraOS release Ed25519 public key (32 bytes, hex) */
#define KORRA_DEFAULT_PUBKEY_HEX \
    "9d0b7435d56e27ddda810553369cdd0bf7dbdf01878425299bd968df3f3b8997"
#define KORRA_EXPECTED_BOARD "wd-korra-rtd1195"

/* ---- Constant-time helpers ---- */

static int ct_memcmp(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return (int)d;
}

static bool hex_decode(const char *hex, uint8_t *out, size_t out_len) {
    if (!hex || strlen(hex) != out_len * 2) return false;
    for (size_t i = 0; i < out_len; i++) {
        int v[2];
        for (int j = 0; j < 2; j++) {
            char c = hex[i * 2 + j];
            if (c >= '0' && c <= '9') v[j] = c - '0';
            else if (c >= 'a' && c <= 'f') v[j] = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v[j] = c - 'A' + 10;
            else return false;
        }
        out[i] = (uint8_t)((v[0] << 4) | v[1]);
    }
    return true;
}

/* ---- FIPS 180-4 SHA-256 ---- */

typedef struct {
    uint32_t s[8];
    uint64_t nbits;
    uint8_t  buf[64];
    size_t   blen;
} sha256_ctx_t;

static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(sha256_ctx_t *c, const uint8_t p[64]) {
    static const uint32_t K[64] = {
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
    };
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=c->s[0],b=c->s[1],cc=c->s[2],d=c->s[3],e=c->s[4],f=c->s[5],g=c->s[6],h=c->s[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->s[0]+=a; c->s[1]+=b; c->s[2]+=cc; c->s[3]+=d;
    c->s[4]+=e; c->s[5]+=f; c->s[6]+=g; c->s[7]+=h;
}

static void sha256_init(sha256_ctx_t *c) {
    c->s[0]=0x6a09e667U; c->s[1]=0xbb67ae85U; c->s[2]=0x3c6ef372U; c->s[3]=0xa54ff53aU;
    c->s[4]=0x510e527fU; c->s[5]=0x9b05688cU; c->s[6]=0x1f83d9abU; c->s[7]=0x5be0cd19U;
    c->nbits = 0; c->blen = 0;
}

static void sha256_update(sha256_ctx_t *c, const uint8_t *data, size_t len) {
    c->nbits += (uint64_t)len * 8ULL;
    while (len > 0) {
        size_t take = 64 - c->blen;
        if (take > len) take = len;
        memcpy(c->buf + c->blen, data, take);
        c->blen += take; data += take; len -= take;
        if (c->blen == 64) { sha256_block(c, c->buf); c->blen = 0; }
    }
}

static void sha256_final(sha256_ctx_t *c, uint8_t out[32]) {
    c->buf[c->blen++] = 0x80;
    if (c->blen > 56) {
        memset(c->buf + c->blen, 0, 64 - c->blen);
        sha256_block(c, c->buf);
        c->blen = 0;
    }
    memset(c->buf + c->blen, 0, 56 - c->blen);
    for (int i = 0; i < 8; i++) c->buf[56 + i] = (uint8_t)(c->nbits >> (56 - i * 8));
    sha256_block(c, c->buf);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (uint8_t)(c->s[i] >> 24);
        out[i*4+1] = (uint8_t)(c->s[i] >> 16);
        out[i*4+2] = (uint8_t)(c->s[i] >> 8);
        out[i*4+3] = (uint8_t)(c->s[i]);
    }
}

/* ---- FIPS 180-4 SHA-512 ---- */

typedef struct {
    uint64_t s[8];
    uint64_t nbytes_lo;
    uint64_t nbytes_hi;
    uint8_t  buf[128];
    size_t   blen;
} sha512_ctx_t;

static inline uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64 - n)); }

static void sha512_block(sha512_ctx_t *c, const uint8_t p[128]) {
    static const uint64_t K[80] = {
        0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
        0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
        0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
        0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
    };
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint64_t)p[i*8] << 56) | ((uint64_t)p[i*8+1] << 48) | ((uint64_t)p[i*8+2] << 40) |
               ((uint64_t)p[i*8+3] << 32) | ((uint64_t)p[i*8+4] << 24) | ((uint64_t)p[i*8+5] << 16) |
               ((uint64_t)p[i*8+6] << 8) | (uint64_t)p[i*8+7];
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i-15], 1) ^ rotr64(w[i-15], 8) ^ (w[i-15] >> 7);
        uint64_t s1 = rotr64(w[i-2], 19) ^ rotr64(w[i-2], 61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint64_t a=c->s[0],b=c->s[1],cc=c->s[2],d=c->s[3],e=c->s[4],f=c->s[5],g=c->s[6],h=c->s[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t t1 = h + S1 + ch + K[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->s[0]+=a; c->s[1]+=b; c->s[2]+=cc; c->s[3]+=d;
    c->s[4]+=e; c->s[5]+=f; c->s[6]+=g; c->s[7]+=h;
}

static void sha512_init(sha512_ctx_t *c) {
    c->s[0]=0x6a09e667f3bcc908ULL; c->s[1]=0xbb67ae8584caa73bULL;
    c->s[2]=0x3c6ef372fe94f82bULL; c->s[3]=0xa54ff53a5f1d36f1ULL;
    c->s[4]=0x510e527fade682d1ULL; c->s[5]=0x9b05688c2b3e6c1fULL;
    c->s[6]=0x1f83d9abfb41bd6bULL; c->s[7]=0x5be0cd19137e2179ULL;
    c->nbytes_lo = 0; c->nbytes_hi = 0; c->blen = 0;
}

static void sha512_update(sha512_ctx_t *c, const uint8_t *data, size_t len) {
    uint64_t prev = c->nbytes_lo;
    c->nbytes_lo += (uint64_t)len;
    if (c->nbytes_lo < prev) c->nbytes_hi++;
    while (len > 0) {
        size_t take = 128 - c->blen;
        if (take > len) take = len;
        memcpy(c->buf + c->blen, data, take);
        c->blen += take; data += take; len -= take;
        if (c->blen == 128) { sha512_block(c, c->buf); c->blen = 0; }
    }
}

static void sha512_final(sha512_ctx_t *c, uint8_t out[64]) {
    uint64_t bits_lo = c->nbytes_lo << 3;
    uint64_t bits_hi = (c->nbytes_hi << 3) | (c->nbytes_lo >> 61);
    c->buf[c->blen++] = 0x80;
    if (c->blen > 112) {
        memset(c->buf + c->blen, 0, 128 - c->blen);
        sha512_block(c, c->buf);
        c->blen = 0;
    }
    memset(c->buf + c->blen, 0, 112 - c->blen);
    for (int i = 0; i < 8; i++) c->buf[112 + i] = (uint8_t)(bits_hi >> (56 - i * 8));
    for (int i = 0; i < 8; i++) c->buf[120 + i] = (uint8_t)(bits_lo >> (56 - i * 8));
    sha512_block(c, c->buf);
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) out[i*8 + j] = (uint8_t)(c->s[i] >> (56 - j * 8));
    }
}

/* ---- RFC 8032 Ed25519 Signature Verification (TweetNaCl GF(2^255-19) field, UB-free) ---- */

typedef int64_t gf[16];

static const gf gf0 = {0};
static const gf gf1 = {1};
static const gf D_ED = {0x78a3,0x1359,0x4dca,0x75eb,0xd8ab,0x4141,0x0a4d,0x0070,
                        0xe898,0x7779,0x4079,0x8cc7,0xfe73,0x2b6f,0x6cee,0x5203};
static const gf D2_ED = {0xf159,0x26b2,0x9b94,0xebd6,0xb156,0x8283,0x149a,0x00e0,
                         0xd130,0xeef3,0x80f2,0x198e,0xfce7,0x56df,0xd9dc,0x2406};
static const gf X_BASE = {0xd51a,0x8f25,0x2d60,0xc956,0xa7b2,0x9525,0xc760,0x692c,
                          0xdc5c,0xfdd6,0xe231,0xc0a4,0x53fe,0xcd6e,0x36d3,0x2169};
static const gf Y_BASE = {0x6658,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,
                          0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666,0x6666};
static const gf I_SQRT = {0xa0b0,0x4a0e,0x1b27,0xc4ee,0xe478,0xad2f,0x1806,0x2f43,
                          0xd7a7,0x3dfb,0x0099,0x2b4d,0xdf0b,0x4fc1,0x2480,0x2b83};

/* Ed25519 group order L = 2^252 + 27742317777372353535851937790883648493 */
static const uint8_t ED_L[32] = {
    0xed,0xd3,0xf5,0x5c,0x1a,0x63,0x12,0x58,0xd6,0x9c,0xf7,0xa2,0xde,0xf9,0xde,0x14,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x10
};

static void set25519(gf r, const gf a) {
    for (int i = 0; i < 16; i++) r[i] = a[i];
}

static void car25519(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += 65536LL;
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536LL;
    }
}

static void sel25519(gf p, gf q, int b) {
    int64_t c = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void pack25519(uint8_t o[32], const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car25519(t); car25519(t); car25519(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
    }
}

static int neq25519(const gf a, const gf b) {
    uint8_t c[32], d[32];
    pack25519(c, a);
    pack25519(d, b);
    return ct_memcmp(c, d, 32) != 0;
}

static uint8_t par25519(const gf a) {
    uint8_t d[32];
    pack25519(d, a);
    return d[0] & 1;
}

static void unpack25519(gf o, const uint8_t n[32]) {
    for (int i = 0; i < 16; i++) o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

static void gf_add(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void gf_sub(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void gf_mul(gf o, const gf a, const gf b) {
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car25519(o);
    car25519(o);
}

static void gf_sq(gf o, const gf a) { gf_mul(o, a, a); }

static void inv25519(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) {
        gf_sq(c, c);
        if (a != 2 && a != 4) gf_mul(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

static void pow2523(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 250; a >= 0; a--) {
        gf_sq(c, c);
        if (a != 1) gf_mul(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

static void pt_add(gf p[4], gf q[4]) {
    gf a, b, c, d, t, e, f, g, h;
    gf_sub(a, p[1], p[0]); gf_sub(t, q[1], q[0]); gf_mul(a, a, t);
    gf_add(b, p[0], p[1]); gf_add(t, q[0], q[1]); gf_mul(b, b, t);
    gf_mul(c, p[3], q[3]); gf_mul(c, c, D2_ED);
    gf_mul(d, p[2], q[2]); gf_add(d, d, d);
    gf_sub(e, b, a); gf_sub(f, d, c); gf_add(g, d, c); gf_add(h, b, a);
    gf_mul(p[0], e, f); gf_mul(p[1], h, g); gf_mul(p[2], g, f); gf_mul(p[3], e, h);
}

static void pt_cswap(gf p[4], gf q[4], uint8_t b) {
    for (int i = 0; i < 4; i++) sel25519(p[i], q[i], b);
}

static void pt_pack(uint8_t r[32], gf p[4]) {
    gf tx, ty, zi;
    inv25519(zi, p[2]);
    gf_mul(tx, p[0], zi);
    gf_mul(ty, p[1], zi);
    pack25519(r, ty);
    r[31] ^= (uint8_t)(par25519(tx) << 7);
}

static void scalarmult(gf p[4], gf q[4], const uint8_t s[32]) {
    set25519(p[0], gf0); set25519(p[1], gf1);
    set25519(p[2], gf1); set25519(p[3], gf0);
    for (int i = 255; i >= 0; i--) {
        uint8_t b = (uint8_t)((s[i / 8] >> (i & 7)) & 1);
        pt_cswap(p, q, b);
        pt_add(q, p);
        pt_add(p, p);
        pt_cswap(p, q, b);
    }
}

static void scalarbase(gf p[4], const uint8_t s[32]) {
    gf q[4];
    set25519(q[0], X_BASE); set25519(q[1], Y_BASE);
    set25519(q[2], gf1);    gf_mul(q[3], X_BASE, Y_BASE);
    scalarmult(p, q, s);
}

static void modL(uint8_t r[32], int64_t x[64]) {
    for (int i = 63; i >= 32; i--) {
        int64_t carry = 0;
        for (int j = i - 32; j < i - 12; j++) {
            x[j] += carry - 16 * x[i] * (int64_t)ED_L[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[i - 12] += carry;
        x[i] = 0;
    }
    int64_t carry = 0;
    for (int j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * (int64_t)ED_L[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (int j = 0; j < 32; j++) x[j] -= carry * (int64_t)ED_L[j];
    for (int i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

static void reduce_scalar(uint8_t r[64]) {
    int64_t x[64];
    for (int i = 0; i < 64; i++) x[i] = (int64_t)r[i];
    modL(r, x);
}

static int unpackneg(gf r[4], const uint8_t p[32]) {
    gf t, chk, num, den, den2, den4, den6;
    set25519(r[2], gf1);
    unpack25519(r[1], p);
    gf_sq(num, r[1]);
    gf_mul(den, num, D_ED);
    gf_sub(num, num, r[2]);
    gf_add(den, r[2], den);
    gf_sq(den2, den);
    gf_sq(den4, den2);
    gf_mul(den6, den4, den2);
    gf_mul(t, den6, num);
    gf_mul(t, t, den);
    pow2523(t, t);
    gf_mul(t, t, num);
    gf_mul(t, t, den);
    gf_mul(t, t, den);
    gf_mul(r[0], t, den);
    gf_sq(chk, r[0]);
    gf_mul(chk, chk, den);
    if (neq25519(chk, num)) gf_mul(r[0], r[0], I_SQRT);
    gf_sq(chk, r[0]);
    gf_mul(chk, chk, den);
    if (neq25519(chk, num)) return -1;
    if (par25519(r[0]) == (p[31] >> 7)) gf_sub(r[0], gf0, r[0]);
    gf_mul(r[3], r[0], r[1]);
    return 0;
}

/* Reject non-canonical S >= L per RFC 8032 §5.1.7 (prevents signature malleability) */
static bool scalar_lt_L(const uint8_t s[32]) {
    for (int i = 31; i >= 0; i--) {
        if (s[i] < ED_L[i]) return true;
        if (s[i] > ED_L[i]) return false;
    }
    return false;
}

static bool ed25519_verify(const uint8_t sig[64], const uint8_t *msg, size_t mlen, const uint8_t pk[32]) {
    if (!scalar_lt_L(sig + 32)) return false;

    gf p[4], q[4];
    if (unpackneg(q, pk) != 0) return false;

    uint8_t h[64];
    sha512_ctx_t ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, sig, 32);
    sha512_update(&ctx, pk, 32);
    if (mlen > 0) sha512_update(&ctx, msg, mlen);
    sha512_final(&ctx, h);
    reduce_scalar(h);

    scalarmult(p, q, h);
    scalarbase(q, sig + 32);
    pt_add(p, q);

    uint8_t t[32];
    pt_pack(t, p);
    return ct_memcmp(sig, t, 32) == 0;
}

/* ---- RFC 8032 Official Test Vectors Self-Test ---- */

static bool run_self_test(void) {
    /* RFC 8032 Section 7.1 TEST 1 (empty message) */
    uint8_t pk1[32], sig1[64];
    if (!hex_decode("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk1, 32)) return false;
    if (!hex_decode("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                    "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b", sig1, 64)) return false;
    if (!ed25519_verify(sig1, (const uint8_t *)"", 0, pk1)) return false;
    sig1[0] ^= 1;
    if (ed25519_verify(sig1, (const uint8_t *)"", 0, pk1)) return false;

    /* RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72) */
    uint8_t pk2[32], sig2[64], m2[1] = { 0x72 };
    if (!hex_decode("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", pk2, 32)) return false;
    if (!hex_decode("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
                    "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00", sig2, 64)) return false;
    if (!ed25519_verify(sig2, m2, 1, pk2)) return false;

    /* RFC 8032 Section 7.1 TEST 3 (2-byte message 0xaf82) */
    uint8_t pk3[32], sig3[64], m3[2] = { 0xaf, 0x82 };
    if (!hex_decode("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", pk3, 32)) return false;
    if (!hex_decode("6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
                    "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a", sig3, 64)) return false;
    if (!ed25519_verify(sig3, m3, 2, pk3)) return false;

    /* SHA-256("abc") NIST vector */
    sha256_ctx_t s256;
    uint8_t d256[32], exp256[32];
    sha256_init(&s256);
    sha256_update(&s256, (const uint8_t *)"abc", 3);
    sha256_final(&s256, d256);
    if (!hex_decode("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", exp256, 32)) return false;
    if (ct_memcmp(d256, exp256, 32) != 0) return false;

    return true;
}

static bool sha256_file(const char *path, uint8_t out[32], uint64_t *size_out) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); return false; }
#ifdef POSIX_FADV_SEQUENTIAL
    (void)posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    uint8_t buf[65536];
    uint64_t total = 0;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; close(fd); return false; }
        if (n == 0) break;
        sha256_update(&ctx, buf, (size_t)n);
        uint64_t prev = total;
        total += (uint64_t)n;
#ifdef POSIX_FADV_DONTNEED
        if ((total >> 22) != (prev >> 22)) {
            (void)posix_fadvise(fd, 0, (off_t)total, POSIX_FADV_DONTNEED);
        }
#else
        (void)prev;
#endif
    }
#ifdef POSIX_FADV_DONTNEED
    (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
#endif
    close(fd);
    sha256_final(&ctx, out);
    if (size_out) *size_out = total;
    return true;
}

static bool load_pubkey(const char *arg, uint8_t pk[32]) {
    if (!arg || !arg[0]) {
        /* Try /etc/korraos/ota-pubkey.hex if present, else compiled-in default */
        FILE *f = fopen("/etc/korraos/ota-pubkey.hex", "r");
        if (f) {
            char line[128] = "";
            if (fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\r\n \t")] = '\0';
                fclose(f);
                return hex_decode(line, pk, 32);
            }
            fclose(f);
            return false;
        }
        return hex_decode(KORRA_DEFAULT_PUBKEY_HEX, pk, 32);
    }
    if (strlen(arg) == 64 && hex_decode(arg, pk, 32)) return true;
    FILE *f = fopen(arg, "r");
    if (!f) return false;
    char line[128] = "";
    bool ok = false;
    if (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n \t")] = '\0';
        ok = hex_decode(line, pk, 32);
    }
    fclose(f);
    return ok;
}

static bool parse_semver(const char *s, unsigned long out[3]) {
    if (!s || !*s) return false;
    if (*s == 'v' || *s == 'V') s++;
    out[0] = out[1] = out[2] = 0;
    for (int i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9') return false;
        char *ep = NULL;
        errno = 0;
        unsigned long v = strtoul(s, &ep, 10);
        if (errno != 0 || ep == s) return false;
        out[i] = v;
        s = ep;
        if (i < 2) {
            if (*s == '.') s++;
            else if (*s == '\0' || *s == '-' || *s == '+') break;
            else return false;
        }
    }
    return (*s == '\0' || *s == '-' || *s == '+');
}

static int compare_semver(const char *a, const char *b) {
    unsigned long va[3], vb[3];
    if (!parse_semver(a, va) || !parse_semver(b, vb)) return -2;
    for (int i = 0; i < 3; i++) {
        if (va[i] < vb[i]) return -1;
        if (va[i] > vb[i]) return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *pk_arg = NULL;
    const char *min_ver = NULL;
    const char *img_path = NULL;
    const char *man_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--self-test") == 0) {
            if (run_self_test()) {
                printf("korra-ota-verify: RFC 8032 Ed25519 + SHA-256 self-test PASS\n");
                return 0;
            }
            fprintf(stderr, "ERROR: self-test FAILED\n");
            return 1;
        } else if (strcmp(argv[i], "--pubkey") == 0 && i + 1 < argc) {
            pk_arg = argv[++i];
        } else if (strcmp(argv[i], "--min-version") == 0 && i + 1 < argc) {
            min_ver = argv[++i];
        } else if (!img_path) {
            img_path = argv[i];
        } else if (!man_path) {
            man_path = argv[i];
        } else {
            fprintf(stderr, "Usage: %s [--self-test] [--pubkey <hex|file>] [--min-version <ver>] <rootfs.tar.gz> <manifest>\n", argv[0]);
            return 2;
        }
    }
    if (!img_path || !man_path) {
        fprintf(stderr, "Usage: %s [--self-test] [--pubkey <hex|file>] [--min-version <ver>] <rootfs.tar.gz> <manifest>\n", argv[0]);
        return 2;
    }

    uint8_t pk[32];
    if (!load_pubkey(pk_arg, pk)) {
        fprintf(stderr, "ERROR: invalid Ed25519 public key\n");
        return 1;
    }

    /* Read signed manifest (max 4096 bytes) */
    int mfd = open(man_path, O_RDONLY | O_NOFOLLOW);
    if (mfd < 0) {
        fprintf(stderr, "ERROR: cannot open manifest: %s\n", man_path);
        return 1;
    }
    char mbuf[4097];
    ssize_t mlen = read(mfd, mbuf, sizeof(mbuf) - 1);
    close(mfd);
    if (mlen <= 0 || mlen >= 4096) {
        fprintf(stderr, "ERROR: invalid manifest size\n");
        return 1;
    }
    mbuf[mlen] = '\0';

    /* Locate final "\nsig=<128-hex>" line */
    char *sig_line = strstr(mbuf, "\nsig=");
    if (!sig_line) {
        fprintf(stderr, "ERROR: manifest missing Ed25519 signature line\n");
        return 1;
    }
    size_t payload_len = (size_t)(sig_line - mbuf) + 1; /* includes trailing '\n' before sig= */
    const char *sig_hex = sig_line + 5;
    char sig_clean[132] = "";
    size_t sl = 0;
    while (sig_hex[sl] && sig_hex[sl] != '\n' && sig_hex[sl] != '\r' && sl < sizeof(sig_clean) - 1) {
        sig_clean[sl] = sig_hex[sl];
        sl++;
    }
    sig_clean[sl] = '\0';
    /* Ensure no trailing garbage after sig line */
    const char *tail = sig_hex + sl;
    while (*tail == '\r' || *tail == '\n') tail++;
    if (*tail != '\0') {
        fprintf(stderr, "ERROR: unexpected trailing data after signature\n");
        return 1;
    }
    uint8_t sig[64];
    if (!hex_decode(sig_clean, sig, 64)) {
        fprintf(stderr, "ERROR: malformed Ed25519 signature hex\n");
        return 1;
    }

    /* 1. Verify Ed25519 signature over manifest payload BEFORE parsing/trusting fields */
    if (!ed25519_verify(sig, (const uint8_t *)mbuf, payload_len, pk)) {
        fprintf(stderr, "ERROR: Ed25519 signature verification FAILED\n");
        return 1;
    }

    /* 2. Parse verified manifest fields */
    char payload[4097];
    memcpy(payload, mbuf, payload_len);
    payload[payload_len] = '\0';

    bool hdr_ok = false;
    char version[64] = "", board[64] = "", sha_hex[80] = "";
    uint64_t want_size = 0;
    bool have_size = false;

    char *save = NULL;
    int line_no = 0;
    for (char *ln = strtok_r(payload, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save), line_no++) {
        ln[strcspn(ln, "\r")] = '\0';
        if (line_no == 0) {
            if (strcmp(ln, "KORRAOS-OTA-V1") == 0) hdr_ok = true;
            continue;
        }
        if (strncmp(ln, "version=", 8) == 0) snprintf(version, sizeof(version), "%.63s", ln + 8);
        else if (strncmp(ln, "board=", 6) == 0) snprintf(board, sizeof(board), "%.63s", ln + 6);
        else if (strncmp(ln, "sha256=", 7) == 0) snprintf(sha_hex, sizeof(sha_hex), "%.79s", ln + 7);
        else if (strncmp(ln, "size=", 5) == 0) {
            char *ep = NULL;
            errno = 0;
            unsigned long long v = strtoull(ln + 5, &ep, 10);
            if (errno == 0 && ep && *ep == '\0' && v > 0) { want_size = (uint64_t)v; have_size = true; }
        }
    }

    if (!hdr_ok || !version[0] || !have_size || strcmp(board, KORRA_EXPECTED_BOARD) != 0) {
        fprintf(stderr, "ERROR: manifest header/board/metadata invalid (board=%s)\n", board);
        return 1;
    }
    if (min_ver && min_ver[0]) {
        int cmp = compare_semver(version, min_ver);
        if (cmp < 0) {
            fprintf(stderr, "ERROR: OTA downgrade blocked (manifest=%s < current=%s)\n", version, min_ver);
            return 1;
        }
    }
    uint8_t want_sha[32];
    if (!hex_decode(sha_hex, want_sha, 32)) {
        fprintf(stderr, "ERROR: invalid manifest sha256\n");
        return 1;
    }

    /* 3. Verify image file size and streaming SHA-256 */
    uint8_t got_sha[32];
    uint64_t got_size = 0;
    if (!sha256_file(img_path, got_sha, &got_size)) {
        fprintf(stderr, "ERROR: failed to read image file: %s\n", img_path);
        return 1;
    }
    if (got_size != want_size) {
        fprintf(stderr, "ERROR: image size mismatch (manifest=%llu actual=%llu)\n",
                (unsigned long long)want_size, (unsigned long long)got_size);
        return 1;
    }
    if (ct_memcmp(got_sha, want_sha, 32) != 0) {
        fprintf(stderr, "ERROR: image SHA-256 mismatch\n");
        return 1;
    }

    printf("OK version=%s board=%s size=%llu sha256=%s\n",
           version, board, (unsigned long long)got_size, sha_hex);
    return 0;
}
