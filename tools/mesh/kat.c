/* BlackDeck - one line of known answers from the mesh crypto (commons/mesh/crypto/).
 *
 * The QEMU firmware prints the same line (control byte 0x1F: commons/mesh/mesh.c
 * includes this file when BD_QEMU is defined and flavours/tdeck/hal_esp.c calls
 * crypto_kat), so 32-bit Xtensa and the PC can be compared:
 *
 *   gcc -O2 -I. -Icommons -Iflavours/tdeck -o /tmp/kat tools/mesh/kat.c commons/mesh/crypto/aes.c commons/mesh/crypto/sha2.c \
 *       commons/mesh/crypto/curve25519.c commons/mesh/crypto/ed25519.c && /tmp/kat
 */
#include <stdio.h>
#include <string.h>
#include "mesh/crypto/crypto.h"

/* Run every primitive once on fixed inputs and print a few bytes of each result
 * into out (n bytes; 200 is enough): Ed25519 public key and signature, verify of
 * the good and of a damaged signature, X25519 public value, SHA-512, AES-CCM tag
 * and HMAC-SHA256 (over data that also went through CCM and CTR, and with the
 * key exchange result as the CTR counter block, so those feed into it too). */
void crypto_kat(char *out, size_t n)
{
    uint8_t seed[32], pub[32], prv[64], sig[64], x[32], sh[32], h[64], buf[40], tag[8],
        nonce[13] = { 1, 2, 3 };
    for (int i = 0; i < 32; i++)
        seed[i] = (uint8_t)(i * 7 + 1);
    bd_ed25519_keypair(seed, pub, prv);
    bd_ed25519_sign(sig, "BlackDeck", 9, pub, prv);
    int ok = bd_ed25519_verify(sig, "BlackDeck", 9, pub);
    sig[5] ^= 1;
    int bad = bd_ed25519_verify(sig, "BlackDeck", 9, pub);
    bd_x25519_base(x, seed);
    bd_ed25519_key_exchange(sh, pub, prv);
    bd_sha512("abc", 3, h);
    for (int i = 0; i < 40; i++)
        buf[i] = (uint8_t)i;
    bd_aes_ccm_enc(seed, 32, nonce, NULL, 0, buf, 40, tag, 8);
    bd_aes_ctr(seed, 16, sh, buf, 40);
    bd_hmac_sha256(seed, 32, buf, 40, sh + 0);
    snprintf(out, n,
             "#KAT ed=%02x%02x%02x%02x sig=%02x%02x%02x%02x ok=%d bad=%d x=%02x%02x%02x%02x "
             "sha=%02x%02x%02x%02x ccm=%02x%02x%02x%02x mac=%02x%02x%02x%02x",
             pub[0], pub[1], pub[2], pub[3], sig[0], sig[1], sig[62], sig[63], ok, bad, x[0], x[1], x[2],
             x[3], h[0], h[1], h[62], h[63], tag[0], tag[1], tag[6], tag[7], sh[0], sh[1], sh[30], sh[31]);
}

/* standalone program on the PC; the firmware only wants crypto_kat() */
#ifndef BD_QEMU
int main(void)
{
    char b[200];
    crypto_kat(b, sizeof b);
    puts(b);
    return 0;
}
#endif
