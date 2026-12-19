/**
 * @file dcp_jsonrpc.c
 * @brief Complete Delta Chat & DeltaGram compatible JSON-RPC 2.0 server
 *        dispatcher and multi-threaded stdio runner.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_jsonrpc.h"
#include "dcp_color.h"
#include "dcp_crypto.h"
#include "dcp_json.h"
#include "dcp_net.h"
#include "dcp_qr.h"
#include "dcp_qr_svg.h"
#include "dcp_securejoin.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* -------------------------------------------------------------------------- */
/* Param extraction & JSON-RPC framing helpers                                */
/* -------------------------------------------------------------------------- */

static const dcp_json_val_t *p_at(const dcp_json_val_t *params, size_t idx) {
    if (!params || params->type != DCP_JSON_ARRAY || idx >= params->u.arr.len) return NULL;
    return params->u.arr.items[idx];
}

static uint32_t p_u32(const dcp_json_val_t *params, size_t idx, uint32_t def) {
    const dcp_json_val_t *v = p_at(params, idx);
    return (v && v->type == DCP_JSON_NUMBER) ? (uint32_t)v->u.number : def;
}

static const char *p_str(const dcp_json_val_t *params, size_t idx) {
    const dcp_json_val_t *v = p_at(params, idx);
    return (v && v->type == DCP_JSON_STRING) ? v->u.str : NULL;
}

static bool p_bool(const dcp_json_val_t *params, size_t idx, bool def) {
    const dcp_json_val_t *v = p_at(params, idx);
    return (v && v->type == DCP_JSON_BOOL) ? v->u.boolean : def;
}

static dcp_status_t rpc_ok(dcp_buf_t *out, int64_t id, const char *result_json) {
    dcp_buf_clear(out);
    return dcp_buf_append_printf(out, "{\"jsonrpc\":\"2.0\",\"id\":%" PRId64 ",\"result\":%s}", id, result_json);
}

static dcp_status_t rpc_err(dcp_buf_t *out, int64_t id, int code, const char *msg) {
    dcp_buf_clear(out);
    dcp_buf_append_printf(out, "{\"jsonrpc\":\"2.0\",\"id\":%" PRId64 ",\"error\":{\"code\":%d,\"message\":", id, code);
    dcp_json_write_str(out, msg ? msg : "Error");
    return dcp_buf_append_str(out, "}}");
}

static void write_stdout_line(dcp_rpc_server_t *srv, const char *line, size_t len) {
    pthread_mutex_lock(&srv->stdout_mu);
    fwrite(line, 1U, len, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    pthread_mutex_unlock(&srv->stdout_mu);
}

static void make_random_token(dcp_rng_t *rng, char *out, size_t len) {
    static const char ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for (size_t i = 0; i < len; i++) {
        out[i] = ALPHA[dcp_rng_next_u64(rng) % 64U];
    }
    out[len] = '\0';
}

/* -------------------------------------------------------------------------- */
/* Server Lifecycle                                                           */
/* -------------------------------------------------------------------------- */

void dcp_rpc_server_init(dcp_rpc_server_t *srv, const char *accounts_dir) {
    memset(srv, 0, sizeof(*srv));
    dcp_copy_str(srv->accounts_dir, sizeof(srv->accounts_dir),
                 (accounts_dir && accounts_dir[0]) ? accounts_dir : "accounts");
    srv->next_account_id = 1U;
    dcp_rng_seed(&srv->rng, (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 16) ^ 0xD17AC4A7ULL);
    pthread_mutex_init(&srv->state_mu, NULL);
    pthread_mutex_init(&srv->stdout_mu, NULL);
    pthread_mutex_init(&srv->ev_mu, NULL);
    pthread_cond_init(&srv->ev_cv, NULL);
    dcp_rpc_load_all(srv);
    dcp_rpc_io_start_thread(srv);
}

void dcp_rpc_server_free(dcp_rpc_server_t *srv) {
    if (!srv) return;
    dcp_rpc_io_stop_thread(srv);
    for (size_t i = 0; i < srv->account_count; i++) {
        dcp_rpc_account_free(srv->accounts[i]);
        srv->accounts[i] = NULL;
    }
    srv->account_count = 0U;
    pthread_cond_destroy(&srv->ev_cv);
    pthread_mutex_destroy(&srv->ev_mu);
    pthread_mutex_destroy(&srv->stdout_mu);
    pthread_mutex_destroy(&srv->state_mu);
}

/* -------------------------------------------------------------------------- */
/* Synchronous/Local Method Helpers                                           */
/* -------------------------------------------------------------------------- */

static void ensure_acc_has_key_and_addr(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc, const char *addr) {
    if (addr && addr[0] && !acc->has_key) {
        if (dcp_openpgp_keygen(addr, addr, (uint32_t)time(NULL), &acc->self_key) == DCP_OK) {
            acc->has_key = true;
        }
    }
    if (addr && addr[0] && acc->transport_count == 0U) {
        acc->transport_count = 1U;
        memset(&acc->transports[0], 0, sizeof(acc->transports[0]));
        dcp_copy_str(acc->transports[0].addr, sizeof(acc->transports[0].addr), addr);
    }
    if (addr && addr[0]) {
        acc->configured = true;
        dcp_rpc_ensure_device_chat(srv, acc);
    }
}

static dcp_rpc_msg_t *create_msg_from_data(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc,
                                           uint32_t chat_id, uint32_t from_id,
                                           const dcp_json_val_t *data) {
    const char *text = dcp_json_get_str(data, "text");
    const char *html = dcp_json_get_str(data, "html");
    const char *vt = dcp_json_get_str(data, "viewtype");
    const char *file = dcp_json_get_str(data, "file");
    const char *fname = dcp_json_get_str(data, "filename");
    const char *osn = dcp_json_get_str(data, "overrideSenderName");
    const char *qtext = dcp_json_get_str(data, "quotedText");
    int64_t qmid = 0;
    dcp_json_get_i64(data, "quotedMessageId", &qmid);

    dcp_rpc_msg_t *m = dcp_rpc_append_msg(acc, chat_id, from_id, text ? text : "");
    if (!m) return NULL;
    dcp_create_uuid_mid(&srv->rng, m->rfc724_mid, sizeof(m->rfc724_mid));

    dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, chat_id);
    m->show_padlock = (ch && ch->is_encrypted);
    if (html && html[0]) m->html = strdup(html);
    if (osn && osn[0]) dcp_copy_str(m->override_sender_name, sizeof(m->override_sender_name), osn);
    if (qmid > 0) m->quote_msg_id = (uint32_t)qmid;
    if (qtext && qtext[0]) dcp_copy_str(m->quote_text, sizeof(m->quote_text), qtext);

    if (file && file[0]) {
        char dest[512] = { 0 };
        uint64_t bytes = 0;
        if (dcp_rpc_copy_file_to_blobs(srv, acc->id, file, fname, dest, sizeof(dest), &bytes)) {
            dcp_copy_str(m->file, sizeof(m->file), dest);
            m->file_bytes = bytes;
            const char *base = (fname && fname[0]) ? fname : strrchr(dest, '/');
            if (base && *base == '/') base++;
            dcp_copy_str(m->file_name, sizeof(m->file_name), base ? base : "");
        } else {
            dcp_copy_str(m->file, sizeof(m->file), file);
            const char *base = (fname && fname[0]) ? fname : strrchr(file, '/');
            if (base && *base == '/') base++;
            dcp_copy_str(m->file_name, sizeof(m->file_name), base ? base : "");
        }
        char auto_vt[32], auto_mime[128];
        dcp_rpc_detect_viewtype(m->file, auto_vt, sizeof(auto_vt), auto_mime, sizeof(auto_mime));
        dcp_copy_str(m->view_type, sizeof(m->view_type), (vt && vt[0]) ? vt : auto_vt);
        dcp_copy_str(m->file_mime, sizeof(m->file_mime), auto_mime);

        if (strcmp(m->view_type, "Vcard") == 0 && m->file[0]) {
            FILE *vf = fopen(m->file, "rb");
            if (vf) {
                fseek(vf, 0, SEEK_END);
                long sz = ftell(vf);
                fseek(vf, 0, SEEK_SET);
                if (sz > 0 && sz < 4 * 1024 * 1024) {
                    char *vbuf = (char *)malloc((size_t)sz + 1U);
                    if (vbuf) {
                        size_t nr = fread(vbuf, 1U, (size_t)sz, vf);
                        vbuf[nr] = '\0';
                        if (dcp_rpc_parse_vcard_str(vbuf, m->vcard_addr, sizeof(m->vcard_addr),
                                                    m->vcard_name, sizeof(m->vcard_name),
                                                    &m->vcard_key_b64, &m->vcard_photo_b64, &m->vcard_ts)) {
                            m->has_vcard = true;
                            uint32_t rgb = dcp_color_str_to_color(m->vcard_addr);
                            snprintf(m->vcard_color, sizeof(m->vcard_color), "#%06x", (unsigned int)(rgb & 0xFFFFFFU));
                        }
                        free(vbuf);
                    }
                }
                fclose(vf);
            }
        }
    } else if (vt && vt[0]) {
        dcp_copy_str(m->view_type, sizeof(m->view_type), vt);
    }

    const dcp_json_val_t *loc = dcp_json_get(data, "location");
    if (loc && loc->type == DCP_JSON_ARRAY && loc->u.arr.len >= 2U &&
        loc->u.arr.items[0]->type == DCP_JSON_NUMBER && loc->u.arr.items[1]->type == DCP_JSON_NUMBER) {
        m->has_location = true;
        m->lat = loc->u.arr.items[0]->u.number;
        m->lon = loc->u.arr.items[1]->u.number;
    }
    return m;
}

static void build_chat_qr(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc,
                          const dcp_rpc_chat_t *ch, dcp_buf_t *out_qr) {
    char inv[32], auth[32];
    make_random_token(&srv->rng, inv, 22U);
    make_random_token(&srv->rng, auth, 22U);
    if (acc->sj_token_count < DCP_RPC_MAX_SJ_TOKENS) {
        dcp_rpc_sj_token_t *tok = &acc->sj_tokens[acc->sj_token_count++];
        memset(tok, 0, sizeof(*tok));
        tok->active = true;
        tok->chat_id = ch ? ch->id : 0U;
        dcp_copy_str(tok->inv, sizeof(tok->inv), inv);
        dcp_copy_str(tok->auth, sizeof(tok->auth), auth);
        if (ch) dcp_copy_str(tok->grpid, sizeof(tok->grpid), ch->grpid);
    }

    const char *addr = (acc->transport_count > 0U) ? acc->transports[0].addr : dcp_rpc_get_cfg(acc, "configured_addr");
    if (!addr || !addr[0]) addr = "user@localhost";
    ensure_acc_has_key_and_addr(srv, acc, addr);
    const char *dn = dcp_rpc_get_cfg(acc, "displayname");
    const char *fpr = acc->has_key ? acc->self_key.pub.fpr_hex : "0000000000000000000000000000000000000000";

    dcp_buf_t pa, pn, pg;
    dcp_buf_init(&pa);
    dcp_buf_init(&pn);
    dcp_buf_init(&pg);
    dcp_percent_encode(addr, false, false, &pa);
    dcp_percent_encode(dn ? dn : "", false, true, &pn);

    dcp_buf_clear(out_qr);
    dcp_buf_append_printf(out_qr, "https://i.delta.chat/#%s&v=3&i=%s&s=%s&a=%s&n=%s",
                          fpr, inv, auth, dcp_buf_cstr(&pa), dcp_buf_cstr(&pn));
    if (ch && ch->type == DCP_RPC_CHAT_OUT_BROADCAST) {
        dcp_percent_encode(ch->name, false, true, &pg);
        dcp_buf_append_printf(out_qr, "&x=%s&b=%s", ch->grpid, dcp_buf_cstr(&pg));
    } else if (ch && ch->type == DCP_RPC_CHAT_GROUP) {
        dcp_percent_encode(ch->name, false, true, &pg);
        dcp_buf_append_printf(out_qr, "&x=%s&g=%s", ch->grpid, dcp_buf_cstr(&pg));
    }
    dcp_buf_free(&pa);
    dcp_buf_free(&pn);
    dcp_buf_free(&pg);
}

static void format_vcard_for_contacts(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc,
                                      const dcp_json_val_t *ids, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!ids || ids->type != DCP_JSON_ARRAY) return;
    for (size_t i = 0; i < ids->u.arr.len; i++) {
        if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
        uint32_t cid = (uint32_t)ids->u.arr.items[i]->u.number;
        const char *addr = "";
        const char *name = "";
        const char *key_b64 = NULL;
        dcp_buf_t self_k;
        dcp_buf_init(&self_k);
        if (cid == 1U) {
            addr = (acc->transport_count > 0U) ? acc->transports[0].addr : dcp_rpc_get_cfg(acc, "configured_addr");
            if (!addr) addr = "";
            ensure_acc_has_key_and_addr(srv, acc, addr);
            name = dcp_rpc_get_cfg(acc, "displayname");
            if (!name || !name[0]) name = addr;
            if (acc->has_key) {
                dcp_b64_encode(acc->self_key.tpk_bin.data, acc->self_key.tpk_bin.len, false, true, &self_k);
                key_b64 = dcp_buf_cstr(&self_k);
            }
        } else {
            dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, cid);
            if (!c) { dcp_buf_free(&self_k); continue; }
            addr = c->addr;
            name = c->auth_name[0] ? c->auth_name : (c->name[0] ? c->name : c->addr);
            if (c->pubkey_b64.len > 0U) key_b64 = dcp_buf_cstr(&c->pubkey_b64);
        }
        dcp_buf_append_printf(out, "BEGIN:VCARD\r\nVERSION:4.0\r\nEMAIL:%s\r\nFN:%s\r\n", addr, name);
        if (key_b64 && key_b64[0]) {
            dcp_buf_append_printf(out, "KEY:data:application/pgp-keys;base64,%s\r\n", key_b64);
        }
        dcp_buf_append_str(out, "END:VCARD\r\n");
        dcp_buf_free(&self_k);
    }
}

static void import_vcard_text(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc,
                              const char *text, dcp_buf_t *out_ids_json) {
    dcp_buf_clear(out_ids_json);
    dcp_buf_append_char(out_ids_json, '[');
    bool first = true;
    const char *p = text;
    while (p && (p = dcp_strcasestr(p, "BEGIN:VCARD")) != NULL) {
        const char *end = dcp_strcasestr(p, "END:VCARD");
        size_t len = end ? (size_t)((end + 9) - p) : strlen(p);
        char *chunk = (char *)malloc(len + 1U);
        if (!chunk) break;
        memcpy(chunk, p, len);
        chunk[len] = '\0';

        char addr[256], name[128];
        char *kb64 = NULL, *pb64 = NULL;
        int64_t ts = 0;
        if (dcp_rpc_parse_vcard_str(chunk, addr, sizeof(addr), name, sizeof(name), &kb64, &pb64, &ts)) {
            dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, addr, name, kb64 != NULL);
            if (c) {
                if (name[0] && !c->auth_name[0]) dcp_copy_str(c->auth_name, sizeof(c->auth_name), name);
                if (kb64 && kb64[0]) {
                    dcp_pgp_pubkey_t pk;
                    if (dcp_openpgp_parse_autocrypt_key(kb64, &pk) == DCP_OK) {
                        c->pubkey = pk;
                        c->has_pubkey = true;
                        c->is_key_contact = true;
                        dcp_buf_clear(&c->pubkey_b64);
                        dcp_buf_append_str(&c->pubkey_b64, kb64);
                    }
                }
                if (pb64 && pb64[0]) {
                    dcp_buf_t raw_img;
                    dcp_buf_init(&raw_img);
                    if (dcp_b64_decode(pb64, strlen(pb64), false, &raw_img) == DCP_OK && raw_img.len > 0U) {
                        char blob_dir[768], ppath[1024];
                        dcp_rpc_ensure_account_dirs(srv, acc->id, blob_dir, sizeof(blob_dir));
                        snprintf(ppath, sizeof(ppath), "%s/contact-%u-avatar.jpg", blob_dir, c->id);
                        FILE *pf = fopen(ppath, "wb");
                        if (pf) {
                            fwrite(raw_img.data, 1U, raw_img.len, pf);
                            fclose(pf);
                            dcp_copy_str(c->profile_image, sizeof(c->profile_image), ppath);
                        }
                    }
                    dcp_buf_free(&raw_img);
                }
                if (!first) dcp_buf_append_char(out_ids_json, ',');
                dcp_buf_append_printf(out_ids_json, "%u", c->id);
                first = false;
            }
        }
        free(kb64);
        free(pb64);
        free(chunk);
        p = end ? (end + 9) : NULL;
    }
    dcp_buf_append_char(out_ids_json, ']');
}

/* -------------------------------------------------------------------------- */
/* Main JSON-RPC 2.0 Method Dispatch                                          */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_rpc_handle_line(dcp_rpc_server_t *srv, const char *json_line, dcp_buf_t *out_response) {
    dcp_json_val_t *req = NULL;
    if (dcp_json_parse(json_line, &req) != DCP_OK || !req) {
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
    dcp_buf_t res;
    dcp_buf_init(&res);

    /* ---- 1. System & Event Queue (no state_mu needed) ---- */
    if (strcmp(method, "get_system_info") == 0) {
#ifdef _SC_NPROCESSORS_ONLN
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
#else
        long ncpu = 4;
#endif
        if (ncpu < 1) ncpu = 1;
        dcp_buf_append_printf(&res,
            "{\"arch\":\"%zu\",\"debug_assertions\":\"Off\",\"deltachat_core_version\":\"%s\","
            "\"level\":\"awesome\",\"num_cpus\":\"%ld\",\"sqlite_version\":\"c-json-store\"}",
            sizeof(void *) * 8U, DCP_RPC_VERSION_STR, ncpu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    if (strcmp(method, "get_next_event") == 0) {
        pthread_mutex_lock(&srv->ev_mu);
        while (srv->ev_count == 0U && !srv->shutting_down) {
            pthread_cond_wait(&srv->ev_cv, &srv->ev_mu);
        }
        if (srv->ev_count > 0U) {
            dcp_rpc_event_t ev = srv->ev_ring[srv->ev_head];
            srv->ev_head = (srv->ev_head + 1U) % DCP_RPC_MAX_EVENTS;
            srv->ev_count--;
            pthread_mutex_unlock(&srv->ev_mu);
            dcp_buf_append_printf(&res, "{\"contextId\":%u,\"event\":%s}", ev.context_id, ev.json_payload);
            rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        } else {
            pthread_mutex_unlock(&srv->ev_mu);
            rc = rpc_err(out_response, id, -32000, "Event channel closed");
        }
        goto finish;
    }

    if (strcmp(method, "get_next_event_batch") == 0) {
        pthread_mutex_lock(&srv->ev_mu);
        while (srv->ev_count == 0U && !srv->shutting_down) {
            pthread_cond_wait(&srv->ev_cv, &srv->ev_mu);
        }
        dcp_buf_append_char(&res, '[');
        size_t taken = 0;
        while (srv->ev_count > 0U && taken < 64U) {
            dcp_rpc_event_t ev = srv->ev_ring[srv->ev_head];
            srv->ev_head = (srv->ev_head + 1U) % DCP_RPC_MAX_EVENTS;
            srv->ev_count--;
            if (taken > 0U) dcp_buf_append_char(&res, ',');
            dcp_buf_append_printf(&res, "{\"contextId\":%u,\"event\":%s}", ev.context_id, ev.json_payload);
            taken++;
        }
        pthread_mutex_unlock(&srv->ev_mu);
        dcp_buf_append_char(&res, ']');
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    /* ---- 2. Network / IO methods (manage their own locking) ---- */
    if (strcmp(method, "add_transport_from_qr") == 0 || strcmp(method, "init_transports") == 0) {
        uint32_t acc_id = p_u32(params, 0, 0);
        const char *qr = p_str(params, 1);
        char err[256] = { 0 };
        if (dcp_rpc_io_onboard_qr(srv, acc_id, qr, err, sizeof(err)) != DCP_OK) {
            rc = rpc_err(out_response, id, -32002, err[0] ? err : "Transport onboarding failed");
        } else {
            rc = rpc_ok(out_response, id, "null");
        }
        goto finish;
    }

    if (strcmp(method, "secure_join") == 0) {
        uint32_t acc_id = p_u32(params, 0, 0);
        const char *qr = p_str(params, 1);
        uint32_t chat_id = 0;
        char err[256] = { 0 };
        if (dcp_rpc_io_start_securejoin(srv, acc_id, qr, &chat_id, err, sizeof(err)) != DCP_OK) {
            rc = rpc_err(out_response, id, -32004, err[0] ? err : "SecureJoin failed");
        } else {
            dcp_buf_append_printf(&res, "%u", chat_id);
            rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        }
        goto finish;
    }

    if (strcmp(method, "get_http_response") == 0) {
        const char *url = p_str(params, 1);
        int status = 0;
        char mime[128] = { 0 }, err[256] = { 0 };
        dcp_buf_t body, b64;
        dcp_buf_init(&body);
        dcp_buf_init(&b64);
        if (!url || dcp_net_http_request("GET", url, NULL, NULL, 0U, &status, mime, sizeof(mime), &body, err, sizeof(err)) != DCP_OK) {
            rc = rpc_err(out_response, id, -32011, err[0] ? err : "HTTP request failed");
        } else {
            dcp_b64_encode(body.data, body.len, false, true, &b64);
            dcp_buf_append_str(&res, "{\"blob\":");
            dcp_json_write_str(&res, dcp_buf_cstr(&b64));
            dcp_buf_append_str(&res, ",\"mimetype\":");
            if (mime[0]) dcp_json_write_str(&res, mime);
            else dcp_buf_append_str(&res, "null");
            dcp_buf_append_str(&res, ",\"encoding\":\"utf-8\"}");
            rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        }
        dcp_buf_free(&body);
        dcp_buf_free(&b64);
        goto finish;
    }

    if (strcmp(method, "create_qr_svg") == 0) {
        /* Support both 1-arg [text] (DeltaGram) and 2-arg [account_id, text] */
        const char *text = (params && params->type == DCP_JSON_ARRAY && params->u.arr.len >= 2U)
            ? p_str(params, 1) : p_str(params, 0);
        if (!text) {
            rc = rpc_err(out_response, id, -32602, "Missing text");
        } else {
            dcp_buf_t svg;
            dcp_buf_init(&svg);
            if (dcp_qr_create_svg(text, &svg) != DCP_OK) {
                rc = rpc_err(out_response, id, -32012, "QR generation failed");
            } else {
                dcp_json_write_str(&res, dcp_buf_cstr(&svg));
                rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
            }
            dcp_buf_free(&svg);
        }
        goto finish;
    }

    if (strcmp(method, "parse_vcard") == 0) {
        const char *path = p_str(params, 0);
        FILE *f = path ? fopen(path, "rb") : NULL;
        if (!f) {
            rc = rpc_err(out_response, id, -32013, "Cannot open vCard file");
            goto finish;
        }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *buf = (sz > 0 && sz < 4 * 1024 * 1024) ? (char *)malloc((size_t)sz + 1U) : NULL;
        if (!buf) { fclose(f); rc = rpc_err(out_response, id, -32013, "Empty or huge vCard"); goto finish; }
        size_t nr = fread(buf, 1U, (size_t)sz, f);
        fclose(f);
        buf[nr] = '\0';

        char addr[256], name[128];
        char *kb64 = NULL, *pb64 = NULL;
        int64_t ts = 0;
        dcp_buf_append_char(&res, '[');
        if (dcp_rpc_parse_vcard_str(buf, addr, sizeof(addr), name, sizeof(name), &kb64, &pb64, &ts)) {
            uint32_t rgb = dcp_color_str_to_color(addr);
            char col[16];
            snprintf(col, sizeof(col), "#%06x", (unsigned int)(rgb & 0xFFFFFFU));
            dcp_buf_append_str(&res, "{\"addr\":");
            dcp_json_write_str(&res, addr);
            dcp_buf_append_str(&res, ",\"displayName\":");
            dcp_json_write_str(&res, name[0] ? name : addr);
            dcp_buf_append_str(&res, ",\"key\":");
            if (kb64) dcp_json_write_str(&res, kb64); else dcp_buf_append_str(&res, "null");
            dcp_buf_append_str(&res, ",\"profileImage\":");
            if (pb64) dcp_json_write_str(&res, pb64); else dcp_buf_append_str(&res, "null");
            dcp_buf_append_str(&res, ",\"color\":");
            dcp_json_write_str(&res, col);
            dcp_buf_append_printf(&res, ",\"timestamp\":%" PRId64 "}", ts);
        }
        dcp_buf_append_char(&res, ']');
        free(kb64);
        free(pb64);
        free(buf);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    /* ---- 3. State-locked Account & Domain Methods ---- */
    pthread_mutex_lock(&srv->state_mu);

    if (strcmp(method, "add_account") == 0) {
        dcp_rpc_account_t *acc = dcp_rpc_create_account(srv, 0U);
        if (!acc) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32001, "Max accounts reached");
            goto finish;
        }
        uint32_t aid = acc->id;
        dcp_rpc_save_account(srv, acc);
        dcp_rpc_save_index(srv);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, 0U, "{\"kind\":\"AccountsChanged\"}");
        dcp_buf_append_printf(&res, "%u", aid);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    if (strcmp(method, "remove_account") == 0) {
        uint32_t aid = p_u32(params, 0, 0);
        for (size_t i = 0; i < srv->account_count; i++) {
            if (srv->accounts[i] && srv->accounts[i]->id == aid) {
                dcp_rpc_account_free(srv->accounts[i]);
                memmove(&srv->accounts[i], &srv->accounts[i + 1U],
                        (srv->account_count - i - 1U) * sizeof(dcp_rpc_account_t *));
                srv->account_count--;
                if (srv->selected_account_id == aid) {
                    srv->selected_account_id = (srv->account_count > 0U) ? srv->accounts[0]->id : 0U;
                }
                break;
            }
        }
        dcp_rpc_save_index(srv);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, 0U, "{\"kind\":\"AccountsChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    if (strcmp(method, "get_all_account_ids") == 0) {
        dcp_buf_append_char(&res, '[');
        for (size_t i = 0; i < srv->account_count; i++) {
            if (i > 0U) dcp_buf_append_char(&res, ',');
            dcp_buf_append_printf(&res, "%u", srv->accounts[i]->id);
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    if (strcmp(method, "get_all_accounts") == 0) {
        dcp_buf_append_char(&res, '[');
        for (size_t i = 0; i < srv->account_count; i++) {
            if (i > 0U) dcp_buf_append_char(&res, ',');
            dcp_rpc_ser_account(srv->accounts[i], &res);
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    if (strcmp(method, "select_account") == 0) {
        uint32_t aid = p_u32(params, 0, 0);
        if (!dcp_rpc_find_account(srv, aid)) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32003, "Account not found");
            goto finish;
        }
        srv->selected_account_id = aid;
        dcp_rpc_save_index(srv);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    if (strcmp(method, "get_selected_account_id") == 0) {
        if (srv->selected_account_id > 0U) dcp_buf_append_printf(&res, "%u", srv->selected_account_id);
        else dcp_buf_append_str(&res, "null");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    if (strcmp(method, "set_accounts_order") == 0) {
        const dcp_json_val_t *arr = p_at(params, 0);
        if (arr && arr->type == DCP_JSON_ARRAY) {
            dcp_rpc_account_t *ordered[DCP_RPC_MAX_ACCOUNTS];
            size_t ocnt = 0;
            for (size_t i = 0; i < arr->u.arr.len; i++) {
                if (arr->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                uint32_t aid = (uint32_t)arr->u.arr.items[i]->u.number;
                dcp_rpc_account_t *a = dcp_rpc_find_account(srv, aid);
                if (a && ocnt < DCP_RPC_MAX_ACCOUNTS) ordered[ocnt++] = a;
            }
            for (size_t i = 0; i < srv->account_count; i++) {
                bool present = false;
                for (size_t j = 0; j < ocnt; j++) if (ordered[j] == srv->accounts[i]) present = true;
                if (!present && ocnt < DCP_RPC_MAX_ACCOUNTS) ordered[ocnt++] = srv->accounts[i];
            }
            for (size_t i = 0; i < ocnt; i++) srv->accounts[i] = ordered[i];
            srv->account_count = ocnt;
            dcp_rpc_save_index(srv);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    if (strcmp(method, "start_io_for_all_accounts") == 0) {
        for (size_t i = 0; i < srv->account_count; i++) srv->accounts[i]->io_running = true;
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    if (strcmp(method, "stop_io_for_all_accounts") == 0) {
        for (size_t i = 0; i < srv->account_count; i++) srv->accounts[i]->io_running = false;
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    /* ---- 4. Per-Account Methods (params[0] = account_id) ---- */
    uint32_t acc_id = p_u32(params, 0, 0);
    dcp_rpc_account_t *acc = dcp_rpc_find_account(srv, acc_id);
    if (!acc) {
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_err(out_response, id, -32003, "Account not found");
        goto finish;
    }

    if (strcmp(method, "get_account_info") == 0) {
        dcp_rpc_ser_account(acc, &res);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "is_configured") == 0) {
        bool c = acc->configured;
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, c ? "true" : "false");
        goto finish;
    }
    if (strcmp(method, "start_io") == 0) {
        acc->io_running = true;
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConnectivityChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "stop_io") == 0) {
        acc->io_running = false;
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ConnectivityChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "stop_ongoing_process") == 0 || strcmp(method, "configure") == 0 ||
        strcmp(method, "download_full_message") == 0 || strcmp(method, "leave_webxdc_realtime") == 0 ||
        strcmp(method, "send_webxdc_realtime_advertisement") == 0 || strcmp(method, "send_webxdc_realtime_data") == 0) {
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "ice_servers") == 0) {
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "[]");
        goto finish;
    }
    if (strcmp(method, "get_connectivity") == 0) {
        int conn = (acc->configured && acc->io_running) ? 4000 : (acc->configured ? 2000 : 1000);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_buf_append_printf(&res, "%d", conn);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_connectivity_html") == 0) {
        const char *addr = (acc->transport_count > 0U) ? acc->transports[0].addr : "(unconfigured)";
        const char *fpr = acc->has_key ? acc->self_key.pub.fpr_hex : "(no key)";
        dcp_buf_t html;
        dcp_buf_init(&html);
        dcp_buf_append_printf(&html,
            "<!DOCTYPE html><html><body><h3>madcore C11 Experimental Core (%s)</h3>"
            "<p>Address: <b>%s</b><br/>Status: %s<br/>OpenPGP Fingerprint: <code>%s</code></p></body></html>",
            DCP_RPC_VERSION_STR, addr, acc->io_running ? "Connected (IMAPS/SMTPS TLS)" : "Idle", fpr);
        dcp_json_write_str(&res, dcp_buf_cstr(&html));
        dcp_buf_free(&html);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_blob_dir") == 0) {
        char bdir[768];
        dcp_rpc_ensure_account_dirs(srv, acc->id, bdir, sizeof(bdir));
        dcp_json_write_str(&res, bdir);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "copy_to_blob_dir") == 0) {
        const char *src = p_str(params, 1);
        char dest[768] = { 0 };
        bool ok = dcp_rpc_copy_file_to_blobs(srv, acc->id, src, NULL, dest, sizeof(dest), NULL);
        pthread_mutex_unlock(&srv->state_mu);
        if (!ok) rc = rpc_err(out_response, id, -32014, "Failed to copy file to blob dir");
        else { dcp_json_write_str(&res, dest); rc = rpc_ok(out_response, id, dcp_buf_cstr(&res)); }
        goto finish;
    }

    /* Config */
    if (strcmp(method, "set_config") == 0) {
        const char *k = p_str(params, 1);
        const char *v = p_str(params, 2);
        if (k) {
            if (strcmp(k, "selfavatar") == 0 && v && v[0]) {
                char dest[512] = { 0 };
                if (dcp_rpc_copy_file_to_blobs(srv, acc->id, v, "selfavatar.png", dest, sizeof(dest), NULL)) {
                    dcp_rpc_set_cfg(acc, k, dest);
                } else {
                    dcp_rpc_set_cfg(acc, k, v);
                }
            } else {
                dcp_rpc_set_cfg(acc, k, v);
            }
            if ((strcmp(k, "configured_addr") == 0 || strcmp(k, "addr") == 0) && v && v[0]) {
                ensure_acc_has_key_and_addr(srv, acc, v);
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_config") == 0) {
        const char *k = p_str(params, 1);
        const char *v = NULL;
        if (k) {
            if (strcmp(k, "configured") == 0) v = acc->configured ? "1" : "0";
            else if (strcmp(k, "addr") == 0 || strcmp(k, "configured_addr") == 0) {
                v = (acc->transport_count > 0U && acc->transports[0].addr[0])
                    ? acc->transports[0].addr : dcp_rpc_get_cfg(acc, k);
            } else {
                v = dcp_rpc_get_cfg(acc, k);
            }
        }
        if (v) dcp_json_write_str(&res, v);
        else dcp_buf_append_str(&res, "null");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "batch_set_config") == 0) {
        const dcp_json_val_t *obj = p_at(params, 1);
        if (obj && obj->type == DCP_JSON_OBJECT) {
            for (size_t i = 0; i < obj->u.obj.len; i++) {
                const char *k = obj->u.obj.items[i].key;
                const dcp_json_val_t *vv = obj->u.obj.items[i].val;
                const char *s = (vv && vv->type == DCP_JSON_STRING) ? vv->u.str : NULL;
                dcp_rpc_set_cfg(acc, k, s);
                if ((strcmp(k, "configured_addr") == 0 || strcmp(k, "addr") == 0) && s && s[0]) {
                    ensure_acc_has_key_and_addr(srv, acc, s);
                }
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "batch_get_config") == 0) {
        const dcp_json_val_t *keys = p_at(params, 1);
        dcp_buf_append_char(&res, '{');
        if (keys && keys->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < keys->u.arr.len; i++) {
                if (keys->u.arr.items[i]->type != DCP_JSON_STRING) continue;
                const char *k = keys->u.arr.items[i]->u.str;
                const char *v = (strcmp(k, "configured") == 0) ? (acc->configured ? "1" : "0") : dcp_rpc_get_cfg(acc, k);
                if (i > 0U) dcp_buf_append_char(&res, ',');
                dcp_json_write_str(&res, k);
                dcp_buf_append_char(&res, ':');
                if (v) dcp_json_write_str(&res, v);
                else dcp_buf_append_str(&res, "null");
            }
        }
        dcp_buf_append_char(&res, '}');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_all_ui_config_keys") == 0) {
        dcp_buf_append_char(&res, '[');
        bool first = true;
        for (size_t i = 0; i < acc->config_count; i++) {
            if (strncmp(acc->configs[i].key, "ui.", 3U) == 0) {
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_json_write_str(&res, acc->configs[i].key);
                first = false;
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "set_config_from_qr") == 0) {
        const char *qr_s = p_str(params, 1);
        if (qr_s && qr_s[0]) {
            dcp_rpc_set_cfg(acc, "proxy_url", qr_s);
            dcp_rpc_set_cfg(acc, "proxy_enabled", "1");
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    /* Transports */
    if (strcmp(method, "list_transports") == 0) {
        dcp_buf_append_char(&res, '[');
        for (size_t i = 0; i < acc->transport_count; i++) {
            if (i > 0U) dcp_buf_append_char(&res, ',');
            dcp_rpc_ser_transport(&acc->transports[i], &res);
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "add_or_update_transport") == 0 || strcmp(method, "add_transport") == 0) {
        const dcp_json_val_t *tp = p_at(params, 1);
        const char *addr = tp ? dcp_json_get_str(tp, "addr") : NULL;
        const char *pw = tp ? dcp_json_get_str(tp, "password") : NULL;
        if (!addr || !addr[0]) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32602, "Missing transport addr");
            goto finish;
        }
        dcp_rpc_transport_t *t = NULL;
        for (size_t i = 0; i < acc->transport_count; i++) {
            if (dcp_strcasecmp(acc->transports[i].addr, addr) == 0) { t = &acc->transports[i]; break; }
        }
        if (!t && acc->transport_count < 4U) t = &acc->transports[acc->transport_count++];
        if (t) {
            memset(t, 0, sizeof(*t));
            dcp_copy_str(t->addr, sizeof(t->addr), addr);
            if (pw) dcp_copy_str(t->password, sizeof(t->password), pw);
            const char *at = strchr(addr, '@');
            const char *def_host = at ? (at + 1) : "";
            const char *s;
            int64_t iv = 0;
            s = dcp_json_get_str(tp, "imapServer");
            dcp_copy_str(t->imap_server, sizeof(t->imap_server), (s && s[0]) ? s : def_host);
            t->imap_port = (dcp_json_get_i64(tp, "imapPort", &iv) && iv > 0) ? (uint16_t)iv : 993U;
            s = dcp_json_get_str(tp, "imapUser");
            dcp_copy_str(t->imap_user, sizeof(t->imap_user), (s && s[0]) ? s : addr);
            s = dcp_json_get_str(tp, "smtpServer");
            dcp_copy_str(t->smtp_server, sizeof(t->smtp_server), (s && s[0]) ? s : def_host);
            t->smtp_port = (dcp_json_get_i64(tp, "smtpPort", &iv) && iv > 0) ? (uint16_t)iv : 465U;
            s = dcp_json_get_str(tp, "smtpUser");
            dcp_copy_str(t->smtp_user, sizeof(t->smtp_user), (s && s[0]) ? s : addr);
            s = dcp_json_get_str(tp, "smtpPassword");
            dcp_copy_str(t->smtp_password, sizeof(t->smtp_password), (s && s[0]) ? s : (pw ? pw : ""));
        }
        ensure_acc_has_key_and_addr(srv, acc, addr);
        dcp_rpc_set_cfg(acc, "addr", addr);
        dcp_rpc_set_cfg(acc, "configured_addr", addr);
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, 0U, "{\"kind\":\"AccountsChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "delete_transport") == 0) {
        const char *addr = p_str(params, 1);
        if (acc->transport_count <= 1U) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32015, "Cannot delete the last transport");
            goto finish;
        }
        for (size_t i = 0; i < acc->transport_count; i++) {
            if (addr && dcp_strcasecmp(acc->transports[i].addr, addr) == 0) {
                memmove(&acc->transports[i], &acc->transports[i + 1U],
                        (acc->transport_count - i - 1U) * sizeof(dcp_rpc_transport_t));
                acc->transport_count--;
                break;
            }
        }
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    /* Contacts & vCards */
    if (strcmp(method, "create_contact") == 0) {
        const char *email = p_str(params, 1);
        const char *name = p_str(params, 2);
        if (!email || !email[0]) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32602, "Missing email");
            goto finish;
        }
        dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, email, name, false);
        uint32_t cid = c ? c->id : 0U;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        dcp_buf_append_printf(&res, "%u", cid);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_contact") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_ser_contact(acc, cid, &res);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_contacts") == 0 || strcmp(method, "get_contact_ids") == 0) {
        bool want_ids = (strcmp(method, "get_contact_ids") == 0);
        uint32_t flags = p_u32(params, 1, 0);
        const char *query = p_str(params, 2);
        bool add_self = (flags & 2U) != 0U;
        bool want_addr = (flags & 4U) != 0U;
        bool verified_only = (flags & 1U) != 0U;

        dcp_buf_append_char(&res, '[');
        bool first = true;
        if (add_self && (!query || !query[0] || dcp_strcasestr("Me", query))) {
            if (want_ids) dcp_buf_append_str(&res, "1");
            else dcp_rpc_ser_contact(acc, 1U, &res);
            first = false;
        }
        for (size_t i = 0; i < acc->contact_count; i++) {
            const dcp_rpc_contact_t *c = &acc->contacts[i];
            if (c->deleted || c->blocked) continue;
            if (!want_addr && !c->is_key_contact) continue;
            if (verified_only && !c->verified) continue;
            if (query && query[0] &&
                !dcp_strcasestr(c->name, query) &&
                !dcp_strcasestr(c->auth_name, query) &&
                !dcp_strcasestr(c->addr, query)) continue;
            if (!first) dcp_buf_append_char(&res, ',');
            if (want_ids) dcp_buf_append_printf(&res, "%u", c->id);
            else dcp_rpc_ser_contact(acc, c->id, &res);
            first = false;
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_contacts_by_ids") == 0) {
        const dcp_json_val_t *ids = p_at(params, 1);
        dcp_buf_append_char(&res, '{');
        bool first = true;
        if (ids && ids->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < ids->u.arr.len; i++) {
                if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                uint32_t cid = (uint32_t)ids->u.arr.items[i]->u.number;
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "\"%u\":", cid);
                dcp_rpc_ser_contact(acc, cid, &res);
                first = false;
            }
        }
        dcp_buf_append_char(&res, '}');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "change_contact_name") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *name = p_str(params, 2);
        dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, cid);
        if (c && name) {
            dcp_copy_str(c->name, sizeof(c->name), name);
            dcp_rpc_chat_t *dm = dcp_rpc_find_dm_chat(acc, cid);
            if (dm) dcp_copy_str(dm->name, sizeof(dm->name), name[0] ? name : c->addr);
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "delete_contact") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, cid);
        if (c) { c->deleted = true; dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "block_contact") == 0 || strcmp(method, "unblock_contact") == 0) {
        bool blk = (strcmp(method, "block_contact") == 0);
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, cid);
        if (c) { c->blocked = blk; dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_blocked_contacts") == 0) {
        dcp_buf_append_char(&res, '[');
        bool first = true;
        for (size_t i = 0; i < acc->contact_count; i++) {
            if (!acc->contacts[i].deleted && acc->contacts[i].blocked) {
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_rpc_ser_contact(acc, acc->contacts[i].id, &res);
                first = false;
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_contact_encryption_info") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, cid);
        dcp_buf_t info;
        dcp_buf_init(&info);
        if (cid == 1U) {
            dcp_buf_append_printf(&info, "Own OpenPGP fingerprint:\n%s",
                                  acc->has_key ? acc->self_key.pub.fpr_hex : "(none)");
        } else if (c && c->has_pubkey) {
            dcp_buf_append_printf(&info, "End-to-end encryption available.\n%s:\n%s",
                                  c->addr, c->pubkey.fpr_hex);
        } else {
            dcp_buf_append_str(&info, "No encryption key yet.");
        }
        dcp_json_write_str(&res, dcp_buf_cstr(&info));
        dcp_buf_free(&info);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "make_vcard") == 0) {
        dcp_buf_t vc;
        dcp_buf_init(&vc);
        format_vcard_for_contacts(srv, acc, p_at(params, 1), &vc);
        dcp_json_write_str(&res, dcp_buf_cstr(&vc));
        dcp_buf_free(&vc);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "import_vcard") == 0 || strcmp(method, "import_vcard_contents") == 0) {
        const char *arg = p_str(params, 1);
        char *owned = NULL;
        const char *vtext = arg;
        if (strcmp(method, "import_vcard") == 0 && arg) {
            FILE *f = fopen(arg, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                fseek(f, 0, SEEK_SET);
                if (sz > 0 && sz < 4 * 1024 * 1024) {
                    owned = (char *)malloc((size_t)sz + 1U);
                    if (owned) { size_t nr = fread(owned, 1U, (size_t)sz, f); owned[nr] = '\0'; }
                }
                fclose(f);
            }
            vtext = owned;
        }
        if (!vtext) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32016, "Empty vCard");
            goto finish;
        }
        import_vcard_text(srv, acc, vtext, &res);
        free(owned);
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ContactsChanged\",\"contactId\":null}");
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    /* Chats & Chatlist */
    if (strcmp(method, "get_chatlist_entries") == 0) {
        uint32_t flags = p_u32(params, 1, 0);
        const char *query = p_str(params, 2);
        uint32_t qcid = p_u32(params, 3, 0);
        bool archived_only = (flags & 1U) != 0U;
        bool no_specials = (flags & 2U) != 0U;

        uint32_t ids[DCP_RPC_MAX_CHATS];
        size_t cnt = 0;
        bool has_archived = false;
        for (size_t i = 0; i < acc->chat_count; i++) {
            dcp_rpc_chat_t *ch = &acc->chats[i];
            if (ch->deleted || ch->blocked) continue;
            if (ch->visibility == DCP_RPC_VIS_ARCHIVED) has_archived = true;
            if (archived_only && ch->visibility != DCP_RPC_VIS_ARCHIVED) continue;
            if (!archived_only && ch->visibility == DCP_RPC_VIS_ARCHIVED) continue;
            if (query && query[0] && !dcp_strcasestr(ch->name, query)) continue;
            if (qcid > 0U) {
                bool has = false;
                for (size_t m = 0; m < ch->member_count; m++) if (ch->members[m] == qcid) has = true;
                if (!has) continue;
            }
            ids[cnt++] = ch->id;
        }
        /* Sort: pinned first, then last_updated desc */
        for (size_t i = 0; i < cnt; i++) {
            for (size_t j = i + 1U; j < cnt; j++) {
                dcp_rpc_chat_t *a = dcp_rpc_find_chat(acc, ids[i]);
                dcp_rpc_chat_t *b = dcp_rpc_find_chat(acc, ids[j]);
                if (!a || !b) continue;
                int pa = (a->visibility == DCP_RPC_VIS_PINNED) ? 1 : 0;
                int pb = (b->visibility == DCP_RPC_VIS_PINNED) ? 1 : 0;
                if (pb > pa || (pb == pa && (b->last_updated > a->last_updated ||
                    (b->last_updated == a->last_updated && b->id > a->id)))) {
                    uint32_t tmp = ids[i]; ids[i] = ids[j]; ids[j] = tmp;
                }
            }
        }

        dcp_buf_append_char(&res, '[');
        bool first = true;
        if (!archived_only && !no_specials && has_archived && (!query || !query[0]) && qcid == 0U) {
            dcp_buf_append_str(&res, "6");
            first = false;
        }
        for (size_t i = 0; i < cnt; i++) {
            if (!first) dcp_buf_append_char(&res, ',');
            dcp_buf_append_printf(&res, "%u", ids[i]);
            first = false;
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_chatlist_items_by_entries") == 0) {
        const dcp_json_val_t *arr = p_at(params, 1);
        dcp_buf_append_char(&res, '{');
        bool first = true;
        if (arr && arr->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < arr->u.arr.len; i++) {
                if (arr->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                uint32_t cid = (uint32_t)arr->u.arr.items[i]->u.number;
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "\"%u\":", cid);
                dcp_rpc_ser_chatlist_item(acc, cid, &res);
                first = false;
            }
        }
        dcp_buf_append_char(&res, '}');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_full_chat_by_id") == 0 || strcmp(method, "get_basic_chat_info") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (!ch) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32005, "Chat not found");
            goto finish;
        }
        if (strcmp(method, "get_full_chat_by_id") == 0) dcp_rpc_ser_full_chat(acc, ch, &res);
        else dcp_rpc_ser_basic_chat(acc, ch, &res);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_chat_contacts") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        dcp_buf_append_char(&res, '[');
        if (ch) {
            for (size_t i = 0; i < ch->member_count; i++) {
                if (i > 0U) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "%u", ch->members[i]);
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_chat_id_by_contact_id") == 0) {
        uint32_t contact_id = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_dm_chat(acc, contact_id);
        if (ch) dcp_buf_append_printf(&res, "%u", ch->id);
        else dcp_buf_append_str(&res, "null");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "create_chat_by_contact_id") == 0) {
        uint32_t contact_id = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_dm_chat(acc, contact_id);
        if (!ch) {
            if (contact_id == 1U) {
                ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE, "Saved messages");
                if (ch) { ch->is_self_talk = true; ch->is_encrypted = true; ch->members[0] = 1U; ch->member_count = 1U; }
            } else if (contact_id == 5U) {
                dcp_rpc_ensure_device_chat(srv, acc);
                ch = dcp_rpc_find_dm_chat(acc, 5U);
            } else {
                dcp_rpc_contact_t *c = dcp_rpc_find_contact(acc, contact_id);
                if (!c) {
                    pthread_mutex_unlock(&srv->state_mu);
                    rc = rpc_err(out_response, id, -32006, "Contact not found");
                    goto finish;
                }
                const char *nm = c->name[0] ? c->name : (c->auth_name[0] ? c->auth_name : c->addr);
                ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE, nm);
                if (ch) {
                    ch->members[0] = c->id;
                    ch->member_count = 1U;
                    ch->is_encrypted = c->is_key_contact || c->has_pubkey;
                }
            }
        }
        uint32_t cid = ch ? ch->id : 0U;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        dcp_buf_append_printf(&res, "%u", cid);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "create_group_chat") == 0 || strcmp(method, "create_group_chat_unencrypted") == 0) {
        bool unenc = (strcmp(method, "create_group_chat_unencrypted") == 0);
        const char *name = p_str(params, 1);
        dcp_rpc_chat_t *ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_GROUP, (name && name[0]) ? name : "Group");
        if (!ch) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32007, "Max chats"); goto finish; }
        ch->is_encrypted = !unenc;
        ch->members[0] = 1U;
        ch->member_count = 1U;
        ch->self_in_group = true;
        make_random_token(&srv->rng, ch->grpid, 16U);
        uint32_t cid = ch->id;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        dcp_buf_append_printf(&res, "%u", cid);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "create_broadcast") == 0) {
        const char *name = p_str(params, 1);
        dcp_rpc_chat_t *ch = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_OUT_BROADCAST, (name && name[0]) ? name : "Channel");
        if (!ch) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32007, "Max chats"); goto finish; }
        ch->is_encrypted = true;
        ch->member_count = 0U;
        ch->self_in_group = true;
        make_random_token(&srv->rng, ch->grpid, 16U);
        uint32_t cid = ch->id;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        dcp_buf_append_printf(&res, "%u", cid);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "add_contact_to_chat") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        uint32_t uid = p_u32(params, 2, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (!ch || ch->type == DCP_RPC_CHAT_OUT_BROADCAST || ch->type == DCP_RPC_CHAT_IN_BROADCAST) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32008, "Cannot add contacts directly to broadcast channel");
            goto finish;
        }
        bool has = false;
        for (size_t i = 0; i < ch->member_count; i++) if (ch->members[i] == uid) has = true;
        if (!has && ch->member_count < DCP_RPC_MAX_MEMBERS) ch->members[ch->member_count++] = uid;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "remove_contact_from_chat") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        uint32_t uid = p_u32(params, 2, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) {
            for (size_t i = 0; i < ch->member_count; i++) {
                if (ch->members[i] == uid) {
                    memmove(&ch->members[i], &ch->members[i + 1U], (ch->member_count - i - 1U) * sizeof(uint32_t));
                    ch->member_count--;
                    if (ch->past_member_count < DCP_RPC_MAX_MEMBERS) ch->past_members[ch->past_member_count++] = uid;
                    break;
                }
            }
            if (uid == 1U) ch->self_in_group = false;
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "set_chat_name") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *name = p_str(params, 2);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch && name) { dcp_copy_str(ch->name, sizeof(ch->name), name); dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "set_chat_description") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *desc = p_str(params, 2);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) { dcp_copy_str(ch->description, sizeof(ch->description), desc ? desc : ""); dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_chat_description") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        dcp_json_write_str(&res, ch ? ch->description : "");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "set_chat_profile_image") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *path = p_str(params, 2);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) {
            if (path && path[0]) {
                char dest[512] = { 0 };
                if (dcp_rpc_copy_file_to_blobs(srv, acc->id, path, NULL, dest, sizeof(dest), NULL)) {
                    dcp_copy_str(ch->profile_image, sizeof(ch->profile_image), dest);
                } else {
                    dcp_copy_str(ch->profile_image, sizeof(ch->profile_image), path);
                }
            } else {
                ch->profile_image[0] = '\0';
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "set_chat_mute_duration") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const dcp_json_val_t *dur = p_at(params, 2);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch && dur && dur->type == DCP_JSON_OBJECT) {
            const char *kind = dcp_json_get_str(dur, "kind");
            if (kind && strcmp(kind, "Forever") == 0) ch->mute_until = -1;
            else if (kind && strcmp(kind, "Until") == 0) {
                int64_t secs = 0;
                dcp_json_get_i64(dur, "duration", &secs);
                ch->mute_until = (int64_t)time(NULL) + secs;
            } else {
                ch->mute_until = 0;
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "is_chat_muted") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        bool muted = ch && (ch->mute_until < 0 || (ch->mute_until > 0 && ch->mute_until > (int64_t)time(NULL)));
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, muted ? "true" : "false");
        goto finish;
    }
    if (strcmp(method, "set_chat_visibility") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *vis = p_str(params, 2);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch && vis) {
            if (strcmp(vis, "Archived") == 0) ch->visibility = DCP_RPC_VIS_ARCHIVED;
            else if (strcmp(vis, "Pinned") == 0) ch->visibility = DCP_RPC_VIS_PINNED;
            else ch->visibility = DCP_RPC_VIS_NORMAL;
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "set_chat_ephemeral_timer") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        uint32_t secs = p_u32(params, 2, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) { ch->ephemeral_timer = secs; dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_chat_ephemeral_timer") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        dcp_buf_append_printf(&res, "%u", ch ? ch->ephemeral_timer : 0U);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "accept_chat") == 0 || strcmp(method, "block_chat") == 0 || strcmp(method, "delete_chat") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) {
            if (strcmp(method, "accept_chat") == 0) ch->is_contact_request = false;
            else if (strcmp(method, "block_chat") == 0) ch->blocked = true;
            else ch->deleted = true;
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_chat_encryption_info") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        dcp_buf_t info;
        dcp_buf_init(&info);
        dcp_buf_append_printf(&info, "Chat encryption: %s\nOwn fingerprint: %s",
                              (ch && ch->is_encrypted) ? "End-to-end encrypted (OpenPGP RFC 9580)" : "Unencrypted",
                              acc->has_key ? acc->self_key.pub.fpr_hex : "(none)");
        dcp_json_write_str(&res, dcp_buf_cstr(&info));
        dcp_buf_free(&info);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_chat_media") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *vt1 = p_str(params, 2);
        const char *vt2 = p_str(params, 3);
        const char *vt3 = p_str(params, 4);
        dcp_buf_append_char(&res, '[');
        bool first = true;
        for (size_t i = 0; i < acc->msg_count; i++) {
            dcp_rpc_msg_t *m = &acc->msgs[i];
            if (m->deleted || m->chat_id != cid) continue;
            if ((vt1 && strcmp(m->view_type, vt1) == 0) ||
                (vt2 && strcmp(m->view_type, vt2) == 0) ||
                (vt3 && strcmp(m->view_type, vt3) == 0)) {
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "%u", m->id);
                first = false;
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "can_send") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        bool ok = ch && !ch->is_device_talk && ch->type != DCP_RPC_CHAT_IN_BROADCAST &&
                  !(ch->type == DCP_RPC_CHAT_GROUP && !ch->self_in_group) &&
                  !ch->is_contact_request && !ch->blocked;
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, ok ? "true" : "false");
        goto finish;
    }
    if (strcmp(method, "marknoticed_chat") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        for (size_t i = 0; i < acc->msg_count; i++) {
            if (!acc->msgs[i].deleted && acc->msgs[i].chat_id == cid && acc->msgs[i].state == 10U) {
                acc->msgs[i].state = 13U;
            }
        }
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        char ev[96];
        snprintf(ev, sizeof(ev), "{\"kind\":\"MsgsNoticed\",\"chatId\":%u}", cid);
        dcp_rpc_emit_event(srv, acc_id, ev);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "marknoticed_all_chats") == 0) {
        for (size_t i = 0; i < acc->msg_count; i++) {
            if (!acc->msgs[i].deleted && acc->msgs[i].state == 10U) acc->msgs[i].state = 13U;
        }
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }

    /* Messages, Edits, Reactions, Deletes, Drafts, Search */
    if (strcmp(method, "send_msg") == 0 || strcmp(method, "misc_send_text_message") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (!ch) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32005, "Chat not found"); goto finish; }
        dcp_rpc_msg_t *m = NULL;
        if (strcmp(method, "misc_send_text_message") == 0) {
            const char *txt = p_str(params, 2);
            m = dcp_rpc_append_msg(acc, cid, 1U, txt ? txt : "");
            if (m) {
                dcp_create_uuid_mid(&srv->rng, m->rfc724_mid, sizeof(m->rfc724_mid));
                m->show_padlock = ch->is_encrypted;
            }
        } else {
            m = create_msg_from_data(srv, acc, cid, 1U, p_at(params, 2));
        }
        if (!m) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32009, "Message limit reached"); goto finish; }
        uint32_t mid_num = m->id;
        bool should_send_net = (!ch->is_self_talk && !ch->is_device_talk &&
                                acc->transport_count > 0U && acc->transports[0].smtp_server[0] != '\0');
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);

        if (should_send_net) {
            char err[256] = { 0 };
            dcp_rpc_io_send_chat_msg(srv, acc_id, mid_num, NULL, err, sizeof(err));
        }
        char ev[128];
        snprintf(ev, sizeof(ev), "{\"kind\":\"MsgsChanged\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
        dcp_rpc_emit_event(srv, acc_id, ev);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        dcp_buf_append_printf(&res, "%u", mid_num);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "add_device_message") == 0) {
        const dcp_json_val_t *data = p_at(params, 2);
        dcp_rpc_ensure_device_chat(srv, acc);
        dcp_rpc_chat_t *dev = dcp_rpc_find_dm_chat(acc, 5U);
        if (!dev || !data || data->type != DCP_JSON_OBJECT) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_ok(out_response, id, "null");
            goto finish;
        }
        dcp_rpc_msg_t *m = create_msg_from_data(srv, acc, dev->id, 5U, data);
        uint32_t mid_num = m ? m->id : 0U;
        if (m) m->state = 10U;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        if (mid_num) {
            dcp_buf_append_printf(&res, "%u", mid_num);
            rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        } else {
            rc = rpc_ok(out_response, id, "null");
        }
        goto finish;
    }
    if (strcmp(method, "get_message_ids") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        bool info_only = p_bool(params, 2, false);
        dcp_buf_append_char(&res, '[');
        bool first = true;
        for (size_t i = 0; i < acc->msg_count; i++) {
            dcp_rpc_msg_t *m = &acc->msgs[i];
            if (m->deleted || m->chat_id != cid) continue;
            if (info_only && !m->is_info) continue;
            if (!first) dcp_buf_append_char(&res, ',');
            dcp_buf_append_printf(&res, "%u", m->id);
            first = false;
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_message") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (!m) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32010, "Message not found"); goto finish; }
        dcp_rpc_ser_message(acc, m, &res);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_messages") == 0) {
        const dcp_json_val_t *ids = p_at(params, 1);
        dcp_buf_append_char(&res, '{');
        bool first = true;
        if (ids && ids->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < ids->u.arr.len; i++) {
                if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                uint32_t mid_num = (uint32_t)ids->u.arr.items[i]->u.number;
                dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "\"%u\":", mid_num);
                if (m) {
                    dcp_buf_t mb;
                    dcp_buf_init(&mb);
                    dcp_rpc_ser_message(acc, m, &mb);
                    /* Inject "kind":"message", right after leading '{' */
                    dcp_buf_append_str(&res, "{\"kind\":\"message\",");
                    if (mb.len > 1U) dcp_buf_append(&res, mb.data + 1U, mb.len - 1U);
                    dcp_buf_free(&mb);
                } else {
                    dcp_buf_append_str(&res, "{\"kind\":\"loadingError\",\"error\":\"Message not found\"}");
                }
                first = false;
            }
        }
        dcp_buf_append_char(&res, '}');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_message_info") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        dcp_buf_t info;
        dcp_buf_init(&info);
        if (m) {
            char ds[64];
            dcp_format_rfc2822_utc(m->timestamp, ds, sizeof(ds));
            dcp_buf_append_printf(&info, "Sent: %s\nMessage-ID: %s\n", ds, m->rfc724_mid);
            if (m->file_name[0]) dcp_buf_append_printf(&info, "File: %s (%" PRIu64 " bytes)\n", m->file_name, m->file_bytes);
            dcp_buf_append_printf(&info, "Encryption: %s\n", m->show_padlock ? "OpenPGP RFC 9580 E2EE" : "None");
        }
        dcp_json_write_str(&res, dcp_buf_cstr(&info));
        dcp_buf_free(&info);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_message_html") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (m && m->html && m->html[0]) dcp_json_write_str(&res, m->html);
        else dcp_buf_append_str(&res, "null");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_message_reactions") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        dcp_rpc_ser_reactions(m, &res);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_message_read_receipt_count") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        dcp_buf_append_printf(&res, "%u", m ? m->read_receipt_count : 0U);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "send_edit_request") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        const char *new_txt = p_str(params, 2);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (!m || !new_txt) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32010, "Message not found"); goto finish; }
        free(m->text);
        m->text = strdup(new_txt);
        m->is_edited = true;
        uint32_t cid = m->chat_id;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        char err[256] = { 0 };
        dcp_rpc_io_send_edit(srv, acc_id, mid_num, err, sizeof(err));
        char ev[128];
        snprintf(ev, sizeof(ev), "{\"kind\":\"MsgsChanged\",\"chatId\":%u,\"msgId\":%u}", cid, mid_num);
        dcp_rpc_emit_event(srv, acc_id, ev);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "send_reaction") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        const dcp_json_val_t *rarr = p_at(params, 2);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (!m) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32010, "Message not found"); goto finish; }
        char joined[64] = { 0 };
        if (rarr && rarr->type == DCP_JSON_ARRAY && rarr->u.arr.len > 0U && rarr->u.arr.items[0]->type == DCP_JSON_STRING) {
            dcp_copy_str(joined, sizeof(joined), rarr->u.arr.items[0]->u.str);
        }
        size_t found = SIZE_MAX;
        for (size_t i = 0; i < m->reaction_count; i++) {
            if (m->reactions[i].contact_id == 1U) { found = i; break; }
        }
        if (!joined[0]) {
            if (found != SIZE_MAX) {
                memmove(&m->reactions[found], &m->reactions[found + 1U],
                        (m->reaction_count - found - 1U) * sizeof(dcp_rpc_reaction_t));
                m->reaction_count--;
            }
        } else if (found != SIZE_MAX) {
            dcp_copy_str(m->reactions[found].emoji, sizeof(m->reactions[0].emoji), joined);
        } else if (m->reaction_count < DCP_RPC_MAX_REACTIONS) {
            m->reactions[m->reaction_count].contact_id = 1U;
            dcp_copy_str(m->reactions[m->reaction_count].emoji, sizeof(m->reactions[0].emoji), joined);
            m->reaction_count++;
        }
        uint32_t cid = m->chat_id;
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        char err[256] = { 0 };
        dcp_rpc_io_send_reaction(srv, acc_id, mid_num, joined, err, sizeof(err));
        char ev[160];
        snprintf(ev, sizeof(ev), "{\"kind\":\"ReactionsChanged\",\"chatId\":%u,\"msgId\":%u,\"contactId\":1}", cid, mid_num);
        dcp_rpc_emit_event(srv, acc_id, ev);
        dcp_buf_append_printf(&res, "%u", mid_num);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "delete_messages") == 0 || strcmp(method, "delete_messages_for_all") == 0) {
        bool for_all = (strcmp(method, "delete_messages_for_all") == 0);
        const dcp_json_val_t *ids = p_at(params, 1);
        char del_mids[16][160];
        uint32_t del_cids[16];
        uint32_t del_ids[16];
        size_t dcnt = 0;
        if (ids && ids->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < ids->u.arr.len; i++) {
                if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                uint32_t mid_num = (uint32_t)ids->u.arr.items[i]->u.number;
                dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
                if (m) {
                    m->deleted = true;
                    if (dcnt < 16U) {
                        del_ids[dcnt] = m->id;
                        del_cids[dcnt] = m->chat_id;
                        dcp_copy_str(del_mids[dcnt], 160U, m->rfc724_mid);
                        dcnt++;
                    }
                }
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        for (size_t i = 0; i < dcnt; i++) {
            if (for_all && del_mids[i][0]) {
                char err[256] = { 0 };
                dcp_rpc_io_send_delete(srv, acc_id, del_cids[i], del_mids[i], err, sizeof(err));
            }
            char ev[128];
            snprintf(ev, sizeof(ev), "{\"kind\":\"MsgDeleted\",\"chatId\":%u,\"msgId\":%u}", del_cids[i], del_ids[i]);
            dcp_rpc_emit_event(srv, acc_id, ev);
        }
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "forward_messages") == 0) {
        const dcp_json_val_t *ids = p_at(params, 1);
        uint32_t dst_cid = p_u32(params, 2, 0);
        if (ids && ids->type == DCP_JSON_ARRAY && dcp_rpc_find_chat(acc, dst_cid)) {
            for (size_t i = 0; i < ids->u.arr.len; i++) {
                if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                dcp_rpc_msg_t *src = dcp_rpc_find_msg(acc, (uint32_t)ids->u.arr.items[i]->u.number);
                if (src) {
                    dcp_rpc_msg_t *copy = dcp_rpc_append_msg(acc, dst_cid, 1U, src->text);
                    if (copy) {
                        dcp_create_uuid_mid(&srv->rng, copy->rfc724_mid, sizeof(copy->rfc724_mid));
                        copy->is_forwarded = true;
                        dcp_copy_str(copy->view_type, sizeof(copy->view_type), src->view_type);
                        dcp_copy_str(copy->file, sizeof(copy->file), src->file);
                        dcp_copy_str(copy->file_mime, sizeof(copy->file_mime), src->file_mime);
                        dcp_copy_str(copy->file_name, sizeof(copy->file_name), src->file_name);
                        copy->file_bytes = src->file_bytes;
                    }
                }
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        dcp_rpc_emit_event(srv, acc_id, "{\"kind\":\"ChatlistChanged\"}");
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "markseen_msgs") == 0) {
        const dcp_json_val_t *ids = p_at(params, 1);
        if (ids && ids->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < ids->u.arr.len; i++) {
                if (ids->u.arr.items[i]->type != DCP_JSON_NUMBER) continue;
                dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, (uint32_t)ids->u.arr.items[i]->u.number);
                if (m && (m->state == 10U || m->state == 13U)) m->state = 16U;
            }
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_fresh_msgs") == 0) {
        dcp_buf_append_char(&res, '[');
        bool first = true;
        for (size_t i = 0; i < acc->msg_count; i++) {
            if (!acc->msgs[i].deleted && acc->msgs[i].state == 10U) {
                if (!first) dcp_buf_append_char(&res, ',');
                dcp_buf_append_printf(&res, "%u", acc->msgs[i].id);
                first = false;
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "search_messages") == 0) {
        const char *q = p_str(params, 1);
        uint32_t cid = p_u32(params, 2, 0);
        dcp_buf_append_char(&res, '[');
        bool first = true;
        if (q && q[0]) {
            for (size_t i = 0; i < acc->msg_count; i++) {
                dcp_rpc_msg_t *m = &acc->msgs[i];
                if (m->deleted) continue;
                if (cid > 0U && m->chat_id != cid) continue;
                if (m->text && dcp_strcasestr(m->text, q)) {
                    if (!first) dcp_buf_append_char(&res, ',');
                    dcp_buf_append_printf(&res, "%u", m->id);
                    first = false;
                }
            }
        }
        dcp_buf_append_char(&res, ']');
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_draft") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (!ch || !ch->has_draft) {
            dcp_buf_append_str(&res, "null");
        } else {
            dcp_rpc_msg_t dm;
            memset(&dm, 0, sizeof(dm));
            dm.id = 0U;
            dm.chat_id = cid;
            dm.from_id = 1U;
            dm.text = ch->draft_text;
            dcp_copy_str(dm.view_type, sizeof(dm.view_type), ch->draft_file[0] ? "File" : "Text");
            dcp_copy_str(dm.system_msg_type, sizeof(dm.system_msg_type), "Unknown");
            dcp_copy_str(dm.file, sizeof(dm.file), ch->draft_file);
            dm.quote_msg_id = ch->draft_quote_id;
            dm.state = 22U;
            dcp_rpc_ser_message(acc, &dm, &res);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "misc_set_draft") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        const char *txt = p_str(params, 2);
        const char *file = p_str(params, 3);
        uint32_t qid = p_u32(params, 5, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) {
            bool any = (txt && txt[0]) || (file && file[0]) || qid > 0U;
            ch->has_draft = any;
            dcp_copy_str(ch->draft_text, sizeof(ch->draft_text), txt ? txt : "");
            dcp_copy_str(ch->draft_file, sizeof(ch->draft_file), file ? file : "");
            ch->draft_quote_id = qid;
            dcp_rpc_save_account(srv, acc);
        }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "remove_draft") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (ch) { ch->has_draft = false; ch->draft_text[0] = '\0'; ch->draft_file[0] = '\0'; ch->draft_quote_id = 0U; dcp_rpc_save_account(srv, acc); }
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "misc_send_draft") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, cid);
        if (!ch || !ch->has_draft) { pthread_mutex_unlock(&srv->state_mu); rc = rpc_err(out_response, id, -32010, "No draft"); goto finish; }
        dcp_rpc_msg_t *m = dcp_rpc_append_msg(acc, cid, 1U, ch->draft_text);
        uint32_t mid_num = m ? m->id : 0U;
        if (m) {
            dcp_create_uuid_mid(&srv->rng, m->rfc724_mid, sizeof(m->rfc724_mid));
            m->show_padlock = ch->is_encrypted;
        }
        ch->has_draft = false;
        ch->draft_text[0] = '\0';
        ch->draft_file[0] = '\0';
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        dcp_buf_append_printf(&res, "%u", mid_num);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    /* QR & SecureJoin Code Generation / Parsing */
    if (strcmp(method, "get_chat_securejoin_qr_code") == 0 || strcmp(method, "get_chat_securejoin_qr_code_svg") == 0) {
        uint32_t cid = p_u32(params, 1, 0);
        dcp_rpc_chat_t *ch = (cid > 0U) ? dcp_rpc_find_chat(acc, cid) : NULL;
        dcp_buf_t qr;
        dcp_buf_init(&qr);
        build_chat_qr(srv, acc, ch, &qr);
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        if (strcmp(method, "get_chat_securejoin_qr_code") == 0) {
            dcp_json_write_str(&res, dcp_buf_cstr(&qr));
        } else {
            dcp_buf_t svg;
            dcp_buf_init(&svg);
            dcp_qr_create_svg(dcp_buf_cstr(&qr), &svg);
            dcp_buf_append_char(&res, '[');
            dcp_json_write_str(&res, dcp_buf_cstr(&qr));
            dcp_buf_append_char(&res, ',');
            dcp_json_write_str(&res, dcp_buf_cstr(&svg));
            dcp_buf_append_char(&res, ']');
            dcp_buf_free(&svg);
        }
        dcp_buf_free(&qr);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "check_qr") == 0) {
        const char *qr_s = p_str(params, 1);
        dcp_qr_result_t qr;
        const char *self_addr = (acc->transport_count > 0U) ? acc->transports[0].addr : NULL;
        if (!qr_s || dcp_qr_parse(qr_s, self_addr, &qr) != DCP_OK) {
            dcp_buf_append_str(&res, "{\"kind\":\"text\",\"text\":");
            dcp_json_write_str(&res, qr_s ? qr_s : "");
            dcp_buf_append_char(&res, '}');
        } else if (qr.kind == DCP_QR_ASK_VERIFY_CONTACT) {
            dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, qr.addr, qr.name, true);
            dcp_buf_append_printf(&res, "{\"kind\":\"askVerifyContact\",\"contact_id\":%u,\"fingerprint\":", c ? c->id : 0U);
            dcp_json_write_str(&res, qr.fpr);
            dcp_buf_append_str(&res, ",\"invitenumber\":");
            dcp_json_write_str(&res, qr.invitenumber);
            dcp_buf_append_str(&res, ",\"authcode\":");
            dcp_json_write_str(&res, qr.auth);
            dcp_buf_append_printf(&res, ",\"is_v3\":%s}", qr.is_v3 ? "true" : "false");
        } else if (qr.kind == DCP_QR_ASK_VERIFY_GROUP) {
            dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, qr.addr, qr.name, true);
            dcp_buf_append_str(&res, "{\"kind\":\"askVerifyGroup\",\"grpname\":");
            dcp_json_write_str(&res, qr.group_name);
            dcp_buf_append_str(&res, ",\"grpid\":");
            dcp_json_write_str(&res, qr.grpid);
            dcp_buf_append_printf(&res, ",\"contact_id\":%u,\"fingerprint\":", c ? c->id : 0U);
            dcp_json_write_str(&res, qr.fpr);
            dcp_buf_append_str(&res, ",\"invitenumber\":");
            dcp_json_write_str(&res, qr.invitenumber);
            dcp_buf_append_str(&res, ",\"authcode\":");
            dcp_json_write_str(&res, qr.auth);
            dcp_buf_append_printf(&res, ",\"is_v3\":%s}", qr.is_v3 ? "true" : "false");
        } else if (qr.kind == DCP_QR_ASK_JOIN_BROADCAST) {
            dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, qr.addr, qr.name, true);
            dcp_buf_append_str(&res, "{\"kind\":\"askJoinBroadcast\",\"name\":");
            dcp_json_write_str(&res, qr.group_name);
            dcp_buf_append_str(&res, ",\"grpid\":");
            dcp_json_write_str(&res, qr.grpid);
            dcp_buf_append_printf(&res, ",\"contact_id\":%u,\"fingerprint\":", c ? c->id : 0U);
            dcp_json_write_str(&res, qr.fpr);
            dcp_buf_append_str(&res, ",\"invitenumber\":");
            dcp_json_write_str(&res, qr.invitenumber);
            dcp_buf_append_str(&res, ",\"authcode\":");
            dcp_json_write_str(&res, qr.auth);
            dcp_buf_append_printf(&res, ",\"is_v3\":%s}", qr.is_v3 ? "true" : "false");
        } else if (qr.kind == DCP_QR_ACCOUNT) {
            dcp_buf_append_str(&res, "{\"kind\":\"account\",\"domain\":");
            dcp_json_write_str(&res, qr.url);
            dcp_buf_append_char(&res, '}');
        } else if (qr.kind == DCP_QR_ADDR) {
            dcp_rpc_contact_t *c = dcp_rpc_upsert_contact(acc, qr.addr, qr.name, false);
            dcp_buf_append_printf(&res, "{\"kind\":\"addr\",\"contact_id\":%u,\"draft\":null}", c ? c->id : 0U);
        } else if (qr.kind == DCP_QR_URL) {
            dcp_buf_append_str(&res, "{\"kind\":\"url\",\"url\":");
            dcp_json_write_str(&res, qr.url);
            dcp_buf_append_char(&res, '}');
        } else {
            dcp_buf_append_str(&res, "{\"kind\":\"text\",\"text\":");
            dcp_json_write_str(&res, qr_s);
            dcp_buf_append_char(&res, '}');
        }
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    /* WebXDC */
    if (strcmp(method, "get_webxdc_info") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (!m || !m->file[0]) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32017, "Not a WebXDC message");
            goto finish;
        }
        char wname[128], wicon[64], wsrc[256];
        dcp_rpc_parse_webxdc_manifest(m->file, wname, sizeof(wname), wicon, sizeof(wicon), wsrc, sizeof(wsrc));
        if (!wname[0]) dcp_copy_str(wname, sizeof(wname), m->file_name[0] ? m->file_name : "WebXDC");
        char self_seed[256];
        snprintf(self_seed, sizeof(self_seed), "%s-%s",
                 acc->has_key ? acc->self_key.pub.fpr_hex : "SELF", m->rfc724_mid);
        uint8_t sh[32];
        char self_addr[65];
        dcp_sha256((const uint8_t *)self_seed, strlen(self_seed), sh);
        dcp_hex_encode(sh, 32U, false, self_addr);
        dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, m->chat_id);

        dcp_buf_append_str(&res, "{\"name\":");
        dcp_json_write_str(&res, wname);
        dcp_buf_append_str(&res, ",\"icon\":");
        dcp_json_write_str(&res, wicon);
        dcp_buf_append_str(&res, ",\"document\":");
        if (m->webxdc_document[0]) dcp_json_write_str(&res, m->webxdc_document); else dcp_buf_append_str(&res, "null");
        dcp_buf_append_str(&res, ",\"summary\":");
        if (m->webxdc_summary[0]) dcp_json_write_str(&res, m->webxdc_summary); else dcp_buf_append_str(&res, "null");
        dcp_buf_append_str(&res, ",\"sourceCodeUrl\":");
        if (wsrc[0]) dcp_json_write_str(&res, wsrc); else dcp_buf_append_str(&res, "null");
        dcp_buf_append_str(&res, ",\"internetAccess\":false,\"selfAddr\":");
        dcp_json_write_str(&res, self_addr);
        dcp_buf_append_printf(&res, ",\"isAppSender\":%s,\"isBroadcast\":%s,\"sendUpdateInterval\":10000,\"sendUpdateMaxSize\":128000}",
                              m->from_id == 1U ? "true" : "false",
                              (ch && (ch->type == DCP_RPC_CHAT_OUT_BROADCAST || ch->type == DCP_RPC_CHAT_IN_BROADCAST)) ? "true" : "false");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "get_webxdc_blob") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        const char *entry = p_str(params, 2);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        dcp_buf_t data, b64;
        dcp_buf_init(&data);
        dcp_buf_init(&b64);
        bool ok = (m && m->file[0] && entry && dcp_rpc_read_zip_entry(m->file, entry, &data));
        pthread_mutex_unlock(&srv->state_mu);
        if (!ok) {
            rc = rpc_err(out_response, id, -32018, "WebXDC blob not found");
        } else {
            dcp_b64_encode(data.data, data.len, false, true, &b64);
            dcp_json_write_str(&res, dcp_buf_cstr(&b64));
            rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        }
        dcp_buf_free(&data);
        dcp_buf_free(&b64);
        goto finish;
    }
    if (strcmp(method, "get_webxdc_href") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (m && m->webxdc_href[0]) dcp_json_write_str(&res, m->webxdc_href);
        else dcp_buf_append_str(&res, "null");
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }
    if (strcmp(method, "send_webxdc_status_update") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        const char *upd_str = p_str(params, 2);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        if (!m || !upd_str) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32017, "WebXDC message not found");
            goto finish;
        }
        dcp_json_val_t *uj = NULL;
        if (dcp_json_parse(upd_str, &uj) != DCP_OK || !uj) {
            pthread_mutex_unlock(&srv->state_mu);
            rc = rpc_err(out_response, id, -32602, "Invalid WebXDC update JSON");
            goto finish;
        }
        const char *sum = dcp_json_get_str(uj, "summary");
        if (sum) dcp_copy_str(m->webxdc_summary, sizeof(m->webxdc_summary), sum);
        const char *doc = dcp_json_get_str(uj, "document");
        if (doc) dcp_copy_str(m->webxdc_document, sizeof(m->webxdc_document), doc);

        if (m->webxdc_update_count == m->webxdc_update_cap) {
            size_t ncap = m->webxdc_update_cap ? m->webxdc_update_cap * 2U : 8U;
            dcp_rpc_webxdc_upd_t *nu = (dcp_rpc_webxdc_upd_t *)realloc(m->webxdc_updates, ncap * sizeof(*nu));
            if (nu) { m->webxdc_updates = nu; m->webxdc_update_cap = ncap; }
        }
        uint32_t serial = (uint32_t)(m->webxdc_update_count + 1U);
        if (m->webxdc_update_count < m->webxdc_update_cap) {
            dcp_rpc_webxdc_upd_t *slot = &m->webxdc_updates[m->webxdc_update_count++];
            slot->serial = serial;
            dcp_buf_t uobj;
            dcp_buf_init(&uobj);
            const dcp_json_val_t *pl = dcp_json_get(uj, "payload");
            dcp_buf_append_printf(&uobj, "{\"serial\":%u,\"max_serial\":%u,\"payload\":", serial, serial);
            if (pl) dcp_json_serialize(pl, &uobj); else dcp_buf_append_str(&uobj, "null");
            if (sum) { dcp_buf_append_str(&uobj, ",\"summary\":"); dcp_json_write_str(&uobj, sum); }
            if (doc) { dcp_buf_append_str(&uobj, ",\"document\":"); dcp_json_write_str(&uobj, doc); }
            dcp_buf_append_char(&uobj, '}');
            dcp_copy_str(slot->json, sizeof(slot->json), dcp_buf_cstr(&uobj));
            dcp_buf_free(&uobj);
        }
        dcp_json_free(uj);
        dcp_rpc_save_account(srv, acc);
        pthread_mutex_unlock(&srv->state_mu);
        char ev[128];
        snprintf(ev, sizeof(ev), "{\"kind\":\"WebxdcStatusUpdate\",\"msgId\":%u,\"statusUpdateSerial\":%u}", mid_num, serial);
        dcp_rpc_emit_event(srv, acc_id, ev);
        rc = rpc_ok(out_response, id, "null");
        goto finish;
    }
    if (strcmp(method, "get_webxdc_status_updates") == 0) {
        uint32_t mid_num = p_u32(params, 1, 0);
        uint32_t last_serial = p_u32(params, 2, 0);
        dcp_rpc_msg_t *m = dcp_rpc_find_msg(acc, mid_num);
        dcp_buf_t arr;
        dcp_buf_init(&arr);
        dcp_buf_append_char(&arr, '[');
        bool first = true;
        if (m) {
            for (size_t i = 0; i < m->webxdc_update_count; i++) {
                if (m->webxdc_updates[i].serial > last_serial) {
                    if (!first) dcp_buf_append_char(&arr, ',');
                    dcp_buf_append_str(&arr, m->webxdc_updates[i].json);
                    first = false;
                }
            }
        }
        dcp_buf_append_char(&arr, ']');
        dcp_json_write_str(&res, dcp_buf_cstr(&arr));
        dcp_buf_free(&arr);
        pthread_mutex_unlock(&srv->state_mu);
        rc = rpc_ok(out_response, id, dcp_buf_cstr(&res));
        goto finish;
    }

    pthread_mutex_unlock(&srv->state_mu);
    rc = rpc_err(out_response, id, -32601, "Method not found");

finish:
    dcp_buf_free(&res);
    dcp_json_free(req);
    return rc;
}

/* -------------------------------------------------------------------------- */
/* Multi-Threaded Concurrent stdio Loop                                       */
/* -------------------------------------------------------------------------- */

typedef struct worker_task {
    dcp_rpc_server_t *srv;
    char             *line;
    pthread_mutex_t  *cnt_mu;
    pthread_cond_t   *cnt_cv;
    int              *active_cnt;
} worker_task_t;

static void *worker_main(void *arg) {
    worker_task_t *t = (worker_task_t *)arg;
    dcp_buf_t resp;
    dcp_buf_init(&resp);
    if (dcp_rpc_handle_line(t->srv, t->line, &resp) == DCP_OK && resp.len > 0U) {
        write_stdout_line(t->srv, dcp_buf_cstr(&resp), resp.len);
    }
    dcp_buf_free(&resp);
    free(t->line);

    pthread_mutex_lock(t->cnt_mu);
    (*t->active_cnt)--;
    pthread_cond_broadcast(t->cnt_cv);
    pthread_mutex_unlock(t->cnt_mu);
    free(t);
    return NULL;
}

static bool should_run_async(const char *line) {
    return strstr(line, "\"get_next_event\"") != NULL ||
           strstr(line, "\"get_next_event_batch\"") != NULL ||
           strstr(line, "\"add_transport_from_qr\"") != NULL ||
           strstr(line, "\"init_transports\"") != NULL ||
           strstr(line, "\"secure_join\"") != NULL ||
           strstr(line, "\"get_http_response\"") != NULL;
}

int dcp_rpc_server_run_stdio(dcp_rpc_server_t *srv) {
    pthread_mutex_t cnt_mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cnt_cv = PTHREAD_COND_INITIALIZER;
    int active_cnt = 0;

    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;
    dcp_buf_t resp;
    dcp_buf_init(&resp);

    while ((nread = getline(&line, &cap, stdin)) != -1) {
        while (nread > 0 && (line[nread - 1] == '\n' || line[nread - 1] == '\r')) {
            line[--nread] = '\0';
        }
        if (nread == 0) continue;

        if (should_run_async(line)) {
            worker_task_t *t = (worker_task_t *)malloc(sizeof(*t));
            if (t) {
                t->srv = srv;
                t->line = strdup(line);
                t->cnt_mu = &cnt_mu;
                t->cnt_cv = &cnt_cv;
                t->active_cnt = &active_cnt;
                pthread_mutex_lock(&cnt_mu);
                active_cnt++;
                pthread_mutex_unlock(&cnt_mu);
                pthread_t th;
                if (pthread_create(&th, NULL, worker_main, t) == 0) {
                    pthread_detach(th);
                    continue;
                }
                pthread_mutex_lock(&cnt_mu);
                active_cnt--;
                pthread_mutex_unlock(&cnt_mu);
                free(t->line);
                free(t);
            }
        }

        if (dcp_rpc_handle_line(srv, line, &resp) == DCP_OK && resp.len > 0U) {
            write_stdout_line(srv, dcp_buf_cstr(&resp), resp.len);
        }
    }

    free(line);
    dcp_buf_free(&resp);

    /* Signal shutdown so any blocked get_next_event threads exit cleanly */
    pthread_mutex_lock(&srv->state_mu);
    srv->shutting_down = true;
    pthread_mutex_unlock(&srv->state_mu);
    pthread_mutex_lock(&srv->ev_mu);
    pthread_cond_broadcast(&srv->ev_cv);
    pthread_mutex_unlock(&srv->ev_mu);

    pthread_mutex_lock(&cnt_mu);
    while (active_cnt > 0) {
        pthread_cond_wait(&cnt_cv, &cnt_mu);
    }
    pthread_mutex_unlock(&cnt_mu);
    pthread_cond_destroy(&cnt_cv);
    pthread_mutex_destroy(&cnt_mu);
    return 0;
}
