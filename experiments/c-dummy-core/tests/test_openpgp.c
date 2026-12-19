/**
 * @file test_openpgp.c
 * @brief Roundtrip tests for the real RFC 4880/6637/9580 OpenPGP engine
 *        (keygen, keypair persistence, v6 SKESK + v2 SEIPD, v6 PKESK + v2 SEIPD,
 *         v3 PKESK + v1 SEIPD, ZLIB compression, Ed25519 signature verification).
 */
#include "test_framework.h"
#include "dcp_openpgp.h"
#include "dcp_crypto.h"
#include "dcp_qr_svg.h"

int g_tests_run = 0;
int g_tests_failed = 0;

static void test_keygen_parse_and_reload(void) {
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

    /* Persisted keypair reload */
    dcp_pgp_keypair_t reloaded;
    ASSERT_EQ_INT(dcp_openpgp_keypair_load("alice@example.org", alice.primary_priv, alice.subkey_priv,
                                           alice.tpk_bin.data, alice.tpk_bin.len, &reloaded), DCP_OK);
    ASSERT_EQ_STR(reloaded.pub.fpr_hex, alice.pub.fpr_hex);
    ASSERT_TRUE(memcmp(reloaded.pub.subkey_fpr, alice.pub.subkey_fpr, 20U) == 0);

    dcp_pgp_keypair_free(&reloaded);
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

static void test_asym_pkesk_v6_seipd_v2_and_sig_verify(void) {
    dcp_pgp_keypair_t alice, bob;
    ASSERT_EQ_INT(dcp_openpgp_keygen("alice@example.org", "alice@example.org", 1797670800U, &alice), DCP_OK);
    ASSERT_EQ_INT(dcp_openpgp_keygen("bob@example.org", "bob@example.org", 1797670800U, &bob), DCP_OK);

    const char *msg = "Hello Bob from Alice! Real OpenPGP v6 PKESK + AES-128-OCB + Ed25519 signature + ZLIB.";
    dcp_pgp_pubkey_t recips[2] = { bob.pub, alice.pub };
    dcp_buf_t armor;
    dcp_buf_init(&armor);
    ASSERT_EQ_INT(dcp_openpgp_asym_encrypt((const uint8_t *)msg, strlen(msg), recips, 2U, &alice, true, &armor), DCP_OK);

    dcp_pgp_dec_info_t dec;
    dcp_pgp_dec_info_init(&dec);
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), &bob, NULL, 0U, &alice.pub, 1U, &dec), DCP_OK);
    ASSERT_TRUE(dec.was_encrypted && dec.seipd_v2 && dec.compressed && dec.has_signature);
    ASSERT_TRUE(dec.sig_verified);
    ASSERT_EQ_STR(dec.signer_fpr_hex, alice.pub.fpr_hex);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec.plaintext), msg);

    /* Verify wrong key does NOT verify signature */
    dcp_pgp_dec_info_free(&dec);
    dcp_pgp_dec_info_init(&dec);
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), &bob, NULL, 0U, &bob.pub, 1U, &dec), DCP_OK);
    ASSERT_TRUE(!dec.sig_verified);

    dcp_pgp_dec_info_free(&dec);
    dcp_buf_free(&armor);
    dcp_pgp_keypair_free(&alice);
    dcp_pgp_keypair_free(&bob);
}

static void test_asym_pkesk_v3_seipd_v1_fallback(void) {
    dcp_pgp_keypair_t alice, legacy_bob;
    ASSERT_EQ_INT(dcp_openpgp_keygen("alice@example.org", "alice@example.org", 1797670800U, &alice), DCP_OK);
    ASSERT_EQ_INT(dcp_openpgp_keygen("legacy@example.org", "legacy@example.org", 1797670800U, &legacy_bob), DCP_OK);
    legacy_bob.pub.supports_seipd_v2 = false;

    const char *msg = "Legacy RFC 4880 v3 PKESK + SEIPDv1 AES-128-CFB + SHA-1 MDC roundtrip!";
    dcp_pgp_pubkey_t recips[2] = { legacy_bob.pub, alice.pub };
    dcp_buf_t armor;
    dcp_buf_init(&armor);
    ASSERT_EQ_INT(dcp_openpgp_asym_encrypt((const uint8_t *)msg, strlen(msg), recips, 2U, &alice, false, &armor), DCP_OK);

    dcp_pgp_dec_info_t dec;
    dcp_pgp_dec_info_init(&dec);
    ASSERT_EQ_INT(dcp_openpgp_decrypt(dcp_buf_cstr(&armor), &legacy_bob, NULL, 0U, &alice.pub, 1U, &dec), DCP_OK);
    ASSERT_TRUE(dec.was_encrypted && !dec.seipd_v2 && dec.sig_verified);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec.plaintext), msg);

    dcp_pgp_dec_info_free(&dec);
    dcp_buf_free(&armor);
    dcp_pgp_keypair_free(&alice);
    dcp_pgp_keypair_free(&legacy_bob);
}

static void test_qr_svg_generator(void) {
    const char *qr = "https://i.delta.chat/#D7EBB98A5AAE4F4C2FF2DB92BF316328E1D7B026&v=3&i=gAtG1yYgyTydWt-vcFfnuVsV&s=0ZM6Y_PfDZ3RYV7SIssbSWn8&a=alice%40example.org&n=Alice";
    dcp_buf_t svg;
    dcp_buf_init(&svg);
    ASSERT_EQ_INT(dcp_qr_create_svg(qr, &svg), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&svg), "<svg ") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&svg), "viewBox=\"0 0 ") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&svg), "</svg>") != NULL);
    dcp_buf_free(&svg);
}

int main(void) {
    printf("=== Real OpenPGP (RFC 4880/6637/9580) & QR SVG Test Suite ===\n");
    RUN_TEST(test_keygen_parse_and_reload);
    RUN_TEST(test_symm_skesk_v6_seipd_v2);
    RUN_TEST(test_asym_pkesk_v6_seipd_v2_and_sig_verify);
    RUN_TEST(test_asym_pkesk_v3_seipd_v1_fallback);
    RUN_TEST(test_qr_svg_generator);
    printf("\nSummary: %d tests run, %d failures.\n", g_tests_run, g_tests_failed);
    return g_tests_failed == 0 ? 0 : 1;
}
