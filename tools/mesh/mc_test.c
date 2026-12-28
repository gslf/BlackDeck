/* BlackDeck - host tests for the MeshCore module (commons/mesh/meshcore/).
 *
 * Build + run from the repository root (crypto from OpenSSL through mc_stub.c):
 *   cc -std=c11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
 *      -Icommons -Iflavours/tdeck tools/mesh/mc_test.c -lcrypto -o /tmp/mc_test && /tmp/mc_test
 * With the firmware's own crypto instead:
 *   cc -std=c11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
 *      -DMC_REAL_CRYPTO -Icommons -Iflavours/tdeck tools/mesh/mc_test.c commons/mesh/crypto/aes.c commons/mesh/crypto/sha2.c \
 *      commons/mesh/crypto/curve25519.c commons/mesh/crypto/ed25519.c -o /tmp/mc_test && /tmp/mc_test
 * Optional argument: number of fuzz packets (default 1200000).
 *
 * The module and the fake core are compiled into this one translation unit so the
 * tests can reach the module's internals: each simulated device owns a saved
 * copy of the module state (mc_state), swapped in by use().
 *
 * This file pulls everything together and has main(); the tests are in the
 * parts included below:
 *   mc_test_sim.c    the simulated devices, radio links, repeater and clock
 *   mc_test_proto.c  known answers, presets, adverts
 *   mc_test_msg.c    channel and direct messages, repeater paths, retries
 *   mc_test_comp.c, mc_test_comp_msg.c   the phone app link: a companion session with a fake phone
 *   mc_test_fuzz.c   crafted packets and the fuzzers (radio packets, phone commands)
 */
#include "mc_stub.c"
#include "mc_test_phone.c"
#include "../../commons/mesh/meshcore/mc.c"
#include "../../commons/mesh/meshcore/mc_radio.c"
#include "../../commons/mesh/meshcore/mc_packet.c"
#include "../../commons/mesh/meshcore/mc_crypt.c"
#include "../../commons/mesh/meshcore/mc_advert.c"
#include "../../commons/mesh/meshcore/mc_direct.c"
#include "../../commons/mesh/meshcore/mc_channel.c"
#include "../../commons/mesh/meshcore/mc_companion.c"
#include "../../commons/mesh/meshcore/mc_companion_dev.c"
#include "../../commons/mesh/meshcore/mc_companion_contacts.c"
#include "../../commons/mesh/meshcore/mc_companion_msg.c"
/* test bookkeeping: CHECK counts a passed or failed condition and reports failures */
static int n_ok, n_fail;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (c)                                                                                               \
            n_ok++;                                                                                          \
        else {                                                                                               \
            n_fail++;                                                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                              \
        }                                                                                                    \
    } while (0)

#include "mc_test_sim.c"
#include "mc_test_proto.c"
#include "mc_test_msg.c"
#include "mc_test_comp.c"
#include "mc_test_comp_msg.c"
#include "mc_test_fuzz.c"

/* Run every test group, then the fuzzer; exit status 1 if any check failed. */
int main(int argc, char **argv)
{
    long fuzz = argc > 1 ? atol(argv[1]) : 1200000;
    struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        { "known answers", test_known }, { "adverts", test_adverts },
        { "messages", test_messages },   { "repeater / paths", test_repeater },
        { "retries", test_retries },     { "crafted packets", test_crafted },
        { "phone: session", test_comp_session }, { "phone: contacts", test_comp_contacts },
        { "phone: messages", test_comp_messages }, { "phone: settings", test_comp_settings },
    };
    for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        int f0 = n_fail, k0 = n_ok;
        printf("%s\n", tests[i].name);
        tests[i].fn();
        printf("  %d checks, %d failed\n", n_ok - k0 + n_fail - f0, n_fail - f0);
    }
    printf("fuzz\n");
    test_fuzz(fuzz);
    test_comp_fuzz(fuzz / 8);
    printf("%s: %d checks passed, %d failed\n", n_fail ? "FAILED" : "OK", n_ok, n_fail);
    return n_fail != 0;
}
