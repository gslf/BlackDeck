/* BlackDeck - crypto cross-check, part of tools/mesh/crypto_test.c (included
 * there, not compiled on its own): the symmetric primitives. AES-ECB/CTR/CCM, the
 * two hashes and HMAC are compared with OpenSSL on random keys, lengths and
 * contents, plus the edge cases of each mode.
 */

/* --------------------------------------------------------------- AES */

/* reference: one EVP cipher run (enc = 1 encrypt, 0 decrypt) over n bytes, no padding */
static void ossl_cipher(const EVP_CIPHER *c, const uint8_t *key, const uint8_t *iv, int enc,
                        const uint8_t *in, uint8_t *out, size_t n)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int l1 = 0, l2 = 0;
    MUST(ctx);
    MUST(EVP_CipherInit_ex(ctx, c, NULL, key, iv, enc));
    MUST(EVP_CIPHER_CTX_set_padding(ctx, 0));
    MUST(EVP_CipherUpdate(ctx, out, &l1, in, (int)n));
    MUST(EVP_CipherFinal_ex(ctx, out + l1, &l2));
    MUST((size_t)(l1 + l2) == n);
    EVP_CIPHER_CTX_free(ctx);
}

/* AES-ECB in both directions; keylen = 16 or 32 */
static void test_aes_ecb(int keylen)
{
    suite_t s = { keylen == 16 ? "AES-128-ECB" : "AES-256-ECB", 0, 0 };
    const EVP_CIPHER *c = keylen == 16 ? EVP_aes_128_ecb() : EVP_aes_256_ecb();
    uint8_t key[32];
    int i;

    for (i = 0; i < 1000; i++) {
        size_t nb = rnd(9), n = nb * 16;
        rnd_bytes(key, 32);
        rnd_bytes(g_a, n);
        /* encrypt: ours vs OpenSSL */
        memcpy(g_b, g_a, n);
        bd_aes_ecb(key, keylen, true, g_b, nb);
        ossl_cipher(c, key, NULL, 1, g_a, g_c, n);
        check(&s, memcmp(g_b, g_c, n) == 0, "encrypt");
        /* decrypt random data: ours vs OpenSSL */
        memcpy(g_b, g_a, n);
        bd_aes_ecb(key, keylen, false, g_b, nb);
        ossl_cipher(c, key, NULL, 0, g_a, g_c, n);
        check(&s, memcmp(g_b, g_c, n) == 0, "decrypt");
        /* round trip */
        bd_aes_ecb(key, keylen, true, g_b, nb);
        check(&s, memcmp(g_b, g_a, n) == 0, "roundtrip");
    }
    if (keylen == 16) { /* FIPS-197 appendix C.1 */
        uint8_t k[16], pt[16], ct[16];
        unhex(k, "000102030405060708090a0b0c0d0e0f");
        unhex(pt, "00112233445566778899aabbccddeeff");
        unhex(ct, "69c4e0d86a7b0430d8cdb78070b4c55a");
        bd_aes_ecb(k, 16, true, pt, 1);
        check(&s, memcmp(pt, ct, 16) == 0, "FIPS-197 C.1");
    } else { /* FIPS-197 appendix C.3 */
        uint8_t k[32], pt[16], ct[16];
        unhex(k, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
        unhex(pt, "00112233445566778899aabbccddeeff");
        unhex(ct, "8ea2b7ca516745bfeafc49904b496089");
        bd_aes_ecb(k, 32, true, pt, 1);
        check(&s, memcmp(pt, ct, 16) == 0, "FIPS-197 C.3");
    }
    report(&s);
}

/* AES-CTR, including counters that wrap around */
static void test_aes_ctr(int keylen)
{
    suite_t s = { keylen == 16 ? "AES-128-CTR" : "AES-256-CTR", 0, 0 };
    const EVP_CIPHER *c = keylen == 16 ? EVP_aes_128_ctr() : EVP_aes_256_ctr();
    uint8_t key[32], iv[16];
    int i;

    for (i = 0; i < 2000; i++) {
        size_t n = rnd_len(MAXMSG);
        rnd_bytes(key, 32);
        rnd_bytes(iv, 16);
        if (rnd(4) == 0) { /* force carries through the counter */
            size_t from = rnd(16);
            memset(iv + from, 0xff, 16 - from);
        }
        if (rnd(8) == 0) { /* full 128-bit wrap-around */
            memset(iv, 0xff, 16);
            iv[15] = (uint8_t)(0xff - rnd(4));
        }
        rnd_bytes(g_a, n);
        memcpy(g_b, g_a, n);
        bd_aes_ctr(key, keylen, iv, g_b, n);
        ossl_cipher(c, key, iv, 1, g_a, g_c, n);
        check(&s, memcmp(g_b, g_c, n) == 0, "encrypt");
        bd_aes_ctr(key, keylen, iv, g_b, n);
        check(&s, memcmp(g_b, g_a, n) == 0, "roundtrip");
    }
    report(&s);
}

/* returns 1 on success; for decrypt, 0 means authentication failure */
static int ossl_ccm(int keylen, int enc, const uint8_t *key, const uint8_t *nonce, const uint8_t *aad,
                    size_t aadlen, const uint8_t *in, uint8_t *out, size_t n, uint8_t *tag, int taglen)
{
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    uint8_t dummy[16];
    int l = 0, ok;

    MUST(ctx);
    MUST(EVP_CipherInit_ex(ctx, keylen == 16 ? EVP_aes_128_ccm() : EVP_aes_256_ccm(), NULL, NULL, NULL, enc));
    MUST(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 13, NULL));
    MUST(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, taglen, enc ? NULL : tag));
    MUST(EVP_CipherInit_ex(ctx, NULL, NULL, key, nonce, enc));
    MUST(EVP_CipherUpdate(ctx, NULL, &l, NULL, (int)n)); /* total message length */
    if (aadlen)
        MUST(EVP_CipherUpdate(ctx, NULL, &l, aad, (int)aadlen));
    ok = EVP_CipherUpdate(ctx, n ? out : dummy, &l, n ? in : dummy, (int)n) > 0;
    if (enc) {
        MUST(ok);
        MUST(EVP_CipherFinal_ex(ctx, dummy, &l));
        MUST(EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, taglen, tag));
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

/* AES-CCM: every tag length, with and without additional data, and rejection of forgeries */
static void test_aes_ccm(int keylen)
{
    suite_t s = { keylen == 16 ? "AES-128-CCM" : "AES-256-CCM", 0, 0 };
    static const int taglens[] = { 4, 8, 16, 8, 6, 10, 12, 14, 8 };
    uint8_t key[32], nonce[13], tag[16], tag2[16], badnonce[13];
    int i;

    for (i = 0; i < 3000; i++) {
        int taglen = taglens[i % 9];
        size_t n = rnd_len(MAXMSG);
        size_t aadlen = (i % 3 == 0) ? 0 : rnd_len(300);
        size_t bit;
        if (i % 500 == 499) /* long form of the AAD length encoding */
            aadlen = (i % 1000 == 499) ? 0xff00 : 0xfeff + rnd(4000);
        if (i % 500 == 498)
            aadlen = 0xfeff;
        rnd_bytes(key, 32);
        rnd_bytes(nonce, 13);
        rnd_bytes(g_aad, aadlen);
        rnd_bytes(g_a, n);

        memcpy(g_b, g_a, n);
        memset(tag, 0, 16);
        memset(tag2, 0, 16);
        bd_aes_ccm_enc(key, keylen, nonce, g_aad, aadlen, g_b, n, tag, taglen);
        ossl_ccm(keylen, 1, key, nonce, g_aad, aadlen, g_a, g_c, n, tag2, taglen);
        check(&s, memcmp(g_b, g_c, n) == 0, "ciphertext");
        check(&s, memcmp(tag, tag2, 16) == 0, "tag");

        /* OpenSSL accepts our output */
        check(&s,
              ossl_ccm(keylen, 0, key, nonce, g_aad, aadlen, g_b, g_c, n, tag, taglen) &&
                  memcmp(g_c, g_a, n) == 0,
              "OpenSSL decrypts ours");

        /* we decrypt OpenSSL's output */
        ossl_ccm(keylen, 1, key, nonce, g_aad, aadlen, g_a, g_c, n, tag2, taglen);
        check(&s, bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag2, taglen),
              "decrypt accepted");
        check(&s, memcmp(g_c, g_a, n) == 0, "decrypt plaintext");

        /* tampering: tag, ciphertext, aad, nonce, key */
        bit = rnd((size_t)taglen * 8);
        memcpy(tag2, tag, 16);
        tag2[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        memcpy(g_c, g_b, n);
        check(&s, !bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag2, taglen),
              "bad tag rejected");
        if (n) {
            bit = rnd(n * 8);
            memcpy(g_c, g_b, n);
            g_c[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            check(&s, !bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag, taglen),
                  "bad ciphertext rejected");
        }
        if (aadlen) {
            bit = rnd(aadlen * 8);
            g_aad[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            memcpy(g_c, g_b, n);
            check(&s, !bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag, taglen),
                  "bad aad rejected");
            g_aad[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            /* dropping the AAD entirely must fail too */
            memcpy(g_c, g_b, n);
            check(&s, !bd_aes_ccm_dec(key, keylen, nonce, NULL, 0, g_c, n, tag, taglen),
                  "missing aad rejected");
        }
        bit = rnd(13 * 8);
        memcpy(badnonce, nonce, 13);
        badnonce[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        memcpy(g_c, g_b, n);
        check(&s, !bd_aes_ccm_dec(key, keylen, badnonce, g_aad, aadlen, g_c, n, tag, taglen),
              "bad nonce rejected");
        bit = rnd((size_t)keylen * 8);
        key[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        memcpy(g_c, g_b, n);
        check(&s, !bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag, taglen),
              "bad key rejected");
        key[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        /* a different tag length must not verify with a truncated tag */
        if (taglen > 4) {
            memcpy(g_c, g_b, n);
            check(&s, !bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag, taglen - 2),
                  "truncated tag rejected");
        }
        /* and the untampered message still verifies after all that */
        memcpy(g_c, g_b, n);
        check(&s,
              bd_aes_ccm_dec(key, keylen, nonce, g_aad, aadlen, g_c, n, tag, taglen) &&
                  memcmp(g_c, g_a, n) == 0,
              "final roundtrip");
    }
    if (keylen == 16) { /* RFC 3610 packet vector #1 (13-byte nonce, M = 8) */
        uint8_t k[16], nn[13], pkt[31], exp[39], t[8];
        unhex(k, "c0c1c2c3c4c5c6c7c8c9cacbcccdcecf");
        unhex(nn, "00000003020100a0a1a2a3a4a5");
        unhex(pkt, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e");
        unhex(exp, "0001020304050607588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0");
        bd_aes_ccm_enc(k, 16, nn, pkt, 8, pkt + 8, 23, t, 8);
        check(&s, memcmp(pkt, exp, 31) == 0 && memcmp(t, exp + 31, 8) == 0, "RFC 3610 vector 1");
    }
    report(&s);
}

/* ------------------------------------------------------------ hashes */

/* SHA-256, SHA-512 and HMAC-SHA256 on random lengths around the block boundaries */
static void test_hashes(void)
{
    suite_t s256 = { "SHA-256", 0, 0 }, s512 = { "SHA-512", 0, 0 }, sh = { "HMAC-SHA256", 0, 0 };
    uint8_t d1[64], d2[64], key[256];
    unsigned int l;
    int i;

    for (i = 0; i < 3000; i++) {
        size_t n = i < 300 ? (size_t)i : rnd_len(MAXMSG);
        size_t kl = (i % 7 == 0) ? (size_t[]){ 0, 1, 32, 63, 64, 65, 128, 200 }[rnd(8)] : rnd(201);
        rnd_bytes(g_a, n);
        rnd_bytes(key, kl);

        bd_sha256(g_a, n, d1);
        SHA256(g_a, n, d2);
        check(&s256, memcmp(d1, d2, 32) == 0, "digest");

        bd_sha512(g_a, n, d1);
        SHA512(g_a, n, d2);
        check(&s512, memcmp(d1, d2, 64) == 0, "digest");

        bd_hmac_sha256(key, kl, g_a, n, d1);
        MUST(HMAC(EVP_sha256(), kl ? key : (const uint8_t *)"", (int)kl, g_a, n, d2, &l));
        check(&sh, memcmp(d1, d2, 32) == 0, "mac");
    }
    /* NULL message with length 0 must be fine */
    bd_sha256(NULL, 0, d1);
    SHA256((const uint8_t *)"", 0, d2);
    check(&s256, memcmp(d1, d2, 32) == 0, "empty/NULL");
    bd_sha512(NULL, 0, d1);
    SHA512((const uint8_t *)"", 0, d2);
    check(&s512, memcmp(d1, d2, 64) == 0, "empty/NULL");
    bd_hmac_sha256(NULL, 0, NULL, 0, d1);
    MUST(HMAC(EVP_sha256(), "", 0, (const uint8_t *)"", 0, d2, &l));
    check(&sh, memcmp(d1, d2, 32) == 0, "empty/NULL");
    /* a large message (many blocks) */
    {
        static uint8_t big[70000];
        rnd_bytes(big, sizeof big);
        bd_sha256(big, sizeof big, d1);
        SHA256(big, sizeof big, d2);
        check(&s256, memcmp(d1, d2, 32) == 0, "70000 bytes");
        bd_sha512(big, sizeof big, d1);
        SHA512(big, sizeof big, d2);
        check(&s512, memcmp(d1, d2, 64) == 0, "70000 bytes");
    }
    report(&s256);
    report(&s512);
    report(&sh);
}
