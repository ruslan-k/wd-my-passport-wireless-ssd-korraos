#ifndef KORRA_CLOUD_CRYPT_H
#define KORRA_CLOUD_CRYPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RCLONE_CRYPT_HEADER_LEN 32 /* "RCLONE\x00\x00" (8) + 24-byte nonce */
#define RCLONE_CRYPT_BLOCK_PT   65536
#define RCLONE_CRYPT_BLOCK_MAC  16
#define RCLONE_CRYPT_BLOCK_CT   (RCLONE_CRYPT_BLOCK_PT + RCLONE_CRYPT_BLOCK_MAC)

typedef struct {
    uint8_t data_key[32];
    uint8_t name_key[32];
    uint8_t name_tweak[16];
    bool    initialized;
} cloud_crypt_ctx_t;

void cloud_secure_zero(void *p, size_t n);
bool cloud_csprng(uint8_t *out, size_t n);

void cloud_sha256(const uint8_t *in, size_t len, uint8_t out[32]);
void cloud_sha256_hex(const uint8_t *in, size_t len, char out[65]);
void cloud_hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen, uint8_t out[32]);
void cloud_pbkdf2_sha256(const uint8_t *pw, size_t pw_len, const uint8_t *salt, size_t salt_len,
                         uint32_t iters, uint8_t *dk, size_t dk_len);

bool cloud_base64url_encode(const uint8_t *in, size_t in_len, char *out, size_t out_sz);
bool cloud_base32hex_encode_lower(const uint8_t *in, size_t in_len, char *out, size_t out_sz);
bool cloud_base32hex_decode_lower(const char *in, uint8_t *out, size_t out_cap, size_t *out_len);

/* Derive rclone crypt keys using scrypt(N=16384, r=8, p=1).
 * Empty salt uses rclone's built-in default salt. */
bool cloud_crypt_derive(cloud_crypt_ctx_t *ctx, const char *password, const char *salt);

/* Deterministic encrypted file size for rclone crypt format. */
uint64_t cloud_crypt_enc_size(uint64_t plain_size);

/* Compute block nonce = base_nonce + block_index (24-byte little-endian). */
void cloud_crypt_nonce_add64(const uint8_t base[24], uint64_t add, uint8_t out[24]);

/* Seal/open one block (up to 65536 plaintext bytes) with XSalsa20-Poly1305. */
void cloud_crypt_seal_block(const uint8_t key[32], const uint8_t nonce[24],
                            const uint8_t *pt, size_t pt_len, uint8_t *ct_out);
bool cloud_crypt_open_block(const uint8_t key[32], const uint8_t nonce[24],
                            const uint8_t *ct, size_t ct_len, uint8_t *pt_out);

/* Encrypt/decrypt single path segment (no slashes) using AES-256-EME + base32hex lower. */
bool cloud_crypt_enc_segment(const cloud_crypt_ctx_t *ctx, const char *plain, char *out, size_t out_sz);
bool cloud_crypt_dec_segment(const cloud_crypt_ctx_t *ctx, const char *enc, char *out, size_t out_sz);

/* rclone obscure (AES-256-CTR with fixed rclone key + 16-byte random IV, base64url no padding). */
bool cloud_rclone_obscure(const char *plain, char *out, size_t out_sz);

/* Run built-in golden vector self-tests (matches rclone v1.74.4). */
bool cloud_crypt_self_test(void);

#endif
