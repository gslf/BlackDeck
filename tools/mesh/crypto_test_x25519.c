/* BlackDeck - crypto cross-check, part of tools/mesh/crypto_test.c (included
 * there, not compiled on its own): X25519 against OpenSSL and the
 * RFC 7748 test vectors.
 */

/* ------------------------------------------------------------ X25519 */

/* returns 0 if OpenSSL refuses (all-zero shared secret) */
static int ossl_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    EVP_PKEY *sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32);
    EVP_PKEY *pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, point, 32);
    EVP_PKEY_CTX *ctx;
    size_t len = 32;
    int ok;

    MUST(sk && pk);
    MUST(ctx = EVP_PKEY_CTX_new(sk, NULL));
    MUST(EVP_PKEY_derive_init(ctx) > 0);
    MUST(EVP_PKEY_derive_set_peer(ctx, pk) > 0);
    ok = EVP_PKEY_derive(ctx, out, &len) > 0 && len == 32;
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(sk);
    EVP_PKEY_free(pk);
    return ok;
}

/* reference: public value for a private scalar, by OpenSSL */
static void ossl_x25519_pub(uint8_t out[32], const uint8_t scalar[32])
{
    EVP_PKEY *sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32);
    size_t len = 32;
    MUST(sk);
    MUST(EVP_PKEY_get_raw_public_key(sk, out, &len) && len == 32);
    EVP_PKEY_free(sk);
}

/* RFC 7748 vectors, then random scalars and points against OpenSSL */
static void test_x25519(void)
{
    suite_t s = { "X25519", 0, 0 };
    uint8_t k[32], u[32], o1[32], o2[32], exp[32];
    int i;

    /* RFC 7748 section 5.2 */
    unhex(k, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    unhex(exp, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    bd_x25519(o1, k, u);
    check(&s, memcmp(o1, exp, 32) == 0, "RFC 7748 vector 1");
    unhex(k, "4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d");
    unhex(u, "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493");
    unhex(exp, "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");
    bd_x25519(o1, k, u);
    check(&s, memcmp(o1, exp, 32) == 0, "RFC 7748 vector 2");
    /* iterated: 1 and 1000 rounds */
    memset(k, 0, 32);
    k[0] = 9;
    memcpy(u, k, 32);
    for (i = 1; i <= 1000; i++) {
        bd_x25519(o1, k, u);
        memcpy(u, k, 32);
        memcpy(k, o1, 32);
        if (i == 1) {
            unhex(exp, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079");
            check(&s, memcmp(k, exp, 32) == 0, "RFC 7748 iterated x1");
        }
    }
    unhex(exp, "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51");
    check(&s, memcmp(k, exp, 32) == 0, "RFC 7748 iterated x1000");
    /* RFC 7748 section 6.1 Diffie-Hellman */
    {
        uint8_t a[32], b[32], A[32], B[32];
        unhex(a, "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
        unhex(b, "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
        bd_x25519_base(A, a);
        bd_x25519_base(B, b);
        unhex(exp, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
        check(&s, memcmp(A, exp, 32) == 0, "RFC 7748 6.1 Alice public");
        unhex(exp, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
        check(&s, memcmp(B, exp, 32) == 0, "RFC 7748 6.1 Bob public");
        unhex(exp, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
        bd_x25519(o1, a, B);
        bd_x25519(o2, b, A);
        check(&s, memcmp(o1, exp, 32) == 0 && memcmp(o2, exp, 32) == 0, "RFC 7748 6.1 shared");
    }
    /* random scalars and points (arbitrary u, including non-canonical / twist / high bit set) */
    for (i = 0; i < 1000; i++) {
        rnd_bytes(k, 32);
        rnd_bytes(u, 32);
        if (i % 10 == 0) { /* u close to 2^255-19 or small: exercises the final reduction */
            memset(u, i % 20 ? 0xff : 0x00, 32);
            u[0] = (uint8_t)rnd64();
            if (i % 20)
                u[31] = (i % 40 == 10) ? 0x7f : 0xff;
        }
        bd_x25519(o1, k, u);
        if (ossl_x25519(o2, k, u))
            check(&s, memcmp(o1, o2, 32) == 0, "random vs OpenSSL");
        else {
            memset(o2, 0, 32);
            check(&s, memcmp(o1, o2, 32) == 0, "low-order point gives zero");
        }
        bd_x25519_base(o1, k);
        ossl_x25519_pub(o2, k);
        check(&s, memcmp(o1, o2, 32) == 0, "base vs OpenSSL");
    }
    /* DH agreement */
    for (i = 0; i < 200; i++) {
        uint8_t a[32], b[32], A[32], B[32];
        rnd_bytes(a, 32);
        rnd_bytes(b, 32);
        bd_x25519_base(A, a);
        bd_x25519_base(B, b);
        bd_x25519(o1, a, B);
        bd_x25519(o2, b, A);
        check(&s, memcmp(o1, o2, 32) == 0, "DH agreement");
    }
    report(&s);
}
