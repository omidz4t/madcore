/**
 * @file dcp_account.c
 * @brief DCP-0022 Multi-Device Sync, DCP-0023 POSIX USTAR Tar Backup, and
 *        DCP-0024 Push Token / AppVersions / Statistics (pure ISO C11).
 */
#include "dcp_account.h"
#include "dcp_json.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* DCP-0022: Multi-Device Account Synchronization                             */
/* -------------------------------------------------------------------------- */

bool dcp_sync_is_config_allowed(const char *key) {
    if (!key) return false;
    return strcmp(key, "displayname") == 0 ||
           strcmp(key, "mdns_enabled") == 0 ||
           strcmp(key, "selfavatar") == 0 ||
           strcmp(key, "selfstatus") == 0;
}

bool dcp_sync_transport_remove_wins(int64_t remove_ts, int64_t add_ts) {
    return remove_ts >= add_ts; /* removal wins ties */
}

dcp_status_t dcp_sync_build_config_item(int64_t ts, const char *key, const char *val, dcp_buf_t *out_json) {
    if (!dcp_sync_is_config_allowed(key)) return DCP_ERR_DENIED;
    dcp_buf_clear(out_json);
    dcp_buf_append_printf(out_json, "{\"timestamp\":%" PRId64 ",\"data\":{\"Config\":{\"key\":", ts);
    dcp_json_write_str(out_json, key);
    dcp_buf_append_str(out_json, ",\"val\":");
    dcp_json_write_str(out_json, val ? val : "");
    return dcp_buf_append_str(out_json, "}}}");
}

dcp_status_t dcp_sync_build_delete_msgs_item(int64_t ts, const char *const *mids, size_t count, dcp_buf_t *out_json) {
    dcp_buf_clear(out_json);
    dcp_buf_append_printf(out_json, "{\"timestamp\":%" PRId64 ",\"data\":{\"DeleteMessages\":{\"msgs\":[", ts);
    for (size_t i = 0; i < count; i++) {
        if (i > 0) dcp_buf_append_char(out_json, ',');
        dcp_json_write_str(out_json, mids[i]);
    }
    return dcp_buf_append_str(out_json, "]}}}");
}

dcp_status_t dcp_sync_build_envelope(dcp_rng_t *rng, int64_t now, const char *self_addr,
                                     const dcp_keypair_t *self_key, const char *items_json,
                                     dcp_buf_t *out_rfc5322) {
    if (!rng || !self_addr || !self_key || !items_json || !out_rfc5322) return DCP_ERR_INVALID_ARG;
    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), self_addr);
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), self_addr);
    dcp_copy_str(spec.subject, sizeof(spec.subject), "Multi Device Synchronization");
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
    dcp_headers_add(&spec.extra_headers, "Auto-Submitted", "auto-generated");

    dcp_keypair_t self_pub;
    dcp_keypair_public_copy(self_key, &self_pub);
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = self_key->supports_seipd_v2;
    spec.enc_opt.signer = self_key;
    spec.enc_opt.recipients = &self_pub;
    spec.enc_opt.recipient_count = 1U;

    dcp_mime_part_t parts[2];
    memset(parts, 0, sizeof(parts));
    dcp_buf_init(&parts[0].data);
    dcp_buf_init(&parts[1].data);
    dcp_copy_str(parts[0].content_type, sizeof(parts[0].content_type), "text/plain; charset=utf-8");
    dcp_buf_append_str(&parts[0].data, "This message is used to synchronize data between your devices.");
    dcp_copy_str(parts[1].content_type, sizeof(parts[1].content_type), "application/json");
    dcp_copy_str(parts[1].disposition, sizeof(parts[1].disposition), "attachment");
    dcp_copy_str(parts[1].filename, sizeof(parts[1].filename), "multi-device-sync.json");
    dcp_buf_append_str(&parts[1].data, items_json);

    spec.multipart_subtype = "report; report-type=multi-device-sync";
    spec.parts = parts;
    spec.part_count = 2U;
    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_buf_free(&parts[0].data);
    dcp_buf_free(&parts[1].data);
    dcp_headers_free(&spec.extra_headers);
    return st;
}

size_t dcp_sync_count_known_items(const char *items_json, size_t *out_unknown_skipped) {
    if (out_unknown_skipped) *out_unknown_skipped = 0;
    dcp_json_val_t *root = NULL;
    if (dcp_json_parse(items_json, &root) != DCP_OK) return 0;
    const dcp_json_val_t *arr = dcp_json_get(root, "items");
    size_t known = 0;
    if (arr && arr->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < arr->u.arr.len; i++) {
            const dcp_json_val_t *data = dcp_json_get(arr->u.arr.items[i], "data");
            bool recognized = false;
            if (data && data->type == DCP_JSON_OBJECT && data->u.obj.len == 1U) {
                const char *v = data->u.obj.items[0].key;
                if (strcmp(v, "AddQrToken") == 0 || strcmp(v, "DeleteQrToken") == 0 ||
                    strcmp(v, "AlterChat") == 0 || strcmp(v, "Config") == 0 ||
                    strcmp(v, "SaveMessage") == 0 || strcmp(v, "DeleteMessages") == 0 ||
                    strcmp(v, "Transports") == 0) {
                    recognized = true;
                }
            }
            if (recognized) known++;
            else if (out_unknown_skipped) (*out_unknown_skipped)++;
        }
    }
    dcp_json_free(root);
    return known;
}

/* -------------------------------------------------------------------------- */
/* DCP-0023: POSIX USTAR Tar Backup & Direct Transfer Framing                 */
/* -------------------------------------------------------------------------- */

static void write_octal(uint8_t *dst, size_t width, uint64_t val) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%0*" PRIo64, (int)(width - 1U), val);
    memcpy(dst, tmp, width - 1U);
    dst[width - 1U] = '\0';
}

dcp_status_t dcp_tar_build(const dcp_tar_entry_t *entries, size_t count, dcp_buf_t *out_tar, uint64_t *out_raw_sum) {
    if (!out_tar) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_tar);
    uint64_t raw_sum = 0;
    for (size_t i = 0; i < count; i++) {
        uint8_t hdr[512];
        memset(hdr, 0, sizeof(hdr));
        size_t nlen = strlen(entries[i].name);
        if (nlen == 0 || nlen >= 100U) return DCP_ERR_INVALID_ARG;
        memcpy(hdr, entries[i].name, nlen);
        memcpy(hdr + 100, "0000644", 7U);
        memcpy(hdr + 108, "0000000", 7U);
        memcpy(hdr + 116, "0000000", 7U);
        write_octal(hdr + 124, 12U, (uint64_t)entries[i].data.len);
        write_octal(hdr + 136, 12U, 0U);
        memset(hdr + 148, ' ', 8U);
        hdr[156] = '0'; /* regular file */
        memcpy(hdr + 257, "ustar\0", 6U);
        memcpy(hdr + 263, "00", 2U);

        uint32_t sum = 0;
        for (size_t b = 0; b < 512U; b++) sum += hdr[b];
        snprintf((char *)(hdr + 148), 7U, "%06o", (unsigned int)sum);
        hdr[154] = '\0';
        hdr[155] = ' ';

        dcp_buf_append(out_tar, hdr, 512U);
        if (entries[i].data.len > 0) {
            dcp_buf_append(out_tar, entries[i].data.data, entries[i].data.len);
            size_t pad = (512U - (entries[i].data.len % 512U)) % 512U;
            if (pad > 0) {
                uint8_t zeros[512];
                memset(zeros, 0, pad);
                dcp_buf_append(out_tar, zeros, pad);
            }
        }
        raw_sum += (uint64_t)entries[i].data.len;
    }
    /* Two 512-byte zero EOF blocks */
    uint8_t eof[1024];
    memset(eof, 0, sizeof(eof));
    dcp_status_t st = dcp_buf_append(out_tar, eof, sizeof(eof));
    if (out_raw_sum) *out_raw_sum = raw_sum;
    return st;
}

dcp_status_t dcp_tar_parse(const uint8_t *tar, size_t tar_len, dcp_tar_entry_t *out_entries,
                           size_t max_entries, size_t *out_count) {
    if (!tar || !out_entries || !out_count) return DCP_ERR_INVALID_ARG;
    *out_count = 0;
    size_t pos = 0;
    while (pos + 512U <= tar_len) {
        const uint8_t *hdr = tar + pos;
        bool all_zero = true;
        for (size_t b = 0; b < 512U; b++) {
            if (hdr[b] != 0) { all_zero = false; break; }
        }
        if (all_zero) break;
        if (memcmp(hdr + 257, "ustar", 5U) != 0) return DCP_ERR_PARSE;

        char size_str[13];
        memcpy(size_str, hdr + 124, 12U);
        size_str[12] = '\0';
        size_t fsize = (size_t)strtoull(size_str, NULL, 8);
        pos += 512U;
        if (pos + fsize > tar_len) return DCP_ERR_PARSE;
        if (*out_count < max_entries) {
            dcp_tar_entry_t *e = &out_entries[(*out_count)++];
            memcpy(e->name, hdr, 99U);
            e->name[99] = '\0';
            dcp_buf_init(&e->data);
            if (fsize > 0) dcp_buf_append(&e->data, tar + pos, fsize);
        }
        pos += fsize + ((512U - (fsize % 512U)) % 512U);
    }
    return DCP_OK;
}

dcp_status_t dcp_backup_filename(int64_t now, uint32_t seq_nn, const char *fpr_hex, char *out, size_t out_cap) {
    if (seq_nn > 63U || !fpr_hex || !out || out_cap == 0) return DCP_ERR_INVALID_ARG;
    char iso[32];
    dcp_format_iso8601_utc(now, iso, sizeof(iso));
    iso[10] = '\0'; /* YYYY-MM-DD */
    int w = snprintf(out, out_cap, "delta-chat-backup-%s-%02u-%s.tar", iso, seq_nn, fpr_hex);
    return (w > 0 && (size_t)w < out_cap) ? DCP_OK : DCP_ERR_LIMIT;
}

dcp_status_t dcp_backup_transfer_header(uint64_t raw_files_sum, uint8_t out_be[8]) {
    for (int i = 0; i < 8; i++) {
        out_be[i] = (uint8_t)((raw_files_sum >> (56 - i * 8)) & 0xffU);
    }
    return DCP_OK;
}

uint64_t dcp_backup_parse_transfer_header(const uint8_t in_be[8]) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (v << 8) | (uint64_t)in_be[i];
    }
    return v;
}

bool dcp_backup_version_supported(uint32_t ver) {
    return ver <= DCP_BACKUP_VERSION;
}

/* -------------------------------------------------------------------------- */
/* DCP-0024: Push Notifications, AppVersions & Optional Statistics            */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_push_pad_token(const char *token, char out[DCP_PUSH_TOKEN_PADDED_LEN + 1U]) {
    if (!token || !out) return DCP_ERR_INVALID_ARG;
    size_t len = strlen(token);
    if (len > DCP_PUSH_TOKEN_PADDED_LEN) return DCP_ERR_LIMIT;
    memcpy(out, token, len);
    if (len < DCP_PUSH_TOKEN_PADDED_LEN) {
        memset(out + len, ' ', DCP_PUSH_TOKEN_PADDED_LEN - len);
    }
    out[DCP_PUSH_TOKEN_PADDED_LEN] = '\0';
    return DCP_OK;
}

dcp_status_t dcp_push_encrypt_token(const char *token, const dcp_keypair_t *notifiers_pub, dcp_buf_t *out_value) {
    if (!token || !notifiers_pub || !out_value) return DCP_ERR_INVALID_ARG;
    char padded[DCP_PUSH_TOKEN_PADDED_LEN + 1U];
    dcp_status_t st = dcp_push_pad_token(token, padded);
    if (st != DCP_OK) return st;

    dcp_enc_options_t opt;
    memset(&opt, 0, sizeof(opt));
    opt.mode = DCP_ENC_ASYMMETRIC;
    opt.should_sign = false;
    opt.should_compress = false;
    opt.use_seipd_v2 = true;
    opt.recipients = notifiers_pub;
    opt.recipient_count = 1U;

    dcp_buf_t enc, b64;
    dcp_buf_init(&enc);
    dcp_buf_init(&b64);
    st = dcp_pgp_encrypt(&opt, (const uint8_t *)padded, DCP_PUSH_TOKEN_PADDED_LEN, &enc);
    if (st == DCP_OK) {
        st = dcp_b64_encode(enc.data, enc.len, false, true, &b64);
    }
    if (st == DCP_OK) {
        dcp_buf_clear(out_value);
        st = dcp_buf_append_printf(out_value, "openpgp:%s", dcp_buf_cstr(&b64));
    }
    dcp_buf_free(&enc);
    dcp_buf_free(&b64);
    if (st == DCP_OK && !dcp_push_validate_encoded_token(dcp_buf_cstr(out_value))) {
        return DCP_ERR_LIMIT;
    }
    return st;
}

bool dcp_push_validate_encoded_token(const char *encoded) {
    if (!encoded) return false;
    size_t len = strlen(encoded);
    if (len == 0 || len > DCP_PUSH_TOKEN_MAX_ENCODED) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)encoded[i];
        if (c < 0x20U || c > 0x7eU || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

dcp_status_t dcp_appver_sanitize(const char *version_str, char out[17]) {
    if (!version_str || !out) return DCP_ERR_INVALID_ARG;
    char *copy = dcp_strdup(version_str);
    if (!copy) return DCP_ERR_NOMEM;
    char *t = dcp_trim_inplace(copy);
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)t; *p && w < 16U; p++) {
        unsigned char c = (unsigned char)tolower(*p);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.') {
            out[w++] = (char)c;
        } else {
            out[w++] = '-';
        }
    }
    out[w] = '\0';
    free(copy);
    return w > 0 ? DCP_OK : DCP_ERR_PARSE;
}

bool dcp_appver_find_latest(const char *json, const char *client_id, const char *source_id, dcp_app_source_t *out) {
    if (!json || !client_id || !source_id || !out) return false;
    dcp_json_val_t *root = NULL;
    if (dcp_json_parse(json, &root) != DCP_OK) return false;
    bool found = false;
    memset(out, 0, sizeof(*out));
    const dcp_json_val_t *clients = dcp_json_get(root, "clients");
    if (clients && clients->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < clients->u.arr.len; i++) {
            const dcp_json_val_t *cl = clients->u.arr.items[i];
            const char *cid = dcp_json_get_str(cl, "clientId");
            if (!cid || strcmp(cid, client_id) != 0) continue;
            const dcp_json_val_t *srcs = dcp_json_get(cl, "sources");
            if (!srcs || srcs->type != DCP_JSON_ARRAY) continue;
            for (size_t s = 0; s < srcs->u.arr.len; s++) {
                const dcp_json_val_t *so = srcs->u.arr.items[s];
                const char *sid = dcp_json_get_str(so, "sourceId");
                const char *vstr = dcp_json_get_str(so, "versionString");
                int64_t vint = 0;
                if (!sid || strcmp(sid, source_id) != 0 || !vstr) continue;
                char clean[17];
                if (dcp_appver_sanitize(vstr, clean) != DCP_OK) continue;
                dcp_json_get_i64(so, "versionInteger", &vint);
                if (!found || (uint32_t)vint > out->version_integer) {
                    found = true;
                    dcp_copy_str(out->client_id, sizeof(out->client_id), cid);
                    dcp_copy_str(out->source_id, sizeof(out->source_id), sid);
                    out->version_integer = (uint32_t)vint;
                    dcp_copy_str(out->version_string, sizeof(out->version_string), clean);
                    const char *url = dcp_json_get_str(so, "downloadUrl");
                    if (url) dcp_copy_str(out->download_url, sizeof(out->download_url), url);
                }
            }
        }
    }
    dcp_json_free(root);
    return found;
}

dcp_status_t dcp_stats_build_json(const char *core_version, const char *stats_id,
                                  const dcp_stats_summary_t *sum, dcp_buf_t *out_json) {
    if (!core_version || !stats_id || !sum || !out_json) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_json);
    return dcp_buf_append_printf(
        out_json,
        "{\"core_version\":\"%s\",\"number_of_transports\":%u,\"stats_id\":\"%s\","
        "\"message_stats\":{"
        "\"Single\":{\"encrypted\":%u,\"unencrypted\":%u,\"only_to_self\":0},"
        "\"Group\":{\"encrypted\":%u,\"unencrypted\":0,\"only_to_self\":0},"
        "\"OutBroadcast\":{\"encrypted\":%u,\"unencrypted\":0,\"only_to_self\":0}},"
        "\"securejoin_sources\":{\"unknown\":0,\"external_link\":%u,\"internal_link\":0,\"clipboard\":0,\"image_loaded\":0,\"scan\":%u},"
        "\"securejoin_uipaths\":{\"other\":0,\"qr_icon\":%u,\"new_contact\":0},"
        "\"securejoin_invites\":[]}",
        core_version, sum->number_of_transports, stats_id,
        sum->single_encrypted, sum->single_unencrypted,
        sum->group_encrypted, sum->out_broadcast_encrypted,
        sum->sj_external_link, sum->sj_scan, sum->sj_scan);
}
