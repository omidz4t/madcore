/**
 * @file main_cli.c
 * @brief Standalone ISO C11 demo CLI showcasing DCP-0001..DCP-0030 flows.
 */
#include "dcp_core.h"

#include <stdio.h>
#include <string.h>

int main(void) {
    const int64_t now = 1797670800; /* 2026-12-19T09:00:00Z */
    printf("=== madcore C11 Dummy Core (%s) ===\n", DCP_VERSION_STR);
    printf("HeaderDef registry entries: %zu (DCP-0002)\n", dcp_header_registry_count());

    char hex[8];
    dcp_color_to_hex(dcp_color_str_to_color("Romeo"), hex);
    printf("DCP-0029 OKLCh color(\"Romeo\") = %s\n", hex);

    dcp_bus_t bus;
    dcp_bus_init(&bus);
    dcp_core_t alice, bob;
    dcp_core_init(&alice, "alice@example.org", "Alice", 0xA11CEULL, now);
    dcp_core_init(&bob, "bob@example.org", "Bob", 0xB0B0ULL, now);

    /* DCP-0006 SecureJoin v3 contact verification */
    dcp_buf_t qr;
    dcp_buf_init(&qr);
    dcp_core_create_securejoin_qr(&alice, 0, &qr);
    printf("DCP-0006 v3 QR: %.72s...\n", dcp_buf_cstr(&qr));

    dcp_core_join_qr(&bob, dcp_buf_cstr(&qr), &bus);
    for (int round = 0; round < 5 && bus.count > 0; round++) {
        dcp_bus_deliver_to(&bus, &alice);
        dcp_bus_deliver_to(&bus, &bob);
    }
    dcp_buf_free(&qr);

    dcp_contact_t *b_alice = dcp_core_find_contact(&bob, "alice@example.org");
    dcp_contact_t *a_bob = dcp_core_find_contact(&alice, "bob@example.org");
    printf("SecureJoin verified: alice->bob=%d bob->alice=%d (DCP-0030 freshness=%s)\n",
           a_bob && a_bob->verified ? 1 : 0,
           b_alice && b_alice->verified ? 1 : 0,
           dcp_freshness_str(dcp_contact_freshness(
               a_bob ? a_bob->id : 0, true, false,
               a_bob ? a_bob->last_seen : 0, now)));

    /* DCP-0009/0015/0016/0017/0021 messaging flow */
    uint32_t a_chat = dcp_core_create_chat_single(&alice, "bob@example.org");
    char mid[256] = { 0 };
    dcp_core_send_text(&alice, a_chat, "Hello wordl!", &bus, mid);
    dcp_bus_deliver_to(&bus, &bob);

    dcp_core_send_edit(&alice, mid, "Hello world!", &bus);
    dcp_bus_deliver_to(&bus, &bob);

    dcp_core_send_reaction(&bob, mid, "\xF0\x9F\x91\x8D", &bus);
    dcp_core_mark_seen(&bob, mid, &bus);
    dcp_bus_deliver_to(&bus, &alice);

    dcp_core_send_pin(&alice, mid, true, &bus);
    dcp_bus_deliver_to(&bus, &bob);

    dcp_msg_t *b_msg = dcp_core_find_msg_by_mid(&bob, mid);
    dcp_msg_t *a_msg = dcp_core_find_msg_by_mid(&alice, mid);
    printf("Bob msg: \"%s\" edited=%d pinned=%d\n",
           b_msg ? b_msg->text : "", b_msg && b_msg->is_edited ? 1 : 0, b_msg && b_msg->is_pinned ? 1 : 0);
    printf("Alice msg: reaction=\"%s\" mdn_count=%u\n",
           a_msg ? a_msg->reaction_by_peer : "", a_msg ? a_msg->mdn_count : 0U);

    dcp_bus_free(&bus);
    dcp_core_free(&alice);
    dcp_core_free(&bob);
    printf("All demo protocol flows completed cleanly.\n");
    return 0;
}
