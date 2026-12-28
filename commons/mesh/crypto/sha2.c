/* BlackDeck - mesh crypto: SHA-256, SHA-512 and HMAC-SHA256.
 *
 * The SHA-2 hash functions of FIPS 180-4 and HMAC (RFC 2104 / FIPS 198-1) over
 * SHA-256. Both hashes are built the same way: a context holding the chaining
 * value, the byte count and a partial block; init / update / final; a compression
 * function that keeps only a 16-word window of the message schedule and rotates
 * the eight working variables with a memmove instead of naming them a..h.
 *
 * SHA-256 and its streaming form are private to this file. The streaming SHA-512
 * is shared with ed25519.c through crypto_i.h, which also defines its context.
 *
 * Cross-checked against OpenSSL by tools/mesh/crypto_test.c.
 */
#include "mesh/crypto/crypto_i.h"

/* ------------------------------------------------------------------ SHA-256 */

/* Hash state: init, any number of updates, then final. */
typedef struct {
    uint32_t h[8];
    uint64_t len; /* total bytes */
    uint8_t buf[64];
} sha256_t;

/* round constants K (FIPS 180-4, section 4.2.2) */
static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

/* initial hash value H(0) (FIPS 180-4, section 5.3.3) */
static const uint32_t sha256_iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

/* rotate a 32-bit word right by n bits, 0 < n < 32 */
#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

/* Compression function: mix the 64-byte block p into the chaining value c->h.
 * w is a sliding 16-word window of the message schedule; s[0..7] are the working
 * variables a..h, shifted down by one place every round. */
static void sha256_block(sha256_t *c, const uint8_t *p)
{
    uint32_t w[16], s[8], t1, t2, x;
    int i;

    memcpy(s, c->h, sizeof s);
    for (i = 0; i < 64; i++) {
        if (i < 16) {
            /* message words are big-endian */
            w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
                   ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
        } else {
            x = w[(i + 1) & 15];
            t1 = ROR32(x, 7) ^ ROR32(x, 18) ^ (x >> 3);
            x = w[(i + 14) & 15];
            t2 = ROR32(x, 17) ^ ROR32(x, 19) ^ (x >> 10);
            w[i & 15] += t1 + t2 + w[(i + 9) & 15];
        }
        /* T1 = h + Sigma1(e) + Ch(e, f, g) + K[i] + W[i] ; T2 = Sigma0(a) + Maj(a, b, c) */
        t1 = s[7] + (ROR32(s[4], 6) ^ ROR32(s[4], 11) ^ ROR32(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) +
             sha256_k[i] + w[i & 15];
        t2 = (ROR32(s[0], 2) ^ ROR32(s[0], 13) ^ ROR32(s[0], 22)) +
             ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        memmove(s + 1, s, 7 * sizeof s[0]);
        s[4] += t1;
        s[0] = t1 + t2;
    }
    for (i = 0; i < 8; i++)
        c->h[i] += s[i];
}

/* Start a new hash. */
static void sha256_init(sha256_t *c)
{
    memcpy(c->h, sha256_iv, sizeof c->h);
    c->len = 0;
}

/* Append n bytes of message; whole blocks are compressed as they fill up. */
static void sha256_update(sha256_t *c, const void *msg, size_t n)
{
    const uint8_t *p = (const uint8_t *)msg;
    size_t fill = (size_t)(c->len & 63);

    c->len += n;
    while (n) {
        size_t k = 64 - fill;
        if (k > n)
            k = n;
        memcpy(c->buf + fill, p, k);
        fill += k;
        p += k;
        n -= k;
        if (fill == 64) {
            sha256_block(c, c->buf);
            fill = 0;
        }
    }
}

/* Pad (0x80, zeros, 64-bit big-endian bit count), finish and write the 32-byte
 * digest. padlen is chosen so that the count ends exactly on a block boundary. */
static void sha256_final(sha256_t *c, uint8_t out[32])
{
    uint64_t bits = c->len << 3;
    uint8_t pad[72];
    size_t padlen = 1 + ((119 - (size_t)(c->len & 63)) & 63);
    int i;

    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padlen + (size_t)i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(c, pad, padlen + 8);
    for (i = 0; i < 32; i++)
        out[i] = (uint8_t)(c->h[i >> 2] >> (24 - 8 * (i & 3)));
}

/* SHA-256 of the n bytes at msg. */
void bd_sha256(const void *msg, size_t n, uint8_t out[32])
{
    sha256_t c;

    sha256_init(&c);
    sha256_update(&c, msg, n);
    sha256_final(&c, out);
}

/* HMAC-SHA256 (RFC 2104): out = H((K ^ opad) || H((K ^ ipad) || msg)). A key
 * longer than the 64-byte block is replaced by its hash, a shorter one is zero
 * padded. key may be NULL when keylen is 0. */
void bd_hmac_sha256(const uint8_t *key, size_t keylen, const void *msg, size_t n, uint8_t out[32])
{
    sha256_t c;
    uint8_t k[64], pad[64];
    int i;

    memset(k, 0, sizeof k);
    if (keylen > 64)
        bd_sha256(key, keylen, k);
    else if (keylen)
        memcpy(k, key, keylen);

    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    sha256_init(&c);
    sha256_update(&c, pad, 64);
    sha256_update(&c, msg, n);
    sha256_final(&c, out);

    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    sha256_init(&c);
    sha256_update(&c, pad, 64);
    sha256_update(&c, out, 32);
    sha256_final(&c, out);
}

/* ------------------------------------------------------------------ SHA-512 */

/* round constants K (FIPS 180-4, section 4.2.3) */
static const uint64_t sha512_k[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

/* initial hash value H(0) (FIPS 180-4, section 5.3.5) */
static const uint64_t sha512_iv[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
                                      0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
                                      0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};

/* rotate a 64-bit word right by n bits, 0 < n < 64 */
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

/* Compression function: mix the 128-byte block p into the chaining value c->h.
 * Same structure as sha256_block(), with 64-bit words and 80 rounds. */
static void sha512_block(bd_sha512_ctx_t *c, const uint8_t *p)
{
    uint64_t w[16], s[8], t1, t2, x;
    int i, j;

    memcpy(s, c->h, sizeof s);
    for (i = 0; i < 80; i++) {
        if (i < 16) {
            x = 0;
            for (j = 0; j < 8; j++)
                x = (x << 8) | p[8 * i + j];
            w[i] = x;
        } else {
            x = w[(i + 1) & 15];
            t1 = ROR64(x, 1) ^ ROR64(x, 8) ^ (x >> 7);
            x = w[(i + 14) & 15];
            t2 = ROR64(x, 19) ^ ROR64(x, 61) ^ (x >> 6);
            w[i & 15] += t1 + t2 + w[(i + 9) & 15];
        }
        /* T1 = h + Sigma1(e) + Ch(e, f, g) + K[i] + W[i] ; T2 = Sigma0(a) + Maj(a, b, c) */
        t1 = s[7] + (ROR64(s[4], 14) ^ ROR64(s[4], 18) ^ ROR64(s[4], 41)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) +
             sha512_k[i] + w[i & 15];
        t2 = (ROR64(s[0], 28) ^ ROR64(s[0], 34) ^ ROR64(s[0], 39)) +
             ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
        memmove(s + 1, s, 7 * sizeof s[0]);
        s[4] += t1;
        s[0] = t1 + t2;
    }
    for (i = 0; i < 8; i++)
        c->h[i] += s[i];
}

/* Start a new hash. */
void bd_sha512_init(bd_sha512_ctx_t *c)
{
    memcpy(c->h, sha512_iv, sizeof c->h);
    c->len = 0;
}

/* Append n bytes of message; whole blocks are compressed as they fill up. */
void bd_sha512_update(bd_sha512_ctx_t *c, const void *msg, size_t n)
{
    const uint8_t *p = (const uint8_t *)msg;
    size_t fill = (size_t)(c->len & 127);

    c->len += n;
    while (n) {
        size_t k = 128 - fill;
        if (k > n)
            k = n;
        memcpy(c->buf + fill, p, k);
        fill += k;
        p += k;
        n -= k;
        if (fill == 128) {
            sha512_block(c, c->buf);
            fill = 0;
        }
    }
}

/* Pad (0x80, zeros, 128-bit big-endian bit count), finish and write the 64-byte
 * digest. padlen is chosen so that the count ends exactly on a block boundary. */
void bd_sha512_final(bd_sha512_ctx_t *c, uint8_t out[64])
{
    uint64_t bits = c->len << 3;
    uint8_t pad[144];
    size_t padlen = 1 + ((239 - (size_t)(c->len & 127)) & 127);
    int i;

    memset(pad, 0, sizeof pad);
    pad[0] = 0x80;
    for (i = 0; i < 8; i++) /* upper 64 bits of the 128-bit length stay zero */
        pad[padlen + 8 + (size_t)i] = (uint8_t)(bits >> (56 - 8 * i));
    bd_sha512_update(c, pad, padlen + 16);
    for (i = 0; i < 64; i++)
        out[i] = (uint8_t)(c->h[i >> 3] >> (56 - 8 * (i & 7)));
}

/* SHA-512 of the n bytes at msg. */
void bd_sha512(const void *msg, size_t n, uint8_t out[64])
{
    bd_sha512_ctx_t c;

    bd_sha512_init(&c);
    bd_sha512_update(&c, msg, n);
    bd_sha512_final(&c, out);
}
