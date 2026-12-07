/* BlackDeck - crypto cross-check, part of tools/mesh/crypto_test.c (included
 * there, not compiled on its own): Ed25519 signatures (RFC 8032 vectors,
 * OpenSSL on random inputs, rejection of altered signatures) and the orlp-style
 * key exchange.
 */

/* ----------------------------------------------------------- Ed25519 */

static const uint8_t ED_L[32] = { 0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                  0xa2, 0xde, 0xf9, 0xde, 0x14, 0,    0,    0,    0,    0,    0,
                                  0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10 };

/* reference: key pair from a seed and signature of msg, by OpenSSL */
static void ossl_ed_sign(uint8_t sig[64], uint8_t pub[32], const uint8_t seed[32], const uint8_t *msg,
                         size_t n)
{
    EVP_PKEY *sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, seed, 32);
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    size_t len = 32, siglen = 64;

    MUST(sk && md);
    MUST(EVP_PKEY_get_raw_public_key(sk, pub, &len) && len == 32);
    MUST(EVP_DigestSignInit(md, NULL, NULL, NULL, sk) > 0);
    MUST(EVP_DigestSign(md, sig, &siglen, msg, n) > 0 && siglen == 64);
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(sk);
}

/* reference: 1 if OpenSSL accepts the signature */
static int ossl_ed_verify(const uint8_t sig[64], const uint8_t pub[32], const uint8_t *msg, size_t n)
{
    EVP_PKEY *pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pub, 32);
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    int ok;

    MUST(md);
    if (!pk) {
        EVP_MD_CTX_free(md);
        return 0;
    }
    MUST(EVP_DigestVerifyInit(md, NULL, NULL, NULL, pk) > 0);
    ok = EVP_DigestVerify(md, sig, 64, msg, n) == 1;
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(pk);
    return ok;
}

/* one known-answer test given as hex strings: key pair, signature, verification */
static void ed_kat(suite_t *s, const char *seedh, const char *pubh, const char *msgh, const char *sigh,
                   const char *name)
{
    uint8_t seed[32], pub[32], prv[64], epub[32], esig[64], sig[64], msg[16];
    size_t n = strlen(msgh) / 2;

    unhex(seed, seedh);
    unhex(epub, pubh);
    unhex(esig, sigh);
    unhex(msg, msgh);
    bd_ed25519_keypair(seed, pub, prv);
    check(s, memcmp(pub, epub, 32) == 0, name);
    bd_ed25519_sign(sig, msg, n, pub, prv);
    check(s, memcmp(sig, esig, 64) == 0, name);
    check(s, bd_ed25519_verify(esig, msg, n, epub), name);
}

/* key generation, signing and verification against the RFC vectors and OpenSSL */
static void test_ed25519(void)
{
    suite_t s = { "Ed25519", 0, 0 };
    uint8_t seed[32], pub[32], prv[64], opub[32], sig[64], osig[64], bad[64], h[64], badpub[32];
    int i, j;

    /* RFC 8032 section 7.1, tests 1-3 */
    ed_kat(&s, "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
           "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
           "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
           "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
           "RFC 8032 test 1");
    ed_kat(&s, "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
           "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
           "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
           "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
           "RFC 8032 test 2");
    ed_kat(&s, "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
           "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
           "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
           "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
           "RFC 8032 test 3");

    for (i = 0; i < 1000; i++) {
        size_t n = i < 140 ? (size_t)i : rnd_len(MAXMSG);
        size_t bit;
        unsigned carry;

        rnd_bytes(seed, 32);
        rnd_bytes(g_a, n);

        bd_ed25519_keypair(seed, pub, prv);
        ossl_ed_sign(osig, opub, seed, g_a, n);
        check(&s, memcmp(pub, opub, 32) == 0, "public key vs OpenSSL");

        /* expanded private key layout: SHA-512(seed), clamped (orlp) */
        SHA512(seed, 32, h);
        h[0] &= 248;
        h[31] &= 63;
        h[31] |= 64;
        check(&s, memcmp(prv, h, 64) == 0, "expanded private key");

        /* Ed25519 is deterministic: signatures must be byte-identical */
        memset(sig, 0, 64);
        bd_ed25519_sign(sig, g_a, n, pub, prv);
        check(&s, memcmp(sig, osig, 64) == 0, "signature vs OpenSSL");
        check(&s, ossl_ed_verify(sig, pub, g_a, n), "OpenSSL verifies ours");
        check(&s, bd_ed25519_verify(osig, g_a, n, opub), "we verify OpenSSL's");

        /* corrupted signature: one bit in R, one bit in S, one anywhere */
        for (j = 0; j < 3; j++) {
            bit = j == 0 ? rnd(256) : j == 1 ? 256 + rnd(256) : rnd(512);
            memcpy(bad, osig, 64);
            bad[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            check(&s, !bd_ed25519_verify(bad, g_a, n, pub), "corrupted signature rejected");
            check(&s, !ossl_ed_verify(bad, pub, g_a, n), "(OpenSSL agrees: corrupted signature)");
        }
        /* non-canonical S: S + L is the same scalar mod L and must be rejected */
        memcpy(bad, osig, 64);
        carry = 0;
        for (j = 0; j < 32; j++) {
            carry += (unsigned)bad[32 + j] + ED_L[j];
            bad[32 + j] = (uint8_t)carry;
            carry >>= 8;
        }
        check(&s, carry == 0 && !bd_ed25519_verify(bad, g_a, n, pub), "non-canonical S (S+L) rejected");
        check(&s, !ossl_ed_verify(bad, pub, g_a, n), "(OpenSSL agrees: S+L)");
        /* S = L exactly and S = all ones */
        memcpy(bad + 32, ED_L, 32);
        check(&s, !bd_ed25519_verify(bad, g_a, n, pub), "S = L rejected");
        memset(bad + 32, 0xff, 32);
        check(&s, !bd_ed25519_verify(bad, g_a, n, pub), "S = 2^256-1 rejected");

        /* corrupted message: flipped bit, truncated, extended */
        if (n) {
            bit = rnd(n * 8);
            g_a[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            check(&s, !bd_ed25519_verify(osig, g_a, n, pub), "corrupted message rejected");
            g_a[bit / 8] ^= (uint8_t)(1 << (bit % 8));
            check(&s, !bd_ed25519_verify(osig, g_a, n - 1, pub), "truncated message rejected");
        }
        check(&s, !bd_ed25519_verify(osig, g_a, n + 1, pub), "extended message rejected");

        /* corrupted / wrong public key (may or may not decode: both must reject) */
        bit = rnd(256);
        memcpy(badpub, pub, 32);
        badpub[bit / 8] ^= (uint8_t)(1 << (bit % 8));
        check(&s, !bd_ed25519_verify(osig, g_a, n, badpub), "corrupted public key rejected");
        check(&s, !ossl_ed_verify(osig, badpub, g_a, n), "(OpenSSL agrees: corrupted public key)");
        rnd_bytes(badpub, 32);
        check(&s, !bd_ed25519_verify(osig, g_a, n, badpub), "random public key rejected");

        /* still fine afterwards */
        check(&s, bd_ed25519_verify(sig, g_a, n, pub), "self verify");
    }
    report(&s);
}

/* --------------------------------------------------- Ed25519 key exchange */

/* Independent Edwards-y -> Montgomery-u conversion with OpenSSL bignums. */
static void ed_pub_to_mont(uint8_t u[32], const uint8_t pub[32])
{
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *p = BN_new(), *y = BN_new(), *num = BN_new(), *den = BN_new();
    uint8_t t[32];

    MUST(ctx && p && y && num && den);
    memcpy(t, pub, 32);
    t[31] &= 0x7f; /* drop the x sign bit */
    MUST(BN_lebin2bn(t, 32, y));
    MUST(BN_one(p) && BN_lshift(p, p, 255) && BN_sub_word(p, 19));
    MUST(BN_one(num) && BN_mod_add(num, num, y, p, ctx)); /* 1 + y */
    MUST(BN_one(den) && BN_mod_sub(den, den, y, p, ctx)); /* 1 - y */
    MUST(BN_mod_inverse(den, den, p, ctx));
    MUST(BN_mod_mul(num, num, den, p, ctx));
    MUST(BN_bn2lebinpad(num, u, 32) == 32);
    BN_free(p);
    BN_free(y);
    BN_free(num);
    BN_free(den);
    BN_CTX_free(ctx);
}

/* bd_ed25519_key_exchange against X25519 on the converted keys, and its symmetry */
static void test_key_exchange(void)
{
    suite_t s = { "Ed25519 key exchange", 0, 0 };
    uint8_t sa[32], sb[32], pa[32], pb[32], ka[64], kb[64], s1[32], s2[32], s3[32], ua[32], ub[32], t[32];
    int i;

    for (i = 0; i < 1000; i++) {
        rnd_bytes(sa, 32);
        rnd_bytes(sb, 32);
        bd_ed25519_keypair(sa, pa, ka);
        bd_ed25519_keypair(sb, pb, kb);

        bd_ed25519_key_exchange(s1, pb, ka);
        bd_ed25519_key_exchange(s2, pa, kb);
        check(&s, memcmp(s1, s2, 32) == 0, "both sides agree");

        /* OpenSSL X25519 on independently converted keys */
        ed_pub_to_mont(ua, pa);
        ed_pub_to_mont(ub, pb);
        MUST(ossl_x25519(s3, ka, ub));
        check(&s, memcmp(s1, s3, 32) == 0, "vs OpenSSL X25519(a, mont(B))");
        MUST(ossl_x25519(s3, kb, ua));
        check(&s, memcmp(s2, s3, 32) == 0, "vs OpenSSL X25519(b, mont(A))");

        /* the Montgomery form of our Ed25519 public key is the X25519 public key of the same scalar */
        ossl_x25519_pub(t, ka);
        check(&s, memcmp(t, ua, 32) == 0, "mont(A) == X25519 base * a");

        /* the sign bit of the public key and the unclamped bits of the private key are ignored
         * (as in orlp) */
        memcpy(t, pb, 32);
        t[31] ^= 0x80;
        bd_ed25519_key_exchange(s3, t, ka);
        check(&s, memcmp(s1, s3, 32) == 0, "sign bit ignored");
        ka[0] ^= 7;
        ka[31] ^= 0x80;
        rnd_bytes(ka + 32, 32);
        bd_ed25519_key_exchange(s3, pb, ka);
        check(&s, memcmp(s1, s3, 32) == 0, "private key is clamped, upper half unused");
    }
    report(&s);
}
