/* BlackDeck - mesh crypto, declarations shared between the files of this folder.
 *
 * Not for use outside commons/mesh/crypto: the rest of the firmware only sees crypto.h.
 *
 *   aes.c         AES-128/256 block cipher, ECB, CTR and CCM modes
 *   sha2.c        SHA-256, SHA-512, HMAC-SHA256
 *   curve25519.c  arithmetic in GF(2^255 - 19) and the X25519 key exchange
 *   ed25519.c     Ed25519 signatures and the Ed25519 -> X25519 key exchange
 *
 * Two things cross file boundaries: the streaming SHA-512 (Ed25519 hashes several
 * buffers in a row) and the field arithmetic (used by both curves).
 */
#ifndef BD_CRYPTO_I_H
#define BD_CRYPTO_I_H

#include "mesh/crypto/crypto.h"

#include <string.h>

/* The big field / group routines are kept out of line: inlining them into their
 * callers multiplies the code size and the stack frames for no gain. */
#if defined(__GNUC__)
#define BD_NOINLINE __attribute__((noinline))
#else
#define BD_NOINLINE
#endif

/* ------------------------------------------------- streaming SHA-512 (sha2.c) */

/* Hash state: init, any number of updates, then final. */
typedef struct {
    uint64_t h[8];
    uint64_t len; /* total bytes (messages over 2^61 bytes are not supported) */
    uint8_t buf[128];
} bd_sha512_ctx_t;

/* Start a new hash. */
void bd_sha512_init(bd_sha512_ctx_t *c);
/* Append n bytes of message. */
void bd_sha512_update(bd_sha512_ctx_t *c, const void *msg, size_t n);
/* Pad, finish and write the 64-byte digest. The state must not be used again. */
void bd_sha512_final(bd_sha512_ctx_t *c, uint8_t out[64]);

/* ------------------------------- GF(2^255 - 19), 16 limbs of 16 bits (curve25519.c) */

/* A field element: value = sum(limb[i] * 2^(16*i)), little-endian limb order,
 * not necessarily reduced.
 *
 * Limb invariant: every value that is fed to bd_fe_mul has |limb| < 2^19. The
 * output of bd_fe_mul has limbs in [0, 2^16) except limb 0 in [-38, 2^16 + 38),
 * and nothing in this folder chains more than two add/sub steps in between. */
typedef int32_t bd_gf[16];

extern const bd_gf bd_gf_0; /* 0 */
extern const bd_gf bd_gf_1; /* 1 */

/* o = a */
static inline void bd_fe_copy(bd_gf o, const bd_gf a)
{
    memcpy(o, a, sizeof(bd_gf));
}

/* o = a + b, limb by limb, no carry propagation (see the limb invariant) */
static inline void bd_fe_add(bd_gf o, const bd_gf a, const bd_gf b)
{
    int i;
    for (i = 0; i < 16; i++)
        o[i] = a[i] + b[i];
}

/* o = a - b, limb by limb, no borrow propagation: limbs may become negative */
static inline void bd_fe_sub(bd_gf o, const bd_gf a, const bd_gf b)
{
    int i;
    for (i = 0; i < 16; i++)
        o[i] = a[i] - b[i];
}

/* Constant-time conditional swap of p and q: swapped when b = 1, untouched when
 * b = 0 (no other value allowed). No branch or memory access depends on b. */
static inline void bd_fe_cswap(bd_gf p, bd_gf q, uint32_t b)
{
    uint32_t mask = 0u - b, t;
    int i;
    for (i = 0; i < 16; i++) {
        t = mask & ((uint32_t)p[i] ^ (uint32_t)q[i]);
        p[i] = (int32_t)((uint32_t)p[i] ^ t);
        q[i] = (int32_t)((uint32_t)q[i] ^ t);
    }
}

/* o = a * b mod p. o may alias a and/or b. */
BD_NOINLINE void bd_fe_mul(bd_gf o, const bd_gf a, const bd_gf b);

/* o = a^2 mod p. o may alias a. */
static inline void bd_fe_sq(bd_gf o, const bd_gf a)
{
    bd_fe_mul(o, a, a);
}

/* o = a^(p-2) = 1/a (0 for a = 0). o may alias a. */
void bd_fe_inv(bd_gf o, const bd_gf a);
/* o = a^((p-5)/8), the exponentiation behind the square root. o may alias a. */
void bd_fe_pow2523(bd_gf o, const bd_gf a);
/* Load a 32-byte little-endian value; the top bit (bit 255) is ignored. */
void bd_fe_unpack(bd_gf o, const uint8_t n[32]);
/* Fully reduce n mod p and store it as 32 little-endian bytes (canonical encoding). */
void bd_fe_pack(uint8_t o[32], const bd_gf n);

#endif
