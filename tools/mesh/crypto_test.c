/* BlackDeck - host cross-check of the mesh crypto (commons/mesh/crypto/) against OpenSSL.
 *
 * Build and run (from the repository root):
 *
 *   gcc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
 *       -Icommons -Iflavours/tdeck tools/mesh/crypto_test.c commons/mesh/crypto/aes.c commons/mesh/crypto/sha2.c \
 *       commons/mesh/crypto/curve25519.c commons/mesh/crypto/ed25519.c -lcrypto -o /tmp/bd_crypto_test \
 *     && /tmp/bd_crypto_test
 *
 * (takes about two minutes with the sanitizers, a few seconds with plain -O2)
 *
 * Optional argument: PRNG seed (decimal). Prints PASS/FAIL per primitive and
 * exits non-zero if anything failed. A second optional argument "bench"
 * additionally prints host timings (build with -O2 and no sanitizers for that).
 *
 * This file has the shared utilities (random inputs, bookkeeping), the timing
 * loop and main(). The tests themselves are in three parts that are included
 * below, so that everything is one translation unit:
 *   crypto_test_sym.c      AES (ECB, CTR, CCM), SHA-256, SHA-512, HMAC-SHA256
 *   crypto_test_x25519.c   X25519
 *   crypto_test_ed25519.c  Ed25519 and the Ed25519 -> X25519 key exchange
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>

#include "mesh/crypto/crypto.h"

/* ------------------------------------------------------------ utilities */

static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

/* 64 pseudo-random bits (xorshift), reproducible from the seed */
static uint64_t rnd64(void)
{
    uint64_t z = (rng_state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

/* a pseudo-random number below n */
static size_t rnd(size_t n) /* 0..n-1 */
{
    return (size_t)(rnd64() % n);
}

/* n pseudo-random bytes */
static void rnd_bytes(uint8_t *p, size_t n)
{
    while (n--)
        *p++ = (uint8_t)rnd64();
}

/* message lengths: lots of boundaries, the rest random */
static size_t rnd_len(size_t max)
{
    static const size_t edge[] = { 0,   1,   2,   15,  16,  17,  31,  32,  33,  47,  48,  55,
                                   56,  57,  63,  64,  65,  95,  96,  111, 112, 113, 119, 120,
                                   127, 128, 129, 191, 192, 239, 240, 255, 256, 257 };
    size_t l;
    if (rnd(3) == 0)
        l = edge[rnd(sizeof edge / sizeof edge[0])];
    else
        l = rnd(max + 1);
    return l > max ? max : l;
}

static int total_fail;

typedef struct {
    const char *name;
    long cases, fails;
} suite_t;

/* count one comparison; the first few mismatches of a suite are printed */
static void check(suite_t *s, int ok, const char *what)
{
    s->cases++;
    if (!ok) {
        if (s->fails++ < 5)
            printf("    mismatch in %s: %s (case %ld)\n", s->name, what, s->cases);
    }
}

/* print the PASS / FAIL line of a suite */
static void report(suite_t *s)
{
    printf("%-28s %s  (%ld checks, %ld failed)\n", s->name, s->fails ? "FAIL" : "PASS", s->cases, s->fails);
    if (s->fails)
        total_fail++;
}

#define MUST(x)                                                                                              \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            printf("OpenSSL call failed: %s (line %d)\n", #x, __LINE__);                                     \
            exit(2);                                                                                         \
        }                                                                                                    \
    } while (0)

/* decode a hex string (test vectors) into out */
static void unhex(uint8_t *out, const char *hex)
{
    unsigned v;
    while (hex[0] && hex[1]) {
        sscanf(hex, "%2x", &v);
        *out++ = (uint8_t)v;
        hex += 2;
    }
}

#define MAXMSG 1024
static uint8_t g_a[MAXMSG + 64], g_b[MAXMSG + 64], g_c[MAXMSG + 64];
static uint8_t g_aad[70016];

#include "crypto_test_sym.c"
#include "crypto_test_x25519.c"
#include "crypto_test_ed25519.c"

/* ---------------------------------------------------------------- bench */

/* monotonic time in milliseconds */
static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* time the slow operations (average of N runs each) */
static void bench(void)
{
    uint8_t seed[32] = { 1 }, pub[32], prv[64], sig[64], out[32], msg[64] = { 0 };
    const int N = 200;
    double t0;
    int i, ok = 1;

    bd_ed25519_keypair(seed, pub, prv);
    t0 = now_ms();
    for (i = 0; i < N; i++)
        bd_ed25519_sign(sig, msg, sizeof msg, pub, prv);
    printf("bench: ed25519 sign   %.3f ms\n", (now_ms() - t0) / N);
    t0 = now_ms();
    for (i = 0; i < N; i++)
        ok &= bd_ed25519_verify(sig, msg, sizeof msg, pub);
    printf("bench: ed25519 verify %.3f ms (%s)\n", (now_ms() - t0) / N, ok ? "ok" : "BAD");
    t0 = now_ms();
    for (i = 0; i < N; i++)
        bd_x25519(out, prv, pub);
    printf("bench: x25519         %.3f ms\n", (now_ms() - t0) / N);
    t0 = now_ms();
    for (i = 0; i < N; i++)
        bd_ed25519_key_exchange(out, pub, prv);
    printf("bench: key_exchange   %.3f ms\n", (now_ms() - t0) / N);
}

/* arguments: [seed] [bench] */
int main(int argc, char **argv)
{
    if (argc > 1)
        rng_state = strtoull(argv[1], NULL, 10);
    printf("BlackDeck crypto self-test vs %s (seed %llu)\n", OpenSSL_version(OPENSSL_VERSION),
           (unsigned long long)rng_state);

    test_aes_ecb(16);
    test_aes_ecb(32);
    test_aes_ctr(16);
    test_aes_ctr(32);
    test_aes_ccm(16);
    test_aes_ccm(32);
    test_hashes();
    test_x25519();
    test_ed25519();
    test_key_exchange();

    if (argc > 2 && strcmp(argv[2], "bench") == 0)
        bench();

    printf("%s\n", total_fail ? "RESULT: FAIL" : "RESULT: PASS (all primitives)");
    return total_fail ? 1 : 0;
}
