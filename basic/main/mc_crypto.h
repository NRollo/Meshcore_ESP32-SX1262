#pragma once

#include "mc_defs.h"

/* Platform hooks (implemented in mc_platform.c, or by a test harness). */
void     mc_random(uint8_t *dest, size_t len);
uint32_t mc_millis(void);
uint32_t mc_rtc_get(void);
void     mc_rtc_set(uint32_t epoch_secs);
uint32_t mc_rtc_get_unique(void);

void mc_crypto_init(void);

/* SHA-256, truncated to out_len bytes. */
void mc_sha256(uint8_t *out, size_t out_len, const uint8_t *msg, size_t len);
void mc_sha256_2(uint8_t *out, size_t out_len, const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len);
void mc_hmac_sha256(uint8_t out[32], const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len);

/* AES-128 ECB. Source lengths are rounded up to whole blocks (zero padded). */
int mc_encrypt(const uint8_t key[MC_CIPHER_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len);
int mc_decrypt(const uint8_t key[MC_CIPHER_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len);

/* secret is always 32 bytes: AES key is its first 16 bytes, HMAC key all 32. */
int mc_encrypt_then_mac(const uint8_t secret[MC_PUB_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len);
int mc_mac_then_decrypt(const uint8_t secret[MC_PUB_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len);

/* Ed25519 identities */
void mc_identity_generate(mc_local_identity_t *id);
bool mc_identity_validate_private_key(const uint8_t prv[MC_PRV_KEY_SIZE]);
void mc_identity_from_private_key(mc_local_identity_t *id, const uint8_t prv[MC_PRV_KEY_SIZE]);
void mc_identity_sign(const mc_local_identity_t *id, uint8_t sig[MC_SIGNATURE_SIZE], const uint8_t *msg, size_t len);
bool mc_identity_verify(const uint8_t pub[MC_PUB_KEY_SIZE], const uint8_t sig[MC_SIGNATURE_SIZE], const uint8_t *msg, size_t len);
void mc_identity_shared_secret(uint8_t secret[MC_PUB_KEY_SIZE], const mc_local_identity_t *id, const uint8_t other_pub[MC_PUB_KEY_SIZE]);

void mc_to_hex(char *dest, const uint8_t *src, size_t len);
