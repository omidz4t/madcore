/**
 * @file dcp_securejoin.c
 * @brief DCP-0006 SecureJoin v2 & v3 wire messages and protocol helpers.
 */
#include "dcp_securejoin.h"

#include <stdio.h>
#include <string.h>

dcp_status_t dcp_sj_derive_v3_secret(const char *alice_fpr_upper, const char *auth, char *out, size_t out_cap) {
    if (!alice_fpr_upper || !auth || !out || out_cap == 0) return DCP_ERR_INVALID_ARG;
    char fpr[65];
    dcp_copy_str(fpr, sizeof(fpr), alice_fpr_upper);
    dcp_strtoupper_inplace(fpr);
    int w = snprintf(out, out_cap, "securejoin/%s/%s", fpr, auth);
    return (w > 0 && (size_t)w < out_cap) ? DCP_OK : DCP_ERR_LIMIT;
}

dcp_sj_step_t dcp_sj_detect_step(const dcp_header_list_t *headers) {
    if (!headers) return DCP_SJ_STEP_NONE;
    /* DCP-0006 §4.4: inspect Secure-Join-Invitenumber first, then Secure-Join. */
    if (dcp_headers_get(headers, "secure-join-invitenumber")) {
        return DCP_SJ_STEP_REQUEST;
    }
    const char *sj = dcp_headers_get(headers, "secure-join");
    if (!sj) return DCP_SJ_STEP_NONE;
    if (dcp_strcasecmp(sj, "vc-request") == 0 || dcp_strcasecmp(sj, "vg-request") == 0)
        return DCP_SJ_STEP_REQUEST;
    if (dcp_strcasecmp(sj, "vc-auth-required") == 0 || dcp_strcasecmp(sj, "vg-auth-required") == 0)
        return DCP_SJ_STEP_AUTH_REQUIRED;
    if (dcp_strcasecmp(sj, "vc-request-pubkey") == 0)
        return DCP_SJ_STEP_REQUEST_PUBKEY;
    if (dcp_strcasecmp(sj, "vc-pubkey") == 0)
        return DCP_SJ_STEP_PUBKEY;
    if (dcp_strcasecmp(sj, "vc-request-with-auth") == 0 || dcp_strcasecmp(sj, "vg-request-with-auth") == 0)
        return DCP_SJ_STEP_REQUEST_WITH_AUTH;
    if (dcp_strcasecmp(sj, "vc-contact-confirm") == 0)
        return DCP_SJ_STEP_CONTACT_CONFIRM;
    if (dcp_strcasecmp(sj, "vg-member-added") == 0)
        return DCP_SJ_STEP_MEMBER_ADDED;
    if (dcp_strcasecmp(sj, "vc-contact-confirm-received") == 0 ||
        dcp_strcasecmp(sj, "vg-member-added-received") == 0)
        return DCP_SJ_STEP_DONE;
    return DCP_SJ_STEP_NONE;
}

bool dcp_sj_is_v3_bootstrap(dcp_sj_step_t step) {
    return step == DCP_SJ_STEP_REQUEST_PUBKEY || step == DCP_SJ_STEP_PUBKEY;
}

bool dcp_sj_requires_gossip_check(dcp_sj_step_t step) {
    /* Anti-surreptitious-forwarding applies to all except Request, RequestPubkey, Pubkey. */
    return step == DCP_SJ_STEP_REQUEST_WITH_AUTH ||
           step == DCP_SJ_STEP_CONTACT_CONFIRM ||
           step == DCP_SJ_STEP_MEMBER_ADDED ||
           step == DCP_SJ_STEP_AUTH_REQUIRED;
}

bool dcp_sj_can_shortcut(const dcp_keypair_t *alice_known_pub, const dcp_qr_result_t *qr) {
    if (!alice_known_pub || !qr || qr->relay_count == 0) return false;
    if (dcp_strcasecmp(alice_known_pub->fingerprint, qr->fpr) != 0) return false;
    const char *ptrs[DCP_MAX_RELAYS];
    for (size_t i = 0; i < qr->relay_count; i++) ptrs[i] = qr->relays[i];
    return dcp_keypair_covers_all_relays(alice_known_pub, ptrs, qr->relay_count);
}

static const char *step_header_value(dcp_sj_step_t step) {
    switch (step) {
        case DCP_SJ_STEP_REQUEST:           return "vc-request";
        case DCP_SJ_STEP_AUTH_REQUIRED:     return "vc-auth-required";
        case DCP_SJ_STEP_REQUEST_PUBKEY:    return "vc-request-pubkey";
        case DCP_SJ_STEP_PUBKEY:            return "vc-pubkey";
        case DCP_SJ_STEP_REQUEST_WITH_AUTH: return "vc-request-with-auth";
        case DCP_SJ_STEP_CONTACT_CONFIRM:   return "vc-contact-confirm";
        case DCP_SJ_STEP_MEMBER_ADDED:      return "vg-member-added";
        default:                            return "";
    }
}

dcp_status_t dcp_sj_build_message(
    dcp_rng_t           *rng,
    int64_t              now,
    dcp_sj_step_t        step,
    const char          *from_addr,
    const char          *from_name,
    const dcp_keypair_t *from_key,
    const char          *to_addr,
    const dcp_keypair_t *to_pub_key,
    const char          *invitenumber,
    const char          *auth,
    const char          *grpid,
    const char          *chat_name,
    const char          *broadcast_secret,
    const char          *alice_fpr_for_v3,
    dcp_buf_t           *out_rfc5322) {
    if (!rng || !from_addr || !from_key || !to_addr || !out_rfc5322) return DCP_ERR_INVALID_ARG;

    dcp_mail_build_t spec;
    memset(&spec, 0, sizeof(spec));
    dcp_headers_init(&spec.extra_headers);
    spec.rng = rng;
    spec.date_ts = now;
    dcp_copy_str(spec.from_addr, sizeof(spec.from_addr), from_addr);
    if (from_name && step != DCP_SJ_STEP_REQUEST) {
        dcp_copy_str(spec.from_name, sizeof(spec.from_name), from_name);
    }
    dcp_copy_str(spec.to_header, sizeof(spec.to_header), to_addr);
    dcp_create_uuid_mid(rng, spec.message_id, sizeof(spec.message_id));

    dcp_aheader_t self_ah;
    memset(&self_ah, 0, sizeof(self_ah));
    dcp_copy_str(self_ah.addr, sizeof(self_ah.addr), from_addr);
    self_ah.prefer_encrypt = DCP_PREFER_MUTUAL;
    dcp_keypair_public_copy(from_key, &self_ah.key);

    dcp_aheader_t gossip_ah;
    memset(&gossip_ah, 0, sizeof(gossip_ah));
    dcp_keypair_t recips[2];
    char v3_secret[256] = { 0 };
    char body_buf[128] = { 0 };

    const char *sj_val = step_header_value(step);
    dcp_headers_add(&spec.extra_headers, "Secure-Join", sj_val);

    if (step == DCP_SJ_STEP_REQUEST) {
        /* v2 plaintext ForcePlaintext */
        spec.is_encrypted = false;
        spec.attach_autocrypt = true;
        spec.autocrypt = &self_ah;
        dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
        if (invitenumber) dcp_headers_add(&spec.extra_headers, "Secure-Join-Invitenumber", invitenumber);
        snprintf(body_buf, sizeof(body_buf), "Secure-Join: %s", sj_val);
        dcp_copy_str(spec.subject, sizeof(spec.subject), "Secure-Join");
    } else if (dcp_sj_is_v3_bootstrap(step)) {
        /* v3 symmetric SEIPDv2, Salted(SHA-256), non_chat_headers, no compression */
        if (!auth || !alice_fpr_for_v3) {
            dcp_headers_free(&spec.extra_headers);
            return DCP_ERR_INVALID_ARG;
        }
        dcp_sj_derive_v3_secret(alice_fpr_for_v3, auth, v3_secret, sizeof(v3_secret));
        spec.is_encrypted = true;
        spec.hide_recipients = true;
        spec.attach_autocrypt = (step == DCP_SJ_STEP_PUBKEY);
        spec.autocrypt = (step == DCP_SJ_STEP_PUBKEY) ? &self_ah : NULL;
        dcp_copy_str(spec.subject, sizeof(spec.subject), "Secure-Join");
        dcp_headers_add(&spec.extra_headers, "Secure-Join-Auth", auth);
        dcp_headers_add(&spec.extra_headers, "Auto-Submitted", "auto-generated");
        spec.enc_opt.mode = DCP_ENC_SYMMETRIC;
        spec.enc_opt.use_seipd_v2 = true;
        spec.enc_opt.should_compress = false;
        spec.enc_opt.s2k_kind = "salted";
        spec.enc_opt.passphrase = v3_secret;
        spec.enc_opt.should_sign = (step == DCP_SJ_STEP_PUBKEY);
        spec.enc_opt.signer = from_key;
        dcp_copy_str(body_buf, sizeof(body_buf), "Secure-Join");
    } else {
        /* Asymmetric E2EE + signed, NO compression (DCP-0006 §6) */
        if (!to_pub_key) {
            dcp_headers_free(&spec.extra_headers);
            return DCP_ERR_INVALID_ARG;
        }
        dcp_keypair_public_copy(to_pub_key, &recips[0]);
        dcp_keypair_public_copy(from_key, &recips[1]);
        spec.is_encrypted = true;
        spec.attach_autocrypt = true;
        spec.autocrypt = &self_ah;
        dcp_headers_add(&spec.extra_headers, "Chat-Version", DCP_CHAT_VERSION);
        dcp_copy_str(spec.subject, sizeof(spec.subject), "Secure-Join");
        spec.enc_opt.mode = DCP_ENC_ASYMMETRIC;
        spec.enc_opt.should_sign = true;
        spec.enc_opt.should_compress = false;
        spec.enc_opt.use_seipd_v2 = (to_pub_key->supports_seipd_v2 && from_key->supports_seipd_v2);
        spec.enc_opt.signer = from_key;
        spec.enc_opt.recipients = recips;
        spec.enc_opt.recipient_count = 2U;

        if (step == DCP_SJ_STEP_REQUEST_WITH_AUTH) {
            if (auth) dcp_headers_add(&spec.extra_headers, "Secure-Join-Auth", auth);
            dcp_headers_add(&spec.extra_headers, "Secure-Join-Fingerprint", from_key->fingerprint);
            if (grpid && grpid[0]) dcp_headers_add(&spec.extra_headers, "Secure-Join-Group", grpid);
            /* Always gossip Alice's key for anti-surreptitious-forwarding check */
            dcp_copy_str(gossip_ah.addr, sizeof(gossip_ah.addr), to_addr);
            dcp_keypair_public_copy(to_pub_key, &gossip_ah.key);
            spec.gossip = &gossip_ah;
            spec.gossip_count = 1U;
        } else if (step == DCP_SJ_STEP_MEMBER_ADDED) {
            if (grpid && grpid[0]) dcp_headers_add(&spec.extra_headers, "Chat-Group-ID", grpid);
            if (chat_name && chat_name[0]) dcp_headers_add(&spec.extra_headers, "Chat-Group-Name", chat_name);
            dcp_headers_add(&spec.extra_headers, "Chat-Group-Member-Added", to_addr);
            dcp_headers_add(&spec.extra_headers, "Chat-Group-Member-Added-Fpr", to_pub_key->fingerprint);
            if (broadcast_secret && broadcast_secret[0]) {
                dcp_headers_add(&spec.extra_headers, "Chat-Broadcast-Secret", broadcast_secret);
            }
            dcp_copy_str(gossip_ah.addr, sizeof(gossip_ah.addr), to_addr);
            dcp_keypair_public_copy(to_pub_key, &gossip_ah.key);
            spec.gossip = &gossip_ah;
            spec.gossip_count = 1U;
        } else if (step == DCP_SJ_STEP_CONTACT_CONFIRM) {
            dcp_copy_str(gossip_ah.addr, sizeof(gossip_ah.addr), to_addr);
            dcp_keypair_public_copy(to_pub_key, &gossip_ah.key);
            spec.gossip = &gossip_ah;
            spec.gossip_count = 1U;
        }
        snprintf(body_buf, sizeof(body_buf), "Secure-Join: %s", sj_val);
    }

    spec.body = (const uint8_t *)body_buf;
    spec.body_len = strlen(body_buf);
    dcp_status_t st = dcp_imf_render(&spec, out_rfc5322);
    dcp_headers_free(&spec.extra_headers);
    return st;
}
