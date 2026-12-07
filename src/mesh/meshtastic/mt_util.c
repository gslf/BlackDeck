/* BlackDeck - Meshtastic module: small helpers with no protocol state of their own
 * (random numbers, the two hashes the protocol uses, cleaning up text received from strangers). */
#include "mesh/meshtastic/mt_i.h"

/* 32 random bits from the core's generator. */
uint32_t mt_rnd32(void)
{
    uint8_t b[4];
    mesh_random(b, 4);
    return mt_get32(b);
}

/* A random number in 0 .. n-1 (0 when n is 0). */
uint32_t mt_rnd_below(uint32_t n)
{
    return n ? mt_rnd32() % n : 0;
}

/* djb2 string hash (h * 33 + c, seed 5381): the firmware picks the frequency slot with it. */
uint32_t mt_djb2(const char *s)
{
    uint32_t h = 5381;
    for (; *s; s++)
        h = ((h << 5) + h) + (unsigned char)*s;
    return h;
}

/* XOR of n bytes: the building block of the channel hash. */
uint8_t mt_xor_hash(const uint8_t *p, size_t n)
{
    uint8_t c = 0;
    while (n--)
        c ^= *p++;
    return c;
}

/* Copy untrusted bytes as clean UTF-8: bad sequences become '?', control characters a space.
 * Reads at most n bytes of s (stopping at a 0 byte) and writes at most cap bytes to dst, always
 * 0-terminated; a character that does not fit entirely is left out. */
void mt_put_text(char *dst, size_t cap, const uint8_t *s, int n)
{
    size_t o = 0;
    int i = 0;
    while (i < n && s[i]) {
        uint8_t c = s[i];
        /* length of the sequence announced by the lead byte, 0 for a byte that cannot start one */
        int need = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = need > 0 && i + need <= n;
        for (int k = 1; ok && k < need; k++) {
            if ((s[i + k] & 0xC0) != 0x80)   /* not a continuation byte */
                ok = false;
        }
        if (ok && need > 1) {
            uint32_t cp = need == 2 ? (c & 0x1Fu) : need == 3 ? (c & 0x0Fu) : (c & 0x07u);
            for (int k = 1; k < need; k++)
                cp = cp << 6 | (s[i + k] & 0x3Fu);
            /* overlong encodings, values beyond Unicode and UTF-16 surrogates are not valid UTF-8 */
            if ((need == 2 && cp < 0x80) || (need == 3 && cp < 0x800) || (need == 4 && cp < 0x10000) ||
                cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                ok = false;
        }
        if (!ok)
            need = 1;                        /* skip just the offending byte */
        if (o + (size_t)need >= cap)
            break;
        if (!ok) {
            dst[o++] = '?';
        } else if (need == 1) {
            dst[o++] = (c < 0x20 && c != '\n') || c == 0x7F ? ' ' : (char)c;
        } else {
            memcpy(dst + o, s + i, (size_t)need);
            o += (size_t)need;
        }
        i += need;
    }
    dst[o] = 0;
}
