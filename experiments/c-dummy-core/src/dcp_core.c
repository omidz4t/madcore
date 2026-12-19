/**
 * @file dcp_core.c
 * @brief High-level in-memory DCP dummy core integrating DCP-0001..DCP-0030.
 */
#include "dcp_core.h"
#include "dcp_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fix forward-ref typedef warning in dcp_core.h if any */

void dcp_bus_init(dcp_bus_t *bus) {
    memset(bus, 0, sizeof(*bus));
    for (size_t i = 0; i < DCP_CORE_MAX_BUS_MSGS; i++) {
        dcp_buf_init(&bus->queue[i].raw_rfc5322);
    }
}

void dcp_bus_free(dcp_bus_t *bus) {
    if (!bus) return;
    for (size_t i = 0; i < DCP_CORE_MAX_BUS_MSGS; i++) {
        dcp_buf_free(&bus->queue[i].raw_rfc5322);
    }
    bus->count = 0;
}

dcp_status_t dcp_bus_enqueue(dcp_bus_t *bus, const char *from_addr, const char *to_addr, const dcp_buf_t *raw) {
    if (!bus || !to_addr || !raw) return DCP_ERR_INVALID_ARG;
    if (bus->count >= DCP_CORE_MAX_BUS_MSGS) return DCP_ERR_LIMIT;
    dcp_bus_envelope_t *e = &bus->queue[bus->count++];
    dcp_copy_str(e->from_addr, sizeof(e->from_addr), from_addr ? from_addr : "");
    dcp_copy_str(e->to_addr, sizeof(e->to_addr), to_addr);
    dcp_strtolower_inplace(e->to_addr);
    dcp_buf_clear(&e->raw_rfc5322);
    return dcp_buf_append(&e->raw_rfc5322, raw->data, raw->len);
}

size_t dcp_bus_deliver_to(dcp_bus_t *bus, dcp_core_t *core) {
    if (!bus || !core) return 0;
    size_t delivered = 0;
    size_t i = 0;
    while (i < bus->count) {
        if (dcp_strcasecmp(bus->queue[i].to_addr, core->addr) == 0) {
            dcp_buf_t raw_copy;
            dcp_buf_init(&raw_copy);
            dcp_buf_append(&raw_copy, bus->queue[i].raw_rfc5322.data, bus->queue[i].raw_rfc5322.len);
            /* Shift queue down before receiving (receive may enqueue replies) */
            for (size_t j = i; j + 1U < bus->count; j++) {
                dcp_copy_str(bus->queue[j].from_addr, sizeof(bus->queue[j].from_addr), bus->queue[j + 1U].from_addr);
                dcp_copy_str(bus->queue[j].to_addr, sizeof(bus->queue[j].to_addr), bus->queue[j + 1U].to_addr);
                dcp_buf_clear(&bus->queue[j].raw_rfc5322);
                dcp_buf_append(&bus->queue[j].raw_rfc5322, bus->queue[j + 1U].raw_rfc5322.data, bus->queue[j + 1U].raw_rfc5322.len);
            }
            bus->count--;
            dcp_core_receive_imf(core, dcp_buf_cstr(&raw_copy), bus);
            dcp_buf_free(&raw_copy);
            delivered++;
        } else {
            i++;
        }
    }
    return delivered;
}

void dcp_core_init(dcp_core_t *c, const char *addr, const char *display_name, uint64_t seed, int64_t now) {
    memset(c, 0, sizeof(*c));
    dcp_copy_str(c->addr, sizeof(c->addr), addr);
    dcp_strtolower_inplace(c->addr);
    dcp_copy_str(c->display_name, sizeof(c->display_name), display_name ? display_name : "");
    dcp_rng_seed(&c->rng, seed);
    c->now = now;
    c->bcc_self = true;
    c->sync_msgs = true;
    c->mdns_enabled = true;
    c->next_contact_id = 10U;
    c->next_chat_id = 10U;
    c->next_msg_id = 10U;
    dcp_keypair_generate(&c->rng, c->addr, now, &c->self_key);
    dcp_ratelimit_init(&c->smtp_rl, 3.0, 3.0, now);
}

void dcp_core_free(dcp_core_t *c) {
    (void)c; /* all state is self-contained with zero dangling heap ownership */
}

dcp_contact_t *dcp_core_find_contact(dcp_core_t *c, const char *addr) {
    if (!c || !addr) return NULL;
    for (size_t i = 0; i < c->contact_count; i++) {
        if (dcp_strcasecmp(c->contacts[i].addr, addr) == 0) return &c->contacts[i];
    }
    return NULL;
}

dcp_contact_t *dcp_core_upsert_contact(dcp_core_t *c, const char *addr, const char *name, const dcp_keypair_t *pub) {
    dcp_contact_t *ct = dcp_core_find_contact(c, addr);
    if (!ct) {
        if (c->contact_count >= DCP_CORE_MAX_CONTACTS) return NULL;
        ct = &c->contacts[c->contact_count++];
        memset(ct, 0, sizeof(*ct));
        ct->id = c->next_contact_id++;
        dcp_copy_str(ct->addr, sizeof(ct->addr), addr);
        dcp_strtolower_inplace(ct->addr);
    }
    if (name && name[0]) dcp_copy_str(ct->name, sizeof(ct->name), name);
    if (pub && pub->fingerprint[0]) {
        if (ct->pubkey.fingerprint[0] && dcp_strcasecmp(ct->pubkey.fingerprint, pub->fingerprint) == 0) {
            dcp_keypair_merge(&ct->pubkey, pub);
        } else {
            dcp_keypair_public_copy(pub, &ct->pubkey);
        }
    }
    ct->color = dcp_color_for_contact(ct->pubkey.fingerprint, ct->addr, false);
    return ct;
}

static dcp_chat_t *find_chat_by_id(dcp_core_t *c, uint32_t chat_id) {
    for (size_t i = 0; i < c->chat_count; i++) {
        if (c->chats[i].id == chat_id) return &c->chats[i];
    }
    return NULL;
}

dcp_chat_t *dcp_core_find_chat_by_grpid(dcp_core_t *c, const char *grpid) {
    if (!c || !grpid || !grpid[0]) return NULL;
    for (size_t i = 0; i < c->chat_count; i++) {
        if (strcmp(c->chats[i].grpid, grpid) == 0) return &c->chats[i];
    }
    return NULL;
}

dcp_msg_t *dcp_core_find_msg_by_mid(dcp_core_t *c, const char *mid) {
    if (!c || !mid || !mid[0]) return NULL;
    char clean[256];
    dcp_imf_strip_angle_brackets(mid, clean, sizeof(clean));
    for (size_t i = 0; i < c->msg_count; i++) {
        if (strcmp(c->msgs[i].rfc724_mid, clean) == 0) return &c->msgs[i];
    }
    return NULL;
}

static bool is_tombstoned(const dcp_core_t *c, const char *mid) {
    for (size_t i = 0; i < c->tombstone_count; i++) {
        if (strcmp(c->tombstones[i], mid) == 0) return true;
    }
    return false;
}

uint32_t dcp_core_create_chat_single(dcp_core_t *c, const char *peer_addr) {
    for (size_t i = 0; i < c->chat_count; i++) {
        if (c->chats[i].type == DCP_CHAT_SINGLE && dcp_strcasecmp(c->chats[i].name, peer_addr) == 0) {
            return c->chats[i].id;
        }
    }
    if (c->chat_count >= DCP_CORE_MAX_CHATS) return DCP_CHAT_ID_UNDEFINED;
    dcp_chat_t *ch = &c->chats[c->chat_count++];
    memset(ch, 0, sizeof(*ch));
    ch->id = c->next_chat_id++;
    ch->type = DCP_CHAT_SINGLE;
    dcp_copy_str(ch->name, sizeof(ch->name), peer_addr);
    dcp_strtolower_inplace(ch->name);
    dcp_contact_t *peer = dcp_core_find_contact(c, peer_addr);
    ch->color = dcp_color_for_chat("", ch->name, true, peer ? peer->color : 0x808080U);
    return ch->id;
}

uint32_t dcp_core_create_chat_group(dcp_core_t *c, const char *name) {
    if (c->chat_count >= DCP_CORE_MAX_CHATS) return DCP_CHAT_ID_UNDEFINED;
    dcp_chat_t *ch = &c->chats[c->chat_count++];
    memset(ch, 0, sizeof(*ch));
    ch->id = c->next_chat_id++;
    ch->type = DCP_CHAT_GROUP;
    dcp_create_id(&c->rng, ch->grpid);
    dcp_copy_str(ch->name, sizeof(ch->name), name);
    ch->group.name_timestamp = c->now;
    dcp_copy_str(ch->group.grpid, sizeof(ch->group.grpid), ch->grpid);
    dcp_copy_str(ch->group.name, sizeof(ch->group.name), name);
    dcp_group_local_add(&ch->group, c->addr, c->self_key.fingerprint, c->now);
    ch->color = dcp_color_for_chat(ch->grpid, ch->name, false, 0);
    return ch->id;
}

uint32_t dcp_core_create_broadcast(dcp_core_t *c, const char *name) {
    uint32_t id = dcp_core_create_chat_group(c, name);
    dcp_chat_t *ch = find_chat_by_id(c, id);
    if (ch) {
        ch->type = DCP_CHAT_OUT_BROADCAST;
        ch->muted_forever = true;
        dcp_create_broadcast_secret(&c->rng, ch->broadcast_secret);
        dcp_copy_str(ch->owner_fpr, sizeof(ch->owner_fpr), c->self_key.fingerprint);
    }
    return id;
}

dcp_status_t dcp_core_create_securejoin_qr(dcp_core_t *c, uint32_t chat_id, dcp_buf_t *out_qr) {
    char inv[25], auth[25];
    dcp_create_id(&c->rng, inv);
    dcp_create_id(&c->rng, auth);
    const char *grpid = NULL;
    const char *cname = NULL;
    bool is_bc = false;
    if (chat_id != 0) {
        dcp_chat_t *ch = find_chat_by_id(c, chat_id);
        if (!ch) return DCP_ERR_NOT_FOUND;
        grpid = ch->grpid;
        cname = ch->name;
        is_bc = (ch->type == DCP_CHAT_OUT_BROADCAST);
    }
    if (c->token_count + 2U <= DCP_CORE_MAX_TOKENS) {
        dcp_sj_token_t *ti = &c->tokens[c->token_count++];
        ti->ns = DCP_SJ_TOKEN_NS_INVITE;
        dcp_copy_str(ti->token, sizeof(ti->token), inv);
        dcp_copy_str(ti->foreign_key, sizeof(ti->foreign_key), grpid ? grpid : "");
        ti->timestamp = c->now;

        dcp_sj_token_t *ta = &c->tokens[c->token_count++];
        ta->ns = DCP_SJ_TOKEN_NS_AUTH;
        dcp_copy_str(ta->token, sizeof(ta->token), auth);
        dcp_copy_str(ta->foreign_key, sizeof(ta->foreign_key), grpid ? grpid : "");
        ta->timestamp = c->now;
    }
    const char *relays[1] = { c->addr };
    return dcp_qr_format_securejoin_v3(c->self_key.fingerprint, inv, auth, relays, 1U,
                                       c->display_name, grpid, cname, is_bc, out_qr);
}

dcp_status_t dcp_core_join_qr(dcp_core_t *c, const char *qr_str, dcp_bus_t *bus) {
    dcp_qr_result_t qr;
    dcp_status_t st = dcp_qr_parse(qr_str, c->addr, &qr);
    if (st != DCP_OK) return st;
    if (qr.kind != DCP_QR_ASK_VERIFY_CONTACT && qr.kind != DCP_QR_ASK_VERIFY_GROUP &&
        qr.kind != DCP_QR_ASK_JOIN_BROADCAST) {
        return DCP_ERR_INVALID_ARG;
    }
    memset(&c->bobstate, 0, sizeof(c->bobstate));
    c->bobstate.active = true;
    dcp_copy_str(c->bobstate.invite_fpr, sizeof(c->bobstate.invite_fpr), qr.fpr);
    dcp_copy_str(c->bobstate.invite_addr, sizeof(c->bobstate.invite_addr), qr.addr);
    dcp_copy_str(c->bobstate.invitenumber, sizeof(c->bobstate.invitenumber), qr.invitenumber);
    dcp_copy_str(c->bobstate.auth, sizeof(c->bobstate.auth), qr.auth);
    dcp_copy_str(c->bobstate.grpid, sizeof(c->bobstate.grpid), qr.grpid);
    c->bobstate.is_v3 = qr.is_v3;
    dcp_sj_derive_v3_secret(qr.fpr, qr.auth, c->bobstate.shared_secret, sizeof(c->bobstate.shared_secret));

    dcp_contact_t *alice = dcp_core_find_contact(c, qr.addr);
    dcp_buf_t raw;
    dcp_buf_init(&raw);
    if (qr.is_v3 && alice && dcp_sj_can_shortcut(&alice->pubkey, &qr)) {
        c->bobstate.progress = DCP_SJ_PROGRESS_REQUEST_WITH_AUTH;
        st = dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_REQUEST_WITH_AUTH, c->addr, c->display_name,
                                  &c->self_key, qr.addr, &alice->pubkey, qr.invitenumber, qr.auth,
                                  qr.grpid, NULL, NULL, qr.fpr, &raw);
    } else if (qr.is_v3) {
        st = dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_REQUEST_PUBKEY, c->addr, c->display_name,
                                  &c->self_key, qr.addr, NULL, qr.invitenumber, qr.auth,
                                  qr.grpid, NULL, NULL, qr.fpr, &raw);
    } else {
        st = dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_REQUEST, c->addr, c->display_name,
                                  &c->self_key, qr.addr, NULL, qr.invitenumber, qr.auth,
                                  qr.grpid, NULL, NULL, NULL, &raw);
    }
    if (st == DCP_OK) st = dcp_bus_enqueue(bus, c->addr, qr.addr, &raw);
    dcp_buf_free(&raw);
    return st;
}

static size_t collect_known_keys(const dcp_core_t *c, dcp_keypair_t out[DCP_CORE_MAX_CONTACTS + 1U]) {
    size_t n = 0;
    dcp_keypair_public_copy(&c->self_key, &out[n++]);
    for (size_t i = 0; i < c->contact_count && n < DCP_CORE_MAX_CONTACTS + 1U; i++) {
        if (c->contacts[i].pubkey.fingerprint[0]) {
            dcp_keypair_public_copy(&c->contacts[i].pubkey, &out[n++]);
        }
    }
    return n;
}

dcp_status_t dcp_core_send_text(dcp_core_t *c, uint32_t chat_id, const char *text, dcp_bus_t *bus, char out_mid[256]) {
    dcp_chat_t *ch = find_chat_by_id(c, chat_id);
    if (!ch || !text) return DCP_ERR_NOT_FOUND;

    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = &c->rng;
    spec.date_ts = c->now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), c->addr);
    dcp_copy_str(spec.from_name, sizeof(spec.from_name), c->display_name);
    dcp_create_uuid_mid(&c->rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
    if (c->mdns_enabled && ch->type != DCP_CHAT_OUT_BROADCAST) {
        dcp_headers_add(&spec.extra_headers, "Chat-Disposition-Notification-To", c->addr);
    }
    if (ch->ephemeral_timer > 0) {
        char tb[16];
        snprintf(tb, sizeof(tb), "%u", ch->ephemeral_timer);
        dcp_headers_add(&spec.extra_headers, "Ephemeral-Timer", tb);
    }

    dcp_aheader_t self_ah;
    memset(&self_ah, 0, sizeof(self_ah));
    dcp_copy_str(self_ah.addr, sizeof(self_ah.addr), c->addr);
    self_ah.prefer_encrypt = DCP_PREFER_MUTUAL;
    dcp_keypair_public_copy(&c->self_key, &self_ah.key);
    spec.attach_autocrypt = true;
    spec.autocrypt = &self_ah;

    dcp_keypair_t recips[16];
    char target_addrs[16][256];
    size_t target_count = 0;

    if (ch->type == DCP_CHAT_OUT_BROADCAST) {
        char lid[320];
        dcp_broadcast_format_list_id(ch->name, ch->grpid, lid, sizeof(lid));
        dcp_headers_add(&spec.extra_headers, "Chat-List-ID", lid);
        dcp_headers_add(&spec.extra_headers, "Chat-Group-Name", ch->name);
        spec.hide_recipients = true;
        spec.enc_opt.mode = DCP_ENC_SYMMETRIC;
        spec.enc_opt.use_seipd_v2 = true;
        spec.enc_opt.should_sign = true;
        spec.enc_opt.should_compress = true;
        spec.enc_opt.s2k_kind = "salted";
        spec.enc_opt.passphrase = ch->broadcast_secret;
        spec.enc_opt.signer = &c->self_key;
        for (size_t i = 0; i < ch->group.member_count && target_count < 16U; i++) {
            if (dcp_group_member_is_active(&ch->group.members[i]) &&
                dcp_strcasecmp(ch->group.members[i].addr, c->addr) != 0) {
                dcp_copy_str(target_addrs[target_count++], 256U, ch->group.members[i].addr);
            }
        }
    } else if (ch->type == DCP_CHAT_GROUP) {
        dcp_headers_add(&spec.extra_headers, "Chat-Group-ID", ch->grpid);
        dcp_headers_add(&spec.extra_headers, "Chat-Group-Name", ch->name);
        size_t rn = 0;
        dcp_keypair_public_copy(&c->self_key, &recips[rn++]);
        for (size_t i = 0; i < ch->group.member_count && rn < 16U; i++) {
            if (dcp_group_member_is_active(&ch->group.members[i]) &&
                dcp_strcasecmp(ch->group.members[i].addr, c->addr) != 0) {
                dcp_contact_t *mc = dcp_core_find_contact(c, ch->group.members[i].addr);
                if (mc && mc->pubkey.fingerprint[0]) {
                    dcp_keypair_public_copy(&mc->pubkey, &recips[rn++]);
                    dcp_copy_str(target_addrs[target_count++], 256U, mc->addr);
                }
            }
        }
        dcp_copy_str(spec.to_header, sizeof(spec.to_header), target_count > 0 ? target_addrs[0] : c->addr);
        spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
        spec.enc_opt.should_sign = true;
        spec.enc_opt.should_compress = true;
        spec.enc_opt.use_seipd_v2 = true;
        spec.enc_opt.signer = &c->self_key;
        spec.enc_opt.recipients = recips;
        spec.enc_opt.recipient_count = rn;
    } else {
        dcp_contact_t *peer = dcp_core_find_contact(c, ch->name);
        if (!peer || !peer->pubkey.fingerprint[0]) {
            dcp_headers_free(&spec.extra_headers);
            return DCP_ERR_CRYPTO;
        }
        dcp_copy_str(spec.to_header, sizeof(spec.to_header), peer->addr);
        dcp_copy_str(target_addrs[target_count++], 256U, peer->addr);
        dcp_keypair_public_copy(&peer->pubkey, &recips[0]);
        dcp_keypair_public_copy(&c->self_key, &recips[1]);
        spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
        spec.enc_opt.should_sign = true;
        spec.enc_opt.should_compress = true;
        spec.enc_opt.use_seipd_v2 = peer->pubkey.supports_seipd_v2;
        spec.enc_opt.signer = &c->self_key;
        spec.enc_opt.recipients = recips;
        spec.enc_opt.recipient_count = 2U;
    }

    spec.body = (const uint8_t *)text;
    spec.body_len = strlen(text);
    dcp_buf_t raw;
    dcp_buf_init(&raw);
    dcp_status_t st = dcp_imf_render(&spec, &raw);
    dcp_headers_free(&spec.extra_headers);

    if (st == DCP_OK && c->msg_count < DCP_CORE_MAX_MSGS) {
        dcp_msg_t *m = &c->msgs[c->msg_count++];
        memset(m, 0, sizeof(*m));
        m->id = c->next_msg_id++;
        m->chat_id = chat_id;
        dcp_copy_str(m->rfc724_mid, sizeof(m->rfc724_mid), spec.message_id);
        dcp_copy_str(m->from_addr, sizeof(m->from_addr), c->addr);
        m->is_encrypted = true;
        m->timestamp_sent = c->now;
        dcp_copy_str(m->text, sizeof(m->text), text);
        if (ch->ephemeral_timer > 0) m->ephemeral_ts = c->now + (int64_t)ch->ephemeral_timer;
        if (out_mid) dcp_copy_str(out_mid, 256U, spec.message_id);
    }
    for (size_t i = 0; st == DCP_OK && i < target_count; i++) {
        st = dcp_bus_enqueue(bus, c->addr, target_addrs[i], &raw);
    }
    dcp_buf_free(&raw);
    return st;
}

static dcp_status_t send_chat_control(dcp_core_t *c, dcp_msg_t *orig, const char *hdr_name,
                                      const char *hdr_val, const char *in_reply_to,
                                      const char *disp, const char *body, dcp_bus_t *bus) {
    dcp_chat_t *ch = find_chat_by_id(c, orig->chat_id);
    if (!ch) return DCP_ERR_NOT_FOUND;
    dcp_contact_t *peer = dcp_core_find_contact(c, ch->name);
    if (!peer || !peer->pubkey.fingerprint[0]) return DCP_ERR_CRYPTO;

    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = &c->rng;
    spec.date_ts = c->now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), c->addr);
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), peer->addr);
    dcp_create_uuid_mid(&c->rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
    if (hdr_name && hdr_val) dcp_headers_add(&spec.extra_headers, hdr_name, hdr_val);
    if (in_reply_to) {
        char irt[260];
        snprintf(irt, sizeof(irt), "<%s>", in_reply_to);
        dcp_headers_add(&spec.extra_headers, "In-Reply-To", irt);
    }
    if (disp) dcp_headers_add(&spec.extra_headers, "Content-Disposition", disp);

    dcp_keypair_t recips[2];
    dcp_keypair_public_copy(&peer->pubkey, &recips[0]);
    dcp_keypair_public_copy(&c->self_key, &recips[1]);
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = true;
    spec.enc_opt.signer = &c->self_key;
    spec.enc_opt.recipients = recips;
    spec.enc_opt.recipient_count = 2U;
    spec.body = (const uint8_t *)body;
    spec.body_len = strlen(body);

    dcp_buf_t raw;
    dcp_buf_init(&raw);
    dcp_status_t st = dcp_imf_render(&spec, &raw);
    dcp_headers_free(&spec.extra_headers);
    if (st == DCP_OK) st = dcp_bus_enqueue(bus, c->addr, peer->addr, &raw);
    dcp_buf_free(&raw);
    return st;
}

dcp_status_t dcp_core_send_edit(dcp_core_t *c, const char *target_mid, const char *new_text, dcp_bus_t *bus) {
    dcp_msg_t *m = dcp_core_find_msg_by_mid(c, target_mid);
    if (!m || m->is_incoming) return DCP_ERR_NOT_FOUND;
    dcp_buf_t body;
    dcp_buf_init(&body);
    dcp_edit_format_body(m->text, new_text, &body);
    char hdr[260];
    snprintf(hdr, sizeof(hdr), "<%s>", m->rfc724_mid);
    dcp_status_t st = send_chat_control(c, m, "Chat-Edit", hdr, m->rfc724_mid, NULL, dcp_buf_cstr(&body), bus);
    if (st == DCP_OK) {
        dcp_copy_str(m->text, sizeof(m->text), new_text);
        m->is_edited = true;
    }
    dcp_buf_free(&body);
    return st;
}

dcp_status_t dcp_core_send_delete(dcp_core_t *c, const char *target_mid, dcp_bus_t *bus) {
    dcp_msg_t *m = dcp_core_find_msg_by_mid(c, target_mid);
    if (!m || m->is_incoming || !m->is_encrypted) return DCP_ERR_NOT_FOUND;
    const char *mids[1] = { m->rfc724_mid };
    dcp_buf_t hdr;
    dcp_buf_init(&hdr);
    dcp_delete_format_header(mids, 1U, &hdr);
    dcp_status_t st = send_chat_control(c, m, "Chat-Delete", dcp_buf_cstr(&hdr), NULL, NULL, "\xF0\x9F\x9A\xAE", bus);
    if (st == DCP_OK) m->is_deleted = true;
    dcp_buf_free(&hdr);
    return st;
}

dcp_status_t dcp_core_send_reaction(dcp_core_t *c, const char *target_mid, const char *emoji, dcp_bus_t *bus) {
    dcp_msg_t *m = dcp_core_find_msg_by_mid(c, target_mid);
    if (!m) return DCP_ERR_NOT_FOUND;
    return send_chat_control(c, m, NULL, NULL, m->rfc724_mid, "reaction", emoji ? emoji : "", bus);
}

dcp_status_t dcp_core_send_pin(dcp_core_t *c, const char *target_mid, bool pinned, dcp_bus_t *bus) {
    dcp_msg_t *m = dcp_core_find_msg_by_mid(c, target_mid);
    if (!m || !dcp_msg_is_pinnable(false, m->is_info, false, false, false, false)) return DCP_ERR_DENIED;
    const char *tok = pinned ? "message-pinned" : "message-unpinned";
    const char *txt = pinned ? "Pinned a message." : "Unpinned a message.";
    dcp_status_t st = send_chat_control(c, m, "Chat-Content", tok, m->rfc724_mid, NULL, txt, bus);
    if (st == DCP_OK) m->is_pinned = pinned;
    return st;
}

dcp_status_t dcp_core_mark_seen(dcp_core_t *c, const char *target_mid, dcp_bus_t *bus) {
    dcp_msg_t *m = dcp_core_find_msg_by_mid(c, target_mid);
    if (!m || !m->is_incoming) return DCP_ERR_NOT_FOUND;
    m->seen = true;
    if (m->wants_mdn && c->mdns_enabled) {
        dcp_contact_t *peer = dcp_core_find_contact(c, m->from_addr);
        if (!peer) return DCP_ERR_NOT_FOUND;
        const char *mids[1] = { m->rfc724_mid };
        dcp_buf_t raw;
        dcp_buf_init(&raw);
        dcp_status_t st = dcp_mdn_build_report(&c->rng, c->now, c->addr, &c->self_key,
                                               peer->addr, &peer->pubkey, false, mids, 1U, &raw);
        if (st == DCP_OK) {
            m->wants_mdn = false;
            st = dcp_bus_enqueue(bus, c->addr, peer->addr, &raw);
        }
        dcp_buf_free(&raw);
        return st;
    }
    return DCP_OK;
}

dcp_status_t dcp_core_send_sync_config(dcp_core_t *c, const char *key, const char *val, dcp_bus_t *bus) {
    if (!dcp_sync_is_config_allowed(key)) return DCP_ERR_DENIED;
    dcp_buf_t item, batch, raw;
    dcp_buf_init(&item);
    dcp_buf_init(&batch);
    dcp_buf_init(&raw);
    dcp_status_t st = dcp_sync_build_config_item(c->now, key, val, &item);
    if (st == DCP_OK) st = dcp_buf_append_printf(&batch, "{\"items\":[%s]}", dcp_buf_cstr(&item));
    if (st == DCP_OK) st = dcp_sync_build_envelope(&c->rng, c->now, c->addr, &c->self_key, dcp_buf_cstr(&batch), &raw);
    if (st == DCP_OK) st = dcp_bus_enqueue(bus, c->addr, c->addr, &raw);
    dcp_buf_free(&item);
    dcp_buf_free(&batch);
    dcp_buf_free(&raw);
    return st;
}

dcp_status_t dcp_core_receive_imf(dcp_core_t *c, const char *raw_rfc5322, dcp_bus_t *reply_bus) {
    dcp_keypair_t known[DCP_CORE_MAX_CONTACTS + 1U];
    size_t known_count = collect_known_keys(c, known);

    /* Collect symmetric passphrases (bobstate + tokens + broadcast secrets) */
    const char *passes[DCP_CORE_MAX_TOKENS + DCP_CORE_MAX_CHATS + 1U];
    char derived[DCP_CORE_MAX_TOKENS][256];
    size_t pass_count = 0;
    if (c->bobstate.active && c->bobstate.shared_secret[0]) {
        passes[pass_count++] = c->bobstate.shared_secret;
    }
    for (size_t i = 0; i < c->token_count; i++) {
        if (c->tokens[i].ns == DCP_SJ_TOKEN_NS_AUTH) {
            dcp_sj_derive_v3_secret(c->self_key.fingerprint, c->tokens[i].token, derived[i], sizeof(derived[0]));
            passes[pass_count++] = derived[i];
        }
    }
    for (size_t i = 0; i < c->chat_count; i++) {
        if (c->chats[i].broadcast_secret[0]) {
            passes[pass_count++] = c->chats[i].broadcast_secret;
        }
    }

    dcp_parsed_mail_t pm;
    dcp_parsed_mail_init(&pm);
    dcp_status_t st = dcp_imf_parse(raw_rfc5322, c->now, c->self_key.fingerprint,
                                    known, known_count, passes, pass_count, NULL, &pm);
    if (st != DCP_OK) {
        dcp_parsed_mail_free(&pm);
        return st;
    }

    /* Learn Autocrypt key if present (or self-v3 key on vc-pubkey) */
    dcp_contact_t *sender = NULL;
    if (pm.from_addr[0] && dcp_strcasecmp(pm.from_addr, c->addr) != 0) {
        sender = dcp_core_upsert_contact(c, pm.from_addr, NULL, pm.has_autocrypt ? &pm.autocrypt.key : NULL);
        if (sender && pm.has_autocrypt && pm.valid_sig_count == 0) {
            /* Re-parse now that we learned sender's Autocrypt key on vc-pubkey / first message */
            dcp_parsed_mail_free(&pm);
            dcp_parsed_mail_init(&pm);
            known_count = collect_known_keys(c, known);
            dcp_imf_parse(raw_rfc5322, c->now, c->self_key.fingerprint,
                          known, known_count, passes, pass_count, NULL, &pm);
        }
    }

    /* DCP-0030: update last_seen for non-special, eligible messages */
    bool is_sj = (dcp_sj_detect_step(&pm.headers) != DCP_SJ_STEP_NONE);
    if (sender && (pm.was_encrypted || is_sj) && pm.timestamp_sent > sender->last_seen) {
        sender->last_seen = pm.timestamp_sent;
    }

    /* DCP-0006 SecureJoin state machine */
    dcp_sj_step_t step = dcp_sj_detect_step(&pm.headers);
    if (step != DCP_SJ_STEP_NONE && reply_bus && sender) {
        dcp_buf_t reply;
        dcp_buf_init(&reply);
        if (step == DCP_SJ_STEP_REQUEST_PUBKEY) {
            const char *auth = dcp_headers_get(&pm.headers, "secure-join-auth");
            if (auth) {
                dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_PUBKEY, c->addr, c->display_name,
                                     &c->self_key, sender->addr, NULL, NULL, auth, NULL, NULL, NULL,
                                     c->self_key.fingerprint, &reply);
                dcp_bus_enqueue(reply_bus, c->addr, sender->addr, &reply);
            }
        } else if (step == DCP_SJ_STEP_PUBKEY && c->bobstate.active) {
            if (pm.has_autocrypt && dcp_strcasecmp(pm.autocrypt.key.fingerprint, c->bobstate.invite_fpr) == 0) {
                c->bobstate.progress = DCP_SJ_PROGRESS_REQUEST_WITH_AUTH;
                dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_REQUEST_WITH_AUTH, c->addr, c->display_name,
                                     &c->self_key, sender->addr, &sender->pubkey, c->bobstate.invitenumber,
                                     c->bobstate.auth, c->bobstate.grpid, NULL, NULL, c->bobstate.invite_fpr, &reply);
                dcp_bus_enqueue(reply_bus, c->addr, sender->addr, &reply);
            }
        } else if (step == DCP_SJ_STEP_REQUEST_WITH_AUTH) {
            /* Anti-surreptitious-forwarding check: self_fp MUST appear in gossiped_keys */
            bool gossip_ok = false;
            for (size_t g = 0; g < pm.gossiped_count; g++) {
                if (dcp_strcasecmp(pm.gossiped_keys[g].key.fingerprint, c->self_key.fingerprint) == 0) {
                    gossip_ok = true;
                    break;
                }
            }
            const char *auth = dcp_headers_get(&pm.headers, "secure-join-auth");
            const char *bfpr = dcp_headers_get(&pm.headers, "secure-join-fingerprint");
            if (gossip_ok && auth && bfpr && dcp_strcasecmp(bfpr, sender->pubkey.fingerprint) == 0) {
                const char *grpid = "";
                for (size_t t = 0; t < c->token_count; t++) {
                    if (c->tokens[t].ns == DCP_SJ_TOKEN_NS_AUTH && strcmp(c->tokens[t].token, auth) == 0) {
                        grpid = c->tokens[t].foreign_key;
                        break;
                    }
                }
                sender->verified = true;
                if (grpid[0]) {
                    dcp_chat_t *ch = dcp_core_find_chat_by_grpid(c, grpid);
                    if (ch) {
                        dcp_group_local_add(&ch->group, sender->addr, sender->pubkey.fingerprint, c->now);
                        dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_MEMBER_ADDED, c->addr, c->display_name,
                                             &c->self_key, sender->addr, &sender->pubkey, NULL, NULL,
                                             ch->grpid, ch->name,
                                             ch->type == DCP_CHAT_OUT_BROADCAST ? ch->broadcast_secret : NULL,
                                             NULL, &reply);
                        dcp_bus_enqueue(reply_bus, c->addr, sender->addr, &reply);
                    }
                } else {
                    dcp_core_create_chat_single(c, sender->addr);
                    dcp_sj_build_message(&c->rng, c->now, DCP_SJ_STEP_CONTACT_CONFIRM, c->addr, c->display_name,
                                         &c->self_key, sender->addr, &sender->pubkey, NULL, NULL,
                                         NULL, NULL, NULL, NULL, &reply);
                    dcp_bus_enqueue(reply_bus, c->addr, sender->addr, &reply);
                }
            }
        } else if (step == DCP_SJ_STEP_CONTACT_CONFIRM || step == DCP_SJ_STEP_MEMBER_ADDED) {
            sender->verified = true;
            c->bobstate.progress = DCP_SJ_PROGRESS_SUCCEEDED;
            c->bobstate.active = false;
            const char *grpid = dcp_headers_get(&pm.headers, "chat-group-id");
            const char *gname = dcp_headers_get(&pm.headers, "chat-group-name");
            const char *bc_sec = dcp_headers_get(&pm.headers, "chat-broadcast-secret");
            if (step == DCP_SJ_STEP_CONTACT_CONFIRM) {
                dcp_core_create_chat_single(c, sender->addr);
            } else if (grpid && gname && c->chat_count < DCP_CORE_MAX_CHATS) {
                dcp_chat_t *ch = &c->chats[c->chat_count++];
                memset(ch, 0, sizeof(*ch));
                ch->id = c->next_chat_id++;
                ch->type = (bc_sec && dcp_validate_broadcast_secret(bc_sec)) ? DCP_CHAT_IN_BROADCAST : DCP_CHAT_GROUP;
                dcp_copy_str(ch->grpid, sizeof(ch->grpid), grpid);
                dcp_copy_str(ch->name, sizeof(ch->name), gname);
                if (bc_sec) dcp_copy_str(ch->broadcast_secret, sizeof(ch->broadcast_secret), bc_sec);
                dcp_copy_str(ch->owner_fpr, sizeof(ch->owner_fpr), sender->pubkey.fingerprint);
                dcp_group_local_add(&ch->group, sender->addr, sender->pubkey.fingerprint, c->now);
                dcp_group_local_add(&ch->group, c->addr, c->self_key.fingerprint, c->now);
            }
        }
        dcp_buf_free(&reply);
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0022: multi-device sync */
    if (dcp_strcasestr(pm.content_type, "multi-device-sync") && pm.was_encrypted &&
        dcp_strcasecmp(pm.from_addr, c->addr) == 0 && c->sync_msgs) {
        for (size_t i = 0; i < pm.part_count; i++) {
            if (strcmp(pm.parts[i].filename, "multi-device-sync.json") == 0) {
                dcp_json_val_t *root = NULL;
                if (dcp_json_parse(dcp_buf_cstr(&pm.parts[i].data), &root) == DCP_OK) {
                    const dcp_json_val_t *arr = dcp_json_get(root, "items");
                    if (arr && arr->type == DCP_JSON_ARRAY) {
                        for (size_t k = 0; k < arr->u.arr.len; k++) {
                            const dcp_json_val_t *cfg = dcp_json_get(dcp_json_get(arr->u.arr.items[k], "data"), "Config");
                            if (cfg) {
                                const char *key = dcp_json_get_str(cfg, "key");
                                const char *val = dcp_json_get_str(cfg, "val");
                                if (key && val && dcp_sync_is_config_allowed(key)) {
                                    if (strcmp(key, "displayname") == 0) dcp_copy_str(c->display_name, sizeof(c->display_name), val);
                                    else if (strcmp(key, "selfstatus") == 0) dcp_copy_str(c->self_status, sizeof(c->self_status), val);
                                }
                            }
                        }
                    }
                    dcp_json_free(root);
                }
            }
        }
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0017: MDN report */
    if (pm.mdn_report_body.len > 0 && pm.was_encrypted) {
        char mids[8][256];
        size_t n = dcp_mdn_parse_report(dcp_buf_cstr(&pm.mdn_report_body),
                                        dcp_headers_get(&pm.headers, "in-reply-to"), mids, 8U);
        for (size_t i = 0; i < n; i++) {
            dcp_msg_t *tm = dcp_core_find_msg_by_mid(c, mids[i]);
            if (tm) tm->mdn_count++;
        }
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0015: Chat-Edit */
    const char *edit_hdr = dcp_headers_get(&pm.headers, "chat-edit");
    if (edit_hdr && pm.was_encrypted) {
        dcp_msg_t *orig = dcp_core_find_msg_by_mid(c, edit_hdr);
        if (orig && dcp_strcasecmp(orig->from_addr, pm.from_addr) == 0) {
            dcp_buf_t stripped;
            dcp_buf_init(&stripped);
            dcp_edit_strip_prefix(dcp_buf_cstr(&pm.text_body), &stripped);
            dcp_copy_str(orig->text, sizeof(orig->text), dcp_buf_cstr(&stripped));
            orig->is_edited = true;
            dcp_buf_free(&stripped);
        }
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0015: Chat-Delete */
    const char *del_hdr = dcp_headers_get(&pm.headers, "chat-delete");
    if (del_hdr && pm.was_encrypted) {
        char mids[8][256];
        size_t n = dcp_delete_parse_header(del_hdr, mids, 8U);
        for (size_t i = 0; i < n; i++) {
            dcp_msg_t *orig = dcp_core_find_msg_by_mid(c, mids[i]);
            if (orig && dcp_strcasecmp(orig->from_addr, pm.from_addr) == 0) {
                orig->is_deleted = true;
            } else if (!orig && c->tombstone_count < 16U) {
                dcp_copy_str(c->tombstones[c->tombstone_count++], 256U, mids[i]);
            }
        }
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0016: reaction */
    const char *cd = dcp_headers_get(&pm.headers, "content-disposition");
    if (cd && dcp_strcasestr(cd, "reaction") && pm.was_encrypted) {
        const char *irt = dcp_headers_get(&pm.headers, "in-reply-to");
        dcp_msg_t *orig = irt ? dcp_core_find_msg_by_mid(c, irt) : NULL;
        if (orig) {
            dcp_reaction_parse(dcp_buf_cstr(&pm.text_body), orig->reaction_by_peer);
        }
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* DCP-0021: pinned/unpinned */
    const char *cc = dcp_headers_get(&pm.headers, "chat-content");
    if (cc && (dcp_strcasecmp(cc, "message-pinned") == 0 || dcp_strcasecmp(cc, "message-unpinned") == 0) && pm.was_encrypted) {
        const char *irt = dcp_headers_get(&pm.headers, "in-reply-to");
        dcp_msg_t *orig = irt ? dcp_core_find_msg_by_mid(c, irt) : NULL;
        if (orig) orig->is_pinned = (dcp_strcasecmp(cc, "message-pinned") == 0);
        dcp_parsed_mail_free(&pm);
        return DCP_OK;
    }

    /* Regular message */
    if (pm.assignment != DCP_ASSIGN_TRASH && !is_tombstoned(c, pm.message_id) && c->msg_count < DCP_CORE_MAX_MSGS) {
        uint32_t chat_id = DCP_CHAT_ID_UNDEFINED;
        if (pm.assignment == DCP_ASSIGN_GROUP || pm.assignment == DCP_ASSIGN_MAILINGLIST) {
            dcp_chat_t *ch = dcp_core_find_chat_by_grpid(c, pm.assigned_grpid);
            if (ch) chat_id = ch->id;
        }
        if (chat_id == DCP_CHAT_ID_UNDEFINED) {
            chat_id = dcp_core_create_chat_single(c, pm.from_addr);
        }
        dcp_msg_t *m = &c->msgs[c->msg_count++];
        memset(m, 0, sizeof(*m));
        m->id = c->next_msg_id++;
        m->chat_id = chat_id;
        dcp_copy_str(m->rfc724_mid, sizeof(m->rfc724_mid), pm.message_id);
        dcp_copy_str(m->from_addr, sizeof(m->from_addr), pm.from_addr);
        m->is_incoming = true;
        m->is_encrypted = pm.was_encrypted;
        m->wants_mdn = pm.wants_mdn;
        m->timestamp_sent = pm.timestamp_sent;
        dcp_copy_str(m->text, sizeof(m->text), dcp_buf_cstr(&pm.text_body));
    }

    dcp_parsed_mail_free(&pm);
    return DCP_OK;
}
