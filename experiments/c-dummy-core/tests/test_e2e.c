/**
 * @file test_e2e.c
 * @brief End-to-end Alice <-> Bob <-> Alice-Device-2 protocol flows over the
 *        in-memory relay bus.
 */
#include "test_framework.h"
#include "dcp_core.h"

static void pump_bus(dcp_bus_t *bus, dcp_core_t *a, dcp_core_t *b) {
    for (int i = 0; i < 8 && bus->count > 0; i++) {
        dcp_bus_deliver_to(bus, a);
        dcp_bus_deliver_to(bus, b);
    }
}

static void test_e2e_securejoin_msg_edit_react_mdn_pin_delete(void) {
    const int64_t now = 1797670800;
    dcp_bus_t bus;
    dcp_bus_init(&bus);
    dcp_core_t alice, bob;
    dcp_core_init(&alice, "alice@example.org", "Alice", 0x1111ULL, now);
    dcp_core_init(&bob, "bob@example.org", "Bob", 0x2222ULL, now);

    /* 1. SecureJoin v3 1:1 handshake */
    dcp_buf_t qr;
    dcp_buf_init(&qr);
    ASSERT_EQ_INT(dcp_core_create_securejoin_qr(&alice, 0, &qr), DCP_OK);
    ASSERT_EQ_INT(dcp_core_join_qr(&bob, dcp_buf_cstr(&qr), &bus), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    dcp_buf_free(&qr);

    dcp_contact_t *a_bob = dcp_core_find_contact(&alice, "bob@example.org");
    dcp_contact_t *b_alice = dcp_core_find_contact(&bob, "alice@example.org");
    ASSERT_TRUE(a_bob && a_bob->verified);
    ASSERT_TRUE(b_alice && b_alice->verified);

    /* 2. Text, Edit, Reaction, MDN, Pin, Delete */
    uint32_t chat_id = dcp_core_create_chat_single(&alice, "bob@example.org");
    char mid[256] = { 0 };
    ASSERT_EQ_INT(dcp_core_send_text(&alice, chat_id, "Draft text", &bus, mid), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    dcp_msg_t *bm = dcp_core_find_msg_by_mid(&bob, mid);
    ASSERT_TRUE(bm && bm->is_encrypted && bm->wants_mdn);
    ASSERT_EQ_STR(bm->text, "Draft text");

    ASSERT_EQ_INT(dcp_core_send_edit(&alice, mid, "Final text", &bus), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    ASSERT_EQ_STR(bm->text, "Final text");
    ASSERT_TRUE(bm->is_edited);

    ASSERT_EQ_INT(dcp_core_send_reaction(&bob, mid, "\xE2\x9D\xA4\xEF\xB8\x8F", &bus), DCP_OK);
    ASSERT_EQ_INT(dcp_core_mark_seen(&bob, mid, &bus), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    dcp_msg_t *am = dcp_core_find_msg_by_mid(&alice, mid);
    ASSERT_EQ_STR(am->reaction_by_peer, "\xE2\x9D\xA4\xEF\xB8\x8F");
    ASSERT_EQ_U32(am->mdn_count, 1U);

    ASSERT_EQ_INT(dcp_core_send_pin(&alice, mid, true, &bus), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    ASSERT_TRUE(bm->is_pinned);

    ASSERT_EQ_INT(dcp_core_send_delete(&alice, mid, &bus), DCP_OK);
    pump_bus(&bus, &alice, &bob);
    ASSERT_TRUE(bm->is_deleted);

    /* 3. Multi-device sync self-addressed Config */
    ASSERT_EQ_INT(dcp_core_send_sync_config(&alice, "selfstatus", "Busy", &bus), DCP_OK);
    dcp_bus_deliver_to(&bus, &alice);
    ASSERT_EQ_STR(alice.self_status, "Busy");

    dcp_bus_free(&bus);
    dcp_core_free(&alice);
    dcp_core_free(&bob);
}

static void test_e2e_broadcast_join_and_post(void) {
    const int64_t now = 1797670800;
    dcp_bus_t bus;
    dcp_bus_init(&bus);
    dcp_core_t owner, sub;
    dcp_core_init(&owner, "owner@example.org", "Owner", 0x3333ULL, now);
    dcp_core_init(&sub, "sub@example.org", "Subscriber", 0x4444ULL, now);

    uint32_t bc_id = dcp_core_create_broadcast(&owner, "News");
    dcp_buf_t qr;
    dcp_buf_init(&qr);
    ASSERT_EQ_INT(dcp_core_create_securejoin_qr(&owner, bc_id, &qr), DCP_OK);
    ASSERT_EQ_INT(dcp_core_join_qr(&sub, dcp_buf_cstr(&qr), &bus), DCP_OK);
    pump_bus(&bus, &owner, &sub);
    dcp_buf_free(&qr);

    dcp_chat_t *sub_bc = dcp_core_find_chat_by_grpid(&sub, owner.chats[0].grpid);
    ASSERT_TRUE(sub_bc && sub_bc->type == DCP_CHAT_IN_BROADCAST);

    char mid[256] = { 0 };
    ASSERT_EQ_INT(dcp_core_send_text(&owner, bc_id, "Release 2.0!", &bus, mid), DCP_OK);
    pump_bus(&bus, &owner, &sub);
    dcp_msg_t *sm = dcp_core_find_msg_by_mid(&sub, mid);
    ASSERT_TRUE(sm && sm->is_encrypted);
    ASSERT_EQ_STR(sm->text, "Release 2.0!");

    dcp_bus_free(&bus);
    dcp_core_free(&owner);
    dcp_core_free(&sub);
}

void suite_e2e(void) {
    printf("[End-to-End Protocol Flows]\n");
    RUN_TEST(test_e2e_securejoin_msg_edit_react_mdn_pin_delete);
    RUN_TEST(test_e2e_broadcast_join_and_post);
}
