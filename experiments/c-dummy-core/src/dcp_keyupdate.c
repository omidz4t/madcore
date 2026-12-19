/**
 * @file dcp_keyupdate.c
 * @brief DCP-0007 Proactive Relay and Key Update Protocol.
 */
#include "dcp_keyupdate.h"

#include <stdlib.h>
#include <string.h>

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return dcp_strcasecmp(sa, sb);
}

dcp_status_t dcp_keyupdate_baseline(const char *const *relays, size_t count, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!relays || count == 0) return DCP_OK;
    const char *sorted[DCP_MAX_RELAYS];
    size_t n = 0;
    for (size_t i = 0; i < count && n < DCP_MAX_RELAYS; i++) {
        if (relays[i] && relays[i][0]) {
            sorted[n++] = relays[i];
        }
    }
    qsort(sorted, n, sizeof(sorted[0]), cmp_str_ptr);
    for (size_t i = 0; i < n; i++) {
        char low[128];
        dcp_copy_str(low, sizeof(low), sorted[i]);
        dcp_strtolower_inplace(low);
        dcp_buf_append_printf(out, "%s%s", i > 0 ? " " : "", low);
    }
    return dcp_buf_reserve(out, 0);
}

static int cmp_cand_freshness_desc(const void *a, const void *b) {
    const dcp_keyupdate_candidate_t *ca = (const dcp_keyupdate_candidate_t *)a;
    const dcp_keyupdate_candidate_t *cb = (const dcp_keyupdate_candidate_t *)b;
    if (cb->freshness > ca->freshness) return 1;
    if (cb->freshness < ca->freshness) return -1;
    return 0;
}

dcp_status_t dcp_keyupdate_plan(
    dcp_rng_t                        *rng,
    int64_t                           now,
    const dcp_keyupdate_candidate_t  *candidates,
    size_t                            candidate_count,
    dcp_keyupdate_chunk_t            *out_chunks,
    size_t                            max_chunks,
    size_t                           *out_chunk_count) {
    if (!rng || !out_chunks || !out_chunk_count) return DCP_ERR_INVALID_ARG;
    *out_chunk_count = 0;
    if (!candidates || candidate_count == 0) return DCP_OK;

    int64_t min_fresh = now - DCP_KEYUPDATE_MAX_SILENCE_SEC;
    dcp_keyupdate_candidate_t *elig = (dcp_keyupdate_candidate_t *)calloc(candidate_count, sizeof(*elig));
    if (!elig) return DCP_ERR_NOMEM;

    size_t n = 0;
    for (size_t i = 0; i < candidate_count; i++) {
        const dcp_keyupdate_candidate_t *c = &candidates[i];
        if (c->contact_id <= DCP_CONTACT_ID_LAST_SPECIAL) continue;
        if (c->blocked) continue;
        if (c->pubkey.fingerprint[0] == '\0') continue;
        if (c->pubkey.relay_count == 0) continue;
        if (c->freshness <= min_fresh) continue;
        elig[n++] = *c;
    }

    qsort(elig, n, sizeof(*elig), cmp_cand_freshness_desc);
    if (n > DCP_KEYUPDATE_MAX_RECIPIENTS) n = DCP_KEYUPDATE_MAX_RECIPIENTS;

    /* Fisher-Yates shuffle to break freshness ordering correlation */
    for (size_t i = n; i > 1U; i--) {
        size_t j = (size_t)(dcp_rng_next_u64(rng) % (uint64_t)i);
        dcp_keyupdate_candidate_t tmp = elig[i - 1U];
        elig[i - 1U] = elig[j];
        elig[j] = tmp;
    }

    size_t pos = 0;
    while (pos < n) {
        if (*out_chunk_count >= max_chunks) {
            free(elig);
            return DCP_ERR_LIMIT;
        }
        dcp_keyupdate_chunk_t *ch = &out_chunks[(*out_chunk_count)++];
        memset(ch, 0, sizeof(*ch));
        while (pos < n && ch->recipient_count < DCP_KEYUPDATE_CHUNK_CONTACTS) {
            ch->keys[ch->recipient_count] = elig[pos].pubkey;
            dcp_copy_str(ch->addrs[ch->recipient_count], sizeof(ch->addrs[0]), elig[pos].addr);
            ch->recipient_count++;
            pos++;
        }
    }
    free(elig);
    return DCP_OK;
}

dcp_status_t dcp_keyupdate_build_message(
    dcp_rng_t                   *rng,
    int64_t                      now,
    const char                  *from_addr,
    const dcp_keypair_t         *self_key,
    const dcp_keyupdate_chunk_t *chunk,
    bool                         is_bot,
    dcp_buf_t                   *out_rfc5322) {
    if (!rng || !from_addr || !self_key || !chunk || !out_rfc5322) return DCP_ERR_INVALID_ARG;
    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), from_addr);
    /* DCP-0007: empty display name, hidden-recipients, no Chat-Version */
    dcp_copy_str(spec.subject, sizeof(spec.subject), "Keyupdate");
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));
    spec.is_encrypted = true;
    spec.hide_recipients = true;
    if (is_bot) dcp_headers_add(&spec.extra_headers, "Auto-Submitted", "auto-generated");

    dcp_aheader_t ah;
    memset(&ah, 0, sizeof(ah));
    dcp_copy_str(ah.addr, sizeof(ah.addr), from_addr);
    ah.prefer_encrypt = DCP_PREFER_MUTUAL;
    dcp_keypair_public_copy(self_key, &ah.key);
    spec.attach_autocrypt = true;
    spec.autocrypt = &ah;

    bool all_v2 = true;
    for (size_t i = 0; i < chunk->recipient_count; i++) {
        if (!chunk->keys[i].supports_seipd_v2) all_v2 = false;
    }
    spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
    spec.enc_opt.should_sign = false;      /* unsigned! */
    spec.enc_opt.should_compress = false;  /* uncompressed! */
    spec.enc_opt.use_seipd_v2 = all_v2;
    spec.enc_opt.recipients = chunk->keys;
    spec.enc_opt.recipient_count = chunk->recipient_count;

    dcp_mime_part_t parts[2];
    memset(parts, 0, sizeof(parts));
    dcp_buf_init(&parts[0].data);
    dcp_buf_init(&parts[1].data);
    dcp_copy_str(parts[0].content_type, sizeof(parts[0].content_type), "text/plain; charset=utf-8");
    dcp_buf_append_str(&parts[0].data, "This message updates the sender's encryption key and relay list.");
    dcp_copy_str(parts[1].content_type, sizeof(parts[1].content_type), "message/disposition-notification");
    dcp_buf_append_str(&parts[1].data, "Disposition: automatic-action/MDN-sent-automatically; processed\r\n");

    spec.multipart_subtype = "report; report-type=disposition-notification";
    spec.parts = parts;
    spec.part_count = 2U;

    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_buf_free(&parts[0].data);
    dcp_buf_free(&parts[1].data);
    dcp_headers_free(&spec.extra_headers);
    return st;
}
