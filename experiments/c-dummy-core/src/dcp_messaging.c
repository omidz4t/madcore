/**
 * @file dcp_messaging.c
 * @brief DCP-0013..DCP-0021 and DCP-0030 implementations (pure ISO C11).
 */
#include "dcp_messaging.h"
#include "dcp_json.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* DCP-0013: Group Chats CRDT & LWW Metadata                                  */
/* -------------------------------------------------------------------------- */

bool dcp_group_member_is_active(const dcp_group_member_t *m) {
    return m && m->add_timestamp >= m->remove_timestamp;
}

bool dcp_group_member_is_past_visible(const dcp_group_member_t *m, int64_t now) {
    return m && m->add_timestamp < m->remove_timestamp &&
           (m->remove_timestamp + DCP_TOMBSTONE_RETENTION_SEC > now);
}

static dcp_group_member_t *find_or_add_member(dcp_group_state_t *g, const char *addr) {
    for (size_t i = 0; i < g->member_count; i++) {
        if (dcp_strcasecmp(g->members[i].addr, addr) == 0) {
            return &g->members[i];
        }
    }
    if (g->member_count >= 32U) return NULL;
    dcp_group_member_t *m = &g->members[g->member_count++];
    memset(m, 0, sizeof(*m));
    dcp_copy_str(m->addr, sizeof(m->addr), addr);
    dcp_strtolower_inplace(m->addr);
    return m;
}

bool dcp_group_is_member_active(const dcp_group_state_t *g, const char *addr) {
    for (size_t i = 0; i < g->member_count; i++) {
        if (dcp_strcasecmp(g->members[i].addr, addr) == 0) {
            return dcp_group_member_is_active(&g->members[i]);
        }
    }
    return false;
}

bool dcp_group_merge_name(dcp_group_state_t *g, const char *new_name, int64_t msg_ts) {
    if (!g || !new_name) return false;
    dcp_buf_t clean;
    dcp_buf_init(&clean);
    dcp_sanitize_single_line(new_name, &clean);
    const char *s = dcp_buf_cstr(&clean);
    if (clean.len == 0 || clean.len >= DCP_GROUP_NAME_MAX_BYTES) {
        dcp_buf_free(&clean);
        return false;
    }
    /* DCP-0013 §4.2: newer ts wins; equal ts picks lexicographically SMALLER name. */
    bool apply = (msg_ts > g->name_timestamp) ||
                 (msg_ts == g->name_timestamp && strcmp(s, g->name) < 0);
    if (apply) {
        dcp_copy_str(g->name, sizeof(g->name), s);
        g->name_timestamp = msg_ts;
    }
    dcp_buf_free(&clean);
    return apply;
}

bool dcp_group_merge_description(dcp_group_state_t *g, const char *new_desc, int64_t msg_ts) {
    if (!g || !new_desc) return false;
    dcp_buf_t clean;
    dcp_buf_init(&clean);
    dcp_sanitize_bidi(new_desc, &clean);
    char *copy = dcp_strdup(dcp_buf_cstr(&clean));
    dcp_buf_free(&clean);
    if (!copy) return false;
    char *t = dcp_trim_inplace(copy);
    /* DCP-0013 §4.2: newer ts wins; equal ts picks lexicographically LARGER description. */
    bool apply = (msg_ts > g->description_timestamp) ||
                 (msg_ts == g->description_timestamp && strcmp(t, g->description) > 0);
    if (apply) {
        dcp_copy_str(g->description, sizeof(g->description), t);
        g->description_timestamp = msg_ts;
    }
    free(copy);
    return apply;
}

void dcp_group_local_add(dcp_group_state_t *g, const char *addr, const char *fpr, int64_t now) {
    dcp_group_member_t *m = find_or_add_member(g, addr);
    if (!m) return;
    if (fpr && fpr[0]) {
        dcp_copy_str(m->fpr, sizeof(m->fpr), fpr);
        dcp_strtoupper_inplace(m->fpr);
    }
    /* Local add: add_timestamp = MAX(remove_timestamp, now) */
    m->add_timestamp = now > m->remove_timestamp ? now : m->remove_timestamp;
}

void dcp_group_local_remove(dcp_group_state_t *g, const char *addr, int64_t now) {
    dcp_group_member_t *m = find_or_add_member(g, addr);
    if (!m) return;
    /* Local remove: remove_timestamp = MAX(add_timestamp + 1, now) */
    int64_t min_rm = m->add_timestamp + 1;
    m->remove_timestamp = now > min_rm ? now : min_rm;
}

void dcp_group_merge_member_vector(dcp_group_state_t *g, const char *const *addrs, const char *const *fprs,
                                   const int64_t *timestamps, size_t active_count, size_t total_count, int64_t now) {
    if (!g || !addrs || !timestamps || active_count > total_count) return;
    int64_t clamp_max = now + DCP_TIMESTAMP_SENT_TOLERANCE;
    for (size_t i = 0; i < total_count; i++) {
        int64_t t = timestamps[i] > clamp_max ? clamp_max : timestamps[i];
        dcp_group_member_t *m = find_or_add_member(g, addrs[i]);
        if (!m) continue;
        if (fprs && fprs[i] && fprs[i][0]) {
            dcp_copy_str(m->fpr, sizeof(m->fpr), fprs[i]);
            dcp_strtoupper_inplace(m->fpr);
        }
        if (i < active_count) {
            /* Active: add wins ties (T > add && T >= remove) */
            if (t > m->add_timestamp && t >= m->remove_timestamp) {
                m->add_timestamp = t;
            }
        } else {
            /* Past tombstone: strict > (T > remove && T > add) */
            if (t > m->remove_timestamp && t > m->add_timestamp) {
                m->remove_timestamp = t;
            }
        }
    }
}

dcp_status_t dcp_avatar_encode_header(const uint8_t *img_bytes, size_t len, bool is_delete, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (is_delete) {
        return dcp_buf_append_str(out, "0");
    }
    if (!img_bytes || len == 0) return DCP_ERR_INVALID_ARG;
    dcp_buf_t b64, wrapped;
    dcp_buf_init(&b64);
    dcp_buf_init(&wrapped);
    dcp_status_t st = dcp_b64_encode(img_bytes, len, false, true, &b64);
    if (st == DCP_OK) {
        st = dcp_b64_wrap_spaces(dcp_buf_cstr(&b64), 0U, 78U, &wrapped);
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(out, "base64:%s", dcp_buf_cstr(&wrapped));
    }
    dcp_buf_free(&b64);
    dcp_buf_free(&wrapped);
    return st;
}

dcp_status_t dcp_avatar_decode_header(const char *hdr_val, bool *is_delete, dcp_buf_t *out_bytes) {
    if (!hdr_val || !is_delete || !out_bytes) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_bytes);
    *is_delete = false;
    if (strcmp(hdr_val, "0") == 0) {
        *is_delete = true;
        return DCP_OK;
    }
    if (dcp_strncasecmp(hdr_val, "base64:", 7U) != 0) {
        return DCP_ERR_PARSE;
    }
    return dcp_b64_decode(hdr_val + 7U, strlen(hdr_val + 7U), false, out_bytes);
}

/* -------------------------------------------------------------------------- */
/* DCP-0014: Broadcast Channels & Mailing Lists                               */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_broadcast_format_list_id(const char *chat_name, const char *grpid, char *out, size_t out_cap) {
    if (!chat_name || !grpid || !out || out_cap == 0) return DCP_ERR_INVALID_ARG;
    int w = snprintf(out, out_cap, "%s <%s>", chat_name, grpid);
    return (w > 0 && (size_t)w < out_cap) ? DCP_OK : DCP_ERR_LIMIT;
}

bool dcp_mailinglist_detect(const dcp_header_list_t *headers, char *out_id, size_t out_cap, bool *keep_footer) {
    if (!headers || !out_id || out_cap == 0) return false;
    if (keep_footer) {
        const char *help = dcp_headers_get(headers, "list-help");
        *keep_footer = (help && dcp_strcasestr(help, "schleuder.org") != NULL);
    }
    const char *lid = dcp_headers_get(headers, "list-id");
    if (!lid) lid = dcp_headers_get(headers, "chat-list-id");
    if (lid) {
        const char *lt = strrchr(lid, '<');
        const char *gt = lt ? strchr(lt, '>') : NULL;
        if (lt && gt && gt > lt + 1) {
            size_t len = (size_t)(gt - lt - 1);
            if (len >= out_cap) len = out_cap - 1U;
            memcpy(out_id, lt + 1, len);
            out_id[len] = '\0';
            return true;
        }
        dcp_copy_str(out_id, out_cap, lid);
        return true;
    }
    const char *sender = dcp_headers_get(headers, "sender");
    const char *prec = dcp_headers_get(headers, "precedence");
    if (sender && prec && (dcp_strcasecmp(prec, "list") == 0 || dcp_strcasecmp(prec, "bulk") == 0)) {
        return dcp_imf_extract_addr(sender, out_id, out_cap) == DCP_OK;
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* DCP-0015: Edit & Delete for Everyone                                       */
/* -------------------------------------------------------------------------- */

static const char EDIT_EMOJI[] = "\xE2\x9C\x8F\xEF\xB8\x8F"; /* U+270F U+FE0F */

dcp_status_t dcp_edit_format_body(const char *orig_text, const char *new_text, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!new_text || !new_text[0]) return DCP_ERR_INVALID_ARG;
    if (orig_text && orig_text[0]) {
        dcp_buf_append_printf(out, "> %s\r\n\r\n", orig_text);
    }
    return dcp_buf_append_printf(out, "%s%s", EDIT_EMOJI, new_text);
}

dcp_status_t dcp_edit_strip_prefix(const char *body, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!body) return DCP_OK;
    const char *p = body;
    /* Skip leading quote block lines if still present */
    while (*p == '>') {
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
        while (*p == '\r' || *p == '\n') p++;
    }
    if (strncmp(p, EDIT_EMOJI, sizeof(EDIT_EMOJI) - 1U) == 0) {
        p += sizeof(EDIT_EMOJI) - 1U;
    }
    return dcp_buf_append_str(out, p);
}

dcp_status_t dcp_delete_format_header(const char *const *mids, size_t count, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!mids || count == 0) return DCP_ERR_INVALID_ARG;
    dcp_buf_append_char(out, '<');
    for (size_t i = 0; i < count; i++) {
        char clean[256];
        dcp_imf_strip_angle_brackets(mids[i], clean, sizeof(clean));
        dcp_buf_append_printf(out, "%s%s", i > 0 ? " " : "", clean);
    }
    return dcp_buf_append_char(out, '>');
}

size_t dcp_delete_parse_header(const char *hdr, char out_mids[][256], size_t max_mids) {
    if (!hdr || !out_mids || max_mids == 0) return 0;
    size_t count = 0;
    const char *p = hdr;
    while (*p && count < max_mids) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        char *tok = dcp_strndup(s, (size_t)(p - s));
        if (tok) {
            dcp_imf_strip_angle_brackets(tok, out_mids[count], 256U);
            free(tok);
            if (out_mids[count][0]) count++;
        }
    }
    return count;
}

/* -------------------------------------------------------------------------- */
/* DCP-0016: Reactions & Chat-Broadcast-States                                */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_reaction_parse(const char *body, char out_emoji[32]) {
    out_emoji[0] = '\0';
    if (!body) return DCP_OK;
    dcp_buf_t clean;
    dcp_buf_init(&clean);
    dcp_imf_remove_footers(body, false, &clean);
    const char *p = dcp_buf_cstr(&clean);
    while (*p && isspace((unsigned char)*p)) p++;
    const char *s = p;
    while (*p && !isspace((unsigned char)*p)) p++;
    size_t len = (size_t)(p - s);
    /* DCP-0016: accept iff UTF-8 byte length < 30 */
    if (len > 0 && len < DCP_REACTION_MAX_BYTES) {
        memcpy(out_emoji, s, len);
        out_emoji[len] = '\0';
    }
    dcp_buf_free(&clean);
    return DCP_OK;
}

bool dcp_reaction_is_broadcast_allowed(const char *emoji) {
    if (!emoji || emoji[0] == '\0') return true;
    static const char *const ALLOWED[] = {
        "\xF0\x9F\x91\x8D",                 /* 👍 */
        "\xF0\x9F\x91\x8E",                 /* 👎 */
        "\xE2\x9D\xA4\xEF\xB8\x8F",         /* ❤️ */
        "\xF0\x9F\x98\x82",                 /* 😂 */
        "\xF0\x9F\x99\x81"                  /* 🙁 */
    };
    for (size_t i = 0; i < sizeof(ALLOWED) / sizeof(ALLOWED[0]); i++) {
        if (strcmp(emoji, ALLOWED[i]) == 0) return true;
    }
    return false;
}

static int cmp_reaction_freq(const void *a, const void *b) {
    const dcp_reaction_freq_t *fa = (const dcp_reaction_freq_t *)a;
    const dcp_reaction_freq_t *fb = (const dcp_reaction_freq_t *)b;
    if (fb->count != fa->count) {
        return fb->count > fa->count ? 1 : -1;
    }
    return strcmp(fa->emoji, fb->emoji);
}

void dcp_reaction_sort_freqs(dcp_reaction_freq_t *freqs, size_t count) {
    if (freqs && count > 1U) {
        qsort(freqs, count, sizeof(*freqs), cmp_reaction_freq);
    }
}

dcp_status_t dcp_broadcast_states_encode(const dcp_broadcast_msg_state_t *items, size_t count, dcp_buf_t *out_hdr_val) {
    dcp_buf_t json;
    dcp_buf_init(&json);
    dcp_status_t st = dcp_buf_append_str(&json, "{\"messages\":[");
    for (size_t i = 0; st == DCP_OK && i < count; i++) {
        if (i > 0) st = dcp_buf_append_char(&json, ',');
        st = dcp_buf_append_str(&json, "{\"id\":");
        if (st == DCP_OK) st = dcp_json_write_str(&json, items[i].rfc724_mid);
        if (st == DCP_OK) st = dcp_buf_append_str(&json, ",\"reactions\":[");
        for (size_t r = 0; st == DCP_OK && r < items[i].reaction_count; r++) {
            if (r > 0) st = dcp_buf_append_char(&json, ',');
            st = dcp_buf_append_str(&json, "{\"emoji\":");
            if (st == DCP_OK) st = dcp_json_write_str(&json, items[i].reactions[r].emoji);
            if (st == DCP_OK) st = dcp_buf_append_printf(&json, ",\"count\":%u}", items[i].reactions[r].count);
        }
        if (st == DCP_OK) st = dcp_buf_append_printf(&json, "],\"pinned\":%s}", items[i].pinned ? "true" : "false");
    }
    if (st == DCP_OK) st = dcp_buf_append_str(&json, "]}");
    if (st == DCP_OK) st = dcp_rfc2047_b_encode(dcp_buf_cstr(&json), out_hdr_val);
    dcp_buf_free(&json);
    return st;
}

dcp_status_t dcp_broadcast_states_decode(const char *hdr_val, dcp_broadcast_msg_state_t *out_items,
                                         size_t max_items, size_t *out_count) {
    if (!hdr_val || !out_items || !out_count) return DCP_ERR_INVALID_ARG;
    *out_count = 0;
    dcp_buf_t json;
    dcp_buf_init(&json);
    dcp_status_t st = dcp_rfc2047_b_decode(hdr_val, &json);
    if (st != DCP_OK) {
        dcp_buf_free(&json);
        return st;
    }
    dcp_json_val_t *root = NULL;
    st = dcp_json_parse(dcp_buf_cstr(&json), &root);
    dcp_buf_free(&json);
    if (st != DCP_OK) return st;

    const dcp_json_val_t *msgs = dcp_json_get(root, "messages");
    if (msgs && msgs->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < msgs->u.arr.len && *out_count < max_items; i++) {
            const dcp_json_val_t *m = msgs->u.arr.items[i];
            dcp_broadcast_msg_state_t *dst = &out_items[(*out_count)++];
            memset(dst, 0, sizeof(*dst));
            const char *id = dcp_json_get_str(m, "id");
            if (id) dcp_copy_str(dst->rfc724_mid, sizeof(dst->rfc724_mid), id);
            dcp_json_get_bool(m, "pinned", &dst->pinned);
            const dcp_json_val_t *rx = dcp_json_get(m, "reactions");
            if (rx && rx->type == DCP_JSON_ARRAY) {
                for (size_t r = 0; r < rx->u.arr.len && dst->reaction_count < 16U; r++) {
                    const char *em = dcp_json_get_str(rx->u.arr.items[r], "emoji");
                    int64_t cnt = 0;
                    if (em && dcp_json_get_i64(rx->u.arr.items[r], "count", &cnt) && cnt > 0) {
                        dcp_copy_str(dst->reactions[dst->reaction_count].emoji,
                                     sizeof(dst->reactions[0].emoji), em);
                        dst->reactions[dst->reaction_count].count = (uint32_t)cnt;
                        dst->reaction_count++;
                    }
                }
            }
        }
    }
    dcp_json_free(root);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* DCP-0017: Read Receipts (MDNs)                                             */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_mdn_build_report(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                  const char *to_addr, const dcp_keypair_t *to_key, bool attach_autocrypt,
                                  const char *const *mids, size_t mid_count, dcp_buf_t *out_rfc5322) {
    if (!rng || !from_addr || !from_key || !to_addr || !to_key || !mids || mid_count == 0) {
        return DCP_ERR_INVALID_ARG;
    }
    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), from_addr);
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), to_addr);
    dcp_copy_str(spec.subject, sizeof(spec.subject), "Receipt Notification");
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    dcp_headers_add(&spec.extra_headers, "Auto-Submitted", "auto-replied");
    dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);

    dcp_aheader_t ah;
    memset(&ah, 0, sizeof(ah));
    dcp_copy_str(ah.addr, sizeof(ah.addr), from_addr);
    ah.prefer_encrypt = DCP_PREFER_MUTUAL;
    dcp_keypair_public_copy(from_key, &ah.key);
    spec.attach_autocrypt = attach_autocrypt;
    spec.autocrypt = attach_autocrypt ? &ah : NULL;

    dcp_keypair_t recips[2];
    dcp_keypair_public_copy(to_key, &recips[0]);
    dcp_keypair_public_copy(from_key, &recips[1]);
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = true;
    spec.enc_opt.should_compress = true;
    spec.enc_opt.use_seipd_v2 = (to_key->supports_seipd_v2 && from_key->supports_seipd_v2);
    spec.enc_opt.signer = from_key;
    spec.enc_opt.recipients = recips;
    spec.enc_opt.recipient_count = 2U;

    dcp_mime_part_t parts[2];
    memset(parts, 0, sizeof(parts));
    dcp_buf_init(&parts[0].data);
    dcp_buf_init(&parts[1].data);
    dcp_copy_str(parts[0].content_type, sizeof(parts[0].content_type), "text/plain; charset=utf-8");
    dcp_buf_append_str(&parts[0].data, "This is a receipt notification.");
    dcp_copy_str(parts[1].content_type, sizeof(parts[1].content_type), "message/disposition-notification");

    char first[256];
    dcp_imf_strip_angle_brackets(mids[0], first, sizeof(first));
    dcp_buf_append_printf(&parts[1].data,
                          "Original-Message-ID: <%s>\r\n"
                          "Disposition: manual-action/MDN-sent-automatically; displayed\r\n",
                          first);
    if (mid_count > 1U) {
        dcp_buf_append_str(&parts[1].data, "Additional-Message-IDs:");
        for (size_t i = 1U; i < mid_count; i++) {
            char m[256];
            dcp_imf_strip_angle_brackets(mids[i], m, sizeof(m));
            dcp_buf_append_printf(&parts[1].data, " <%s>", m);
        }
        dcp_buf_append_str(&parts[1].data, "\r\n");
    }

    spec.multipart_subtype = "report; report-type=disposition-notification";
    spec.parts = parts;
    spec.part_count = 2U;
    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_buf_free(&parts[0].data);
    dcp_buf_free(&parts[1].data);
    dcp_headers_free(&spec.extra_headers);
    return st;
}

size_t dcp_mdn_parse_report(const char *mdn_body, const char *fallback_in_reply_to,
                            char out_mids[][256], size_t max_mids) {
    if (!mdn_body || !out_mids || max_mids == 0) return 0;
    /* DCP-0017: presence-only check on Disposition header */
    if (!dcp_strcasestr(mdn_body, "disposition:")) return 0;
    size_t count = 0;

    const char *orig = dcp_strcasestr(mdn_body, "original-message-id:");
    if (orig) {
        orig += 20;
        const char *eol = strpbrk(orig, "\r\n");
        char *val = eol ? dcp_strndup(orig, (size_t)(eol - orig)) : dcp_strdup(orig);
        if (val) {
            dcp_imf_strip_angle_brackets(val, out_mids[count], 256U);
            free(val);
            if (out_mids[count][0]) count++;
        }
    } else if (fallback_in_reply_to && fallback_in_reply_to[0]) {
        dcp_imf_strip_angle_brackets(fallback_in_reply_to, out_mids[count], 256U);
        if (out_mids[count][0]) count++;
    }

    const char *add = dcp_strcasestr(mdn_body, "additional-message-ids:");
    if (add && count < max_mids) {
        add += 23;
        const char *eol = strpbrk(add, "\r\n");
        char *val = eol ? dcp_strndup(add, (size_t)(eol - add)) : dcp_strdup(add);
        if (val) {
            /* DCP-0017: split on ASCII space ' ' */
            const char *p = val;
            while (*p && count < max_mids) {
                while (*p == ' ') p++;
                if (!*p) break;
                const char *s = p;
                while (*p && *p != ' ') p++;
                char *tok = dcp_strndup(s, (size_t)(p - s));
                if (tok) {
                    dcp_imf_strip_angle_brackets(tok, out_mids[count], 256U);
                    free(tok);
                    if (out_mids[count][0]) count++;
                }
            }
            free(val);
        }
    }
    return count;
}

bool dcp_mdn_should_attach_autocrypt(int64_t attached_ts, int64_t own_dks_ts, int64_t now) {
    if (attached_ts <= 0) return true;
    if (now < attached_ts) return true;
    if (own_dks_ts > attached_ts) return true;
    return (now - attached_ts) >= DCP_GOSSIP_PERIOD_SEC;
}

/* -------------------------------------------------------------------------- */
/* DCP-0018: Ephemeral Disappearing Messages                                  */
/* -------------------------------------------------------------------------- */

uint32_t dcp_ephemeral_parse_header(const char *val) {
    if (!val || !val[0]) return 0U;
    char *end = NULL;
    unsigned long v = strtoul(val, &end, 10);
    if (end == val || *end != '\0' || v > UINT32_MAX) return 0U;
    return (uint32_t)v;
}

bool dcp_ephemeral_should_apply_timer(bool is_explicit_notice, bool prev_msg_same_timer,
                                      int64_t old_settings_ts, int64_t msg_ts) {
    if (!is_explicit_notice && prev_msg_same_timer) {
        return false; /* rollback prevention */
    }
    return msg_ts >= old_settings_ts;
}

int64_t dcp_ephemeral_start_timestamp(int64_t existing_ts, int64_t now, uint32_t duration_sec) {
    if (duration_sec == 0) return existing_ts;
    int64_t target = now + (int64_t)duration_sec;
    if (existing_ts == 0 || target < existing_ts) {
        return target;
    }
    return existing_ts;
}

/* -------------------------------------------------------------------------- */
/* DCP-0019: Pre-Messages & Post-Messages                                     */
/* -------------------------------------------------------------------------- */

bool dcp_pre_msg_should_split(bool has_file, uint64_t filebytes, bool will_encrypt) {
    return has_file && filebytes > DCP_PRE_MSG_THRESHOLD_BYTES && will_encrypt;
}

dcp_status_t dcp_post_msg_metadata_encode(const dcp_post_msg_metadata_t *m, dcp_buf_t *out_json) {
    if (!m || !out_json) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_json);
    dcp_status_t st = dcp_buf_append_printf(out_json, "{\"size\":%" PRIu64 ",\"viewtype\":", m->size);
    if (st == DCP_OK) st = dcp_json_write_str(out_json, m->viewtype);
    if (st == DCP_OK) st = dcp_buf_append_str(out_json, ",\"filename\":");
    if (st == DCP_OK) st = dcp_json_write_str(out_json, m->filename);
    if (st == DCP_OK && m->has_wh) {
        st = dcp_buf_append_printf(out_json, ",\"wh\":[%d,%d]", m->width, m->height);
    }
    if (st == DCP_OK && m->has_duration) {
        st = dcp_buf_append_printf(out_json, ",\"duration\":%d", m->duration_ms);
    }
    if (st == DCP_OK) st = dcp_buf_append_char(out_json, '}');
    return st;
}

dcp_status_t dcp_post_msg_metadata_decode(const char *json, dcp_post_msg_metadata_t *out) {
    if (!json || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    dcp_json_val_t *root = NULL;
    dcp_status_t st = dcp_json_parse(json, &root);
    if (st != DCP_OK) return st;
    int64_t sz = 0;
    if (dcp_json_get_i64(root, "size", &sz) && sz >= 0) out->size = (uint64_t)sz;
    const char *vt = dcp_json_get_str(root, "viewtype");
    if (vt) dcp_copy_str(out->viewtype, sizeof(out->viewtype), vt);
    const char *fn = dcp_json_get_str(root, "filename");
    if (fn) dcp_copy_str(out->filename, sizeof(out->filename), fn);
    const dcp_json_val_t *wh = dcp_json_get(root, "wh");
    if (wh && wh->type == DCP_JSON_ARRAY && wh->u.arr.len == 2U &&
        wh->u.arr.items[0]->type == DCP_JSON_NUMBER &&
        wh->u.arr.items[1]->type == DCP_JSON_NUMBER) {
        out->has_wh = true;
        out->width = (int32_t)wh->u.arr.items[0]->u.number;
        out->height = (int32_t)wh->u.arr.items[1]->u.number;
    }
    int64_t dur = 0;
    if (dcp_json_get_i64(root, "duration", &dur)) {
        out->has_duration = true;
        out->duration_ms = (int32_t)dur;
    }
    dcp_json_free(root);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* DCP-0020: Media durations & vCard 4.0 (RFC 6350)                           */
/* -------------------------------------------------------------------------- */

bool dcp_media_duration_valid(int64_t duration_ms) {
    return duration_ms > 0 && duration_ms < DCP_DURATION_MAX_MS;
}

bool dcp_media_image_pixels_safe(uint64_t width, uint64_t height) {
    if (width == 0 || height == 0) return false;
    if (width > DCP_MAX_RCVD_IMAGE_PIXELS / height) return false;
    return (width * height) <= DCP_MAX_RCVD_IMAGE_PIXELS;
}

void dcp_vcard_init(dcp_vcard_t *v) {
    memset(v, 0, sizeof(*v));
    dcp_buf_init(&v->pgp_key_der);
    dcp_buf_init(&v->photo_jpeg);
}

void dcp_vcard_free(dcp_vcard_t *v) {
    if (v) {
        dcp_buf_free(&v->pgp_key_der);
        dcp_buf_free(&v->photo_jpeg);
    }
}

static dcp_status_t vcard_escape(const char *in, dcp_buf_t *out) {
    dcp_buf_clear(out);
    for (const char *p = in ? in : ""; *p; p++) {
        if (*p == '\\' || *p == ',' || *p == ';') {
            dcp_buf_append_char(out, '\\');
            dcp_buf_append_char(out, *p);
        } else if (*p == '\n') {
            dcp_buf_append_str(out, "\\n");
        } else if (*p != '\r') {
            dcp_buf_append_char(out, *p);
        }
    }
    return dcp_buf_reserve(out, 0);
}

static dcp_status_t vcard_unescape(const char *in, char *out, size_t out_cap) {
    size_t w = 0;
    for (const char *p = in; *p && w + 1U < out_cap; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n' || *p == 'N') out[w++] = '\n';
            else out[w++] = *p;
        } else {
            out[w++] = *p;
        }
    }
    out[w] = '\0';
    return DCP_OK;
}

dcp_status_t dcp_vcard_make(const dcp_vcard_t *v, int64_t now, dcp_buf_t *out_vcf) {
    if (!v || !out_vcf || !dcp_may_be_valid_addr(v->addr)) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_vcf);
    dcp_buf_t em, fn, note, b64;
    dcp_buf_init(&em);
    dcp_buf_init(&fn);
    dcp_buf_init(&note);
    dcp_buf_init(&b64);

    vcard_escape(v->addr, &em);
    vcard_escape(v->display_name[0] ? v->display_name : v->addr, &fn);
    dcp_buf_append_printf(out_vcf, "BEGIN:VCARD\r\nVERSION:4.0\r\nEMAIL:%s\r\nFN:%s\r\n",
                          dcp_buf_cstr(&em), dcp_buf_cstr(&fn));
    if (v->pgp_key_der.len > 0) {
        dcp_b64_encode(v->pgp_key_der.data, v->pgp_key_der.len, false, true, &b64);
        dcp_buf_append_printf(out_vcf, "KEY:data:application/pgp-keys;base64\\,%s\r\n", dcp_buf_cstr(&b64));
    }
    if (v->photo_jpeg.len > 0) {
        dcp_b64_encode(v->photo_jpeg.data, v->photo_jpeg.len, false, true, &b64);
        dcp_buf_append_printf(out_vcf, "PHOTO:data:image/jpeg;base64\\,%s\r\n", dcp_buf_cstr(&b64));
    }
    if (v->note[0]) {
        vcard_escape(v->note, &note);
        dcp_buf_append_printf(out_vcf, "NOTE:%s\r\n", dcp_buf_cstr(&note));
    }
    char rev[32];
    /* DCP-0020 §8: always use current time() for REV to avoid leaking last_seen */
    dcp_format_compact_utc(now, rev, sizeof(rev));
    dcp_buf_append_printf(out_vcf, "REV:%s\r\nEND:VCARD", rev);

    dcp_buf_free(&em);
    dcp_buf_free(&fn);
    dcp_buf_free(&note);
    dcp_buf_free(&b64);
    return DCP_OK;
}

dcp_status_t dcp_vcard_parse(const char *vcf, dcp_vcard_t *out) {
    if (!vcf || !out) return DCP_ERR_INVALID_ARG;
    /* Unfold RFC 6350 continuation lines (\r?\n[ \t]) */
    dcp_buf_t unfolded;
    dcp_buf_init(&unfolded);
    for (size_t i = 0; vcf[i]; i++) {
        if (vcf[i] == '\r' && vcf[i + 1] == '\n' && (vcf[i + 2] == ' ' || vcf[i + 2] == '\t')) {
            i += 2;
            continue;
        }
        if (vcf[i] == '\n' && (vcf[i + 1] == ' ' || vcf[i + 1] == '\t')) {
            i += 1;
            continue;
        }
        dcp_buf_append_char(&unfolded, vcf[i]);
    }

    int card_count = 0;
    bool got_email = false, got_fn = false, got_note = false, got_key = false, got_photo = false;
    const char *p = dcp_buf_cstr(&unfolded);
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        while (llen > 0 && p[llen - 1U] == '\r') llen--;
        char *line = dcp_strndup(p, llen);
        if (line) {
            if (dcp_strcasecmp(line, "BEGIN:VCARD") == 0) {
                card_count++;
            } else {
                const char *l = line;
                if (dcp_strncasecmp(l, "item1.", 6U) == 0) l += 6;
                char *colon = (char *)strchr(l, ':');
                if (colon) {
                    *colon = '\0';
                    const char *val = colon + 1;
                    char *semi = strchr((char *)l, ';');
                    const char *params = semi ? (semi + 1) : "";
                    if (semi) *semi = '\0';

                    if (dcp_strcasecmp(l, "EMAIL") == 0 && !got_email) {
                        vcard_unescape(val, out->addr, sizeof(out->addr));
                        dcp_strtolower_inplace(out->addr);
                        got_email = true;
                    } else if (dcp_strcasecmp(l, "FN") == 0 && !got_fn) {
                        vcard_unescape(val, out->display_name, sizeof(out->display_name));
                        got_fn = true;
                    } else if (dcp_strcasecmp(l, "NOTE") == 0 && !got_note) {
                        vcard_unescape(val, out->note, sizeof(out->note));
                        got_note = true;
                    } else if (dcp_strcasecmp(l, "REV") == 0) {
                        dcp_copy_str(out->rev, sizeof(out->rev), val);
                    } else if (dcp_strcasecmp(l, "KEY") == 0 && !got_key) {
                        static const char K4[] = "data:application/pgp-keys;base64\\,";
                        static const char KL[] = "data:application/pgp-keys;base64,";
                        const char *b64 = dcp_strcasestr(val, K4);
                        if (b64) b64 += sizeof(K4) - 1U;
                        else if ((b64 = dcp_strcasestr(val, KL)) != NULL) b64 += sizeof(KL) - 1U;
                        else if (dcp_strcasestr(params, "PGP") && dcp_strcasestr(params, "BASE64")) b64 = val;
                        if (b64 && dcp_b64_decode(b64, strlen(b64), false, &out->pgp_key_der) == DCP_OK) {
                            got_key = true;
                        }
                    } else if (dcp_strcasecmp(l, "PHOTO") == 0 && !got_photo) {
                        /* DCP-0020: image/jpeg ONLY */
                        static const char P4[] = "data:image/jpeg;base64\\,";
                        static const char PL[] = "data:image/jpeg;base64,";
                        const char *b64 = dcp_strcasestr(val, P4);
                        if (b64) b64 += sizeof(P4) - 1U;
                        else if ((b64 = dcp_strcasestr(val, PL)) != NULL) b64 += sizeof(PL) - 1U;
                        else if (dcp_strcasestr(params, "JPEG") && (dcp_strcasestr(params, "BASE64") || dcp_strcasestr(params, "ENCODING=b"))) b64 = val;
                        if (b64 && dcp_b64_decode(b64, strlen(b64), false, &out->photo_jpeg) == DCP_OK) {
                            got_photo = true;
                        }
                    }
                }
            }
            free(line);
        }
        p = nl ? (nl + 1) : (p + llen);
    }
    dcp_buf_free(&unfolded);
    /* DCP-0020: require exactly 1 contact and valid email */
    if (card_count != 1 || !got_email || !dcp_may_be_valid_addr(out->addr)) {
        return DCP_ERR_PARSE;
    }
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* DCP-0021: Pinned Messages                                                  */
/* -------------------------------------------------------------------------- */

bool dcp_msg_is_pinnable(bool is_special_msg, bool is_info, bool hidden, bool is_draft, bool is_failed, bool is_special_chat) {
    return !is_special_msg && !is_info && !hidden && !is_draft && !is_failed && !is_special_chat;
}

/* -------------------------------------------------------------------------- */
/* DCP-0030: Contact Last-Seen & Freshness                                    */
/* -------------------------------------------------------------------------- */

dcp_freshness_t dcp_contact_freshness(uint32_t contact_id, bool is_key_contact, bool is_blocked,
                                      int64_t last_seen, int64_t now) {
    if (contact_id <= DCP_CONTACT_ID_LAST_SPECIAL || !is_key_contact || is_blocked) {
        return DCP_FRESHNESS_NORMAL;
    }
    if (last_seen <= 0 || dcp_saturating_sub_i64(now, last_seen) > DCP_CONTACT_OLD_SEC) {
        return DCP_FRESHNESS_OLD;
    }
    if (dcp_saturating_sub_i64(now, last_seen) <= DCP_SEEN_RECENTLY_SEC) {
        return DCP_FRESHNESS_RECENTLY_SEEN;
    }
    return DCP_FRESHNESS_NORMAL;
}

const char *dcp_freshness_str(dcp_freshness_t f) {
    switch (f) {
        case DCP_FRESHNESS_NORMAL:        return "Normal";
        case DCP_FRESHNESS_RECENTLY_SEEN: return "RecentlySeen";
        case DCP_FRESHNESS_OLD:           return "Old";
    }
    return "Normal";
}
