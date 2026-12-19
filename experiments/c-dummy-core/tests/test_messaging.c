/**
 * @file test_messaging.c
 * @brief Tests for DCP-0013..DCP-0021 and DCP-0030.
 */
#include "test_framework.h"
#include "dcp_messaging.h"

static void test_dcp0013_group_crdt_and_tiebreak(void) {
    dcp_group_state_t g;
    memset(&g, 0, sizeof(g));
    /* Equal-timestamp tie-break: smaller name wins, larger description wins */
    ASSERT_TRUE(dcp_group_merge_name(&g, "Beta", 100));
    ASSERT_TRUE(dcp_group_merge_name(&g, "Alpha", 100));
    ASSERT_EQ_STR(g.name, "Alpha");
    ASSERT_TRUE(!dcp_group_merge_name(&g, "Gamma", 100));

    ASSERT_TRUE(dcp_group_merge_description(&g, "Alpha desc", 100));
    ASSERT_TRUE(dcp_group_merge_description(&g, "Beta desc", 100));
    ASSERT_EQ_STR(g.description, "Beta desc");

    /* CRDT: add wins ties, remove strict > */
    dcp_group_local_add(&g, "bob@example.org", "AAAA", 1000);
    ASSERT_TRUE(dcp_group_is_member_active(&g, "bob@example.org"));
    const char *addrs[1] = { "bob@example.org" };
    int64_t ts_eq[1] = { 1000 };
    dcp_group_merge_member_vector(&g, addrs, NULL, ts_eq, 0U, 1U, 1000); /* past at 1000 == add 1000 -> ignored */
    ASSERT_TRUE(dcp_group_is_member_active(&g, "bob@example.org"));
    int64_t ts_rm[1] = { 1005 };
    dcp_group_merge_member_vector(&g, addrs, NULL, ts_rm, 0U, 1U, 1005);
    ASSERT_TRUE(!dcp_group_is_member_active(&g, "bob@example.org"));
    ASSERT_TRUE(dcp_group_member_is_past_visible(&g.members[0], 1005 + 86400));
    ASSERT_TRUE(!dcp_group_member_is_past_visible(&g.members[0], 1005 + DCP_TOMBSTONE_RETENTION_SEC));
}

static void test_dcp0015_0016_0017(void) {
    dcp_buf_t out;
    dcp_buf_init(&out);
    const char *mids[2] = { "m1@localhost", "m2@localhost" };
    ASSERT_EQ_INT(dcp_delete_format_header(mids, 2U, &out), DCP_OK);
    ASSERT_EQ_STR(dcp_buf_cstr(&out), "<m1@localhost m2@localhost>");
    char parsed[4][256];
    ASSERT_EQ_INT((int)dcp_delete_parse_header(dcp_buf_cstr(&out), parsed, 4U), 2);
    ASSERT_EQ_STR(parsed[1], "m2@localhost");

    /* Reactions & Chat-Broadcast-States */
    char emoji[32];
    ASSERT_EQ_INT(dcp_reaction_parse("\xF0\x9F\x91\x8D extra\r\n-- \r\nSig", emoji), DCP_OK);
    ASSERT_EQ_STR(emoji, "\xF0\x9F\x91\x8D");
    ASSERT_TRUE(dcp_reaction_is_broadcast_allowed("\xF0\x9F\x91\x8D"));
    ASSERT_TRUE(!dcp_reaction_is_broadcast_allowed("\xF0\x9F\x9A\x80"));

    dcp_broadcast_msg_state_t bs[1];
    memset(bs, 0, sizeof(bs));
    dcp_copy_str(bs[0].rfc724_mid, sizeof(bs[0].rfc724_mid), "mid1@localhost");
    dcp_copy_str(bs[0].reactions[0].emoji, sizeof(bs[0].reactions[0].emoji), "\xF0\x9F\x91\x8D");
    bs[0].reactions[0].count = 4U;
    bs[0].reaction_count = 1U;
    bs[0].pinned = true;
    ASSERT_EQ_INT(dcp_broadcast_states_encode(bs, 1U, &out), DCP_OK);
    dcp_broadcast_msg_state_t bs_dec[2];
    size_t bcnt = 0;
    ASSERT_EQ_INT(dcp_broadcast_states_decode(dcp_buf_cstr(&out), bs_dec, 2U, &bcnt), DCP_OK);
    ASSERT_EQ_INT((int)bcnt, 1);
    ASSERT_TRUE(bs_dec[0].pinned);
    ASSERT_EQ_U32(bs_dec[0].reactions[0].count, 4U);

    /* MDN combined parsing */
    const char *mdn = "Original-Message-ID: <a@l>\r\nDisposition: manual-action/MDN-sent-automatically; displayed\r\nAdditional-Message-IDs: <b@l> <c@l>\r\n";
    ASSERT_EQ_INT((int)dcp_mdn_parse_report(mdn, NULL, parsed, 4U), 3);
    ASSERT_EQ_STR(parsed[2], "c@l");
    ASSERT_TRUE(!dcp_mdn_should_attach_autocrypt(1000, 900, 1000 + 3600));
    ASSERT_TRUE(dcp_mdn_should_attach_autocrypt(1000, 1001, 1000 + 3600));
    dcp_buf_free(&out);
}

static void test_dcp0018_0019_0020_0030(void) {
    ASSERT_EQ_U32(dcp_ephemeral_parse_header("3600"), 3600U);
    ASSERT_EQ_U32(dcp_ephemeral_parse_header("bad"), 0U);
    ASSERT_TRUE(!dcp_ephemeral_should_apply_timer(false, true, 100, 200));
    ASSERT_TRUE(dcp_ephemeral_should_apply_timer(true, true, 100, 200));
    ASSERT_EQ_INT(dcp_ephemeral_start_timestamp(0, 1000, 60), 1060);
    ASSERT_EQ_INT(dcp_ephemeral_start_timestamp(1020, 1000, 60), 1020); /* never extends */

    ASSERT_TRUE(dcp_pre_msg_should_split(true, 140001U, true));
    ASSERT_TRUE(!dcp_pre_msg_should_split(true, 140000U, true));
    dcp_post_msg_metadata_t pm = { 2048000U, "Video", "clip.mp4", true, 1280, 720, true, 15000 };
    dcp_buf_t json;
    dcp_buf_init(&json);
    ASSERT_EQ_INT(dcp_post_msg_metadata_encode(&pm, &json), DCP_OK);
    dcp_post_msg_metadata_t pm2;
    ASSERT_EQ_INT(dcp_post_msg_metadata_decode(dcp_buf_cstr(&json), &pm2), DCP_OK);
    ASSERT_EQ_INT((int)pm2.size, 2048000);
    ASSERT_EQ_STR(pm2.filename, "clip.mp4");
    ASSERT_EQ_INT(pm2.width, 1280);
    dcp_buf_free(&json);

    ASSERT_TRUE(dcp_media_duration_valid(1000));
    ASSERT_TRUE(!dcp_media_duration_valid(86400000));
    ASSERT_TRUE(dcp_media_image_pixels_safe(4000, 3000));
    ASSERT_TRUE(!dcp_media_image_pixels_safe(10000, 10000));

    dcp_vcard_t v, vp;
    dcp_vcard_init(&v);
    dcp_vcard_init(&vp);
    dcp_copy_str(v.addr, sizeof(v.addr), "alice@example.org");
    dcp_copy_str(v.display_name, sizeof(v.display_name), "Alice, W.");
    dcp_copy_str(v.note, sizeof(v.note), "Line1\nLine2");
    dcp_buf_append_str(&v.pgp_key_der, "KEYBYTES");
    dcp_buf_append_str(&v.photo_jpeg, "JPEGBYTES");
    dcp_buf_t vcf;
    dcp_buf_init(&vcf);
    ASSERT_EQ_INT(dcp_vcard_make(&v, 1797670800, &vcf), DCP_OK);
    ASSERT_EQ_INT(dcp_vcard_parse(dcp_buf_cstr(&vcf), &vp), DCP_OK);
    ASSERT_EQ_STR(vp.addr, "alice@example.org");
    ASSERT_EQ_STR(vp.display_name, "Alice, W.");
    ASSERT_EQ_STR(vp.note, "Line1\nLine2");
    ASSERT_EQ_STR(dcp_buf_cstr(&vp.pgp_key_der), "KEYBYTES");
    ASSERT_EQ_STR(dcp_buf_cstr(&vp.photo_jpeg), "JPEGBYTES");
    dcp_buf_free(&vcf);
    dcp_vcard_free(&v);
    dcp_vcard_free(&vp);

    /* DCP-0030 Freshness */
    int64_t now = 10000000;
    ASSERT_EQ_INT(dcp_contact_freshness(1U, true, false, now, now), DCP_FRESHNESS_NORMAL);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, true, true, now, now), DCP_FRESHNESS_NORMAL);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, false, false, now, now), DCP_FRESHNESS_NORMAL);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, true, false, 0, now), DCP_FRESHNESS_OLD);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, true, false, now - 600, now), DCP_FRESHNESS_RECENTLY_SEEN);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, true, false, now - 601, now), DCP_FRESHNESS_NORMAL);
    ASSERT_EQ_INT(dcp_contact_freshness(10U, true, false, now - DCP_CONTACT_OLD_SEC - 1, now), DCP_FRESHNESS_OLD);
}

void suite_messaging(void) {
    printf("[Messaging & Freshness (DCP-0013..0021, DCP-0030)]\n");
    RUN_TEST(test_dcp0013_group_crdt_and_tiebreak);
    RUN_TEST(test_dcp0015_0016_0017);
    RUN_TEST(test_dcp0018_0019_0020_0030);
}
