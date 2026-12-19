/**
 * @file test_openpgp.c
 * @brief Roundtrip tests for the real RFC 4880/6637/9580 OpenPGP engine.
 */
#include "test_framework.h"
#include "dcp_openpgp.h"
#include "dcp_crypto.h"

int g_tests_run = 0;
int g_tests_failed = 0;

static void test_keygen_and_parse(void) {
    dcp_pgp_keypair_t alice;
    ASSERT_EQ_INT(dcp_openpgp_keygen("alice@example.org", "alice@example.org", 1797670800U, &alice), DCP_OK);
    ASSERT_EQ_INT((int)strlen(alice.pub.fpr_hex), 40);
    ASSERT_TRUE(alice.pub.has_subkey);
    ASSERT_TRUE(alice.pub.supports_seipd_v2);

    dcp_pgp_pubkey_t parsed;
    ASSERT_EQ_INT(dcp_openpgp_parse_pubkey(alice.tpk_bin.data, alice.tpk_bin.len, &parsed), DCP_OK);
    ASSERT_EQ_STR(parsed.fpr_hex, alice.pub.fpr_hex);
    ASSERT_TRUE(parsed.has_subkey);
    ASSERT_TRUE(parsed.supports_seipd_v2);

    /* Base64 Autocrypt roundtrip */
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    ASSERT_EQ_INT(dcp_b64_encode(alice.tpk_bin.data, alice.tpk_bin.len, false, true, &b64), DCP_OK);
    dcp_pgp_pubkey_t ac_parsed;
    ASSERT_EQ_INT(dcp_openpgp_parse_autocrypt_key(dcp_buf_cstr(&b64), &ac_parsed), DCP_OK);
    ASSERT_EQ_STR(ac_parsed.fpr_hex, alice.pub.fpr_hex);
    dcp_buf_free(&b64);
    dcp_pgp_keypair_free(&alice);
}

static void test_symm_skesk_v6_seipd_v2(void) {
    const char *msg = "Secure-Join: vc-request-pubkey payload with RFC 9580 SEIPDv2 AES-128-OCB!";
    const char *pass = "securejoin/D7EBB98A5AAE4F4C2FF2DB92BF316328E1D7B026/0ZM6Y_PfDZ3RYV7SIssbSWn8";
    dcp_buf_t armor;
    dcp_buf_init(&armor);
    ASSERT_EQ_INT(dcp_openpgp_symm_encrypt((const uint8_t *)msg, strlen(msg), pass, NULL, false, &armor), DCP_OK);

    dcp_pgp_dec_info_t dec;
    dcp_pgp_dec_info_init(&dec);
    const char *passes[1] = { pass };
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), NULL, passes, 1U, NULL, 0U, &dec), DCP_OK);
    ASSERT_TRUE(dec.was_encrypted && dec.seipd_v2);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec.plaintext), msg);

    /* Wrong passphrase must fail */
    dcp_pgp_dec_info_free(&dec);
    dcp_pgp_dec_info_init(&dec);
    const char *bad[1] = { "wrong-pass" };
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), NULL, bad, 1U, NULL, 0U, &dec), DCP_ERR_CRYPTO);
    dcp_pgp_dec_info_free(&dec);
    dcp_buf_free(&armor);
}

static void test_asym_pkesk_v3_seipd_v2_and_zlib(void) {
    dcp_pgp_keypair_t alice, bob;
    ASSERT_EQ_INT(dcp_openpgp_keygen("alice@example.org", "alice@example.org", 1797670800U, &alice), DCP_OK);
    ASSERT_EQ_INT(dcp_openpgp_keygen("bob@example.org", "bob@example.org", 1797670800U, &bob), DCP_OK);

    const char *msg = "Hello Bob from Alice! Real OpenPGP ECDH Curve25519 + AES-128-OCB + Ed25519 signature + ZLIB.";
    dcp_pgp_pubkey_t recips[2] = { bob.pub, alice.pub };
    dcp_buf_t armor;
    dcp_buf_init(&armor);
    ASSERT_EQ_INT(dcp_openpgp_asym_encrypt((const uint8_t *)msg, strlen(msg), recips, 2U, &alice, true, &armor), DCP_OK);

    dcp_pgp_dec_info_t dec;
    dcp_pgp_dec_info_init(&dec);
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), &bob, NULL, 0U, &alice.pub, 1U, &dec), DCP_OK);
    ASSERT_TRUE(dec.was_encrypted && dec.seipd_v2 && dec.compressed && dec.has_signature);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec.plaintext), msg);

    dcp_pgp_dec_info_free(&dec);
    dcp_buf_free(&armor);
    dcp_pgp_keypair_free(&alice);
    dcp_pgp_keypair_free(&bob);
}

int main(void) {
    printf("=== Real OpenPGP (RFC 4880/6637/9580) Test Suite ===\n");
    RUN_TEST(test_keygen_and_parse);
    RUN_TEST(test_symm_skesk_v6_seipd_v2);
    RUN_TEST(test_asym_pkesk_v3_seipd_v2_and_zlib);
    printf("\nSummary: %d tests run, %d failures.\n", g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
