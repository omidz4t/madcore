/**
 * @file test_acct_ext.c
 * @brief Tests for DCP-0022..DCP-0028 (Sync, Backup/Tar, Push/AppVersions,
 *        WebXDC ZIP/Manifest, Peer Channels, WebRTC Calls, Locations KML).
 */
#include "test_framework.h"
#include "dcp_account.h"
#include "dcp_extensions.h"

static void test_dcp0022_0023_0024(void) {
    ASSERT_TRUE(dcp_sync_is_config_allowed("displayname"));
    ASSERT_TRUE(!dcp_sync_is_config_allowed("proxy_url"));
    ASSERT_TRUE(dcp_sync_transport_remove_wins(100, 100));

    size_t skipped = 0;
    const char *batch = "{\"items\":[{\"timestamp\":1,\"data\":{\"Config\":{\"key\":\"displayname\",\"val\":\"A\"}}},{\"timestamp\":2,\"data\":{\"FutureVariant\":123}}]}";
    ASSERT_EQ_INT((int)dcp_sync_count_known_items(batch, &skipped), 1);
    ASSERT_EQ_INT((int)skipped, 1);

    /* USTAR tar roundtrip + raw_files_sum check */
    dcp_tar_entry_t in[2];
    memset(in, 0, sizeof(in));
    dcp_copy_str(in[0].name, sizeof(in[0].name), "dc_database_backup.sqlite");
    dcp_buf_init(&in[0].data);
    dcp_buf_append_str(&in[0].data, "SQLITE-DUMMY");
    dcp_copy_str(in[1].name, sizeof(in[1].name), "blobs_backup/a.txt");
    dcp_buf_init(&in[1].data);
    dcp_buf_append_str(&in[1].data, "BLOBDATA");
    dcp_buf_t tar;
    dcp_buf_init(&tar);
    uint64_t raw_sum = 0;
    ASSERT_EQ_INT(dcp_tar_build(in, 2U, &tar, &raw_sum), DCP_OK);
    ASSERT_EQ_INT((int)raw_sum, 20); /* 12 + 8, excluding tar headers */
    uint8_t be[8];
    dcp_backup_transfer_header(raw_sum, be);
    ASSERT_EQ_INT((int)dcp_backup_parse_transfer_header(be), 20);
    dcp_tar_entry_t out[4];
    size_t oc = 0;
    ASSERT_EQ_INT(dcp_tar_parse(tar.data, tar.len, out, 4U, &oc), DCP_OK);
    ASSERT_EQ_INT((int)oc, 2);
    ASSERT_EQ_STR(dcp_buf_cstr(&out[1].data), "BLOBDATA");
    dcp_buf_free(&in[0].data); dcp_buf_free(&in[1].data);
    dcp_buf_free(&out[0].data); dcp_buf_free(&out[1].data);
    dcp_buf_free(&tar);

    /* Push token 512B padding + appversions sanitizer */
    char padded[DCP_PUSH_TOKEN_PADDED_LEN + 1U];
    ASSERT_EQ_INT(dcp_push_pad_token("apns-tok", padded), DCP_OK);
    ASSERT_EQ_INT((int)strlen(padded), 512);
    char san[17];
    ASSERT_EQ_INT(dcp_appver_sanitize("  2.57.0_RC1+very-long-suffix ", san), DCP_OK);
    ASSERT_EQ_STR(san, "2.57.0-rc1-very-");

    dcp_app_source_t latest;
    const char *av = "{\"clients\":[{\"clientId\":\"deltachat\",\"sources\":[{\"sourceId\":\"gplay\",\"versionInteger\":754,\"versionString\":\"2.57.0\"},{\"sourceId\":\"gplay\",\"versionInteger\":760,\"versionString\":\"2.58.0\"}]}]}";
    ASSERT_TRUE(dcp_appver_find_latest(av, "deltachat", "gplay", &latest));
    ASSERT_EQ_U32(latest.version_integer, 760U);
    ASSERT_EQ_STR(latest.version_string, "2.58.0");
}

static void test_dcp0025_0026_0027_0028(void) {
    /* DCP-0025 WebXDC */
    char saddr[65];
    ASSERT_EQ_INT(dcp_webxdc_self_addr("abcd", "<mid@l>", saddr), DCP_OK);
    ASSERT_EQ_INT((int)strlen(saddr), 64);

    const char *html = "<html>ok</html>";
    const char *man = "name = \"Poll\"\nmin_api = 1\n";
    dcp_zip_entry_t ze[2] = {
        { "index.html", (const uint8_t *)html, strlen(html) },
        { "manifest.toml", (const uint8_t *)man, strlen(man) }
    };
    dcp_buf_t zip, out;
    dcp_buf_init(&zip);
    dcp_buf_init(&out);
    ASSERT_EQ_INT(dcp_webxdc_build_zip(ze, 2U, &zip), DCP_OK);
    ASSERT_EQ_INT(dcp_webxdc_get_index_html(zip.data, zip.len, &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), html);

    /* min_api > 1 substitution */
    const char *man2 = "min_api = 99\n";
    ze[1].data = (const uint8_t *)man2;
    ze[1].len = strlen(man2);
    ASSERT_EQ_INT(dcp_webxdc_build_zip(ze, 2U, &zip), DCP_OK);
    ASSERT_EQ_INT(dcp_webxdc_get_index_html(zip.data, zip.len, &out), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&out), "newer Delta Chat") != NULL);
    dcp_buf_free(&zip);

    /* DCP-0026 Peer Channels */
    uint8_t topic[32], topic_out[32], pk[32], pk_out[32];
    for (int i = 0; i < 32; i++) { topic[i] = (uint8_t)i; pk[i] = (uint8_t)(i + 100); }
    char b32[53];
    dcp_gossip_topic_encode(topic, b32);
    ASSERT_EQ_INT((int)strlen(b32), 52);
    ASSERT_EQ_INT(dcp_gossip_topic_decode(b32, topic_out), DCP_OK);
    ASSERT_TRUE(memcmp(topic, topic_out, 32U) == 0);
    ASSERT_EQ_INT(dcp_gossip_sanitize_node_addr("{\"node_id\":\"aa\",\"relay_url\":\"https://r/\",\"direct_addresses\":[\"1.2.3.4:5\"]}", &out), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&out), "\"direct_addresses\":[]") != NULL);
    int32_t seq = 0, seq_out = 0;
    dcp_buf_t frame;
    dcp_buf_init(&frame);
    ASSERT_EQ_INT(dcp_gossip_frame_encode((const uint8_t *)"hi", 2U, &seq, pk, &frame), DCP_OK);
    ASSERT_EQ_INT(seq, 1);
    ASSERT_EQ_INT(dcp_gossip_frame_decode(frame.data, frame.len, &out, &seq_out, pk_out), DCP_OK);
    ASSERT_EQ_INT(seq_out, 1);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "hi");
    ASSERT_EQ_INT(dcp_gossip_frame_decode((const uint8_t *)"short", 5U, &out, &seq_out, pk_out), DCP_ERR_PARSE);
    dcp_buf_free(&frame);

    /* DCP-0027 WebRTC Call state machine + TURN */
    dcp_call_record_t rec = { true, 1000, 0, 0, 0 };
    int64_t dur = 0;
    ASSERT_EQ_INT(dcp_call_eval_state(&rec, 1050, &dur), DCP_CALL_ALERTING);
    ASSERT_EQ_INT(dcp_call_eval_state(&rec, 1120, &dur), DCP_CALL_MISSED);
    rec.accepted_ts = 1010; rec.ended_ts = 1025;
    ASSERT_EQ_INT(dcp_call_eval_state(&rec, 1030, &dur), DCP_CALL_COMPLETED);
    ASSERT_EQ_INT(dur, 15);
    int64_t exp = 0;
    ASSERT_EQ_INT(dcp_call_format_turn_json("::1:3478:1800000000:pw", 1000, &out, &exp), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&out), "turn.delta.chat") != NULL); /* fallback on malformed */
    ASSERT_EQ_INT(dcp_call_format_turn_json("turn.ex.org:3478:1800000000:secret", 1000, &out, &exp), DCP_OK);
    ASSERT_TRUE(strstr(dcp_buf_cstr(&out), "turn:turn.ex.org:3478") != NULL);

    /* DCP-0028 Locations KML */
    dcp_location_point_t pts[2] = { { 1797670800, 52.52, 13.405, 4.5, true } };
    ASSERT_EQ_INT(dcp_kml_generate(pts, 1U, false, &out), DCP_OK);
    dcp_location_point_t parsed[4];
    size_t pc = 0;
    ASSERT_EQ_INT(dcp_kml_parse(dcp_buf_cstr(&out), out.len, 1797670900, parsed, 4U, &pc), DCP_OK);
    ASSERT_EQ_INT((int)pc, 1);
    ASSERT_NEAR(parsed[0].latitude, 52.52, 1e-4);
    ASSERT_NEAR(parsed[0].accuracy, 4.5, 1e-4);
    /* 3-component lon,lat,alt dropped per DCP-0028 */
    const char *bad_kml = "<Placemark><when>2026-12-19T09:00:00Z</when><coordinates>13.4,52.5,100.0</coordinates></Placemark>";
    ASSERT_EQ_INT(dcp_kml_parse(bad_kml, strlen(bad_kml), 1797670900, parsed, 4U, &pc), DCP_OK);
    ASSERT_EQ_INT((int)pc, 0);
    dcp_buf_free(&out);
}

void suite_acct_ext(void) {
    printf("[Account & Extensions (DCP-0022..0028)]\n");
    RUN_TEST(test_dcp0022_0023_0024);
    RUN_TEST(test_dcp0025_0026_0027_0028);
}
