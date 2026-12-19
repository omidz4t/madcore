/**
 * @file dcp_jsonrpc.c
 * @brief Real JSON-RPC 2.0 handler with live SecureJoin v3 & E2EE messaging.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_jsonrpc.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"
#include "dcp_json.h"
#include "dcp_net.h"
#include "dcp_qr.h"
#include "dcp_securejoin.h"
#include "dcp_transport.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void dcp_rpc_init(dcp_rpc_state_t *st) {
    memset(st, 0, sizeof(*st));
    st->next_msg_id = 10U;
    dcp_rng_seed(&st->rng, (uint64_t)time(NULL) ^ 0xD17AC4A7ULL);
}

void dcp_rpc_free(dcp_rpc_state_t *st) {
    if (st && st->has_key) {
        dcp_pgp_keypair_free(&st->self_key);
        st->has_key = false;
    }
}

static dcp_status_t rpc_ok(dcp_buf_t *out, int64_t id, const char *result_json) {
    dcp_buf_clear(out);
    return dcp_buf_append_printf(out, "{\"jsonrpc\":\"2.0\",\"id\":%" PRId64 ",\"result\":%s}", id, result_json);
}

static dcp_status_t rpc_err(dcp_buf_t *out, int64_t id, int code, const char *msg) {
    dcp_buf_clear(out);
    dcp_buf_append_printf(out, "{\"jsonrpc\":\"2.0\",\"id\":%" PRId64 ",\"error\":{\"code\":%d,\"message\":", id, code);
    dcp_json_write_str(out, msg);
    return dcp_buf_append_str(out, "}}");
}

static dcp_status_t build_real_ac_header(const dcp_rpc_state_t *st, dcp_buf_t *out) {
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    dcp_b64_encode(st->self_key.tpk_bin.data, st->self_key.tpk_bin.len, false, true, &b64);
    dcp_buf_clear(out);
    dcp_status_t rc = dcp_buf_append_printf(out, "addr=%s; prefer-encrypt=mutual; keydata=%s",
                                            st->addr, dcp_buf_cstr(&b64));
    dcp_buf_free(&b64);
    return rc;
}

static dcp_status_t wrap_pgp_mime(const char *from_addr, const char *mid, int64_t now,
                                  const char *armored, dcp_buf_t *out) {
    char date_s[64];
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
    char bnd[48];
    snprintf(bnd, sizeof(bnd), "dcp-real-%08x", (unsigned int)(now & 0xffffffff));
    dcp_buf_clear(out);
    return dcp_buf_append_printf(
        out,
        "From: %s\r\n"
        "To: \"hidden-recipients\": ;\r\n"
        "Date: %s\r\n"
        "Message-ID: <%s>\r\n"
        "Subject: [...]\r\n"
        "MIME-Version: 1.0\r\n"
        "Content-Type: multipart/encrypted; protocol=\"application/pgp-encrypted\"; boundary=\"%s\"\r\n\r\n"
        "--%s\r\n"
        "Content-Type: application/pgp-encrypted\r\n\r\n"
        "Version: 1\r\n"
        "--%s\r\n"
        "Content-Type: application/octet-stream\r\n\r\n"
        "%s"
        "--%s--\r\n",
        from_addr, date_s, mid, bnd, bnd, bnd, armored, bnd);
}

static void extract_header_value(const char *headers, const char *name, char *out, size_t out_cap) {
    out[0] = '\0';
    size_t nlen = strlen(name);
    const char *p = headers;
    while (*p) {
        if (dcp_strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            p += nlen + 1U;
            while (*p == ' ' || *p == '\t') p++;
            dcp_buf_t val;
            dcp_buf_init(&val);
            while (*p) {
                const char *eol = strchr(p, '\n');
                size_t ll = eol ? (size_t)(eol - p) : strlen(p);
                while (ll > 0 && p[ll - 1U] == '\r') ll--;
                dcp_buf_append(&val, p, ll);
                if (!eol) break;
                p = eol + 1;
                if (*p == ' ' || *p == '\t') {
                    dcp_buf_append_char(&val, ' ');
                    while (*p == ' ' || *p == '\t') p++;
                } else break;
            }
            dcp_copy_str(out, out_cap, dcp_buf_cstr(&val));
            dcp_buf_free(&val);
            return;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
}

static bool extract_ac_keydata(const char *ac_hdr, dcp_buf_t *out_b64) {
    const char *kd = dcp_strcasestr(ac_hdr, "keydata=");
    if (!kd) return false;
    kd += 8;
    dcp_buf_clear(out_b64);
    for (const char *p = kd; *p && *p != ';'; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            dcp_buf_append_char(out_b64, *p);
        }
    }
    return out_b64->len > 0;
}

static dcp_status_t send_sj_v3_req_pubkey(dcp_rpc_state_t *st, const dcp_qr_result_t *qr,
                                          const char *secret, char *err, size_t err_cap) {
    int64_t now = (int64_t)time(NULL);
    char mid[128], date_s[64];
    dcp_create_uuid_mid(&st->rng, mid, sizeof(mid));
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));

    dcp_buf_t inner, armored, raw;
    dcp_buf_init(&inner);
    dcp_buf_init(&armored);
    dcp_buf_init(&raw);
    dcp_buf_append_printf(&inner,
        "From: %s\r\n"
        "HP-Outer: From: %s\r\n"
        "HP-Outer: Date: %s\r\n"
        "Message-ID: <%s>\r\n"
        "HP-Outer: Message-ID: <%s>\r\n"
        "HP-Outer: Subject: [...]\r\n"
        "Subject: Secure-Join\r\n"
        "HP-Outer: To: \"hidden-recipients\": ;\r\n"
        "To: \"hidden-recipients\": ;\r\n"
        "Date: %s\r\n"
        "Auto-Submitted: auto-generated\r\n"
        "Secure-Join: vc-request-pubkey\r\n"
        "Secure-Join-Auth: %s\r\n"
        "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
        "Secure-Join\r\n",
        st->addr, st->addr, date_s, mid, mid, date_s, qr->auth);

    dcp_status_t rc = dcp_openpgp_symm_encrypt(inner.data, inner.len, secret, NULL, false, &armored);
    if (rc == DCP_OK) rc = wrap_pgp_mime(st->addr, mid, now, dcp_buf_cstr(&armored), &raw);
    if (rc == DCP_OK) {
        fprintf(stderr, "[rpc] sending vc-request-pubkey via %s:465 -> %s\n", st->relay_host, qr->addr);
        rc = dcp_net_smtp_send(st->relay_host, 465U, st->user, st->password,
                               st->addr, qr->addr, dcp_buf_cstr(&raw), raw.len, err, err_cap);
    }
    dcp_buf_free(&inner);
    dcp_buf_free(&armored);
    dcp_buf_free(&raw);
    return rc;
}

static dcp_status_t send_sj_v3_req_with_auth(dcp_rpc_state_t *st, const dcp_qr_result_t *qr,
                                             const dcp_pgp_pubkey_t *alice_pub,
                                             const char *alice_ac_b64,
                                             char *err, size_t err_cap) {
    int64_t now = (int64_t)time(NULL);
    char mid[128], date_s[64];
    dcp_create_uuid_mid(&st->rng, mid, sizeof(mid));
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));

    dcp_buf_t self_ac, inner, armored, raw;
    dcp_buf_init(&self_ac);
    dcp_buf_init(&inner);
    dcp_buf_init(&armored);
    dcp_buf_init(&raw);
    build_real_ac_header(st, &self_ac);

    const char *name = st->display_name[0] ? st->display_name : st->addr;
    dcp_buf_append_printf(&inner,
        "From: %s <%s>\r\n"
        "HP-Outer: From: %s\r\n"
        "HP-Outer: Date: %s\r\n"
        "Message-ID: <%s>\r\n"
        "HP-Outer: Message-ID: <%s>\r\n"
        "Autocrypt: %s\r\n"
        "Autocrypt-Gossip: addr=%s; keydata=%s\r\n"
        "HP-Outer: Subject: [...]\r\n"
        "Subject: Secure-Join\r\n"
        "HP-Outer: To: \"hidden-recipients\": ;\r\n"
        "To: %s\r\n"
        "Date: %s\r\n"
        "Chat-Version: 1.0\r\n"
        "Secure-Join: vc-request-with-auth\r\n"
        "Secure-Join-Auth: %s\r\n"
        "Secure-Join-Fingerprint: %s\r\n"
        "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
        "Secure-Join: vc-request-with-auth\r\n",
        name, st->addr, st->addr, date_s, mid, mid,
        dcp_buf_cstr(&self_ac),
        qr->addr, alice_ac_b64,
        qr->addr, date_s, qr->auth, st->self_key.pub.fpr_hex);

    dcp_pgp_pubkey_t recips[2] = { *alice_pub, st->self_key.pub };
    dcp_status_t rc = dcp_openpgp_asym_encrypt(inner.data, inner.len, recips, 2U, &st->self_key, false, &armored);
    if (rc == DCP_OK) rc = wrap_pgp_mime(st->addr, mid, now, dcp_buf_cstr(&armored), &raw);
    if (rc == DCP_OK) {
        fprintf(stderr, "[rpc] sending vc-request-with-auth -> %s (seipd_v2=%d)\n",
                qr->addr, (alice_pub->supports_seipd_v2 && st->self_key.pub.supports_seipd_v2) ? 1 : 0);
        rc = dcp_net_smtp_send(st->relay_host, 465U, st->user, st->password,
                               st->addr, qr->addr, dcp_buf_cstr(&raw), raw.len, err, err_cap);
    }
    dcp_buf_free(&self_ac);
    dcp_buf_free(&inner);
    dcp_buf_free(&armored);
    dcp_buf_free(&raw);
    return rc;
}

static dcp_status_t send_encrypted_text(dcp_rpc_state_t *st, const dcp_rpc_contact_t *peer,
                                        const char *text, char out_mid[128],
                                        char *err, size_t err_cap) {
    int64_t now = (int64_t)time(NULL);
    char date_s[64];
    dcp_create_uuid_mid(&st->rng, out_mid, 128U);
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));

    dcp_buf_t self_ac, inner, armored, raw;
    dcp_buf_init(&self_ac);
    dcp_buf_init(&inner);
    dcp_buf_init(&armored);
    dcp_buf_init(&raw);
    build_real_ac_header(st, &self_ac);

    const char *name = st->display_name[0] ? st->display_name : st->addr;
    dcp_buf_append_printf(&inner,
        "From: %s <%s>\r\n"
        "HP-Outer: From: %s\r\n"
        "HP-Outer: Date: %s\r\n"
        "Message-ID: <%s>\r\n"
        "HP-Outer: Message-ID: <%s>\r\n"
        "Autocrypt: %s\r\n"
        "HP-Outer: Subject: [...]\r\n"
        "Subject: Message from %s\r\n"
        "HP-Outer: To: \"hidden-recipients\": ;\r\n"
        "To: %s\r\n"
        "Date: %s\r\n"
        "Chat-Version: 1.0\r\n"
        "Chat-Disposition-Notification-To: %s\r\n"
        "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
        "%s\r\n",
        name, st->addr, st->addr, date_s, out_mid, out_mid,
        dcp_buf_cstr(&self_ac), name, peer->addr, date_s, st->addr, text);

    dcp_pgp_pubkey_t recips[2] = { peer->pubkey, st->self_key.pub };
    dcp_status_t rc = dcp_openpgp_asym_encrypt(inner.data, inner.len, recips, 2U, &st->self_key, true, &armored);
    if (rc == DCP_OK) rc = wrap_pgp_mime(st->addr, out_mid, now, dcp_buf_cstr(&armored), &raw);
    if (rc == DCP_OK) {
        fprintf(stderr, "[rpc] sending encrypted chat message -> %s\n", peer->addr);
        rc = dcp_net_smtp_send(st->relay_host, 465U, st->user, st->password,
                               st->addr, peer->addr, dcp_buf_cstr(&raw), raw.len, err, err_cap);
    }
    dcp_buf_free(&self_ac);
    dcp_buf_free(&inner);
    dcp_buf_free(&armored);
    dcp_buf_free(&raw);
    return rc;
}

static bool poll_for_sj_step(dcp_rpc_state_t *st, const char *want_step, const char *secret,
                             dcp_pgp_pubkey_t *out_peer_pub, dcp_buf_t *out_peer_ac_b64,
                             int max_polls) {
    const char *passes[1] = { secret };
    for (int p = 0; p < max_polls; p++) {
        sleep(2);
        dcp_imap_msg_t msgs[16];
        size_t cnt = 0;
        char err[256] = { 0 };
        if (dcp_net_imap_fetch_since(st->relay_host, 993U, st->user, st->password,
                                     st->last_uid, msgs, 16U, &cnt, err, sizeof(err)) != DCP_OK) {
            fprintf(stderr, "[rpc] IMAP poll %d failed: %s\n", p + 1, err);
            continue;
        }
        fprintf(stderr, "[rpc] IMAP poll %d: %zu new message(s)\n", p + 1, cnt);
        bool found = false;
        for (size_t i = 0; i < cnt; i++) {
            if (msgs[i].uid > st->last_uid) st->last_uid = msgs[i].uid;
            const char *armor = strstr(dcp_buf_cstr(&msgs[i].raw_rfc5322), "-----BEGIN PGP MESSAGE-----");
            if (!armor) continue;
            dcp_pgp_dec_info_t dec;
            dcp_pgp_dec_info_init(&dec);
            if (dcp_openpgp_decrypt(armor, &st->self_key, secret ? passes : NULL, secret ? 1U : 0U,
                                    NULL, 0U, &dec) == DCP_OK) {
                char sj[64];
                extract_header_value(dcp_buf_cstr(&dec.plaintext), "Secure-Join", sj, sizeof(sj));
                fprintf(stderr, "[rpc] decrypted msg uid=%u Secure-Join=%s\n", msgs[i].uid, sj[0] ? sj : "(none)");
                if (dcp_strcasecmp(sj, want_step) == 0) {
                    if (out_peer_pub && out_peer_ac_b64) {
                        char ac[8192];
                        extract_header_value(dcp_buf_cstr(&dec.plaintext), "Autocrypt", ac, sizeof(ac));
                        if (extract_ac_keydata(ac, out_peer_ac_b64) &&
                            dcp_openpgp_parse_autocrypt_key(dcp_buf_cstr(out_peer_ac_b64), out_peer_pub) == DCP_OK) {
                            found = true;
                        }
                    } else {
                        found = true;
                    }
                }
            } else {
                fprintf(stderr, "[rpc] failed to decrypt msg uid=%u\n", msgs[i].uid);
            }
            dcp_pgp_dec_info_free(&dec);
        }
        for (size_t i = 0; i < cnt; i++) dcp_imap_msg_free(&msgs[i]);
        if (found) return true;
    }
    return false;
}

dcp_status_t dcp_rpc_handle_line(dcp_rpc_state_t *st, const char *json_line, dcp_buf_t *out_response) {
    dcp_json_val_t *req = NULL;
    if (dcp_json_parse(json_line, &req) != DCP_OK) {
        return rpc_err(out_response, 0, -32700, "Parse error");
    }
    int64_t id = 0;
    dcp_json_get_i64(req, "id", &id);
    const char *method = dcp_json_get_str(req, "method");
    const dcp_json_val_t *params = dcp_json_get(req, "params");
    if (!method) {
        dcp_json_free(req);
        return rpc_err(out_response, id, -32600, "Invalid Request");
    }

    dcp_status_t rc = DCP_OK;
    if (strcmp(method, "add_account") == 0) {
        st->account_added = true;
        rc = rpc_ok(out_response, id, "1");
    } else if (strcmp(method, "set_config") == 0) {
        const char *k = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 3U &&
                         params->u.arr.items[1]->type == DCP_JSON_STRING) ? params->u.arr.items[1]->u.str : NULL;
        const char *v = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 3U &&
                         params->u.arr.items[2]->type == DCP_JSON_STRING) ? params->u.arr.items[2]->u.str : "";
        if (k && strcmp(k, "displayname") == 0) dcp_copy_str(st->display_name, sizeof(st->display_name), v);
        rc = rpc_ok(out_response, id, "null");
    } else if (strcmp(method, "get_config") == 0) {
        const char *k = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 2U &&
                         params->u.arr.items[1]->type == DCP_JSON_STRING) ? params->u.arr.items[1]->u.str : "";
        const char *v = (strcmp(k, "addr") == 0) ? st->addr :
                        (strcmp(k, "displayname") == 0) ? st->display_name : "";
        dcp_buf_t s;
        dcp_buf_init(&s);
        dcp_json_write_str(&s, v);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&s));
        dcp_buf_free(&s);
    } else if (strcmp(method, "add_transport_from_qr") == 0) {
        const char *qr_s = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 2U &&
                            params->u.arr.items[1]->type == DCP_JSON_STRING) ? params->u.arr.items[1]->u.str : "";
        dcp_qr_result_t qr;
        if (dcp_qr_parse(qr_s, NULL, &qr) != DCP_OK || qr.kind != DCP_QR_ACCOUNT) {
            rc = rpc_err(out_response, id, -32001, "Expected dcaccount: QR");
        } else {
            const char *host = qr.url;
            if (strncmp(host, "https://", 8U) == 0) host += 8;
            char clean_host[128];
            dcp_copy_str(clean_host, sizeof(clean_host), host);
            char *sl = strchr(clean_host, '/');
            if (sl) *sl = '\0';

            char user[10], pass[24], full_addr[256];
            dcp_dcaccount_gen_creds(&st->rng, false, user, pass);
            snprintf(full_addr, sizeof(full_addr), "%s@%s", user, clean_host);
            fprintf(stderr, "[rpc] JIT onboarding %s ...\n", full_addr);
            if (dcp_net_imap_check_login(clean_host, 993U, full_addr, pass) != DCP_OK) {
                rc = rpc_err(out_response, id, -32002, "IMAPS JIT login failed");
            } else {
                dcp_copy_str(st->relay_host, sizeof(st->relay_host), clean_host);
                dcp_copy_str(st->user, sizeof(st->user), full_addr);
                dcp_copy_str(st->password, sizeof(st->password), pass);
                dcp_copy_str(st->addr, sizeof(st->addr), full_addr);
                if (st->has_key) dcp_pgp_keypair_free(&st->self_key);
                dcp_openpgp_keygen(st->addr, st->addr, (uint32_t)time(NULL), &st->self_key);
                st->has_key = true;
                st->configured = true;
                fprintf(stderr, "[rpc] onboarded %s fpr=%s\n", st->addr, st->self_key.pub.fpr_hex);
                rc = rpc_ok(out_response, id, "null");
            }
        }
    } else if (strcmp(method, "secure_join") == 0) {
        const char *qr_s = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 2U &&
                            params->u.arr.items[1]->type == DCP_JSON_STRING) ? params->u.arr.items[1]->u.str : "";
        dcp_qr_result_t qr;
        char err[256] = { 0 };
        if (!st->configured || !st->has_key) {
            rc = rpc_err(out_response, id, -32003, "Account not configured");
        } else if (dcp_qr_parse(qr_s, st->addr, &qr) != DCP_OK || qr.kind != DCP_QR_ASK_VERIFY_CONTACT || !qr.is_v3) {
            rc = rpc_err(out_response, id, -32004, "Expected v3 contact SecureJoin QR");
        } else {
            char secret[256];
            dcp_sj_derive_v3_secret(qr.fpr, qr.auth, secret, sizeof(secret));
            dcp_pgp_pubkey_t alice_pub;
            dcp_buf_t alice_ac_b64;
            dcp_buf_init(&alice_ac_b64);

            if (send_sj_v3_req_pubkey(st, &qr, secret, err, sizeof(err)) != DCP_OK) {
                rc = rpc_err(out_response, id, -32005, err[0] ? err : "Failed to send vc-request-pubkey");
            } else if (!poll_for_sj_step(st, "vc-pubkey", secret, &alice_pub, &alice_ac_b64, 15)) {
                rc = rpc_err(out_response, id, -32006, "Timed out waiting for vc-pubkey from peer");
            } else if (dcp_strcasecmp(alice_pub.fpr_hex, qr.fpr) != 0) {
                fprintf(stderr, "[rpc] FPR mismatch: got %s expected %s\n", alice_pub.fpr_hex, qr.fpr);
                rc = rpc_err(out_response, id, -32007, "Peer fingerprint mismatch");
            } else if (send_sj_v3_req_with_auth(st, &qr, &alice_pub, dcp_buf_cstr(&alice_ac_b64), err, sizeof(err)) != DCP_OK) {
                rc = rpc_err(out_response, id, -32008, err[0] ? err : "Failed to send vc-request-with-auth");
            } else {
                bool confirmed = poll_for_sj_step(st, "vc-contact-confirm", NULL, NULL, NULL, 12);
                dcp_rpc_contact_t *ct = &st->contacts[st->contact_count++];
                ct->id = (uint32_t)(9U + st->contact_count);
                dcp_copy_str(ct->addr, sizeof(ct->addr), qr.addr);
                ct->pubkey = alice_pub;
                ct->verified = confirmed;
                dcp_rpc_chat_t *ch = &st->chats[st->chat_count++];
                ch->id = (uint32_t)(9U + st->chat_count);
                dcp_copy_str(ch->peer_addr, sizeof(ch->peer_addr), qr.addr);
                dcp_copy_str(ch->name, sizeof(ch->name), qr.addr);
                fprintf(stderr, "[rpc] SecureJoin complete: chat_id=%u verified=%d\n", ch->id, confirmed ? 1 : 0);
                char res[32];
                snprintf(res, sizeof(res), "%u", ch->id);
                rc = rpc_ok(out_response, id, res);
            }
            dcp_buf_free(&alice_ac_b64);
        }
    } else if (strcmp(method, "misc_send_text_message") == 0) {
        uint32_t chat_id = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 3U &&
                            params->u.arr.items[1]->type == DCP_JSON_NUMBER) ? (uint32_t)params->u.arr.items[1]->u.number : 0U;
        const char *text = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 3U &&
                            params->u.arr.items[2]->type == DCP_JSON_STRING) ? params->u.arr.items[2]->u.str : NULL;
        dcp_rpc_chat_t *ch = NULL;
        for (size_t i = 0; i < st->chat_count; i++) {
            if (st->chats[i].id == chat_id) { ch = &st->chats[i]; break; }
        }
        dcp_rpc_contact_t *peer = NULL;
        if (ch) {
            for (size_t i = 0; i < st->contact_count; i++) {
                if (dcp_strcasecmp(st->contacts[i].addr, ch->peer_addr) == 0) { peer = &st->contacts[i]; break; }
            }
        }
        if (!ch || !peer || !text) {
            rc = rpc_err(out_response, id, -32009, "Invalid chat_id or text");
        } else {
            char mid[128], err[256] = { 0 };
            if (send_encrypted_text(st, peer, text, mid, err, sizeof(err)) != DCP_OK) {
                rc = rpc_err(out_response, id, -32010, err[0] ? err : "SMTP send failed");
            } else {
                uint32_t msg_id = st->next_msg_id++;
                char res[32];
                snprintf(res, sizeof(res), "%u", msg_id);
                rc = rpc_ok(out_response, id, res);
            }
        }
    } else {
        rc = rpc_err(out_response, id, -32601, "Method not found");
    }

    dcp_json_free(req);
    return rc;
}
