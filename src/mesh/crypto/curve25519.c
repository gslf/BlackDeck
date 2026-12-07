/* BlackDeck - mesh crypto: arithmetic modulo p = 2^255 - 19 and X25519.
 *
 * The field code follows the TweetNaCl layout (16 limbs of 16 bits) but keeps
 * the limbs in int32_t so that the field multiplication is built from
 * 32x32->64 multiplies, which is what a 32-bit MCU does well. No 128-bit
 * integers are needed. Written for size, not speed.
 *
 * Assumes '>>' on negative signed integers is an arithmetic shift (true for
 * gcc/clang on every target we build for).
 *
 * The field element type, the limb invariant and the small inline operations
 * (copy, add, sub, conditional swap, square) are in crypto_i.h; this file has
 * the out-of-line ones and, on top of them, the X25519 function of RFC 7748.
 * ed25519.c uses the same field code for the Edwards form of the curve.
 *
 * Cross-checked against OpenSSL by tools/mesh/crypto_test.c.
 */
#include "mesh/crypto/crypto_i.h"

/* ------------------------------------------- GF(2^255 - 19), 16x16 bits */

const bd_gf bd_gf_0 = {0};
const bd_gf bd_gf_1 = {1};
/* (A + 2) / 4 = 121665 for the Montgomery curve y^2 = x^3 + A x^2 + x, A = 486662 */
static const bd_gf gf_121665 = {0xdb41, 1};

/* o = a * b mod p. Schoolbook product into 31 64-bit columns, then the upper
 * 15 columns are folded into the lower ones (2^256 = 38 mod p) and two carry
 * passes bring the limbs back into the range given by the limb invariant.
 * o may alias a and/or b. */
BD_NOINLINE void bd_fe_mul(bd_gf o, const bd_gf a, const bd_gf b)
{
    int64_t t[31], c;
    int i, j;

    for (i = 0; i < 31; i++)
        t[i] = 0;
    for (i = 0; i < 16; i++)
        for (j = 0; j < 16; j++)
            t[i + j] += (int64_t)a[i] * b[j];
    for (i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];
    for (j = 0; j < 2; j++) {
        for (i = 0; i < 15; i++) {
            c = t[i] >> 16;
            t[i] -= c * 65536;
            t[i + 1] += c;
        }
        c = t[15] >> 16;
        t[15] -= c * 65536;
        t[0] += 38 * c;
    }
    for (i = 0; i < 16; i++)
        o[i] = (int32_t)t[i];
}

/* o = a^(p-2) = 1/a (0 for a = 0), by Fermat's little theorem. Square-and-multiply
 * over the fixed exponent p - 2 = 2^255 - 21, whose only zero bits are bits 2
 * and 4. o may alias a. */
void bd_fe_inv(bd_gf o, const bd_gf a)
{
    bd_gf c;
    int i;

    bd_fe_copy(c, a);
    for (i = 253; i >= 0; i--) {
        bd_fe_sq(c, c);
        if (i != 2 && i != 4)
            bd_fe_mul(c, c, a);
    }
    bd_fe_copy(o, c);
}

/* o = a^((p-5)/8), used to take square roots when decoding an Ed25519 point.
 * (p-5)/8 = 2^252 - 3, whose only zero bit is bit 1. o may alias a. */
void bd_fe_pow2523(bd_gf o, const bd_gf a)
{
    bd_gf c;
    int i;

    bd_fe_copy(c, a);
    for (i = 250; i >= 0; i--) {
        bd_fe_sq(c, c);
        if (i != 1)
            bd_fe_mul(c, c, a);
    }
    bd_fe_copy(o, c);
}

/* Load a 32-byte little-endian value into 16 limbs. The top bit (bit 255) is
 * dropped: RFC 7748 masks it and Ed25519 keeps the sign of x there. */
void bd_fe_unpack(bd_gf o, const uint8_t n[32])
{
    int i;
    for (i = 0; i < 16; i++)
        o[i] = n[2 * i] + ((int32_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

/* Fully reduce n mod p and serialise it (canonical 32-byte little-endian
 * encoding). Constant time: the two conditional subtractions of p are done
 * with bd_fe_cswap() instead of a branch. */
void bd_fe_pack(uint8_t o[32], const bd_gf n)
{
    bd_gf t, m;
    int32_t c;
    uint32_t b;
    int i, j;

    bd_fe_copy(t, n);
    for (j = 0; j < 3; j++) {
        for (i = 0; i < 15; i++) {
            c = t[i] >> 16;
            t[i] -= c * 65536;
            t[i + 1] += c;
        }
        c = t[15] >> 16;
        t[15] -= c * 65536;
        t[0] += 38 * c;
    }
    /* now 0 <= t < 2^256: subtract p twice, keeping each result only if >= 0 */
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        b = (uint32_t)(m[15] >> 16) & 1;
        m[14] &= 0xffff;
        bd_fe_cswap(t, m, 1 - b);
    }
    for (i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)t[i];
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

/* ---------------------------------------------------------------- X25519 */

/* X25519 (RFC 7748, section 5): out = u-coordinate of scalar * point on
 * Curve25519. scalar is clamped here (a copy, the caller's buffer is untouched);
 * point is the peer's public value (its top bit is ignored). All three buffers
 * are 32 bytes, little-endian. Constant time with respect to the scalar.
 *
 * Montgomery ladder over the 255 scalar bits, most significant first: (a : c)
 * and (b : d) are the projective x-coordinates of two points whose difference is
 * always the input point x; they are swapped when the scalar bit is set. The body
 * of the loop is the TweetNaCl ladder step, kept exactly as it is. */
void bd_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    uint8_t z[32];
    bd_gf x, a, b, c, d, e, f;
    uint32_t r;
    int i;

    memcpy(z, scalar, 32);
    z[0] &= 248;
    z[31] = (uint8_t)((z[31] & 127) | 64);
    bd_fe_unpack(x, point);
    bd_fe_copy(b, x);
    bd_fe_copy(a, bd_gf_1);
    bd_fe_copy(c, bd_gf_0);
    bd_fe_copy(d, bd_gf_1);
    for (i = 254; i >= 0; i--) {
        r = (uint32_t)(z[i >> 3] >> (i & 7)) & 1;
        bd_fe_cswap(a, b, r);
        bd_fe_cswap(c, d, r);
        bd_fe_add(e, a, c);
        bd_fe_sub(a, a, c);
        bd_fe_add(c, b, d);
        bd_fe_sub(b, b, d);
        bd_fe_sq(d, e);
        bd_fe_sq(f, a);
        bd_fe_mul(a, c, a);
        bd_fe_mul(c, b, e);
        bd_fe_add(e, a, c);
        bd_fe_sub(a, a, c);
        bd_fe_sq(b, a);
        bd_fe_sub(c, d, f);
        bd_fe_mul(a, c, gf_121665);
        bd_fe_add(a, a, d);
        bd_fe_mul(c, c, a);
        bd_fe_mul(a, d, f);
        bd_fe_mul(d, b, x);
        bd_fe_sq(b, e);
        bd_fe_cswap(a, b, r);
        bd_fe_cswap(c, d, r);
    }
    bd_fe_inv(c, c);
    bd_fe_mul(a, a, c);
    bd_fe_pack(out, a);
}

/* X25519 with the base point u = 9: the public value that goes with a private scalar. */
void bd_x25519_base(uint8_t out[32], const uint8_t scalar[32])
{
    static const uint8_t nine[32] = {9};

    bd_x25519(out, scalar, nine);
}
