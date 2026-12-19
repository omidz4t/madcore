/**
 * @file test_foundation.c
 * @brief Foundation tests: SHA-1, SHA-256, Base64/32, RFC 2047, JSON, sanitize,
 *        and DCP-0029 OKLCh exact parity vectors against Rust madcore.
 */
#include "test_framework.h"
#include "dcp_color.h"
#include "dcp_crypto.h"
#include "dcp_json.h"

static void test_sha1_and_sha256_vectors(void) {
    uint8_t d1[20], d2[32];
    char h1[41], h2[65];
    dcp_sha1((const uint8_t *)"abc", 3U, d1);
    dcp_hex_encode(d1, 20U, false, h1);
    ASSERT_EQ_STR(h1, "a9993e364706816aba3e25717850c26c9cd0d89d");

    dcp_sha256((const uint8_t *)"abc", 3U, d2);
    dcp_hex_encode(d2, 32U, false, h2);
    ASSERT_EQ_STR(h2, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

static void test_b64_base32_rfc2047(void) {
    dcp_buf_t enc, dec;
    dcp_buf_init(&enc);
    dcp_buf_init(&dec);

    ASSERT_EQ_INT(dcp_b64_encode((const uint8_t *)"foobar", 6U, false, true, &enc), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&enc), "Zm9vYmFy");
    ASSERT_EQ_INT(dcp_b64_decode(dcp_buf_cstr(&enc), enc.len, false, &dec), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec), "foobar");

    ASSERT_EQ_INT(dcp_base32_encode((const uint8_t *)"foobar", 6U, true, false, &enc), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&enc), "mzxw6ytboi");
    ASSERT_EQ_INT(dcp_base32_decode(dcp_buf_cstr(&enc), enc.len, &dec), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec), "foobar");

    ASSERT_EQ_INT(dcp_rfc2047_b_encode("Hello \xE2\x9C\x8F\xEF\xB8\x8F!", &enc), DCP_OK);
    ASSERT_TRUE(strncmp(dcp_buf_cstr(&enc), "=?utf-8?B?", 10U) == 0);
    ASSERT_EQ_INT(dcp_rfc2047_b_decode(dcp_buf_cstr(&enc), &dec), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&dec), "Hello \xE2\x9C\x8F\xEF\xB8\x8F!");

    dcp_buf_free(&enc);
    dcp_buf_free(&dec);
}

static void test_json_roundtrip(void) {
    const char *src = "{\"a\":42,\"b\":true,\"c\":\"hi\\n\\\"x\\\"\",\"d\":[1,2,null]}";
    dcp_json_val_t *root = NULL;
    ASSERT_EQ_INT(dcp_json_parse(src, &root), DCP_OK);
    int64_t a = 0;
    bool b = false;
    ASSERT_TRUE(dcp_json_get_i64(root, "a", &a));
    ASSERT_EQ_INT(a, 42);
    ASSERT_TRUE(dcp_json_get_bool(root, "b", &b));
    ASSERT_TRUE(b);
    ASSERT_EQ_STR(dcp_json_get_str(root, "c"), "hi\n\"x\"");
    dcp_buf_t out;
    dcp_buf_init(&out);
    ASSERT_EQ_INT(dcp_json_serialize(root, &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), src);
    dcp_buf_free(&out);
    dcp_json_free(root);
}

static void test_sanitize_and_ids(void) {
    dcp_buf_t out;
    dcp_buf_init(&out);
    /* RTLO U+202E stripped unconditionally; unbalanced isolate stripped */
    ASSERT_EQ_INT(dcp_sanitize_single_line("  hi\nthere\xE2\x80\xAE! \xE2\x81\xA6x ", &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "hi there! x");
    dcp_buf_free(&out);

    dcp_rng_t rng;
    dcp_rng_seed(&rng, 12345ULL);
    char id[25], sec[44];
    dcp_create_id(&rng, id);
    ASSERT_EQ_INT((int)strlen(id), 24);
    ASSERT_TRUE(dcp_validate_id(id));
    dcp_create_broadcast_secret(&rng, sec);
    ASSERT_EQ_INT((int)strlen(sec), 43);
    ASSERT_TRUE(dcp_validate_broadcast_secret(sec));
}

static void test_dcp0029_colors(void) {
    /* Angles from XEP-0392 / DCP-0029 §7 */
    ASSERT_NEAR(dcp_color_str_to_angle("Romeo"), 327.255249, 1e-5);
    ASSERT_NEAR(dcp_color_str_to_angle("juliet@capulet.lit"), 209.410400, 1e-5);
    ASSERT_NEAR(dcp_color_str_to_angle("\xF0\x9F\x98\xBA"), 331.199341, 1e-5);
    ASSERT_NEAR(dcp_color_str_to_angle("council"), 359.994507, 1e-5);
    ASSERT_NEAR(dcp_color_str_to_angle("Board"), 171.430664, 1e-5);

    /* RGB parity vectors matching colorutils-rs 0.8.0 */
    ASSERT_EQ_U32(dcp_color_str_to_color("Romeo"), 0xc50000U);
    ASSERT_EQ_U32(dcp_color_str_to_color("juliet@capulet.lit"), 0x5b6f00U);
    ASSERT_EQ_U32(dcp_color_str_to_color("\xF0\x9F\x98\xBA"), 0x0057e1U);
    ASSERT_EQ_U32(dcp_color_str_to_color("council"), 0x786400U);
    ASSERT_EQ_U32(dcp_color_str_to_color("Board"), 0x806000U);

    char hex[8];
    dcp_color_to_hex(0x0057e1U, hex);
    ASSERT_EQ_STR(hex, "#0057e1");
    ASSERT_EQ_U32(dcp_color_for_contact("", "", true), 0x808080U);
    ASSERT_EQ_U32(dcp_color_for_chat("", "", true, 0x123456U), 0x123456U);
}

void suite_foundation(void) {
    printf("[Foundation & DCP-0029]\n");
    RUN_TEST(test_sha1_and_sha256_vectors);
    RUN_TEST(test_b64_base32_rfc2047);
    RUN_TEST(test_json_roundtrip);
    RUN_TEST(test_sanitize_and_ids);
    RUN_TEST(test_dcp0029_colors);
}
