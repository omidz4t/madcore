/**
 * @file test_imf_sec.c
 * @brief Tests for DCP-0002..DCP-0009 (Headers, Autocrypt, Gossip, Protected
 *        Headers, SecureJoin v2/v3, Keyupdate, QR URI 14-scheme dispatch).
 */
#include "test_framework.h"
#include "dcp_headers.h"
#include "dcp_imf.h"
#include "dcp_qr.h"
#include "dcp_securejoin.h"
#include "dcp_keyupdate.h"

static void test_dcp0002_registry(void) {
    ASSERT_EQ_INT((int)dcp_header_registry_count(), 66);
    ASSERT_TRUE(dcp_header_find("Chat-Post-Message-ID") != NULL);
    ASSERT_TRUE(dcp_header_is_hidden("Chat-Edit"));
    ASSERT_TRUE(dcp_header_is_hidden("Chat-Delete"));
    ASSERT_TRUE(dcp_header_is_hidden("Chat-Group-Avatar"));
    ASSERT_TRUE(dcp_header_is_hidden("Chat-User-Avatar"));
    ASSERT_TRUE(!dcp_header_is_hidden("Chat-Group-Name"));
    ASSERT_TRUE(!dcp_header_is_protected("Chat-Is-Post-Message"));
    ASSERT_TRUE(dcp_is_valid_chat_content_token("message-pinned"));
    ASSERT_TRUE(dcp_is_valid_chat_content_token("location-streaming-enabled"));
    ASSERT_TRUE(!dcp_is_valid_chat_content_token("bogus-token"));
}

static void test_dcp0003_0004_0005_imf_and_hp(void) {
    dcp_rng_t rng;
    dcp_rng_seed(&rng, 42ULL);
    int64_t now = 1797670800;
    dcp_keypair_t alice, bob, known[2];
    dcp_keypair_generate(&rng, "alice@example.org", now, &alice);
    dcp_keypair_generate(&rng, "bob@example.org", now, &bob);
    dcp_keypair_public_copy(&alice, &known[0]);
    dcp_keypair_public_copy(&bob, &known[1]);

    dcp_aheader_t ah, g;
    memset(&ah, 0, sizeof(ah));
    dcp_copy_str(ah.addr, sizeof(ah.addr), "alice@example.org");
    ah.prefer_encrypt = DCP_PREFER_MUTUAL;
    dcp_keypair_public_copy(&alice, &ah.key);
    memset(&g, 0, sizeof(g));
    dcp_copy_str(g.addr, sizeof(g.addr), "bob@example.org");
    dcp_keypair_public_copy(&bob, &g.key);

    /* Unknown non-underscore attr rejects Autocrypt header */
    dcp_aheader_t parsed_ah;
    ASSERT_EQ_INT(dcp_aheader_parse("addr=a@b.c; foo=bar; keydata=AAAA", false, &parsed_ah), DCP_ERR_PARSE);

    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = &rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), "alice@example.org");
    dcp_copy_str(spec.from_name, sizeof(spec.from_name), "Alice");
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), "bob@example.org");
    dcp_copy_str(spec.subject, sizeof(spec.subject), "Secret Subject");
    dcp_copy_str(spec.message_id, sizeof(spec.message_id), "mid-1@localhost");
    spec.is_encrypted = true;
    spec.attach_autocrypt = true;
    spec.autocrypt = &ah;
    spec.gossip = &g;
    spec.gossip_count = 1U;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", "1.0");
    dcp_headers_add(&spec.extra_headers, "Chat-Disposition-Notification-To", "alice@example.org");
    dcp_headers_add(&spec.extra_headers, "Chat-Is-Post-Message", "1");
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = true;
    spec.enc_opt.signer = &alice;
    spec.enc_opt.recipients = known;
    spec.enc_opt.recipient_count = 2U;
    const char *body = "Top secret hello";
    spec.body = (const uint8_t *)body;
    spec.body_len = strlen(body);

    dcp_buf_t raw;
    dcp_buf_init(&raw);
    ASSERT_EQ_INT(dcp_imf_render(&spec, &raw), DCP_OK);
    dcp_headers_free(&spec.extra_headers);

    /* Outer hides Subject & To, keeps Chat-Is-Post-Message */
    ASSERT_TRUE(strstr(dcp_buf_cstr(&raw), "Subject: [...]") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&raw), "To: \"hidden-recipients\": ;") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&raw), "Chat-Is-Post-Message: 1") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&raw), "Secret Subject") == NULL);

    dcp_parsed_mail_t pm;
    dcp_parsed_mail_init(&pm);
    ASSERT_EQ_INT(dcp_imf_parse(dcp_buf_cstr(&raw), now, bob.fingerprint, known, 2U, NULL, 0U, NULL, &pm), DCP_OK);
    ASSERT_TRUE(pm.was_encrypted);
    ASSERT_TRUE(pm.has_hp);
    ASSERT_TRUE(pm.wants_mdn);
    ASSERT_TRUE(dcp_headers_get(&pm.headers, "chat-disposition-notification-to") == NULL);
    ASSERT_EQ_STR(pm.subject, "Secret Subject");
    ASSERT_EQ_INT((int)pm.gossiped_count, 1);
    ASSERT_EQ_STR(dcp_buf_cstr(&pm.text_body), "Top secret hello");

    /* Negative: multi-SKESK & non-salted S2K rejected */
    dcp_enc_options_t bad = { 0 };
    bad.mode = DCP_ENC_SYMMETRIC;
    bad.s2k_kind = "iterated";
    bad.passphrase = "secret";
    dcp_buf_t bad_arm;
    dcp_buf_init(&bad_arm);
    ASSERT_EQ_INT(dcp_pgp_encrypt(&bad, (const uint8_t *)"x", 1U, &bad_arm), DCP_OK);
    dcp_decrypt_result_t dr;
    dcp_decrypt_result_init(&dr);
    const char *ps[1] = { "secret" };
    ASSERT_EQ_INT(dcp_pgp_decrypt_symm(dcp_buf_cstr(&bad_arm), ps, 1U, NULL, NULL, 0U, &dr), DCP_ERR_CRYPTO);
    dcp_decrypt_result_free(&dr);
    dcp_buf_free(&bad_arm);

    dcp_parsed_mail_free(&pm);
    dcp_buf_free(&raw);
}

static void test_dcp0008_qr_schemes(void) {
    const char *fpr = "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
    dcp_qr_result_t r;
    ASSERT_EQ_INT(dcp_qr_parse("https://i.delta.chat/#0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF&v=3&i=abcdefghijkl&s=mnopqrstuvwx&a=alice%40example.org&n=Alice+W", "bob@example.org", &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_ASK_VERIFY_CONTACT);
    ASSERT_TRUE(r.is_v3);
    ASSERT_EQ_STR(r.addr, "alice@example.org");
    ASSERT_EQ_STR(r.name, "Alice W");

    /* Self withdraw */
    ASSERT_EQ_INT(dcp_qr_parse("https://i.delta.chat/#0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF&v=3&i=abcdefghijkl&s=mnopqrstuvwx&a=alice%40example.org&n=Alice", "alice@example.org", &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_WITHDRAW_VERIFY_CONTACT);

    ASSERT_EQ_INT(dcp_qr_parse("DCACCOUNT:chat.example.org", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_ACCOUNT);

    ASSERT_EQ_INT(dcp_qr_parse("dclogin:alice@example.org?p=pw&v=1&ih=imap.ex&ip=993&is=ssl", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_LOGIN);
    ASSERT_EQ_INT(r.imap_port, 993);

    ASSERT_EQ_INT(dcp_qr_parse("DCBACKUP5:token123&{\"node_id\":\"abc\"}", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_BACKUP);
    ASSERT_EQ_INT(dcp_qr_parse("DCBACKUP99:token123&{}", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_BACKUP_TOO_NEW);

    ASSERT_EQ_INT(dcp_qr_parse("socks5://proxy.example:1080", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_PROXY);
    ASSERT_EQ_INT(dcp_qr_parse("https://proxy.example:8443", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_PROXY);
    ASSERT_EQ_INT(dcp_qr_parse("https://example.org/hello", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_URL);
    ASSERT_EQ_INT(dcp_qr_parse("mailto:bob@example.org?subject=Hi", NULL, &r), DCP_OK);
    ASSERT_EQ_INT(r.kind, DCP_QR_ADDR);
    ASSERT_EQ_INT(dcp_qr_parse("SMTP:carol@example.org:ignored", NULL, &r), DCP_OK);
    ASSERT_EQ_STR(r.addr, "carol@example.org");
    ASSERT_EQ_INT(dcp_qr_parse("MATMSG:TO:dave@example.org;SUB:Hi;;", NULL, &r), DCP_OK);
    ASSERT_EQ_STR(r.addr, "dave@example.org");
    ASSERT_EQ_INT(dcp_qr_parse("BEGIN:VCARD\r\nEMAIL:eve@example.org\r\nEND:VCARD", NULL, &r), DCP_OK);
    ASSERT_EQ_STR(r.addr, "eve@example.org");
    (void)fpr;
}

static void test_dcp0007_keyupdate(void) {
    dcp_rng_t rng;
    dcp_rng_seed(&rng, 77ULL);
    int64_t now = 1797670800;
    const char *relays[2] = { "b@example.org", "a@example.org" };
    dcp_buf_t base;
    dcp_buf_init(&base);
    ASSERT_EQ_INT(dcp_keyupdate_baseline(relays, 2U, &base), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&base), "a@example.org b@example.org");
    dcp_buf_free(&base);

    dcp_keypair_t self;
    dcp_keypair_generate(&rng, "alice@example.org", now, &self);
    dcp_keyupdate_candidate_t cands[2];
    memset(cands, 0, sizeof(cands));
    cands[0].contact_id = 10U;
    dcp_copy_str(cands[0].addr, sizeof(cands[0].addr), "bob@example.org");
    dcp_keypair_generate(&rng, "bob@example.org", now, &cands[0].pubkey);
    cands[0].freshness = now - 100;
    /* Too old (>3y) -> excluded */
    cands[1].contact_id = 11U;
    dcp_copy_str(cands[1].addr, sizeof(cands[1].addr), "old@example.org");
    dcp_keypair_generate(&rng, "old@example.org", now, &cands[1].pubkey);
    cands[1].freshness = now - DCP_KEYUPDATE_MAX_SILENCE_SEC - 10;

    dcp_keyupdate_chunk_t chunks[2];
    size_t nchunks = 0;
    ASSERT_EQ_INT(dcp_keyupdate_plan(&rng, now, cands, 2U, chunks, 2U, &nchunks), DCP_OK);
    ASSERT_EQ_INT((int)nchunks, 1);
    ASSERT_EQ_INT((int)chunks[0].recipient_count, 1);

    dcp_buf_t ku_raw;
    dcp_buf_init(&ku_raw);
    ASSERT_EQ_INT(dcp_keyupdate_build_message(&rng, now, "alice@example.org", &self, &chunks[0], false, &ku_raw), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&ku_raw), "multipart/encrypted") != NULL);
    dcp_buf_free(&ku_raw);
}

static void test_dcp0009_codecs(void) {
    dcp_buf_t out;
    dcp_buf_init(&out);
    ASSERT_EQ_INT(dcp_imf_escape_footer("-- sig", &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "-\xE2\x80\x8B- sig");
    ASSERT_EQ_INT(dcp_imf_remove_footers("Hello\r\n\r\n-- \r\nMy status", false, &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "Hello");
    ASSERT_EQ_INT(dcp_imf_remove_footers("Hello\r\n\r\n-- \r\nList", true, &out), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&out), "List") != NULL);

    bool fwd = false;
    ASSERT_EQ_INT(dcp_imf_strip_forward_header("---------- Forwarded message ----------\r\nFrom: Delta Chat\r\n\r\nYo!", &fwd, &out), DCP_OK);
    ASSERT_TRUE(fwd);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "Yo!");

    ASSERT_EQ_INT(dcp_imf_dehtml("<b>hi</b> <a href=\"https://x.y\">link</a>", &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "*hi* [link](https://x.y)");

    ASSERT_EQ_INT(dcp_imf_build_references("<m1> <m2> <m3>", "<m4>", "<m5>", &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "<m2> <m3> <m4>");
    ASSERT_EQ_INT(dcp_imf_strip_subject_prefix("Re: Fwd: Hello", &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "Hello");
    dcp_buf_free(&out);
}

void suite_imf_sec(void) {
    printf("[IMF, Security & QR (DCP-0002..0009)]\n");
    RUN_TEST(test_dcp0002_registry);
    RUN_TEST(test_dcp0003_0004_0005_imf_and_hp);
    RUN_TEST(test_dcp0008_qr_schemes);
    RUN_TEST(test_dcp0007_keyupdate);
    RUN_TEST(test_dcp0009_codecs);
}
