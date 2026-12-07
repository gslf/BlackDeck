/* BlackDeck - mesh crypto: Ed25519 signatures (RFC 8032) and the orlp key exchange.
 *
 * Points of the twisted Edwards curve -x^2 + y^2 = 1 + d x^2 y^2 over
 * GF(2^255 - 19) are kept in extended coordinates: an array of four field
 * elements (X, Y, Z, T) with x = X/Z, y = Y/Z and X*Y = Z*T. Scalars are 32-byte
 * little-endian numbers modulo the group order L.
 *
 * The private key is the 64-byte expanded form used by the orlp/ed25519 library
 * (and so by MeshCore): SHA-512(seed) with the usual clamping. Bytes 0..31 are
 * the secret scalar a, bytes 32..63 the prefix that is hashed with the message to
 * derive the per-signature nonce.
 *
 * Signing and key generation are constant time. Verification is variable time:
 * it only handles public data.
 *
 * Field arithmetic: curve25519.c. SHA-512: sha2.c. Cross-checked against OpenSSL
 * by tools/mesh/crypto_test.c.
 */
#include "mesh/crypto/crypto_i.h"

/* ------------------------------------------------------------ constants */

/* curve constant d = -121665/121666 */
static const bd_gf gf_D = {0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
                        0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203};
/* 2 * d */
static const bd_gf gf_D2 = {0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
                         0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406};
/* sqrt(-1) = 2^((p-1)/4) */
static const bd_gf gf_I = {0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
                        0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83};
/* Ed25519 base point in extended coordinates (X, Y, Z = 1, T = X*Y) */
static const bd_gf ed_base[4] = {
    {0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
     0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169},
    {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
     0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666},
    {1},
    {0xdda3, 0xa5b7, 0x8ab3, 0x6dde, 0x52f5, 0x7751, 0x9f80, 0x20f0,
     0xe37d, 0x64ab, 0x4e8e, 0x66ea, 0x7665, 0xd78b, 0x5f0f, 0x6787}};

/* group order L, little-endian */
static const uint8_t ed_L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                 0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                                 0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};

/* ---------------------------------------------------------- group law */

/* p += q on the twisted Edwards curve (unified: also valid for p == q).
 * q may alias p. */
static BD_NOINLINE void ed_add(bd_gf p[4], const bd_gf q[4])
{
    bd_gf a, b, c, d, t, e, f, g, h;

    bd_fe_sub(a, p[1], p[0]);
    bd_fe_sub(t, q[1], q[0]);
    bd_fe_mul(a, a, t);
    bd_fe_add(b, p[0], p[1]);
    bd_fe_add(t, q[0], q[1]);
    bd_fe_mul(b, b, t);
    bd_fe_mul(c, p[3], q[3]);
    bd_fe_mul(c, c, gf_D2);
    bd_fe_mul(d, p[2], q[2]);
    bd_fe_add(d, d, d);
    bd_fe_sub(e, b, a);
    bd_fe_sub(f, d, c);
    bd_fe_add(g, d, c);
    bd_fe_add(h, b, a);

    bd_fe_mul(p[0], e, f);
    bd_fe_mul(p[1], h, g);
    bd_fe_mul(p[2], g, f);
    bd_fe_mul(p[3], e, h);
}

/* p = the neutral element (0, 1). */
static void ed_identity(bd_gf p[4])
{
    bd_fe_copy(p[0], bd_gf_0);
    bd_fe_copy(p[1], bd_gf_1);
    bd_fe_copy(p[2], bd_gf_1);
    bd_fe_copy(p[3], bd_gf_0);
}

/* Encode the point p (RFC 8032, section 5.1.2): the 255-bit y coordinate,
 * little-endian, with the low bit of x in the top bit of the last byte. */
static void ed_pack(uint8_t r[32], const bd_gf p[4])
{
    bd_gf tx, ty, zi;
    uint8_t xb[32];

    bd_fe_inv(zi, p[2]);
    bd_fe_mul(tx, p[0], zi);
    bd_fe_mul(ty, p[1], zi);
    bd_fe_pack(r, ty);
    bd_fe_pack(xb, tx);
    r[31] ^= (uint8_t)((xb[0] & 1) << 7);
}

/* True if a = b mod p (the two are compared in canonical form). */
static bool fe_equal(const bd_gf a, const bd_gf b)
{
    uint8_t c[32], d[32];
    unsigned diff = 0;
    int i;

    bd_fe_pack(c, a);
    bd_fe_pack(d, b);
    for (i = 0; i < 32; i++)
        diff |= (unsigned)(c[i] ^ d[i]);
    return diff == 0;
}

/* Decode a public key and negate it: r = -A (RFC 8032, section 5.1.3). Variable
 * time (public input). Returns false if the encoding is not a point on the curve.
 *
 * With y taken from the encoding, x^2 = (y^2 - 1) / (d y^2 + 1) = num / den. The
 * candidate root is x = num * den^3 * (num * den^7)^((p-5)/8); if den * x^2 is
 * not num it is multiplied by sqrt(-1), and if that fails too, num / den has no
 * square root. The root whose low bit equals the sign bit of the encoding is then
 * negated, which yields -A instead of A. */
static BD_NOINLINE bool ed_unpack_neg(bd_gf r[4], const uint8_t p[32])
{
    bd_gf t, chk, num, den, den2, den4, den6;
    uint8_t xb[32];

    bd_fe_copy(r[2], bd_gf_1);
    bd_fe_unpack(r[1], p);
    bd_fe_sq(num, r[1]);
    bd_fe_mul(den, num, gf_D);
    bd_fe_sub(num, num, r[2]);
    bd_fe_add(den, r[2], den);

    bd_fe_sq(den2, den);
    bd_fe_sq(den4, den2);
    bd_fe_mul(den6, den4, den2);
    bd_fe_mul(t, den6, num);
    bd_fe_mul(t, t, den);

    bd_fe_pow2523(t, t);
    bd_fe_mul(t, t, num);
    bd_fe_mul(t, t, den);
    bd_fe_mul(t, t, den);
    bd_fe_mul(r[0], t, den);

    bd_fe_sq(chk, r[0]);
    bd_fe_mul(chk, chk, den);
    if (!fe_equal(chk, num))
        bd_fe_mul(r[0], r[0], gf_I);

    bd_fe_sq(chk, r[0]);
    bd_fe_mul(chk, chk, den);
    if (!fe_equal(chk, num))
        return false;

    bd_fe_pack(xb, r[0]);
    if ((xb[0] & 1) == (p[31] >> 7))
        bd_fe_sub(r[0], bd_gf_0, r[0]);

    bd_fe_mul(r[3], r[0], r[1]);
    return true;
}

/* out = encode(s * B), constant time (Montgomery-style ladder with cswaps). */
static BD_NOINLINE void ed_scalarbase(uint8_t out[32], const uint8_t s[32])
{
    bd_gf p[4], q[4];
    uint32_t b;
    int i, j;

    ed_identity(p);
    memcpy(q, ed_base, sizeof q);
    for (i = 255; i >= 0; i--) {
        b = (uint32_t)(s[i >> 3] >> (i & 7)) & 1;
        for (j = 0; j < 4; j++)
            bd_fe_cswap(p[j], q[j], b);
        ed_add(q, p);
        ed_add(p, p);
        for (j = 0; j < 4; j++)
            bd_fe_cswap(p[j], q[j], b);
    }
    ed_pack(out, p);
}

/* ------------------------------------------------- arithmetic modulo L */

/* r = x mod L, where x is a 512-bit little-endian value given one byte per
 * element (elements may be larger/negative, as produced by sc_muladd). */
static void sc_modl(uint8_t r[32], int64_t x[64])
{
    int64_t carry;
    int i, j;

    for (i = 63; i >= 32; i--) {
        carry = 0;
        for (j = i - 32; j < i - 12; j++) {
            x[j] += carry - 16 * x[i] * ed_L[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[j] += carry;
        x[i] = 0;
    }
    carry = 0;
    for (j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * ed_L[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (j = 0; j < 32; j++)
        x[j] -= carry * ed_L[j];
    for (i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

/* out = (r + h * a) mod L; h, a, r are 32-byte little-endian scalars. With
 * h == NULL this is just out = r mod L for a 64-byte r. */
static BD_NOINLINE void sc_muladd(uint8_t out[32], const uint8_t *h, const uint8_t *a, const uint8_t *r)
{
    int64_t x[64];
    int i, j;

    for (i = 0; i < 64; i++)
        x[i] = (h == NULL || i < 32) ? r[i] : 0;
    if (h != NULL)
        for (i = 0; i < 32; i++)
            for (j = 0; j < 32; j++)
                x[i + j] += (int64_t)h[i] * a[j];
    sc_modl(out, x);
}

/* out = SHA-512(a[0..31] || b[0..31] (optional) || msg) mod L */
static BD_NOINLINE void ed_hash_modl(uint8_t out[32], const uint8_t *a, const uint8_t *b,
                                     const void *msg, size_t n)
{
    bd_sha512_ctx_t c;
    uint8_t h[64];

    bd_sha512_init(&c);
    bd_sha512_update(&c, a, 32);
    if (b != NULL)
        bd_sha512_update(&c, b, 32);
    bd_sha512_update(&c, msg, n);
    bd_sha512_final(&c, h);
    sc_muladd(out, NULL, NULL, h);
}

/* ------------------------------------------------------------- public API */

/* Derive a key pair from a 32-byte seed: prv = clamped SHA-512(seed) (the
 * expanded private key described at the top of this file), pub = encode(a * B). */
void bd_ed25519_keypair(const uint8_t seed[32], uint8_t pub[32], uint8_t prv[64])
{
    bd_sha512(seed, 32, prv);
    prv[0] &= 248;
    prv[31] &= 63;
    prv[31] |= 64;
    ed_scalarbase(pub, prv);
}

/* Sign the n bytes at msg (RFC 8032, section 5.1.6). sig = R (32 bytes) || S (32
 * bytes); pub must be the public key that belongs to prv. */
void bd_ed25519_sign(uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32], const uint8_t prv[64])
{
    uint8_t r[32], h[32];

    ed_hash_modl(r, prv + 32, NULL, msg, n); /* r = H(prefix || M) */
    ed_scalarbase(sig, r);                   /* R = r * B */
    ed_hash_modl(h, sig, pub, msg, n);       /* h = H(R || A || M) */
    sc_muladd(sig + 32, h, prv, r);          /* S = r + h * a */
}

/* Verify a signature (RFC 8032, section 5.1.7, cofactorless form): accept when
 * encode(S * B - h * A) equals R. Returns false for a bad signature, a
 * non-canonical S or a public key that is not a point on the curve. */
bool bd_ed25519_verify(const uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32])
{
    bd_gf acc[4], na[4], nab[4];
    uint8_t h[32], rcheck[32];
    const uint8_t *s = sig + 32;
    unsigned idx, diff = 0;
    int i;

    /* reject S >= L (non-canonical / malleable signatures) */
    for (i = 31; i >= 0; i--) {
        if (s[i] < ed_L[i])
            break;
        if (s[i] > ed_L[i] || i == 0)
            return false;
    }
    if (!ed_unpack_neg(na, pub))
        return false;
    ed_hash_modl(h, sig, pub, msg, n);

    /* acc = S * B + h * (-A), interleaved double-and-add (variable time:
     * everything here is public) */
    memcpy(nab, na, sizeof nab);
    ed_add(nab, ed_base);
    ed_identity(acc);
    for (i = 255; i >= 0; i--) {
        ed_add(acc, acc);
        idx = (unsigned)((s[i >> 3] >> (i & 7)) & 1) | (unsigned)(((h[i >> 3] >> (i & 7)) & 1) << 1);
        if (idx == 1)
            ed_add(acc, ed_base);
        else if (idx == 2)
            ed_add(acc, na);
        else if (idx == 3)
            ed_add(acc, nab);
    }
    ed_pack(rcheck, acc);
    for (i = 0; i < 32; i++)
        diff |= (unsigned)(rcheck[i] ^ sig[i]);
    return diff == 0;
}

/* orlp ed25519_key_exchange: X25519 between the secret scalar of an expanded
 * Ed25519 private key and somebody else's Ed25519 public key, which is first
 * converted to its Montgomery form. Both sides get the same 32-byte shared secret. */
void bd_ed25519_key_exchange(uint8_t shared[32], const uint8_t pub[32], const uint8_t prv[64])
{
    bd_gf y, a, b;
    uint8_t u[32];

    /* Edwards y -> Montgomery u = (1 + y) / (1 - y); the sign bit is ignored */
    bd_fe_unpack(y, pub);
    bd_fe_add(a, bd_gf_1, y);
    bd_fe_sub(b, bd_gf_1, y);
    bd_fe_inv(b, b);
    bd_fe_mul(a, a, b);
    bd_fe_pack(u, a);
    bd_x25519(shared, prv, u); /* clamps prv[0..31] exactly like orlp */
}
