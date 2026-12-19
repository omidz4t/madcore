/**
 * @file dcp_rpc_io.c
 * @brief Real OpenPGP PGP/MIME, SecureJoin v3 (joiner + inviter), SMTPS
 *        sender, and background IMAPS poller for the experimental C RPC server.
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

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* -------------------------------------------------------------------------- */
/* MIME / Header Helpers                                                      */
/* -------------------------------------------------------------------------- */

static void extract_header(const char *headers, const char *name, char *out, size_t out_cap) {
    out[0] = '\0';
    if (!headers || !name) return;
    size_t nlen = strlen(name);
    const char *p = headers;
    while (*p) {
        if (*p == '\r' || *p == '\n') break; /* end of header block */
        if (dcp_strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
            p += nlen + 1U;
            while (*p == ' ' || *p == '\t') p++;
            dcp_buf_t val;
            dcp_buf_init(&val);
            while (*p) {
                const char *eol = strchr(p, '\n');
                size_t ll = eol ? (size_t)(eol - p) : strlen(p);
                while (ll > 0U && p[ll - 1U] == '\r') ll--;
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

static void strip_angle_brackets(const char *src, char *out, size_t cap) {
    while (*src == ' ' || *src == '\t' || *src == '<') src++;
    dcp_copy_str(out, cap, src);
    size_t n = strlen(out);
    while (n > 0U && (out[n - 1U] == '>' || out[n - 1U] == ' ' || out[n - 1U] == '\t' || out[n - 1U] == '\r' || out[n - 1U] == '\n')) {
        out[--n] = '\0';
    }
}

static void parse_from_header(const char *from_hdr, char *addr, size_t acap, char *name, size_t ncap) {
    addr[0] = '\0';
    name[0] = '\0';
    if (!from_hdr || !from_hdr[0]) return;
    const char *lt = strchr(from_hdr, '<');
    const char *gt = lt ? strchr(lt + 1, '>') : NULL;
    if (lt && gt && gt > lt + 1) {
        size_t al = (size_t)(gt - (lt + 1));
        if (al >= acap) al = acap - 1U;
        memcpy(addr, lt + 1, al);
        addr[al] = '\0';
        size_t nl = (size_t)(lt - from_hdr);
        while (nl > 0U && (from_hdr[nl - 1U] == ' ' || from_hdr[nl - 1U] == '"' || from_hdr[nl - 1U] == '\t')) nl--;
        const char *ns = from_hdr;
        while (nl > 0U && (*ns == ' ' || *ns == '"' || *ns == '\t')) { ns++; nl--; }
        if (nl >= ncap) nl = ncap - 1U;
        memcpy(name, ns, nl);
        name[nl] = '\0';
        /* Decode RFC 2047 if present */
        if (strstr(name, "=?") != NULL) {
            dcp_buf_t dec;
            dcp_buf_init(&dec);
            if (dcp_rfc2047_b_decode(name, &dec) == DCP_OK && dec.len > 0U) {
                dcp_copy_str(name, ncap, dcp_buf_cstr(&dec));
            }
            dcp_buf_free(&dec);
        }
    } else {
        dcp_copy_str(addr, acap, from_hdr);
        size_t n = strlen(addr);
        while (n > 0U && isspace((unsigned char)addr[n - 1U])) addr[--n] = '\0';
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
    return out_b64->len > 0U;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static void decode_cte(const char *cte, const char *body, size_t blen, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (cte && dcp_strcasestr(cte, "base64")) {
        if (dcp_b64_decode(body, blen, false, out) == DCP_OK) return;
    } else if (cte && dcp_strcasestr(cte, "quoted-printable")) {
        for (size_t i = 0; i < blen; i++) {
            if (body[i] == '=' && i + 1U < blen) {
                if (body[i + 1U] == '\r' && i + 2U < blen && body[i + 2U] == '\n') { i += 2U; continue; }
                if (body[i + 1U] == '\n') { i += 1U; continue; }
                if (i + 2U < blen) {
                    int h1 = hex_nibble(body[i + 1U]), h2 = hex_nibble(body[i + 2U]);
                    if (h1 >= 0 && h2 >= 0) {
                        dcp_buf_append_char(out, (char)((h1 << 4) | h2));
                        i += 2U;
                        continue;
                    }
                }
            }
            dcp_buf_append_char(out, body[i]);
        }
        return;
    }
    dcp_buf_append(out, body, blen);
}

/* Extract the first text/plain body from a simple or multipart MIME payload. */
static void extract_mime_text_body(const char *mime, dcp_buf_t *out_text) {
    dcp_buf_clear(out_text);
    const char *sep = strstr(mime, "\r\n\r\n");
    size_t skip = 4U;
    if (!sep) { sep = strstr(mime, "\n\n"); skip = 2U; }
    if (!sep) return;

    char ct[512], cte[128];
    extract_header(mime, "Content-Type", ct, sizeof(ct));
    extract_header(mime, "Content-Transfer-Encoding", cte, sizeof(cte));
    const char *body = sep + skip;

    if (dcp_strcasestr(ct, "multipart/")) {
        const char *bp = dcp_strcasestr(ct, "boundary=");
        if (bp) {
            bp += 9;
            char bnd[128] = { 0 };
            if (*bp == '"') {
                bp++;
                const char *end = strchr(bp, '"');
                size_t l = end ? (size_t)(end - bp) : strlen(bp);
                if (l >= sizeof(bnd)) l = sizeof(bnd) - 1U;
                memcpy(bnd, bp, l);
            } else {
                const char *end = strpbrk(bp, "; \t\r\n");
                size_t l = end ? (size_t)(end - bp) : strlen(bp);
                if (l >= sizeof(bnd)) l = sizeof(bnd) - 1U;
                memcpy(bnd, bp, l);
            }
            char marker[140];
            snprintf(marker, sizeof(marker), "--%s", bnd);
            size_t mlen = strlen(marker);
            const char *cur = strstr(body, marker);
            while (cur) {
                cur += mlen;
                if (cur[0] == '-' && cur[1] == '-') break;
                if (cur[0] == '\r' && cur[1] == '\n') cur += 2;
                else if (cur[0] == '\n') cur += 1;
                const char *next = strstr(cur, marker);
                size_t plen = next ? (size_t)(next - cur) : strlen(cur);
                char *part = (char *)malloc(plen + 1U);
                if (part) {
                    memcpy(part, cur, plen);
                    part[plen] = '\0';
                    char pct[256];
                    extract_header(part, "Content-Type", pct, sizeof(pct));
                    if (pct[0] == '\0' || dcp_strcasestr(pct, "text/plain") || dcp_strcasestr(pct, "multipart/")) {
                        extract_mime_text_body(part, out_text);
                        free(part);
                        if (out_text->len > 0U) return;
                    } else {
                        free(part);
                    }
                }
                cur = next;
            }
        }
    }

    decode_cte(cte, body, strlen(body), out_text);
    /* Trim trailing CRLF */
    while (out_text->len > 0U &&
           (out_text->data[out_text->len - 1U] == '\n' || out_text->data[out_text->len - 1U] == '\r')) {
        out_text->data[--out_text->len] = '\0';
    }
}

static dcp_status_t build_self_ac_header(const dcp_rpc_account_t *acc, dcp_buf_t *out) {
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    dcp_b64_encode(acc->self_key.tpk_bin.data, acc->self_key.tpk_bin.len, false, true, &b64);
    dcp_buf_clear(out);
    const char *addr = acc->transport_count > 0U ? acc->transports[0].addr : "";
    dcp_status_t rc = dcp_buf_append_printf(out, "addr=%s; prefer-encrypt=mutual; keydata=%s",
                                            addr, dcp_buf_cstr(&b64));
    dcp_buf_free(&b64);
    return rc;
}

static dcp_status_t wrap_pgp_mime(const char *from_addr, const char *mid, int64_t now,
                                  const char *armored, dcp_buf_t *out) {
    char date_s[64];
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
    char bnd[48];
    snprintf(bnd, sizeof(bnd), "dcp-c-%08x", (unsigned int)(now & 0xffffffff));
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

/* -------------------------------------------------------------------------- */
/* Onboarding (DCACCOUNT: / HTTPS /new / JIT IMAPS)                           */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_rpc_io_onboard_qr(dcp_rpc_server_t *srv, uint32_t acc_id, const char *qr_s,
                                   char *err, size_t err_cap) {
    const char *eff_qr = (qr_s && qr_s[0]) ? qr_s : "DCACCOUNT:nine.testrun.org";
    dcp_qr_result_t qr;
    if (dcp_qr_parse(eff_qr, NULL, &qr) != DCP_OK || qr.kind != DCP_QR_ACCOUNT) {
        if (err) snprintf(err, err_cap, "Unsupported onboarding QR: %s", eff_qr);
        return DCP_ERR_PARSE;
    }

    char host[128] = { 0 };
    const char *hp = qr.url;
    if (dcp_strncasecmp(hp, "https://", 8U) == 0) hp += 8;
    else if (dcp_strncasecmp(hp, "http://", 7U) == 0) hp += 7;
    dcp_copy_str(host, sizeof(host), hp);
    char *sl = strchr(host, '/');
    bool has_path = (sl != NULL && sl[1] != '\0');
    if (sl) *sl = '\0';

    char full_addr[256] = { 0 };
    char password[128] = { 0 };
    bool got_creds = false;

    /* If URL has an explicit registration path (e.g. https://host/new), try HTTP POST first */
    if (has_path && dcp_strncasecmp(qr.url, "http", 4U) == 0) {
        int status = 0;
        dcp_buf_t body;
        dcp_buf_init(&body);
        if (dcp_net_http_request("POST", qr.url, "application/json", "{}", 2U,
                                 &status, NULL, 0U, &body, NULL, 0U) == DCP_OK &&
            status >= 200 && status < 300) {
            dcp_json_val_t *jv = NULL;
            if (dcp_json_parse(dcp_buf_cstr(&body), &jv) == DCP_OK && jv) {
                const char *em = dcp_json_get_str(jv, "email");
                const char *pw = dcp_json_get_str(jv, "password");
                if (em && pw) {
                    dcp_copy_str(full_addr, sizeof(full_addr), em);
                    dcp_copy_str(password, sizeof(password), pw);
                    got_creds = true;
                }
                dcp_json_free(jv);
            }
        }
        dcp_buf_free(&body);
    }

    if (!got_creds) {
        char user[10], pass[24];
        pthread_mutex_lock(&srv->state_mu);
        dcp_dcaccount_gen_creds(&srv->rng, false, user, pass);
        pthread_mutex_unlock(&srv->state_mu);
        snprintf(full_addr, sizeof(full_addr), "%s@%s", user, host);
        dcp_copy_str(password, sizeof(password), pass);
    }

    dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConfigureProgress\",\"progress\":500,\"comment\":null}");
    fprintf(stderr, "[rpc] onboarding %s via %s:993 ...\n", full_addr, host);
    if (dcp_net_imap_check_login(host, 993U, full_addr, password) != DCP_OK) {
        if (err) snprintf(err, err_cap, "IMAPS JIT login failed for %s on %s:993", full_addr, host);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConfigureProgress\",\"progress\":0,\"comment\":\"IMAPS login failed\"}");
        return DCP_ERR_DENIED;
    }

    dcp_pgp_keypair_t kp;
    if (dcp_openpgp_keygen(full_addr, full_addr, (uint32_t)time(NULL), &kp) != DCP_OK) {
        if (err) snprintf(err, err_cap, "OpenPGP keygen failed");
        return DCP_ERR_CRYPTO;
    }

    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc) {
        pthread_mutex_unlock(&srv->state_mu);
        dcp_pgp_keypair_free(&kp);
        if (err) snprintf(err, err_cap, "Account %u not found", acc_id);
        return DCP_ERR_NOT_FOUND;
    }
    if (acc->has_key) dcp_pgp_keypair_free(&acc->self_key);
    acc->self_key = kp;
    acc->has_key = true;
    acc->transport_count = 1U;
    dcp_rpc_transport_t *t = &acc->transports[0];
    memset(t, 0, sizeof(*t));
    dcp_copy_str(t->addr, sizeof(t->addr), full_addr);
    dcp_copy_str(t->password, sizeof(t->password), password);
    dcp_copy_str(t->imap_server, sizeof(t->imap_server), host);
    t->imap_port = 993U;
    dcp_copy_str(t->imap_user, sizeof(t->imap_user), full_addr);
    dcp_copy_str(t->smtp_server, sizeof(t->smtp_server), host);
    t->smtp_port = 465U;
    dcp_copy_str(t->smtp_user, sizeof(t->smtp_user), full_addr);
    dcp_copy_str(t->smtp_password, sizeof(t->smtp_password), password);
    t->is_chatmail = true;
    acc->configured = true;
    dcp_rpc_set_cfg(acc, "addr", full_addr);
    dcp_rpc_set_cfg(acc, "configured_addr", full_addr);
    dcp_rpc_set_cfg(acc, "is_chatmail", "1");
    dcp_rpc_ensure_device_chat(srv, acc);
    dcp_rpc_save_account(srv, acc);
    dcp_rpc_save_index(srv);
    fprintf(stderr, "[rpc] onboarded acc=%u %s fpr=%s\n", acc_id, full_addr, acc->self_key.pub.fpr_hex);
    pthread_mutex_unlock(&srv->state_mu);

    dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConfigureProgress\",\"progress\":1000,\"comment\":null}");
    dcp_rpc_emit_event(srv, 0U, "{\"kind\":\"AccountsChanged\"}");
    dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConnectivityChanged\"}");
    dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* SecureJoin v3 (Joiner + Inviter)                                           */
/* -------------------------------------------------------------------------- */

static dcp_status_t send_symm_sj_mail(const dcp_rpc_transport_t *tr, const char *to_addr,
                                      const char *mid, const char *secret,
                                      const char *inner_mime, char *err, size_t err_cap) {
    dcp_buf_t armored, raw;
    dcp_buf_init(&armored);
    dcp_buf_init(&raw);
    int64_t now = (int64_t)time(NULL);
    dcp_status_t rc = dcp_openpgp_symm_encrypt((const uint8_t *)inner_mime, strlen(inner_mime),
                                               secret, NULL, false, &armored);
    if (rc == DCP_OK) rc = wrap_pgp_mime(tr->addr, mid, now, dcp_buf_cstr(&armored), &raw);
    if (rc == DCP_OK) {
        rc = dcp_net_smtp_send(tr->smtp_server, tr->smtp_port ? tr->smtp_port : 465U,
                               tr->smtp_user[0] ? tr->smtp_user : tr->addr,
                               tr->smtp_password[0] ? tr->smtp_password : tr->password,
                               tr->addr, to_addr, dcp_buf_cstr(&raw), raw.len, err, err_cap);
    }
    dcp_buf_free(&armored);
    dcp_buf_free(&raw);
    return rc;
}

dcp_status_t dcp_rpc_io_start_securejoin(dcp_rpc_server_t *srv, uint32_t acc_id, const char *qr_s,
                                         uint32_t *out_chat_id, char *err, size_t err_cap) {
    dcp_qr_result_t qr;
    if (dcp_qr_parse(qr_s, NULL, &qr) != DCP_OK ||
        (qr.kind != DCP_QR_ASK_VERIFY_CONTACT &&
         qr.kind != DCP_QR_ASK_VERIFY_GROUP &&
         qr.kind != DCP_QR_ASK_JOIN_BROADCAST)) {
        if (err) snprintf(err, err_cap, "Expected SecureJoin QR");
        return DCP_ERR_PARSE;
    }

    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc || !acc->configured) {
        pthread_mutex_unlock(&srv->state_mu);
        if (err) snprintf(err, err_cap, "Account not configured");
        return DCP_ERR_DENIED;
    }

    dcp_rpc_contact_t *ct = dcp_rpc_upsert_contact(acc, qr.addr, qr.name, true);
    if (!ct) {
        pthread_mutex_unlock(&srv->state_mu);
        return DCP_ERR_NOMEM;
    }
    dcp_rpc_chat_t *ch = NULL;
    if (qr.kind == DCP_QR_ASK_VERIFY_CONTACT) {
        ch = dcp_rpc_find_dm_chat(acc, ct->id);
        if (!ch) {
            ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE, ct->name[0] ? ct->name : ct->addr);
            if (ch) {
                ch->members[0] = ct->id;
                ch->member_count = 1U;
                ch->is_encrypted = true;
            }
        }
    } else {
        ch = dcp_rpc_find_chat_by_grpid(acc, qr.grpid);
        if (!ch) {
            dcp_rpc_chat_type_t ctype = (qr.kind == DCP_QR_ASK_JOIN_BROADCAST)
                ? DCP_RPC_CHAT_IN_BROADCAST
                : DCP_RPC_CHAT_GROUP;
            ch = dcp_rpc_create_chat(acc, ctype, qr.group_name[0] ? qr.group_name : "Group");
            if (ch) {
                dcp_copy_str(ch->grpid, sizeof(ch->grpid), qr.grpid);
                ch->is_encrypted = true;
                ch->members[0] = ct->id;
                ch->member_count = 1U;
                ch->self_in_group = (ctype == DCP_RPC_CHAT_GROUP);
            }
        }
    }
    if (!ch) {
        pthread_mutex_unlock(&srv->state_mu);
        return DCP_ERR_NOMEM;
    }
    *out_chat_id = ch->id;

    bool online = (acc->transport_count > 0U && acc->transports[0].smtp_server[0] != '\0' && acc->has_key);
    dcp_rpc_transport_t tr = online ? acc->transports[0] : (dcp_rpc_transport_t){ 0 };
    char mid[128] = { 0 };
    char secret[256] = { 0 };
    if (online && qr.is_v3 && acc->sj_pending_count < DCP_RPC_MAX_SJ_PENDING) {
        dcp_sj_derive_v3_secret(qr.fpr, qr.auth, secret, sizeof(secret));
        dcp_rpc_sj_pending_t *p = &acc->sj_pending[acc->sj_pending_count++];
        memset(p, 0, sizeof(*p));
        p->active = true;
        p->chat_id = ch->id;
        p->contact_id = ct->id;
        dcp_copy_str(p->peer_addr, sizeof(p->peer_addr), qr.addr);
        dcp_copy_str(p->expected_fpr, sizeof(p->expected_fpr), qr.fpr);
        dcp_copy_str(p->inv, sizeof(p->inv), qr.invitenumber);
        dcp_copy_str(p->auth, sizeof(p->auth), qr.auth);
        dcp_copy_str(p->secret, sizeof(p->secret), secret);
        dcp_copy_str(p->grpid, sizeof(p->grpid), qr.grpid);
        p->stage = 1;
        dcp_create_uuid_mid(&srv->rng, mid, sizeof(mid));
    }
    dcp_rpc_save_account(srv, acc);
    pthread_mutex_unlock(&srv->state_mu);

    if (online && qr.is_v3) {
        int64_t now = (int64_t)time(NULL);
        char date_s[64];
        dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
        const char *step = (qr.kind == DCP_QR_ASK_VERIFY_CONTACT) ? "vc-request-pubkey" : "vg-request-pubkey";
        dcp_buf_t inner;
        dcp_buf_init(&inner);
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
            "Secure-Join: %s\r\n"
            "Secure-Join-Auth: %s\r\n"
            "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
            "Secure-Join\r\n",
            tr.addr, tr.addr, date_s, mid, mid, date_s, step, qr.auth);
        fprintf(stderr, "[rpc] sending %s -> %s\n", step, qr.addr);
        dcp_status_t rc = send_symm_sj_mail(&tr, qr.addr, mid, secret, dcp_buf_cstr(&inner), err, err_cap);
        dcp_buf_free(&inner);
        if (rc != DCP_OK) return rc;
    }

    dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* Outgoing E2EE Chat Message / Edit / Reaction / Delete                      */
/* -------------------------------------------------------------------------- */

static dcp_status_t send_asym_to_chat(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t chat_id,
                                      const char *mid, const char *subject,
                                      const char *extra_hdrs, const char *body_text,
                                      bool compress, char *err, size_t err_cap) {
    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc || !acc->configured || !acc->has_key || acc->transport_count == 0U ||
        acc->transports[0].smtp_server[0] == '\0') {
        pthread_mutex_unlock(&srv->state_mu);
        return DCP_OK; /* offline/local mode */
    }
    dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, chat_id);
    if (!ch || ch->is_self_talk || ch->is_device_talk) {
        pthread_mutex_unlock(&srv->state_mu);
        return DCP_OK;
    }

    dcp_pgp_pubkey_t recips[DCP_RPC_MAX_MEMBERS + 1];
    char rcpt_addrs[DCP_RPC_MAX_MEMBERS][256];
    size_t rcnt = 0, acnt = 0;
    for (size_t i = 0; i < ch->member_count; i++) {
        if (ch->members[i] <= 9U) continue;
        dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, ch->members[i]);
        if (c && c->has_pubkey && c->addr[0]) {
            recips[rcnt++] = c->pubkey;
            dcp_copy_str(rcpt_addrs[acnt++], 256U, c->addr);
        }
    }
    if (rcnt == 0U) {
        pthread_mutex_unlock(&srv->state_mu);
        return DCP_ERR_NOT_FOUND; /* peer key not available yet */
    }
    recips[rcnt++] = acc->self_key.pub;

    dcp_rpc_transport_t tr = acc->transports[0];
    const char *dn = dcp_rpc_get_cfg(acc, "displayname");
    char name[128];
    dcp_copy_str(name, sizeof(name), (dn && dn[0]) ? dn : tr.addr);
    char grp_hdr[512] = { 0 };
    if (ch->type == DCP_RPC_CHAT_GROUP && ch->grpid[0]) {
        snprintf(grp_hdr, sizeof(grp_hdr), "Chat-Group-ID: %s\r\nChat-Group-Name: %s\r\n", ch->grpid, ch->name);
    }
    dcp_buf_t self_ac;
    dcp_buf_init(&self_ac);
    build_self_ac_header(acc, &self_ac);

    int64_t now = (int64_t)time(NULL);
    char date_s[64];
    dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
    dcp_buf_t inner, armored, raw;
    dcp_buf_init(&inner);
    dcp_buf_init(&armored);
    dcp_buf_init(&raw);

    dcp_buf_append_printf(&inner,
        "From: %s <%s>\r\n"
        "HP-Outer: From: %s\r\n"
        "HP-Outer: Date: %s\r\n"
        "Message-ID: <%s>\r\n"
        "HP-Outer: Message-ID: <%s>\r\n"
        "Autocrypt: %s\r\n"
        "HP-Outer: Subject: [...]\r\n"
        "Subject: %s\r\n"
        "HP-Outer: To: \"hidden-recipients\": ;\r\n"
        "To: %s\r\n"
        "Date: %s\r\n"
        "Chat-Version: 1.0\r\n"
        "%s%s"
        "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
        "%s\r\n",
        name, tr.addr, tr.addr, date_s, mid, mid,
        dcp_buf_cstr(&self_ac),
        subject && subject[0] ? subject : "Message",
        rcpt_addrs[0], date_s,
        grp_hdr,
        extra_hdrs ? extra_hdrs : "",
        body_text ? body_text : "");

    dcp_status_t rc = dcp_openpgp_asym_encrypt(inner.data, inner.len, recips, rcnt, &acc->self_key, compress, &armored);
    pthread_mutex_unlock(&srv->state_mu);

    if (rc == DCP_OK) rc = wrap_pgp_mime(tr.addr, mid, now, dcp_buf_cstr(&armored), &raw);
    for (size_t i = 0; rc == DCP_OK && i < acnt; i++) {
        fprintf(stderr, "[rpc] SMTP sending encrypted mail -> %s\n", rcpt_addrs[i]);
        rc = dcp_net_smtp_send(tr.smtp_server, tr.smtp_port ? tr.smtp_port : 465U,
                               tr.smtp_user[0] ? tr.smtp_user : tr.addr,
                               tr.smtp_password[0] ? tr.smtp_password : tr.password,
                               tr.addr, rcpt_addrs[i], dcp_buf_cstr(&raw), raw.len, err, err_cap);
    }

    dcp_buf_free(&self_ac);
    dcp_buf_free(&inner);
    dcp_buf_free(&armored);
    dcp_buf_free(&raw);
    return rc;
}

dcp_status_t dcp_rpc_io_send_chat_msg(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id,
                                      const char *extra_hdrs, char *err, size_t err_cap) {
    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    dcp_rpc_msg_t *m = acc ? dcp_rpc_find_msg(acc, msg_id) : NULL;
    if (!acc || !m) { pthread_mutex_unlock(&srv->state_mu); return DCP_ERR_NOT_FOUND; }
    uint32_t chat_id = m->chat_id;
    char mid[160];
    dcp_copy_str(mid, sizeof(mid), m->rfc724_mid);
    char *text_copy = m->text ? strdup(m->text) : strdup("");
    pthread_mutex_unlock(&srv->state_mu);

    dcp_status_t rc = send_asym_to_chat(srv, acc_id, chat_id, mid, "Message", extra_hdrs,
                                        text_copy ? text_copy : "", true, err, err_cap);
    free(text_copy);

    pthread_mutex_lock(&srv->state_mu);
    acc = dcp_rpc_find_account(srv, acc_id);
    m = acc ? dcp_rpc_find_msg(acc, msg_id) : NULL;
    if (m) {
        if (rc == DCP_OK) {
            m->needs_smtp_send = false;
            m->state = 28U; /* OutDelivered */
        } else if (rc == DCP_ERR_NOT_FOUND) {
            /* Keep queued until SecureJoin finishes */
            m->needs_smtp_send = true;
            m->state = 24U; /* OutPending */
        }
        dcp_rpc_save_account(srv, acc);
    }
    pthread_mutex_unlock(&srv->state_mu);
    return rc;
}

dcp_status_t dcp_rpc_io_send_edit(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id, char *err, size_t err_cap) {
    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    dcp_rpc_msg_t *m = acc ? dcp_rpc_find_msg(acc, msg_id) : NULL;
    if (!acc || !m) { pthread_mutex_unlock(&srv->state_mu); return DCP_ERR_NOT_FOUND; }
    uint32_t chat_id = m->chat_id;
    char orig_mid[160], new_mid[128];
    dcp_copy_str(orig_mid, sizeof(orig_mid), m->rfc724_mid);
    dcp_create_uuid_mid(&srv->rng, new_mid, sizeof(new_mid));
    char *text_copy = m->text ? strdup(m->text) : strdup("");
    pthread_mutex_unlock(&srv->state_mu);

    char extra[256];
    snprintf(extra, sizeof(extra), "Chat-Edit: <%s>\r\n", orig_mid);
    dcp_status_t rc = send_asym_to_chat(srv, acc_id, chat_id, new_mid, "Edit", extra,
                                        text_copy ? text_copy : "", true, err, err_cap);
    free(text_copy);
    return rc;
}

dcp_status_t dcp_rpc_io_send_reaction(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id,
                                      const char *reaction, char *err, size_t err_cap) {
    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    dcp_rpc_msg_t *m = acc ? dcp_rpc_find_msg(acc, msg_id) : NULL;
    if (!acc || !m) { pthread_mutex_unlock(&srv->state_mu); return DCP_ERR_NOT_FOUND; }
    uint32_t chat_id = m->chat_id;
    char target_mid[160], new_mid[128];
    dcp_copy_str(target_mid, sizeof(target_mid), m->rfc724_mid);
    dcp_create_uuid_mid(&srv->rng, new_mid, sizeof(new_mid));
    pthread_mutex_unlock(&srv->state_mu);

    char extra[320];
    snprintf(extra, sizeof(extra), "In-Reply-To: <%s>\r\nContent-Disposition: reaction\r\n", target_mid);
    return send_asym_to_chat(srv, acc_id, chat_id, new_mid, "Reaction", extra,
                             reaction ? reaction : "", false, err, err_cap);
}

dcp_status_t dcp_rpc_io_send_delete(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t chat_id,
                                    const char *target_mid, char *err, size_t err_cap) {
    pthread_mutex_lock(&srv->state_mu);
    char new_mid[128];
    dcp_create_uuid_mid(&srv->rng, new_mid, sizeof(new_mid));
    pthread_mutex_unlock(&srv->state_mu);

    char extra[256];
    snprintf(extra, sizeof(extra), "Chat-Delete: <%s>\r\n", target_mid);
    return send_asym_to_chat(srv, acc_id, chat_id, new_mid, "Delete", extra,
                             "Message deleted", false, err, err_cap);
}

/* -------------------------------------------------------------------------- */
/* Incoming Message Processing & Background IMAP Poller                       */
/* -------------------------------------------------------------------------- */

static void process_decrypted_mail(dcp_rpc_server_t *srv, uint32_t acc_id, const dcp_pgp_dec_info_t *dec) {
    const char *plain = dcp_buf_cstr(&dec->plaintext);
    char from_hdr[256], from_addr[256], from_name[128], mid_hdr[192], mid[160];
    char irt_hdr[192], irt[160], sj_step[64], sj_auth[128], sj_fpr[128];
    char ac_hdr[8192], chat_edit[192], chat_del[256], chat_content[64], grpid[128], grpname[256];
    char content_disp[128], content_type[256];

    extract_header(plain, "From", from_hdr, sizeof(from_hdr));
    parse_from_header(from_hdr, from_addr, sizeof(from_addr), from_name, sizeof(from_name));
    extract_header(plain, "Message-ID", mid_hdr, sizeof(mid_hdr));
    strip_angle_brackets(mid_hdr, mid, sizeof(mid));
    extract_header(plain, "In-Reply-To", irt_hdr, sizeof(irt_hdr));
    strip_angle_brackets(irt_hdr, irt, sizeof(irt));
    extract_header(plain, "Secure-Join", sj_step, sizeof(sj_step));
    extract_header(plain, "Secure-Join-Auth", sj_auth, sizeof(sj_auth));
    extract_header(plain, "Secure-Join-Fingerprint", sj_fpr, sizeof(sj_fpr));
    extract_header(plain, "Autocrypt", ac_hdr, sizeof(ac_hdr));
    extract_header(plain, "Chat-Edit", chat_edit, sizeof(chat_edit));
    extract_header(plain, "Chat-Delete", chat_del, sizeof(chat_del));
    extract_header(plain, "Chat-Content", chat_content, sizeof(chat_content));
    extract_header(plain, "Chat-Group-ID", grpid, sizeof(grpid));
    extract_header(plain, "Chat-Group-Name", grpname, sizeof(grpname));
    extract_header(plain, "Content-Disposition", content_disp, sizeof(content_disp));
    extract_header(plain, "Content-Type", content_type, sizeof(content_type));

    /* Skip MDN reports (mark original message read if found) */
    if (dcp_strcasestr(content_type, "multipart/report") ||
        dcp_strcasestr(plain, "message/disposition-notification")) {
        const char *omid = dcp_strcasestr(plain, "Original-Message-ID:");
        if (omid) {
            char orig[160];
            strip_angle_brackets(omid + 20, orig, sizeof(orig));
            char *cr = strpbrk(orig, "\r\n>");
            if (cr) *cr = '\0';
            pthread_mutex_lock(&srv->state_mu);
            dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
            dcp_rpc_msg_t *tm = acc ? dcp_rpc_find_msg_by_mid(acc, orig) : NULL;
            if (tm) { tm->state = 29U; tm->read_receipt_count++; dcp_rpc_save_account(srv, acc); }
            pthread_mutex_unlock(&srv->state_mu);
        }
        return;
    }

    fprintf(stderr, "[rpc] incoming acc=%u from=%s sj=%s edit=%s cc=%s\n",
            acc_id, from_addr, sj_step[0] ? sj_step : "-", chat_edit[0] ? "1" : "0", chat_content[0] ? chat_content : "-");

    /* --- 1. INVITER SIDE: vc-request-pubkey / vg-request-pubkey --- */
    if (dcp_strcasecmp(sj_step, "vc-request-pubkey") == 0 || dcp_strcasecmp(sj_step, "vg-request-pubkey") == 0) {
        pthread_mutex_lock(&srv->state_mu);
        dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
        if (!acc || !acc->has_key || acc->transport_count == 0U) { pthread_mutex_unlock(&srv->state_mu); return; }
        bool matched = false;
        for (size_t i = 0; i < acc->sj_token_count; i++) {
            if (acc->sj_tokens[i].active && strcmp(acc->sj_tokens[i].auth, sj_auth) == 0) { matched = true; break; }
        }
        if (!matched) { pthread_mutex_unlock(&srv->state_mu); return; }
        char secret[256], reply_mid[128];
        dcp_sj_derive_v3_secret(acc->self_key.pub.fpr_hex, sj_auth, secret, sizeof(secret));
        dcp_create_uuid_mid(&srv->rng, reply_mid, sizeof(reply_mid));
        dcp_rpc_transport_t tr = acc->transports[0];
        dcp_buf_t self_ac;
        dcp_buf_init(&self_ac);
        build_self_ac_header(acc, &self_ac);
        pthread_mutex_unlock(&srv->state_mu);

        int64_t now = (int64_t)time(NULL);
        char date_s[64];
        dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
        const char *rstep = (dcp_strcasecmp(sj_step, "vc-request-pubkey") == 0) ? "vc-pubkey" : "vg-pubkey";
        dcp_buf_t inner;
        dcp_buf_init(&inner);
        dcp_buf_append_printf(&inner,
            "From: %s\r\n"
            "HP-Outer: From: %s\r\n"
            "HP-Outer: Date: %s\r\n"
            "Message-ID: <%s>\r\n"
            "HP-Outer: Message-ID: <%s>\r\n"
            "Autocrypt: %s\r\n"
            "HP-Outer: Subject: [...]\r\n"
            "Subject: Secure-Join\r\n"
            "HP-Outer: To: \"hidden-recipients\": ;\r\n"
            "To: \"hidden-recipients\": ;\r\n"
            "Date: %s\r\n"
            "Auto-Submitted: auto-generated\r\n"
            "Secure-Join: %s\r\n"
            "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
            "Secure-Join\r\n",
            tr.addr, tr.addr, date_s, reply_mid, reply_mid, dcp_buf_cstr(&self_ac), date_s, rstep);
        char err[256] = { 0 };
        fprintf(stderr, "[rpc] inviter sending %s -> %s\n", rstep, from_addr);
        send_symm_sj_mail(&tr, from_addr, reply_mid, secret, dcp_buf_cstr(&inner), err, sizeof(err));
        dcp_buf_free(&self_ac);
        dcp_buf_free(&inner);
        return;
    }

    /* --- 2. JOINER SIDE: vc-pubkey / vg-pubkey --- */
    if (dcp_strcasecmp(sj_step, "vc-pubkey") == 0 || dcp_strcasecmp(sj_step, "vg-pubkey") == 0) {
        dcp_buf_t peer_b64;
        dcp_buf_init(&peer_b64);
        dcp_pgp_pubkey_t peer_pub;
        if (!extract_ac_keydata(ac_hdr, &peer_b64) ||
            dcp_openpgp_parse_autocrypt_key(dcp_buf_cstr(&peer_b64), &peer_pub) != DCP_OK) {
            dcp_buf_free(&peer_b64);
            return;
        }
        pthread_mutex_lock(&srv->state_mu);
        dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
        if (!acc || !acc->has_key || acc->transport_count == 0U) {
            pthread_mutex_unlock(&srv->state_mu);
            dcp_buf_free(&peer_b64);
            return;
        }
        dcp_rpc_sj_pending_t *pend = NULL;
        for (size_t i = 0; i < acc->sj_pending_count; i++) {
            if (acc->sj_pending[i].active && acc->sj_pending[i].stage == 1 &&
                dcp_strcasecmp(acc->sj_pending[i].expected_fpr, peer_pub.fpr_hex) == 0) {
                pend = &acc->sj_pending[i];
                break;
            }
        }
        if (!pend) {
            pthread_mutex_unlock(&srv->state_mu);
            dcp_buf_free(&peer_b64);
            return;
        }
        dcp_rpc_contact_t *ct = dcp_rpc_find_contact(acc, pend->contact_id);
        if (ct) {
            ct->pubkey = peer_pub;
            ct->has_pubkey = true;
            dcp_buf_clear(&ct->pubkey_b64);
            dcp_buf_append_str(&ct->pubkey_b64, dcp_buf_cstr(&peer_b64));
        }
        pend->stage = 2;
        uint32_t contact_id = pend->contact_id;
        char auth_copy[64], grpid_copy[128], peer_addr[256], reply_mid[128], self_fpr[65], name[128];
        dcp_copy_str(auth_copy, sizeof(auth_copy), pend->auth);
        dcp_copy_str(grpid_copy, sizeof(grpid_copy), pend->grpid);
        dcp_copy_str(peer_addr, sizeof(peer_addr), pend->peer_addr);
        dcp_copy_str(self_fpr, sizeof(self_fpr), acc->self_key.pub.fpr_hex);
        dcp_create_uuid_mid(&srv->rng, reply_mid, sizeof(reply_mid));
        dcp_rpc_transport_t tr = acc->transports[0];
        const char *dn = dcp_rpc_get_cfg(acc, "displayname");
        dcp_copy_str(name, sizeof(name), (dn && dn[0]) ? dn : tr.addr);
        dcp_buf_t self_ac;
        dcp_buf_init(&self_ac);
        build_self_ac_header(acc, &self_ac);
        dcp_pgp_pubkey_t recips[2] = { peer_pub, acc->self_key.pub };
        dcp_rpc_save_account(srv, acc);

        int64_t now = (int64_t)time(NULL);
        char date_s[64];
        dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
        const char *rstep = grpid_copy[0] ? "vg-request-with-auth" : "vc-request-with-auth";
        char gh[192] = { 0 };
        if (grpid_copy[0]) snprintf(gh, sizeof(gh), "Secure-Join-Group: %s\r\n", grpid_copy);
        dcp_buf_t inner, armored, raw;
        dcp_buf_init(&inner);
        dcp_buf_init(&armored);
        dcp_buf_init(&raw);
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
            "Secure-Join: %s\r\n"
            "%s"
            "Secure-Join-Auth: %s\r\n"
            "Secure-Join-Fingerprint: %s\r\n"
            "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
            "Secure-Join: %s\r\n",
            name, tr.addr, tr.addr, date_s, reply_mid, reply_mid,
            dcp_buf_cstr(&self_ac), peer_addr, dcp_buf_cstr(&peer_b64),
            peer_addr, date_s, rstep, gh, auth_copy, self_fpr, rstep);
        dcp_status_t rc = dcp_openpgp_asym_encrypt(inner.data, inner.len, recips, 2U, &acc->self_key, false, &armored);
        pthread_mutex_unlock(&srv->state_mu);

        if (rc == DCP_OK && wrap_pgp_mime(tr.addr, reply_mid, now, dcp_buf_cstr(&armored), &raw) == DCP_OK) {
            char err[256] = { 0 };
            fprintf(stderr, "[rpc] joiner sending %s -> %s\n", rstep, peer_addr);
            dcp_net_smtp_send(tr.smtp_server, tr.smtp_port ? tr.smtp_port : 465U,
                              tr.smtp_user[0] ? tr.smtp_user : tr.addr,
                              tr.smtp_password[0] ? tr.smtp_password : tr.password,
                              tr.addr, peer_addr, dcp_buf_cstr(&raw), raw.len, err, sizeof(err));
        }
        dcp_buf_free(&self_ac);
        dcp_buf_free(&peer_b64);
        dcp_buf_free(&inner);
        dcp_buf_free(&armored);
        dcp_buf_free(&raw);

        char ev[128];
        snprintf(ev, sizeof(ev), "{\"kind\":\"SecurejoinJoinerProgress\",\"contactId\":%u,\"progress\":400}", contact_id);
        dcp_rpc_emit_event(srv, acc_id, ev);
        return;
    }

    /* --- 3. INVITER SIDE: vc-request-with-auth / vg-request-with-auth --- */
    if (dcp_strcasecmp(sj_step, "vc-request-with-auth") == 0 || dcp_strcasecmp(sj_step, "vg-request-with-auth") == 0) {
        dcp_buf_t peer_b64;
        dcp_buf_init(&peer_b64);
        dcp_pgp_pubkey_t peer_pub;
        if (!extract_ac_keydata(ac_hdr, &peer_b64) ||
            dcp_openpgp_parse_autocrypt_key(dcp_buf_cstr(&peer_b64), &peer_pub) != DCP_OK ||
            dcp_strcasecmp(peer_pub.fpr_hex, sj_fpr) != 0) {
            dcp_buf_free(&peer_b64);
            return;
        }
        pthread_mutex_lock(&srv->state_mu);
        dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
        if (!acc || !acc->has_key || acc->transport_count == 0U) {
            pthread_mutex_unlock(&srv->state_mu);
            dcp_buf_free(&peer_b64);
            return;
        }
        dcp_rpc_sj_token_t *tok = NULL;
        for (size_t i = 0; i < acc->sj_token_count; i++) {
            if (acc->sj_tokens[i].active && strcmp(acc->sj_tokens[i].auth, sj_auth) == 0) {
                tok = &acc->sj_tokens[i];
                break;
            }
        }
        if (!tok) {
            pthread_mutex_unlock(&srv->state_mu);
            dcp_buf_free(&peer_b64);
            return;
        }
        dcp_rpc_contact_t *ct = dcp_rpc_upsert_contact(acc, from_addr, from_name, true);
        if (ct) {
            if (from_name[0]) dcp_copy_str(ct->auth_name, sizeof(ct->auth_name), from_name);
            ct->pubkey = peer_pub;
            ct->has_pubkey = true;
            ct->verified = true;
            ct->last_seen = (int64_t)time(NULL);
            dcp_buf_clear(&ct->pubkey_b64);
            dcp_buf_append_str(&ct->pubkey_b64, dcp_buf_cstr(&peer_b64));
        }
        dcp_rpc_chat_t *ch = NULL;
        if (tok->chat_id > 0U) {
            ch = dcp_rpc_find_chat(acc, tok->chat_id);
            if (ch && ct && ch->member_count < DCP_RPC_MAX_MEMBERS) {
                bool has = false;
                for (size_t j = 0; j < ch->member_count; j++) if (ch->members[j] == ct->id) has = true;
                if (!has) ch->members[ch->member_count++] = ct->id;
            }
        } else if (ct) {
            ch = dcp_rpc_find_dm_chat(acc, ct->id);
            if (!ch) {
                ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE, ct->name[0] ? ct->name : ct->addr);
                if (ch) { ch->members[0] = ct->id; ch->member_count = 1U; ch->is_encrypted = true; }
            }
        }
        uint32_t cid = ch ? ch->id : 0U;
        uint32_t uid = ct ? ct->id : 0U;
        bool is_group_tok = (tok->chat_id > 0U && ch && ch->grpid[0] != '\0');
        char c_grpid[128] = { 0 }, c_gname[256] = { 0 };
        if (is_group_tok) {
            dcp_copy_str(c_grpid, sizeof(c_grpid), ch->grpid);
            dcp_copy_str(c_gname, sizeof(c_gname), ch->name);
        }
        char reply_mid[128], name[128];
        dcp_create_uuid_mid(&srv->rng, reply_mid, sizeof(reply_mid));
        dcp_rpc_transport_t tr = acc->transports[0];
        const char *dn = dcp_rpc_get_cfg(acc, "displayname");
        dcp_copy_str(name, sizeof(name), (dn && dn[0]) ? dn : tr.addr);
        dcp_buf_t self_ac;
        dcp_buf_init(&self_ac);
        build_self_ac_header(acc, &self_ac);
        dcp_pgp_pubkey_t recips[2] = { peer_pub, acc->self_key.pub };
        dcp_rpc_save_account(srv, acc);

        int64_t now = (int64_t)time(NULL);
        char date_s[64];
        dcp_format_rfc2822_utc(now, date_s, sizeof(date_s));
        const char *cstep = is_group_tok ? "vg-member-added" : "vc-contact-confirm";
        char extra_g[768] = { 0 };
        if (is_group_tok) {
            snprintf(extra_g, sizeof(extra_g),
                     "Chat-Group-ID: %s\r\nChat-Group-Name: %s\r\nChat-Group-Member-Added: %s\r\n",
                     c_grpid, c_gname, from_addr);
        }
        dcp_buf_t inner, armored, raw;
        dcp_buf_init(&inner);
        dcp_buf_init(&armored);
        dcp_buf_init(&raw);
        dcp_buf_append_printf(&inner,
            "From: %s <%s>\r\n"
            "HP-Outer: From: %s\r\n"
            "HP-Outer: Date: %s\r\n"
            "Message-ID: <%s>\r\n"
            "HP-Outer: Message-ID: <%s>\r\n"
            "Autocrypt: %s\r\n"
            "HP-Outer: Subject: [...]\r\n"
            "Subject: Secure-Join\r\n"
            "HP-Outer: To: \"hidden-recipients\": ;\r\n"
            "To: %s\r\n"
            "Date: %s\r\n"
            "Chat-Version: 1.0\r\n"
            "%s"
            "Secure-Join: %s\r\n"
            "Content-Type: text/plain; charset=utf-8; protected-headers=\"v1\"; hp=\"cipher\"\r\n\r\n"
            "Secure-Join: %s\r\n",
            name, tr.addr, tr.addr, date_s, reply_mid, reply_mid,
            dcp_buf_cstr(&self_ac), from_addr, date_s, extra_g, cstep, cstep);
        dcp_status_t rc = dcp_openpgp_asym_encrypt(inner.data, inner.len, recips, 2U, &acc->self_key, false, &armored);
        pthread_mutex_unlock(&srv->state_mu);

        if (rc == DCP_OK && wrap_pgp_mime(tr.addr, reply_mid, now, dcp_buf_cstr(&armored), &raw) == DCP_OK) {
            char err[256] = { 0 };
            fprintf(stderr, "[rpc] inviter sending %s -> %s\n", cstep, from_addr);
            dcp_net_smtp_send(tr.smtp_server, tr.smtp_port ? tr.smtp_port : 465U,
                              tr.smtp_user[0] ? tr.smtp_user : tr.addr,
                              tr.smtp_password[0] ? tr.smtp_password : tr.password,
                              tr.addr, from_addr, dcp_buf_cstr(&raw), raw.len, err, sizeof(err));
        }
        dcp_buf_free(&self_ac);
        dcp_buf_free(&peer_b64);
        dcp_buf_free(&inner);
        dcp_buf_free(&armored);
        dcp_buf_free(&raw);

        char ev[256];
        snprintf(ev, sizeof(ev),
                 "{\"kind\":\"SecurejoinInviterProgress\",\"contactId\":%u,\"chatId\":%u,\"chatType\":\"%s\",\"progress\":1000}",
                 uid, cid, is_group_tok ? "Group" : "Single");
        dcp_rpc_emit_event(srv, acc_id, ev);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        return;
    }

    /* --- 4. JOINER SIDE: vc-contact-confirm / vg-member-added --- */
    if (dcp_strcasecmp(sj_step, "vc-contact-confirm") == 0 || dcp_strcasecmp(sj_step, "vg-member-added") == 0) {
        uint32_t contact_id = 0, chat_id = 0;
        uint32_t queued_msgs[16];
        size_t qcnt = 0;
        pthread_mutex_lock(&srv->state_mu);
        dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
        if (acc) {
            for (size_t i = 0; i < acc->sj_pending_count; i++) {
                if (acc->sj_pending[i].active && dcp_strcasecmp(acc->sj_pending[i].peer_addr, from_addr) == 0) {
                    acc->sj_pending[i].stage = 3;
                    acc->sj_pending[i].active = false;
                    contact_id = acc->sj_pending[i].contact_id;
                    chat_id = acc->sj_pending[i].chat_id;
                    dcp_rpc_contact_t *ct = dcp_rpc_find_contact(acc, contact_id);
                    if (ct) {
                        ct->verified = true;
                        if (from_name[0]) dcp_copy_str(ct->auth_name, sizeof(ct->auth_name), from_name);
                        ct->last_seen = (int64_t)time(NULL);
                    }
                    dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, chat_id);
                    if (ch) {
                        ch->is_encrypted = true;
                        if (ch->type == DCP_RPC_CHAT_IN_BROADCAST || ch->type == DCP_RPC_CHAT_GROUP) {
                            bool has_self = false;
                            for (size_t j = 0; j < ch->member_count; j++) if (ch->members[j] == 1U) has_self = true;
                            if (!has_self && ch->member_count < DCP_RPC_MAX_MEMBERS) ch->members[ch->member_count++] = 1U;
                        }
                    }
                    break;
                }
            }
            for (size_t i = 0; i < acc->msg_count && qcnt < 16U; i++) {
                if (!acc->msgs[i].deleted && acc->msgs[i].needs_smtp_send && acc->msgs[i].chat_id == chat_id) {
                    queued_msgs[qcnt++] = acc->msgs[i].id;
                }
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);

        for (size_t i = 0; i < qcnt; i++) {
            char err[256] = { 0 };
            dcp_rpc_io_send_chat_msg(srv, acc_id, queued_msgs[i], NULL, err, sizeof(err));
        }

        char ev[128];
        snprintf(ev, sizeof(ev), "{\"kind\":\"SecurejoinJoinerProgress\",\"contactId\":%u,\"progress\":1000}", contact_id);
        dcp_rpc_emit_event(srv, acc_id, ev);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        return;
    }

    /* --- 5. REGULAR INCOMING MESSAGES (Edit / Delete / Reaction / Text) --- */
    dcp_buf_t body_text;
    dcp_buf_init(&body_text);
    extract_mime_text_body(plain, &body_text);

    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc) { pthread_mutex_unlock(&srv->state_mu); dcp_buf_free(&body_text); return; }

    /* Skip our own echoed messages */
    if (acc->transport_count > 0U && dcp_strcasecmp(from_addr, acc->transports[0].addr) == 0) {
        pthread_mutex_unlock(&srv->state_mu);
        dcp_buf_free(&body_text);
        return;
    }
    /* Deduplicate by Message-ID */
    if (mid[0] && dcp_rpc_find_msg_by_mid(acc, mid) != NULL) {
        pthread_mutex_unlock(&srv->state_mu);
        dcp_buf_free(&body_text);
        return;
    }

    dcp_rpc_contact_t *sender = dcp_rpc_upsert_contact(acc, from_addr, from_name, dec->was_encrypted);
    if (!sender) { pthread_mutex_unlock(&srv->state_mu); dcp_buf_free(&body_text); return; }
    if (from_name[0]) dcp_copy_str(sender->auth_name, sizeof(sender->auth_name), from_name);
    sender->last_seen = (int64_t)time(NULL);
    if (ac_hdr[0]) {
        dcp_buf_t kb64;
        dcp_buf_init(&kb64);
        dcp_pgp_pubkey_t pk;
        if (extract_ac_keydata(ac_hdr, &kb64) && dcp_openpgp_parse_autocrypt_key(dcp_buf_cstr(&kb64), &pk) == DCP_OK) {
            sender->pubkey = pk;
            sender->has_pubkey = true;
            dcp_buf_clear(&sender->pubkey_b64);
            dcp_buf_append_str(&sender->pubkey_b64, dcp_buf_cstr(&kb64));
        }
        dcp_buf_free(&kb64);
    }

    /* Handle Chat-Edit (DCP-0015: strip > topquote lines and leading "✏️" EDITED_PREFIX) */
    if (chat_edit[0]) {
        char tmid[160];
        strip_angle_brackets(chat_edit, tmid, sizeof(tmid));
        dcp_rpc_msg_t *tm = dcp_rpc_find_msg_by_mid(acc, tmid);
        if (tm) {
            const char *ep = dcp_buf_cstr(&body_text);
            /* Skip leading > topquote lines */
            while (*ep == '>') {
                const char *nl = strchr(ep, '\n');
                if (!nl) { ep += strlen(ep); break; }
                ep = nl + 1;
            }
            while (*ep == '\r' || *ep == '\n') ep++;
            /* Strip exact EDITED_PREFIX "✏️" (U+270F U+FE0F = E2 9C 8F EF B8 8F) */
            if (strncmp(ep, "\xE2\x9C\x8F\xEF\xB8\x8F", 6U) == 0) {
                ep += 6;
            } else if (strncmp(ep, "\xE2\x9C\x8F", 3U) == 0 || strncmp(ep, "\xE2\x9C\x8E", 3U) == 0) {
                ep += 3;
                if (*ep == ' ') ep++;
            }
            free(tm->text);
            tm->text = strdup(ep);
            tm->is_edited = true;
            uint32_t cid = tm->chat_id, mid_num = tm->id;
            dcp_rpc_save_account(srv, acc);
            pthread_mutex_unlock(&srv->state_mu);
            char ev[128];
            snprintf(ev, sizeof(ev), "{\"kind\":\"MsgsChanged\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
            dcp_rpc_emit_event(srv, acc_id, ev);
            dcp_buf_free(&body_text);
            return;
        }
    }

    /* Handle Chat-Delete */
    if (chat_del[0]) {
        char tmid[160];
        strip_angle_brackets(chat_del, tmid, sizeof(tmid));
        dcp_rpc_msg_t *tm = dcp_rpc_find_msg_by_mid(acc, tmid);
        if (tm) {
            tm->deleted = true;
            uint32_t cid = tm->chat_id, mid_num = tm->id;
            dcp_rpc_save_account(srv, acc);
            pthread_mutex_unlock(&srv->state_mu);
            char ev[128];
            snprintf(ev, sizeof(ev), "{\"kind\":\"MsgDeleted\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
            dcp_rpc_emit_event(srv, acc_id, ev);
            dcp_buf_free(&body_text);
            return;
        }
    }

    /* Handle RFC 9078 / DCP-0016 Reaction (Content-Disposition: reaction or Chat-Content: reaction) */
    bool is_reaction = (dcp_strcasecmp(chat_content, "reaction") == 0) ||
                       (dcp_strcasestr(content_disp, "reaction") != NULL) ||
                       (dcp_strcasestr(plain, "Content-Disposition: reaction") != NULL);
    if (is_reaction && irt[0]) {
        dcp_rpc_msg_t *tm = dcp_rpc_find_msg_by_mid(acc, irt);
        if (tm) {
            const char *em = dcp_buf_cstr(&body_text);
            /* Trim whitespace */
            while (*em == ' ' || *em == '\t' || *em == '\r' || *em == '\n') em++;
            /* Update or insert reaction for sender->id */
            size_t found_r = SIZE_MAX;
            for (size_t i = 0; i < tm->reaction_count; i++) {
                if (tm->reactions[i].contact_id == sender->id) { found_r = i; break; }
            }
            if (!em[0]) {
                if (found_r != SIZE_MAX) {
                    memmove(&tm->reactions[found_r], &tm->reactions[found_r + 1U],
                            (tm->reaction_count - found_r - 1U) * sizeof(dcp_rpc_reaction_t));
                    tm->reaction_count--;
                }
            } else if (found_r != SIZE_MAX) {
                dcp_copy_str(tm->reactions[found_r].emoji, sizeof(tm->reactions[0].emoji), em);
            } else if (tm->reaction_count < DCP_RPC_MAX_REACTIONS) {
                tm->reactions[tm->reaction_count].contact_id = sender->id;
                dcp_copy_str(tm->reactions[tm->reaction_count].emoji, sizeof(tm->reactions[0].emoji), em);
                tm->reaction_count++;
            }
            uint32_t cid = tm->chat_id, mid_num = tm->id, uid = sender->id;
            dcp_rpc_save_account(srv, acc);
            pthread_mutex_unlock(&srv->state_mu);
            char ev[160];
            snprintf(ev, sizeof(ev),
                     "{\"kind\":\"ReactionsChanged\",\"chatId\":%u,\"msgId\":%u,\"contactId\":%u}",
                     cid, mid_num, uid);
            dcp_rpc_emit_event(srv, acc_id, ev);
            dcp_buf_free(&body_text);
            return;
        }
    }

    /* Route regular message into group or 1:1 chat */
    dcp_rpc_chat_t *ch = NULL;
    if (grpid[0]) {
        ch = dcp_rpc_find_chat_by_grpid(acc, grpid);
        if (!ch) {
            ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_GROUP, grpname[0] ? grpname : "Group");
            if (ch) {
                dcp_copy_str(ch->grpid, sizeof(ch->grpid), grpid);
                ch->is_encrypted = dec->was_encrypted;
                ch->members[0] = 1U;
                ch->members[1] = sender->id;
                ch->member_count = 2U;
            }
        }
    } else {
        ch = dcp_rpc_find_dm_chat(acc, sender->id);
        if (!ch) {
            ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE,
                                     sender->name[0] ? sender->name : (sender->auth_name[0] ? sender->auth_name : sender->addr));
            if (ch) {
                ch->members[0] = sender->id;
                ch->member_count = 1U;
                ch->is_encrypted = dec->was_encrypted;
            }
        }
    }
    if (!ch) { pthread_mutex_unlock(&srv->state_mu); dcp_buf_free(&body_text); return; }

    dcp_rpc_msg_t *m = dcp_rpc_append_msg(acc, ch->id, sender->id, dcp_buf_cstr(&body_text));
    uint32_t cid = ch->id, mid_num = m ? m->id : 0U;
    if (m) {
        dcp_copy_str(m->rfc724_mid, sizeof(m->rfc724_mid), mid);
        m->show_padlock = dec->was_encrypted;
        m->state = 10U; /* InFresh */
        dcp_rpc_save_account(srv, acc);
    }
    pthread_mutex_unlock(&srv->state_mu);
    dcp_buf_free(&body_text);

    if (mid_num > 0U) {
        char ev[160];
        snprintf(ev, sizeof(ev), "{\"kind\":\"IncomingMsg\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
        dcp_rpc_emit_event(srv, acc_id, ev);
        snprintf(ev, sizeof(ev), "{\"kind\":\"MsgsChanged\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
        dcp_rpc_emit_event(srv, acc_id, ev);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
    }
}

void dcp_rpc_io_poll_account_once(dcp_rpc_server_t *srv, uint32_t acc_id) {
    pthread_mutex_lock(&srv->state_mu);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc || !acc->configured || !acc->has_key || acc->transport_count == 0U ||
        acc->transports[0].imap_server[0] == '\0') {
        pthread_mutex_unlock(&srv->state_mu);
        return;
    }
    dcp_rpc_transport_t tr = acc->transports[0];
    uint32_t min_uid = acc->last_uid;
    /* Collect all possible symmetric secrets (active joiner pendings + active inviter tokens) */
    char secrets[DCP_RPC_MAX_SJ_PENDING + DCP_RPC_MAX_SJ_TOKENS][256];
    const char *secret_ptrs[DCP_RPC_MAX_SJ_PENDING + DCP_RPC_MAX_SJ_TOKENS];
    size_t scnt = 0;
    for (size_t i = 0; i < acc->sj_pending_count; i++) {
        if (acc->sj_pending[i].active && acc->sj_pending[i].secret[0]) {
            dcp_copy_str(secrets[scnt], 256U, acc->sj_pending[i].secret);
            secret_ptrs[scnt] = secrets[scnt];
            scnt++;
        }
    }
    for (size_t i = 0; i < acc->sj_token_count; i++) {
        if (acc->sj_tokens[i].active && acc->sj_tokens[i].auth[0]) {
            dcp_sj_derive_v3_secret(acc->self_key.pub.fpr_hex, acc->sj_tokens[i].auth, secrets[scnt], 256U);
            secret_ptrs[scnt] = secrets[scnt];
            scnt++;
        }
    }
    /* Copy own keypair metadata for decrypt (small, safe outside lock) */
    dcp_pgp_keypair_t key_copy;
    memset(&key_copy, 0, sizeof(key_copy));
    key_copy.pub = acc->self_key.pub;
    memcpy(key_copy.primary_priv, acc->self_key.primary_priv, 32U);
    memcpy(key_copy.subkey_priv, acc->self_key.subkey_priv, 32U);
    pthread_mutex_unlock(&srv->state_mu);

    dcp_imap_msg_t msgs[32];
    size_t cnt = 0;
    char err[256] = { 0 };
    if (dcp_net_imap_fetch_since(tr.imap_server, tr.imap_port ? tr.imap_port : 993U,
                                 tr.imap_user[0] ? tr.imap_user : tr.addr, tr.password,
                                 min_uid, msgs, 32U, &cnt, err, sizeof(err)) != DCP_OK) {
        return;
    }

    uint32_t max_uid = min_uid;
    for (size_t i = 0; i < cnt; i++) {
        if (msgs[i].uid > max_uid) max_uid = msgs[i].uid;
        const char *armor = strstr(dcp_buf_cstr(&msgs[i].raw_rfc5322), "-----BEGIN PGP MESSAGE-----");
        if (armor) {
            dcp_pgp_dec_info_t dec;
            dcp_pgp_dec_info_init(&dec);
            if (dcp_openpgp_decrypt(armor, &key_copy, scnt > 0U ? secret_ptrs : NULL, scnt,
                                    NULL, 0U, &dec) == DCP_OK) {
                process_decrypted_mail(srv, acc_id, &dec);
            }
            dcp_pgp_dec_info_free(&dec);
        }
        dcp_imap_msg_free(&msgs[i]);
    }

    if (max_uid > min_uid) {
        pthread_mutex_lock(&srv->state_mu);
        acc = dcp_rpc_find_account(srv, acc_id);
        if (acc && max_uid > acc->last_uid) {
            acc->last_uid = max_uid;
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
    }
}

static void *io_poller_main(void *arg) {
    dcp_rpc_server_t *srv = (dcp_rpc_server_t *)arg;
    for (;;) {
        for (int i = 0; i < 20; i++) {
            pthread_mutex_lock(&srv->state_mu);
            bool stop = srv->shutting_down;
            pthread_mutex_unlock(&srv->state_mu);
            if (stop) return NULL;
            struct timespec ts = { 0, 100000000L }; /* 100ms */
            nanosleep(&ts, NULL);
        }

        uint32_t poll_ids[DCP_RPC_MAX_ACCOUNTS];
        size_t n = 0;
        pthread_mutex_lock(&srv->state_mu);
        if (srv->shutting_down) { pthread_mutex_unlock(&srv->state_mu); return NULL; }
        for (size_t i = 0; i < srv->account_count; i++) {
            dcp_rpc_account_t *a = srv->accounts[i];
            if (!a || !a->active || !a->configured || a->transport_count == 0U ||
                a->transports[0].imap_server[0] == '\0') continue;
            bool has_pending_sj = false;
            for (size_t j = 0; j < a->sj_pending_count; j++) {
                if (a->sj_pending[j].active) { has_pending_sj = true; break; }
            }
            if (a->io_running || has_pending_sj || a->sj_token_count > 0U) {
                poll_ids[n++] = a->id;
            }
        }
        pthread_mutex_unlock(&srv->state_mu);

        for (size_t i = 0; i < n; i++) {
            dcp_rpc_io_poll_account_once(srv, poll_ids[i]);
        }
    }
}

void dcp_rpc_io_start_thread(dcp_rpc_server_t *srv) {
    if (srv->io_thread_started) return;
    if (pthread_create(&srv->io_thread, NULL, io_poller_main, srv) == 0) {
        srv->io_thread_started = true;
    }
}

void dcp_rpc_io_stop_thread(dcp_rpc_server_t *srv) {
    pthread_mutex_lock(&srv->state_mu);
    srv->shutting_down = true;
    pthread_mutex_unlock(&srv->state_mu);
    pthread_mutex_lock(&srv->ev_mu);
    pthread_cond_broadcast(&srv->ev_cv);
    pthread_mutex_unlock(&srv->ev_mu);
    if (srv->io_thread_started) {
        pthread_join(srv->io_thread, NULL);
        srv->io_thread_started = false;
    }
}
