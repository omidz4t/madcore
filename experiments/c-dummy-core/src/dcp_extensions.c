/**
 * @file dcp_extensions.c
 * @brief DCP-0025 WebXDC, DCP-0026 Peer Channels, DCP-0027 WebRTC Calls, and
 *        DCP-0028 Locations KML 2.2 (pure ISO C11).
 */
#include "dcp_extensions.h"
#include "dcp_json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* DCP-0025: WebXDC (stored ZIP, manifest, self_addr, status updates)         */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_webxdc_self_addr(const char *self_fpr_upper, const char *instance_mid, char out_hex[65]) {
    if (!self_fpr_upper || !instance_mid || !out_hex) return DCP_ERR_INVALID_ARG;
    char fpr[65], mid[256];
    dcp_copy_str(fpr, sizeof(fpr), self_fpr_upper);
    dcp_strtoupper_inplace(fpr);
    dcp_imf_strip_angle_brackets(instance_mid, mid, sizeof(mid));
    dcp_buf_t in;
    dcp_buf_init(&in);
    dcp_buf_append_printf(&in, "%s-%s", fpr, mid);
    uint8_t digest[32];
    dcp_sha256(in.data, in.len, digest);
    dcp_hex_encode(digest, 32U, false, out_hex);
    dcp_buf_free(&in);
    return DCP_OK;
}

static uint32_t crc32_compute(const uint8_t *data, size_t len) {
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xedb88320U) : (crc >> 1);
        }
    }
    return ~crc;
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

dcp_status_t dcp_webxdc_build_zip(const dcp_zip_entry_t *entries, size_t count, dcp_buf_t *out_zip) {
    if (!entries || !out_zip) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_zip);
    dcp_buf_t cd;
    dcp_buf_init(&cd);

    for (size_t i = 0; i < count; i++) {
        uint32_t local_off = (uint32_t)out_zip->len;
        uint16_t nlen = (uint16_t)strlen(entries[i].name);
        uint32_t dlen = (uint32_t)entries[i].len;
        uint32_t crc = crc32_compute(entries[i].data, entries[i].len);

        uint8_t lfh[30];
        memset(lfh, 0, sizeof(lfh));
        put_le32(lfh + 0, 0x04034b50U);
        put_le16(lfh + 4, 20U);
        put_le32(lfh + 14, crc);
        put_le32(lfh + 18, dlen);
        put_le32(lfh + 22, dlen);
        put_le16(lfh + 26, nlen);
        dcp_buf_append(out_zip, lfh, sizeof(lfh));
        dcp_buf_append(out_zip, entries[i].name, nlen);
        if (dlen > 0) dcp_buf_append(out_zip, entries[i].data, dlen);

        uint8_t cdh[46];
        memset(cdh, 0, sizeof(cdh));
        put_le32(cdh + 0, 0x02014b50U);
        put_le16(cdh + 4, 20U);
        put_le16(cdh + 6, 20U);
        put_le32(cdh + 16, crc);
        put_le32(cdh + 20, dlen);
        put_le32(cdh + 24, dlen);
        put_le16(cdh + 28, nlen);
        put_le32(cdh + 42, local_off);
        dcp_buf_append(&cd, cdh, sizeof(cdh));
        dcp_buf_append(&cd, entries[i].name, nlen);
    }

    uint32_t cd_off = (uint32_t)out_zip->len;
    uint32_t cd_sz = (uint32_t)cd.len;
    dcp_buf_append(out_zip, cd.data, cd.len);
    dcp_buf_free(&cd);

    uint8_t eocd[22];
    memset(eocd, 0, sizeof(eocd));
    put_le32(eocd + 0, 0x06054b50U);
    put_le16(eocd + 8, (uint16_t)count);
    put_le16(eocd + 10, (uint16_t)count);
    put_le32(eocd + 12, cd_sz);
    put_le32(eocd + 16, cd_off);
    return dcp_buf_append(out_zip, eocd, sizeof(eocd));
}

dcp_status_t dcp_webxdc_zip_get(const uint8_t *zip, size_t zip_len, const char *path, dcp_buf_t *out_data) {
    if (!zip || !path || !out_data) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_data);
    while (*path == '/') path++; /* DCP-0025: strip leading '/' */
    size_t pos = 0;
    while (pos + 30U <= zip_len) {
        if (get_le32(zip + pos) != 0x04034b50U) break;
        uint16_t method = get_le16(zip + pos + 8);
        uint32_t comp_sz = get_le32(zip + pos + 18);
        uint16_t nlen = get_le16(zip + pos + 26);
        uint16_t xlen = get_le16(zip + pos + 28);
        pos += 30U;
        if (pos + nlen + xlen + comp_sz > zip_len) return DCP_ERR_PARSE;
        const char *name = (const char *)(zip + pos);
        pos += nlen + xlen;
        if (strlen(path) == nlen && memcmp(name, path, nlen) == 0) {
            if (method != 0) return DCP_ERR_UNSUPPORTED;
            return dcp_buf_append(out_data, zip + pos, comp_sz);
        }
        pos += comp_sz;
    }
    return DCP_ERR_NOT_FOUND;
}

static void parse_toml_val(const char *line, const char *key, char *out, size_t out_cap) {
    size_t klen = strlen(key);
    while (*line == ' ' || *line == '\t') line++;
    if (strncmp(line, key, klen) != 0) return;
    line += klen;
    while (*line == ' ' || *line == '\t') line++;
    if (*line != '=') return;
    line++;
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '"') {
        line++;
        size_t w = 0;
        while (*line && *line != '"' && w + 1U < out_cap) out[w++] = *line++;
        out[w] = '\0';
    } else {
        size_t w = 0;
        while (*line && *line != '\r' && *line != '\n' && *line != '#' && w + 1U < out_cap) {
            out[w++] = *line++;
        }
        out[w] = '\0';
        char *t = dcp_trim_inplace(out);
        if (t != out) memmove(out, t, strlen(t) + 1U);
    }
}

dcp_status_t dcp_webxdc_parse_manifest(const char *toml, dcp_webxdc_manifest_t *out) {
    if (!toml || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    char min_api_s[32] = { 0 };
    const char *p = toml;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        char *line = dcp_strndup(p, ll);
        if (line) {
            parse_toml_val(line, "name", out->name, sizeof(out->name));
            parse_toml_val(line, "min_api", min_api_s, sizeof(min_api_s));
            parse_toml_val(line, "source_code_url", out->source_code_url, sizeof(out->source_code_url));
            parse_toml_val(line, "request_integration", out->request_integration, sizeof(out->request_integration));
            free(line);
        }
        p = nl ? (nl + 1) : (p + ll);
    }
    if (min_api_s[0]) out->min_api = (uint32_t)strtoul(min_api_s, NULL, 10);
    return DCP_OK;
}

dcp_status_t dcp_webxdc_get_index_html(const uint8_t *zip, size_t zip_len, dcp_buf_t *out_html) {
    dcp_buf_t man;
    dcp_buf_init(&man);
    if (dcp_webxdc_zip_get(zip, zip_len, "manifest.toml", &man) == DCP_OK) {
        dcp_webxdc_manifest_t m;
        dcp_webxdc_parse_manifest(dcp_buf_cstr(&man), &m);
        if (m.min_api > DCP_WEBXDC_API_VERSION) {
            dcp_buf_free(&man);
            dcp_buf_clear(out_html);
            return dcp_buf_append_str(out_html,
                "<!DOCTYPE html>This Webxdc requires a newer Delta Chat version.");
        }
    }
    dcp_buf_free(&man);
    return dcp_webxdc_zip_get(zip, zip_len, "/index.html", out_html);
}

dcp_status_t dcp_webxdc_build_status_update(dcp_rng_t *rng, int64_t now, const char *from_addr,
                                            const dcp_keypair_t *from_key, const char *to_addr,
                                            const dcp_keypair_t *to_key, const char *instance_mid,
                                            const char *updates_json, dcp_buf_t *out_rfc5322) {
    if (!rng || !from_addr || !from_key || !to_addr || !to_key || !instance_mid || !updates_json) {
        return DCP_ERR_INVALID_ARG;
    }
    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), from_addr);
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), to_addr);
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
    dcp_headers_add(&spec.extra_headers, "Auto-Submitted", "auto-generated");
    char mid[256], irt[260];
    dcp_imf_strip_angle_brackets(instance_mid, mid, sizeof(mid));
    snprintf(irt, sizeof(irt), "<%s>", mid);
    dcp_headers_add(&spec.extra_headers, "In-Reply-To", irt);

    dcp_keypair_t recips[2];
    dcp_keypair_public_copy(to_key, &recips[0]);
    dcp_keypair_public_copy(from_key, &recips[1]);
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = true;
    spec.enc_opt.signer = from_key;
    spec.enc_opt.recipients = recips;
    spec.enc_opt.recipient_count = 2U;

    dcp_mime_part_t parts[2];
    memset(parts, 0, sizeof(parts));
    dcp_buf_init(&parts[0].data);
    dcp_buf_init(&parts[1].data);
    dcp_copy_str(parts[0].content_type, sizeof(parts[0].content_type), "text/plain; charset=utf-8");
    dcp_buf_append_str(&parts[0].data, "Webxdc Status Update");
    dcp_copy_str(parts[1].content_type, sizeof(parts[1].content_type), "application/json");
    dcp_copy_str(parts[1].disposition, sizeof(parts[1].disposition), "attachment");
    dcp_copy_str(parts[1].filename, sizeof(parts[1].filename), "status-update.json");
    dcp_buf_append_str(&parts[1].data, updates_json);

    spec.multipart_subtype = "report; report-type=status-update";
    spec.parts = parts;
    spec.part_count = 2U;
    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_buf_free(&parts[0].data);
    dcp_buf_free(&parts[1].data);
    dcp_headers_free(&spec.extra_headers);
    return st;
}

/* -------------------------------------------------------------------------- */
/* DCP-0026: Ephemeral Realtime Peer Channels (Iroh Gossip)                   */
/* -------------------------------------------------------------------------- */

void dcp_gossip_topic_encode(const uint8_t topic[32], char out_b32[53]) {
    dcp_buf_t b;
    dcp_buf_init(&b);
    dcp_base32_encode(topic, 32U, true, false, &b);
    dcp_copy_str(out_b32, 53U, dcp_buf_cstr(&b));
    dcp_buf_free(&b);
}

dcp_status_t dcp_gossip_topic_decode(const char *b32, uint8_t out_topic[32]) {
    if (!b32) return DCP_ERR_INVALID_ARG;
    dcp_buf_t raw;
    dcp_buf_init(&raw);
    dcp_status_t st = dcp_base32_decode(b32, strlen(b32), &raw);
    if (st == DCP_OK && raw.len == 32U) {
        memcpy(out_topic, raw.data, 32U);
    } else {
        st = DCP_ERR_PARSE;
    }
    dcp_buf_free(&raw);
    return st;
}

dcp_status_t dcp_gossip_sanitize_node_addr(const char *node_addr_json, dcp_buf_t *out_json) {
    dcp_json_val_t *root = NULL;
    dcp_status_t st = dcp_json_parse(node_addr_json, &root);
    if (st != DCP_OK) return st;
    const char *node_id = dcp_json_get_str(root, "node_id");
    const char *relay_url = dcp_json_get_str(root, "relay_url");
    /* DCP-0026: require non-null relay_url and strip direct_addresses to [] */
    if (!node_id || !relay_url || !relay_url[0]) {
        dcp_json_free(root);
        return DCP_ERR_DENIED;
    }
    dcp_buf_clear(out_json);
    dcp_buf_append_str(out_json, "{\"node_id\":");
    dcp_json_write_str(out_json, node_id);
    dcp_buf_append_str(out_json, ",\"relay_url\":");
    dcp_json_write_str(out_json, relay_url);
    st = dcp_buf_append_str(out_json, ",\"direct_addresses\":[]}");
    dcp_json_free(root);
    return st;
}

dcp_status_t dcp_gossip_frame_encode(const uint8_t *payload, size_t len, int32_t *seq_state,
                                     const uint8_t sender_pubkey[32], dcp_buf_t *out_frame) {
    if (!seq_state || !sender_pubkey || !out_frame) return DCP_ERR_INVALID_ARG;
    if (len + 36U > DCP_GOSSIP_MAX_MSG_SIZE) return DCP_ERR_LIMIT;
    dcp_buf_clear(out_frame);
    if (len > 0 && payload) dcp_buf_append(out_frame, payload, len);
    /* DCP-0026: wrapping_add(1) before send (first packet seq_num == 1) */
    uint32_t u = (uint32_t)(*seq_state) + 1U;
    *seq_state = (int32_t)u;
    uint8_t seq_le[4];
    put_le32(seq_le, u);
    dcp_buf_append(out_frame, seq_le, 4U);
    return dcp_buf_append(out_frame, sender_pubkey, 32U);
}

dcp_status_t dcp_gossip_frame_decode(const uint8_t *frame, size_t frame_len,
                                     dcp_buf_t *out_payload, int32_t *out_seq, uint8_t out_pubkey[32]) {
    if (!frame || frame_len < 36U || !out_payload) return DCP_ERR_PARSE;
    size_t plen = frame_len - 36U;
    dcp_buf_clear(out_payload);
    if (plen > 0) dcp_buf_append(out_payload, frame, plen);
    if (out_seq) *out_seq = (int32_t)get_le32(frame + plen);
    if (out_pubkey) memcpy(out_pubkey, frame + plen + 4U, 32U);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* DCP-0027: WebRTC Call Signaling                                            */
/* -------------------------------------------------------------------------- */

dcp_call_state_t dcp_call_eval_state(const dcp_call_record_t *rec, int64_t now, int64_t *out_duration_sec) {
    if (out_duration_sec) *out_duration_sec = 0;
    bool accepted = (rec->accepted_ts > 0);
    bool canceled = (rec->canceled_ts > 0);
    bool ended = (rec->ended_ts > 0);
    int64_t rem = rec->timestamp_sent + DCP_CALL_RINGING_SEC - now;
    if (rem < 0) rem = 0;
    if (rem > DCP_CALL_RINGING_SEC) rem = DCP_CALL_RINGING_SEC;
    bool stale = (rec->is_incoming || rec->timestamp_sent != 0) && rem <= 0;

    if (accepted && ended) {
        int64_t dur = rec->ended_ts - rec->accepted_ts;
        if (dur <= 0) dur = 1;
        if (out_duration_sec) *out_duration_sec = dur;
        return DCP_CALL_COMPLETED;
    }
    if (accepted) return DCP_CALL_ACTIVE;
    if (rec->is_incoming) {
        if (canceled) return DCP_CALL_MISSED;
        if (ended) return DCP_CALL_DECLINED;
        if (stale) return DCP_CALL_MISSED;
        return DCP_CALL_ALERTING;
    }
    if (canceled) return DCP_CALL_CANCELED;
    if (ended || stale) return DCP_CALL_DECLINED;
    return DCP_CALL_ALERTING;
}

dcp_status_t dcp_call_format_turn_json(const char *metadata_turn, int64_t now, dcp_buf_t *out_json, int64_t *out_exp) {
    dcp_buf_clear(out_json);
    char host[128] = "turn.delta.chat";
    char port[16] = "3478";
    char user[64] = "public";
    char cred[128] = "o4tR7yG4rG2slhXqRUf9zgmHz";
    int64_t exp = now + 7 * 86400;

    if (metadata_turn && metadata_turn[0]) {
        /* Format: <hostname>:<port>:<expiration_unix_ts>:<password> */
        char *copy = dcp_strdup(metadata_turn);
        if (copy) {
            char *c1 = strchr(copy, ':');
            char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
            char *c3 = c2 ? strchr(c2 + 1, ':') : NULL;
            if (c1 && c2 && c3 && c1 > copy && c2 > c1 + 1 && c3 > c2 + 1) {
                *c1 = *c2 = *c3 = '\0';
                char *ep = NULL;
                long pnum = strtol(c1 + 1, &ep, 10);
                if (ep && *ep == '\0' && pnum > 0 && pnum <= 65535) {
                    dcp_copy_str(host, sizeof(host), copy);
                    dcp_copy_str(port, sizeof(port), c1 + 1);
                    dcp_copy_str(user, sizeof(user), c2 + 1);
                    dcp_copy_str(cred, sizeof(cred), c3 + 1);
                    exp = (int64_t)strtoll(user, NULL, 10);
                }
            }
            free(copy);
        }
    }
    if (out_exp) *out_exp = exp;
    bool is_v6 = (strchr(host, ':') != NULL && host[0] != '[');
    return dcp_buf_append_printf(
        out_json,
        "[{\"urls\":[\"turn:%s%s%s:%s\"],\"username\":\"%s\",\"credential\":\"%s\"}]",
        is_v6 ? "[" : "", host, is_v6 ? "]" : "", port, user, cred);
}

static dcp_status_t build_call_msg(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                   const char *to_addr, const dcp_keypair_t *to_key, const char *content_tok,
                                   const char *hdr_name, const char *hdr_plain, const char *video_flag,
                                   const char *in_reply_to, const char *body, dcp_buf_t *out_rfc5322) {
    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), from_addr);
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), to_addr);
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
    dcp_headers_add(&spec.extra_headers, "Chat-Content", content_tok);
    if (in_reply_to && in_reply_to[0]) {
        char m[256], irt[260];
        dcp_imf_strip_angle_brackets(in_reply_to, m, sizeof(m));
        snprintf(irt, sizeof(irt), "<%s>", m);
        dcp_headers_add(&spec.extra_headers, "In-Reply-To", irt);
    }
    if (hdr_name && hdr_plain) {
        dcp_buf_t enc;
        dcp_buf_init(&enc);
        dcp_rfc2047_b_encode(hdr_plain, &enc);
        dcp_headers_add(&spec.extra_headers, hdr_name, dcp_buf_cstr(&enc));
        dcp_buf_free(&enc);
    }
    if (video_flag) {
        dcp_buf_t enc;
        dcp_buf_init(&enc);
        dcp_rfc2047_b_encode(video_flag, &enc);
        dcp_headers_add(&spec.extra_headers, "Chat-Webrtc-Has-Video-Initially", dcp_buf_cstr(&enc));
        dcp_buf_free(&enc);
    }
    dcp_keypair_t recips[2];
    dcp_keypair_public_copy(to_key, &recips[0]);
    dcp_keypair_public_copy(from_key, &recips[1]);
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = true;
    spec.enc_opt.signer = from_key;
    spec.enc_opt.recipients = recips;
    spec.enc_opt.recipient_count = 2U;
    spec.body = (const uint8_t *)body;
    spec.body_len = strlen(body);
    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_headers_free(&spec.extra_headers);
    return st;
}

dcp_status_t dcp_call_build_offer(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                  const char *to_addr, const dcp_keypair_t *to_key,
                                  const char *sdp_offer, bool has_video, dcp_buf_t *out_rfc5322) {
    return build_call_msg(rng, now, from_addr, from_key, to_addr, to_key,
                          "call", "Chat-Webrtc-Room", sdp_offer, has_video ? "1" : "0", NULL,
                          "[This is a 'Call'. The sender uses an experiment not supported on your version yet]",
                          out_rfc5322);
}

dcp_status_t dcp_call_build_answer(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                   const char *to_addr, const dcp_keypair_t *to_key,
                                   const char *call_mid, const char *sdp_answer, dcp_buf_t *out_rfc5322) {
    return build_call_msg(rng, now, from_addr, from_key, to_addr, to_key,
                          "call-accepted", "Chat-Webrtc-Accepted", sdp_answer, NULL, call_mid,
                          "[Call accepted]", out_rfc5322);
}

dcp_status_t dcp_call_build_ended(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                  const char *to_addr, const dcp_keypair_t *to_key,
                                  const char *call_mid, dcp_buf_t *out_rfc5322) {
    return build_call_msg(rng, now, from_addr, from_key, to_addr, to_key,
                          "call-ended", NULL, NULL, NULL, call_mid,
                          "[Call ended]", out_rfc5322);
}

/* -------------------------------------------------------------------------- */
/* DCP-0028: Locations KML 2.2                                                */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_kml_generate(const dcp_location_point_t *points, size_t count, bool is_poi, dcp_buf_t *out_xml) {
    dcp_buf_clear(out_xml);
    dcp_status_t st = dcp_buf_append_str(out_xml,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<kml xmlns=\"http://www.opengis.net/kml/2.2\">\n"
        "<Document>\n");
    for (size_t i = 0; st == DCP_OK && i < count; i++) {
        char iso[32];
        dcp_format_iso8601_utc(points[i].timestamp, iso, sizeof(iso));
        if (!is_poi && points[i].has_accuracy) {
            st = dcp_buf_append_printf(out_xml,
                "<Placemark><Timestamp><when>%s</when></Timestamp><Point>"
                "<coordinates accuracy=\"%.6g\">%.6f,%.6f</coordinates></Point></Placemark>\n",
                iso, points[i].accuracy, points[i].longitude, points[i].latitude);
        } else {
            st = dcp_buf_append_printf(out_xml,
                "<Placemark><Timestamp><when>%s</when></Timestamp><Point>"
                "<coordinates>%.6f,%.6f</coordinates></Point></Placemark>\n",
                iso, points[i].longitude, points[i].latitude);
        }
    }
    if (st == DCP_OK) st = dcp_buf_append_str(out_xml, "</Document>\n</kml>\n");
    return st;
}

static void strip_ws_copy(const char *src, size_t len, char *out, size_t out_cap) {
    size_t w = 0;
    for (size_t i = 0; i < len && w + 1U < out_cap; i++) {
        if (!isspace((unsigned char)src[i])) out[w++] = src[i];
    }
    out[w] = '\0';
}

dcp_status_t dcp_kml_parse(const char *xml, size_t xml_len, int64_t now,
                           dcp_location_point_t *out_points, size_t max_points, size_t *out_count) {
    if (!xml || !out_points || !out_count) return DCP_ERR_INVALID_ARG;
    if (xml_len > DCP_KML_MAX_BYTES) return DCP_ERR_LIMIT;
    *out_count = 0;

    const char *p = xml;
    while (p && *out_count < max_points) {
        const char *ps = dcp_strcasestr(p, "<placemark");
        if (!ps) break;
        const char *pe = dcp_strcasestr(ps, "</placemark>");
        if (!pe) break;

        dcp_location_point_t pt;
        memset(&pt, 0, sizeof(pt));

        /* Parse <when> */
        const char *ws = dcp_strcasestr(ps, "<when>");
        if (ws && ws < pe) {
            ws += 6;
            const char *we = dcp_strcasestr(ws, "</when>");
            if (we && we <= pe) {
                char wbuf[64];
                strip_ws_copy(ws, (size_t)(we - ws), wbuf, sizeof(wbuf));
                /* DCP-0028: < 19 chars leaves ts=0 (dropped); >= 19 unparseable falls back to now */
                if (strlen(wbuf) >= 19U) {
                    int64_t parsed = 0;
                    if (dcp_parse_iso8601_utc(wbuf, &parsed)) {
                        pt.timestamp = parsed > now ? now : parsed;
                    } else {
                        pt.timestamp = now;
                    }
                }
            }
        }

        /* Parse <coordinates [accuracy="..."]>lon,lat</coordinates> */
        const char *cs = dcp_strcasestr(ps, "<coordinates");
        if (cs && cs < pe) {
            const char *gt = strchr(cs, '>');
            const char *ce = gt ? dcp_strcasestr(gt + 1, "</coordinates>") : NULL;
            if (gt && ce && ce <= pe) {
                const char *acc = dcp_strcasestr(cs, "accuracy=\"");
                if (acc && acc < gt) {
                    pt.accuracy = strtod(acc + 10, NULL);
                    pt.has_accuracy = true;
                }
                char cbuf[128];
                strip_ws_copy(gt + 1, (size_t)(ce - (gt + 1)), cbuf, sizeof(cbuf));
                /* DCP-0028: strict 2-component lon,lat; 3-component lon,lat,alt fails lat parse -> 0.0 -> dropped */
                char *comma = strchr(cbuf, ',');
                if (comma) {
                    *comma = '\0';
                    char *end_lon = NULL, *end_lat = NULL;
                    double lon = strtod(cbuf, &end_lon);
                    double lat = strtod(comma + 1, &end_lat);
                    if (end_lon && *end_lon == '\0' && end_lat && *end_lat == '\0') {
                        pt.longitude = lon;
                        pt.latitude = lat;
                    }
                }
            }
        }

        if (pt.timestamp != 0 && pt.latitude != 0.0 && pt.longitude != 0.0) {
            out_points[(*out_count)++] = pt;
        }
        p = pe + 12;
    }
    return DCP_OK;
}

bool dcp_location_should_send_track(int64_t last_sent, int64_t now) {
    return now > last_sent + DCP_LOCATION_MIN_INTERVAL_SEC;
}
