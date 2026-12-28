/* BlackDeck - small helpers with no better home: random numbers, safe string copy. */
#include "core/bd.h"

#define RNG_DEFAULT_SEED 0x9E3779B9u         /* any non-zero value will do: xorshift must never hold 0 */

static uint32_t rng = RNG_DEFAULT_SEED;

/* Seed the generator. 0 is replaced by the default seed, since a zero state
 * would produce zeros forever. */
void bd_srand(uint32_t s)
{
    rng = s ? s : RNG_DEFAULT_SEED;
}

/* Next 32-bit pseudo-random number (Marsaglia's xorshift32). Good enough for
 * games and jitter, not for cryptography. */
uint32_t bd_rand(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

/* Copy s into d, a buffer of n bytes: at most n-1 characters are copied and
 * the result is always NUL-terminated (unless n is 0, when d is not touched).
 * Returns the length of s, so a result >= n means the copy was cut short. */
size_t bd_strlcpy(char *d, const char *s, size_t n)
{
    size_t l = strlen(s);
    if (n) {
        size_t c = l < n - 1 ? l : n - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return l;
}
