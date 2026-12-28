/* BlackDeck - small portable crypto for the mesh protocols.
 *
 * AES-128/256 (ECB, CTR, CCM), SHA-256, SHA-512, HMAC-SHA256, X25519, Ed25519.
 * Pure C11, no dependencies, no heap, no 128-bit integers, constant tables only.
 * Written for size, not speed. Verified against OpenSSL (tools/mesh/crypto_test.c).
 *
 * This is the only header the rest of the firmware includes; the implementation
 * is split over aes.c, sha2.c, curve25519.c and ed25519.c (see crypto_i.h).
 */
#ifndef BD_CRYPTO_H
#define BD_CRYPTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- AES (FIPS 197); keylen = 16 or 32 bytes ---- */

/* ECB: nblocks 16-byte blocks of buf, encrypted or decrypted in place. */
void bd_aes_ecb(const uint8_t *key, int keylen, bool encrypt, uint8_t *buf, size_t nblocks);
/* CTR: n bytes of buf xored with the key stream, in place. iv is the first counter
 * block; the whole of it is incremented as a 128-bit big-endian number. */
void bd_aes_ctr(const uint8_t *key, int keylen, const uint8_t iv[16], uint8_t *buf, size_t n);
/* AES-CCM (RFC 3610) with a 13-byte nonce (L = 2) and an M-byte tag (4..16, even).
 * Encrypts/decrypts the n bytes of buf in place; aad is authenticated only. */
void bd_aes_ccm_enc(const uint8_t *key, int keylen, const uint8_t nonce[13],
                    const uint8_t *aad, size_t aadlen,
                    uint8_t *buf, size_t n, uint8_t *tag, int taglen);
/* false: tag mismatch (buf is garbage) */
bool bd_aes_ccm_dec(const uint8_t *key, int keylen, const uint8_t nonce[13],
                    const uint8_t *aad, size_t aadlen,
                    uint8_t *buf, size_t n, const uint8_t *tag, int taglen);

/* ---- SHA-2 (FIPS 180-4) and HMAC (RFC 2104); msg = n bytes ---- */
void bd_sha256(const void *msg, size_t n, uint8_t out[32]);
void bd_sha512(const void *msg, size_t n, uint8_t out[64]);
void bd_hmac_sha256(const uint8_t *key, size_t keylen, const void *msg, size_t n, uint8_t out[32]);

/* ---- X25519 (RFC 7748). bd_x25519_base = scalar * 9. ---- */
void bd_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void bd_x25519_base(uint8_t out[32], const uint8_t scalar[32]);

/* ---- Ed25519 (RFC 8032) ----
 * The private key is the 64-byte expanded form used by the orlp/ed25519 library
 * (and so by MeshCore): SHA-512(seed) with the usual clamping. */
void bd_ed25519_keypair(const uint8_t seed[32], uint8_t pub[32], uint8_t prv[64]);
void bd_ed25519_sign(uint8_t sig[64], const void *msg, size_t n,
                     const uint8_t pub[32], const uint8_t prv[64]);
bool bd_ed25519_verify(const uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32]);
/* orlp ed25519_key_exchange: X25519 between an expanded Ed25519 private key and an
 * Ed25519 public key (converted to Montgomery form). */
void bd_ed25519_key_exchange(uint8_t shared[32], const uint8_t pub[32], const uint8_t prv[64]);

#endif
