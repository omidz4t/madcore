/**
 * @file test_transport.c
 * @brief Tests for DCP-0010 (IMAP/SMTP), DCP-0011 (Autoconfig), DCP-0012 (Proxy/TLS).
 */
#include "test_framework.h"
#include "dcp_transport.h"

static void test_dcp0010_imap_smtp(void) {
    dcp_imap_caps_t caps;
    dcp_imap_parse_caps("IMAP4rev1 COMPRESS=DEFLATE ID IDLE METADATA QUOTA", &caps);
    ASSERT_TRUE(caps.compress_deflate && caps.id && caps.idle && caps.metadata && caps.quota);
    ASSERT_EQ_INT(dcp_imap_quota_level(79, 100), 0);
    ASSERT_EQ_INT(dcp_imap_quota_level(80, 100), 1);
    ASSERT_EQ_INT(dcp_imap_quota_level(95, 100), 2);

    uint32_t uids[10] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    char sets[8][1024];
    size_t scnt = 0;
    ASSERT_EQ_INT(dcp_imap_build_uid_sets(uids, 10U, 6U, sets, 8U, &scnt), DCP_OK);
    ASSERT_TRUE(scnt >= 3U);

    ASSERT_TRUE(!dcp_smtp_parse_greeting_done("220-first line"));
    ASSERT_TRUE(dcp_smtp_parse_greeting_done("220 ready"));
    ASSERT_EQ_INT(dcp_smtp_classify_reply(450, "try later"), DCP_SMTP_RETRY);
    ASSERT_EQ_INT(dcp_smtp_classify_reply(550, "5.5.0 temp error"), DCP_SMTP_RETRY);
    ASSERT_EQ_INT(dcp_smtp_classify_reply(550, "User unknown"), DCP_SMTP_PERMANENT);
    ASSERT_EQ_U32(dcp_smtp_max_rcpt_to(0, "nauta.cu"), 20U);
    ASSERT_EQ_U32(dcp_smtp_max_rcpt_to(0, "example.org"), 50U);
    ASSERT_EQ_U32(dcp_smtp_max_rcpt_to(12, "nauta.cu"), 12U);
    ASSERT_TRUE(!dcp_smtp_should_give_up(6U));
    ASSERT_TRUE(dcp_smtp_should_give_up(7U));

    const char *relays[3] = { "a@r1", "b@r2", "c@r3" };
    char ordered[3][256];
    size_t oc = 0;
    dcp_smtp_order_bcc_self(relays, 3U, "a@r1", ordered, &oc);
    ASSERT_EQ_INT((int)oc, 3);
    ASSERT_EQ_STR(ordered[2], "a@r1"); /* active relay last */
}

static void test_dcp0011_autoconfig(void) {
    dcp_autoconfig_result_t res;
    ASSERT_TRUE(dcp_autoconfig_legacy_override("u@nauta.cu", &res));
    ASSERT_EQ_INT((int)res.server_count, 2);
    ASSERT_EQ_U32(res.max_smtp_rcpt_to, 20U);
    ASSERT_TRUE(res.disable_strict_tls && res.worse_media_quality);

    char urls[5][512];
    ASSERT_EQ_INT(dcp_autoconfig_build_urls("alice@example.org", urls), DCP_OK);
    ASSERT_TRUE(strstr(urls[0], "autoconfig.example.org") != NULL);
    ASSERT_TRUE(strstr(urls[4], "autoconfig.thunderbird.net/v1.1/example.org") != NULL);

    const char *xml =
        "<clientConfig><emailProvider>"
        "<incomingServer type=\"imap\"><hostname>imap.example.org</hostname><port>993</port>"
        "<socketType>SSL</socketType><username>%EMAILADDRESS%</username></incomingServer>"
        "<outgoingServer type=\"smtp\"><hostname>smtp.example.org</hostname><port>587</port>"
        "<socketType>STARTTLS</socketType><username>%EMAILLOCALPART%</username></outgoingServer>"
        "</emailProvider></clientConfig>";
    ASSERT_EQ_INT(dcp_autoconfig_parse_mozilla_xml(xml, "alice@example.org", &res), DCP_OK);
    ASSERT_EQ_INT((int)res.server_count, 2);
    ASSERT_EQ_STR(res.servers[0].user, "alice@example.org");
    ASSERT_EQ_STR(res.servers[1].user, "alice");
    ASSERT_EQ_INT(res.servers[1].security, DCP_SOCKET_STARTTLS);

    dcp_rng_t rng;
    dcp_rng_seed(&rng, 99ULL);
    char user[10], pass[24];
    dcp_dcaccount_gen_creds(&rng, false, user, pass);
    ASSERT_EQ_INT((int)strlen(user), 9);
    ASSERT_EQ_INT((int)strlen(pass), 22);
    dcp_dcaccount_gen_creds(&rng, true, user, pass);
    ASSERT_EQ_INT((int)strlen(pass), 23);
}

static void test_dcp0012_proxy_tls(void) {
    dcp_buf_t frame, req, pin;
    dcp_buf_init(&frame);
    dcp_buf_init(&req);
    dcp_buf_init(&pin);

    ASSERT_EQ_INT(dcp_proxy_socks5_connect_req("mail.example.org", 993U, &frame), DCP_OK);
    ASSERT_EQ_U32(frame.data[0], 0x05U);
    ASSERT_EQ_U32(frame.data[3], 0x03U); /* remote DNS ATYP=0x03 */

    ASSERT_EQ_INT(dcp_proxy_http_connect_req("::1", 443U, "u", "p", &req), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&req), "CONNECT [::1]:443 HTTP/1.1") != NULL);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&req), "Proxy-Authorization: Basic ") != NULL);
    ASSERT_EQ_INT(dcp_proxy_parse_http_connect_resp("HTTP/1.1 200 Connection Established\r\n\r\n"), 0);
    ASSERT_EQ_INT(dcp_proxy_parse_http_connect_resp("HTTP/1.1 407 Auth Required\r\n\r\n"), 407);

    dcp_tls_policy_t pol;
    dcp_tls_compute_policy("imap", "imap.example.org", 143U, true, true, false, &pol);
    ASSERT_TRUE(!pol.enable_sni);
    ASSERT_EQ_STR(pol.alpn, "");
    dcp_tls_compute_policy("imap", "_hidden.example.org", 999U, false, true, false, &pol);
    ASSERT_EQ_STR(pol.alpn, "imap");
    ASSERT_TRUE(pol.skip_trust_anchor && pol.verify_hostname);

    ASSERT_EQ_INT(dcp_tls_compute_spki_pin((const uint8_t *)"der", 3U, &pin), DCP_OK);
    ASSERT_TRUE(pin.len > 40U);
    ASSERT_TRUE(dcp_tls_spki_is_fresh(1000, 1000 + 86400));
    ASSERT_TRUE(!dcp_tls_spki_is_fresh(1000, 1000 + 31 * 86400));

    uint32_t delays[5];
    ASSERT_EQ_INT((int)dcp_net_race_delays_ms(delays), 5);
    ASSERT_EQ_U32(delays[0], 0U);
    ASSERT_EQ_U32(delays[4], 10000U);

    dcp_buf_free(&frame);
    dcp_buf_free(&req);
    dcp_buf_free(&pin);
}

void suite_transport(void) {
    printf("[Transport, Autoconfig & Proxy/TLS (DCP-0010..0012)]\n");
    RUN_TEST(test_dcp0010_imap_smtp);
    RUN_TEST(test_dcp0011_autoconfig);
    RUN_TEST(test_dcp0012_proxy_tls);
}
