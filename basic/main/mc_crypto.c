/* Cryptographic primitives used by the MeshCore protocol:
 *   - SHA-256 / HMAC-SHA256 (packet hashes, ACKs, channel hashes, 2 byte MACs)
 *   - AES-128 in ECB mode (MeshCore's "encrypt-then-MAC" payload format)
 *   - Ed25519 signatures and X25519-style key agreement (vendored orlp/ed25519)
 * These are small self-contained implementations so the firmware does not
 * depend on how the IDF's mbedTLS/PSA layer is configured.
 */

#include <string.h>

#include "mc_crypto.h"
#include "ed25519/ed_25519.h"

/* ---------------------------------------------------------------- SHA-256 */

typedef struct {
	uint32_t h[8];
	uint64_t total;
	uint8_t  buf[64];
	size_t   buf_len;
} sha256_ctx_t;

static const uint32_t K256[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx_t *c, const uint8_t *p)
{
	uint32_t w[64];
	for (int i = 0; i < 16; i++) {
		w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
		       ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
	}
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
	uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t t1 = h + S1 + ch + K256[i] + w[i];
		uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
		uint32_t mj = (a & b) ^ (a & cc) ^ (b & cc);
		uint32_t t2 = S0 + mj;
		h = g; g = f; f = e; e = d + t1;
		d = cc; cc = b; b = a; a = t1 + t2;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
	c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(sha256_ctx_t *c)
{
	static const uint32_t iv[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
	};
	memcpy(c->h, iv, sizeof(iv));
	c->total = 0;
	c->buf_len = 0;
}

static void sha256_update(sha256_ctx_t *c, const uint8_t *data, size_t len)
{
	c->total += len;
	while (len > 0) {
		size_t n = 64 - c->buf_len;
		if (n > len) n = len;
		memcpy(c->buf + c->buf_len, data, n);
		c->buf_len += n;
		data += n;
		len -= n;
		if (c->buf_len == 64) {
			sha256_block(c, c->buf);
			c->buf_len = 0;
		}
	}
}

static void sha256_final(sha256_ctx_t *c, uint8_t out[32])
{
	uint64_t bits = c->total * 8;
	uint8_t pad = 0x80;
	sha256_update(c, &pad, 1);
	pad = 0;
	while (c->buf_len != 56) sha256_update(c, &pad, 1);
	uint8_t len_be[8];
	for (int i = 0; i < 8; i++) len_be[i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_update(c, len_be, 8);
	for (int i = 0; i < 8; i++) {
		out[4 * i] = c->h[i] >> 24;
		out[4 * i + 1] = c->h[i] >> 16;
		out[4 * i + 2] = c->h[i] >> 8;
		out[4 * i + 3] = c->h[i];
	}
}

void mc_sha256_2(uint8_t *out, size_t out_len, const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len)
{
	sha256_ctx_t c;
	uint8_t full[32];
	sha256_init(&c);
	if (a_len) sha256_update(&c, a, a_len);
	if (b_len) sha256_update(&c, b, b_len);
	sha256_final(&c, full);
	if (out_len > 32) out_len = 32;
	memcpy(out, full, out_len);
}

void mc_sha256(uint8_t *out, size_t out_len, const uint8_t *msg, size_t len)
{
	mc_sha256_2(out, out_len, msg, len, NULL, 0);
}

void mc_hmac_sha256(uint8_t out[32], const uint8_t *key, size_t key_len, const uint8_t *msg, size_t len)
{
	uint8_t k[64] = {0};
	uint8_t ipad[64], opad[64], inner[32];
	sha256_ctx_t c;

	if (key_len > 64) {
		mc_sha256(k, 32, key, key_len);
	} else {
		memcpy(k, key, key_len);
	}
	for (int i = 0; i < 64; i++) {
		ipad[i] = k[i] ^ 0x36;
		opad[i] = k[i] ^ 0x5c;
	}
	sha256_init(&c);
	sha256_update(&c, ipad, 64);
	sha256_update(&c, msg, len);
	sha256_final(&c, inner);
	sha256_init(&c);
	sha256_update(&c, opad, 64);
	sha256_update(&c, inner, 32);
	sha256_final(&c, out);
}

/* ---------------------------------------------------------------- AES-128 */

static uint8_t sbox[256];
static uint8_t inv_sbox[256];
static bool tables_ready;

static uint8_t rotl8(uint8_t x, int n)
{
	return (uint8_t)((x << n) | (x >> (8 - n)));
}

static uint8_t xtime(uint8_t x)
{
	return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0));
}

static uint8_t gmul(uint8_t a, uint8_t b)
{
	uint8_t r = 0;
	while (b) {
		if (b & 1) r ^= a;
		a = xtime(a);
		b >>= 1;
	}
	return r;
}

/* Generates the S-box from the GF(2^8) multiplicative inverse. */
static void aes_init_tables(void)
{
	uint8_t p = 1, q = 1;
	do {
		p = p ^ (uint8_t)(p << 1) ^ ((p & 0x80) ? 0x1B : 0);      /* p *= 3 */
		q ^= (uint8_t)(q << 1);                                   /* q /= 3 */
		q ^= (uint8_t)(q << 2);
		q ^= (uint8_t)(q << 4);
		if (q & 0x80) q ^= 0x09;
		uint8_t x = q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4);
		sbox[p] = x ^ 0x63;
	} while (p != 1);
	sbox[0] = 0x63;
	for (int i = 0; i < 256; i++) inv_sbox[sbox[i]] = (uint8_t)i;
	tables_ready = true;
}

typedef struct { uint8_t rk[176]; } aes128_t;

static void aes_set_key(aes128_t *a, const uint8_t key[16])
{
	uint8_t rcon = 1;
	memcpy(a->rk, key, 16);
	for (int i = 16; i < 176; i += 4) {
		uint8_t t[4] = { a->rk[i - 4], a->rk[i - 3], a->rk[i - 2], a->rk[i - 1] };
		if (i % 16 == 0) {
			uint8_t t0 = t[0];
			t[0] = sbox[t[1]] ^ rcon;
			t[1] = sbox[t[2]];
			t[2] = sbox[t[3]];
			t[3] = sbox[t0];
			rcon = xtime(rcon);
		}
		for (int j = 0; j < 4; j++) a->rk[i + j] = a->rk[i - 16 + j] ^ t[j];
	}
}

static void add_round_key(uint8_t s[16], const uint8_t *rk)
{
	for (int i = 0; i < 16; i++) s[i] ^= rk[i];
}

static void sub_bytes(uint8_t s[16], const uint8_t *box)
{
	for (int i = 0; i < 16; i++) s[i] = box[s[i]];
}

/* State is column-major: s[4 * column + row]. */
static void shift_rows(uint8_t s[16])
{
	uint8_t t[16];
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) t[4 * c + r] = s[4 * ((c + r) % 4) + r];
	memcpy(s, t, 16);
}

static void inv_shift_rows(uint8_t s[16])
{
	uint8_t t[16];
	for (int c = 0; c < 4; c++)
		for (int r = 0; r < 4; r++) t[4 * ((c + r) % 4) + r] = s[4 * c + r];
	memcpy(s, t, 16);
}

static void mix_columns(uint8_t s[16])
{
	for (int c = 0; c < 4; c++) {
		uint8_t *p = &s[4 * c];
		uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
		p[0] = xtime(a0) ^ (xtime(a1) ^ a1) ^ a2 ^ a3;
		p[1] = a0 ^ xtime(a1) ^ (xtime(a2) ^ a2) ^ a3;
		p[2] = a0 ^ a1 ^ xtime(a2) ^ (xtime(a3) ^ a3);
		p[3] = (xtime(a0) ^ a0) ^ a1 ^ a2 ^ xtime(a3);
	}
}

static void inv_mix_columns(uint8_t s[16])
{
	for (int c = 0; c < 4; c++) {
		uint8_t *p = &s[4 * c];
		uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
		p[0] = gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9);
		p[1] = gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13);
		p[2] = gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11);
		p[3] = gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14);
	}
}

static void aes_encrypt_block(const aes128_t *a, uint8_t out[16], const uint8_t in[16])
{
	uint8_t s[16];
	memcpy(s, in, 16);
	add_round_key(s, a->rk);
	for (int r = 1; r < 10; r++) {
		sub_bytes(s, sbox);
		shift_rows(s);
		mix_columns(s);
		add_round_key(s, a->rk + 16 * r);
	}
	sub_bytes(s, sbox);
	shift_rows(s);
	add_round_key(s, a->rk + 160);
	memcpy(out, s, 16);
}

static void aes_decrypt_block(const aes128_t *a, uint8_t out[16], const uint8_t in[16])
{
	uint8_t s[16];
	memcpy(s, in, 16);
	add_round_key(s, a->rk + 160);
	for (int r = 9; r >= 1; r--) {
		inv_shift_rows(s);
		sub_bytes(s, inv_sbox);
		add_round_key(s, a->rk + 16 * r);
		inv_mix_columns(s);
	}
	inv_shift_rows(s);
	sub_bytes(s, inv_sbox);
	add_round_key(s, a->rk);
	memcpy(out, s, 16);
}

void mc_crypto_init(void)
{
	if (!tables_ready) aes_init_tables();
}

int mc_encrypt(const uint8_t key[MC_CIPHER_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len)
{
	aes128_t aes;
	uint8_t *dp = dest;
	mc_crypto_init();
	aes_set_key(&aes, key);
	while (src_len >= 16) {
		aes_encrypt_block(&aes, dp, src);
		dp += 16; src += 16; src_len -= 16;
	}
	if (src_len > 0) {
		uint8_t tmp[16] = {0};
		memcpy(tmp, src, src_len);
		aes_encrypt_block(&aes, dp, tmp);
		dp += 16;
	}
	return (int)(dp - dest);
}

int mc_decrypt(const uint8_t key[MC_CIPHER_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len)
{
	aes128_t aes;
	const uint8_t *sp = src;
	uint8_t *dp = dest;
	mc_crypto_init();
	aes_set_key(&aes, key);
	while (sp - src < src_len) {
		aes_decrypt_block(&aes, dp, sp);
		dp += 16; sp += 16;
	}
	return (int)(sp - src);
}

int mc_encrypt_then_mac(const uint8_t secret[MC_PUB_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len)
{
	uint8_t mac[32];
	int enc_len = mc_encrypt(secret, dest + MC_CIPHER_MAC_SIZE, src, src_len);
	mc_hmac_sha256(mac, secret, MC_PUB_KEY_SIZE, dest + MC_CIPHER_MAC_SIZE, enc_len);
	memcpy(dest, mac, MC_CIPHER_MAC_SIZE);
	return MC_CIPHER_MAC_SIZE + enc_len;
}

int mc_mac_then_decrypt(const uint8_t secret[MC_PUB_KEY_SIZE], uint8_t *dest, const uint8_t *src, int src_len)
{
	uint8_t mac[32];
	if (src_len <= MC_CIPHER_MAC_SIZE) return 0;
	int enc_len = src_len - MC_CIPHER_MAC_SIZE;
	if (enc_len % MC_CIPHER_BLOCK_SIZE != 0) return 0;

	mc_hmac_sha256(mac, secret, MC_PUB_KEY_SIZE, src + MC_CIPHER_MAC_SIZE, enc_len);
	if (memcmp(mac, src, MC_CIPHER_MAC_SIZE) != 0) return 0;
	return mc_decrypt(secret, dest, src + MC_CIPHER_MAC_SIZE, enc_len);
}

/* ---------------------------------------------------------------- Ed25519 */

void mc_identity_generate(mc_local_identity_t *id)
{
	uint8_t seed[MC_SEED_SIZE];
	/* Hash prefixes 0x00 and 0xFF are reserved by the protocol. */
	for (int attempt = 0; attempt < 16; attempt++) {
		mc_random(seed, sizeof(seed));
		ed25519_create_keypair(id->pub_key, id->prv_key, seed);
		if (id->pub_key[0] != 0x00 && id->pub_key[0] != 0xFF) break;
	}
	memset(seed, 0, sizeof(seed));
}

void mc_identity_from_private_key(mc_local_identity_t *id, const uint8_t prv[MC_PRV_KEY_SIZE])
{
	memcpy(id->prv_key, prv, MC_PRV_KEY_SIZE);
	ed25519_derive_pub(id->pub_key, id->prv_key);
}

bool mc_identity_validate_private_key(const uint8_t prv[MC_PRV_KEY_SIZE])
{
	/* Same self-consistency check as MeshCore: key agreement with a known test client must match both ways. */
	static const uint8_t test_client_prv[64] = {
		0x70, 0x65, 0xe1, 0x8f, 0xd9, 0xfa, 0xbb, 0x70, 0xc1, 0xed, 0x90, 0xdc, 0xa1, 0x99, 0x07, 0xde,
		0x69, 0x8c, 0x88, 0xb7, 0x09, 0xea, 0x14, 0x6e, 0xaf, 0xd9, 0x3d, 0x9b, 0x83, 0x0c, 0x7b, 0x60,
		0xc4, 0x68, 0x11, 0x93, 0xc7, 0x9b, 0xbc, 0x39, 0x94, 0x5b, 0xa8, 0x06, 0x41, 0x04, 0xbb, 0x61,
		0x8f, 0x8f, 0xd7, 0xa8, 0x4a, 0x0a, 0xf6, 0xf5, 0x70, 0x33, 0xd6, 0xe8, 0xdd, 0xcd, 0x64, 0x71
	};
	static const uint8_t test_client_pub[32] = {
		0x1e, 0xc7, 0x71, 0x75, 0xb0, 0x91, 0x8e, 0xd2, 0x06, 0xf9, 0xae, 0x04, 0xec, 0x13, 0x6d, 0x6d,
		0x5d, 0x43, 0x15, 0xbb, 0x26, 0x30, 0x54, 0x27, 0xf6, 0x45, 0xb4, 0x92, 0xe9, 0x35, 0x0c, 0x10
	};
	uint8_t pub[32], ss1[32], ss2[32];

	ed25519_derive_pub(pub, prv);
	if (pub[0] == 0x00 || pub[0] == 0xFF) return false;

	ed25519_key_exchange(ss1, test_client_pub, prv);
	ed25519_key_exchange(ss2, pub, test_client_prv);
	if (memcmp(ss1, ss2, 32) != 0) return false;

	for (int i = 0; i < 32; i++) {
		if (ss1[i] != 0) return true;
	}
	return false;
}

void mc_identity_sign(const mc_local_identity_t *id, uint8_t sig[MC_SIGNATURE_SIZE], const uint8_t *msg, size_t len)
{
	ed25519_sign(sig, msg, len, id->pub_key, id->prv_key);
}

bool mc_identity_verify(const uint8_t pub[MC_PUB_KEY_SIZE], const uint8_t sig[MC_SIGNATURE_SIZE], const uint8_t *msg, size_t len)
{
	return ed25519_verify(sig, msg, len, pub) != 0;
}

void mc_identity_shared_secret(uint8_t secret[MC_PUB_KEY_SIZE], const mc_local_identity_t *id, const uint8_t other_pub[MC_PUB_KEY_SIZE])
{
	ed25519_key_exchange(secret, other_pub, id->prv_key);
}

void mc_to_hex(char *dest, const uint8_t *src, size_t len)
{
	static const char hex[] = "0123456789ABCDEF";
	while (len--) {
		*dest++ = hex[*src >> 4];
		*dest++ = hex[*src & 0x0F];
		src++;
	}
	*dest = 0;
}
