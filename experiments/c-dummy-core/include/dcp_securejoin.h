/**
 * @file dcp_securejoin.h
 * @brief DCP-0006 SecureJoin v2 & v3 verification and verified group/broadcast
 *        handshake protocol (Alice/Inviter and Bob/Joiner state machines).
 */
#ifndef DCP_SECUREJOIN_H
#define DCP_SECUREJOIN_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"
#include "dcp_qr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DCP_SJ_TOKEN_NS_INVITE 100U
#define DCP_SJ_TOKEN_NS_AUTH   110U

#define DCP_SJ_PROGRESS_REQUEST_WITH_AUTH 400U
#define DCP_SJ_PROGRESS_SUCCEEDED         1000U

typedef enum dcp_sj_step {
    DCP_SJ_STEP_NONE = 0,
    DCP_SJ_STEP_REQUEST,           /* vc-request / vg-request (v2) */
    DCP_SJ_STEP_AUTH_REQUIRED,     /* vc-auth-required / vg-auth-required (v2) */
    DCP_SJ_STEP_REQUEST_PUBKEY,    /* vc-request-pubkey (v3) */
    DCP_SJ_STEP_PUBKEY,            /* vc-pubkey (v3) */
    DCP_SJ_STEP_REQUEST_WITH_AUTH, /* vc-request-with-auth / vg-request-with-auth */
    DCP_SJ_STEP_CONTACT_CONFIRM,   /* vc-contact-confirm */
    DCP_SJ_STEP_MEMBER_ADDED,      /* vg-member-added */
    DCP_SJ_STEP_DONE               /* deprecated *-received */
} dcp_sj_step_t;

typedef struct dcp_sj_token {
    uint32_t ns;
    char     token[64];
    char     foreign_key[64]; /* grpid or "" for 1:1 */
    int64_t  timestamp;
} dcp_sj_token_t;

typedef struct dcp_sj_bobstate {
    bool     active;
    char     invite_fpr[65];
    char     invite_addr[256];
    char     invitenumber[64];
    char     auth[64];
    char     grpid[64];
    bool     is_v3;
    char     shared_secret[256];
    uint32_t progress;
} dcp_sj_bobstate_t;

/** Derive v3 symmetric passphrase: "securejoin/<ALICE_FPR_UPPER_HEX>/<auth>". */
dcp_status_t dcp_sj_derive_v3_secret(const char *alice_fpr_upper, const char *auth, char *out, size_t out_cap);

/** Detect SecureJoin step from parsed IMF headers (Invitenumber first, then Secure-Join). */
dcp_sj_step_t dcp_sj_detect_step(const dcp_header_list_t *headers);

/** True if step uses symmetric SEIPDv2 without Chat-Version/compression (v3 bootstrap). */
bool dcp_sj_is_v3_bootstrap(dcp_sj_step_t step);

/** True if step requires self_fingerprint in Autocrypt-Gossip (anti-forwarding). */
bool dcp_sj_requires_gossip_check(dcp_sj_step_t step);

/** Determine whether Bob can skip vc-request-pubkey via known key covering all QR relays. */
bool dcp_sj_can_shortcut(const dcp_keypair_t *alice_known_pub, const dcp_qr_result_t *qr);

/** Build a SecureJoin IMF message matching DCP-0006 §4.2-4.4 exactly. */
dcp_status_t dcp_sj_build_message(
    dcp_rng_t           *rng,
    int64_t              now,
    dcp_sj_step_t        step,
    const char          *from_addr,
    const char          *from_name,
    const dcp_keypair_t *from_key,
    const char          *to_addr,
    const dcp_keypair_t *to_pub_key,        /* NULL for v2 vc-request & v3 bootstrap */
    const char          *invitenumber,
    const char          *auth,
    const char          *grpid,             /* optional */
    const char          *chat_name,         /* optional for vg-member-added */
    const char          *broadcast_secret,  /* optional for broadcast vg-member-added */
    const char          *alice_fpr_for_v3,  /* Alice's fpr for v3 secret derivation */
    dcp_buf_t           *out_rfc5322);

#ifdef __cplusplus
}
#endif

#endif /* DCP_SECUREJOIN_H */
