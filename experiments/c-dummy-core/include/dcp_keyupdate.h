/**
 * @file dcp_keyupdate.h
 * @brief DCP-0007 Proactive Relay and Key Update Protocol (relays@chatmail.at
 *        notation, recipient eligibility, 200-contact chunking, baseline).
 */
#ifndef DCP_KEYUPDATE_H
#define DCP_KEYUPDATE_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcp_keyupdate_candidate {
    uint32_t      contact_id;
    char          addr[256];
    dcp_keypair_t pubkey;
    int64_t       freshness;
    bool          blocked;
} dcp_keyupdate_candidate_t;

typedef struct dcp_keyupdate_chunk {
    size_t        recipient_count;
    dcp_keypair_t keys[DCP_KEYUPDATE_CHUNK_CONTACTS];
    char          addrs[DCP_KEYUPDATE_CHUNK_CONTACTS][256];
} dcp_keyupdate_chunk_t;

/** Compute DCP-0007 KeyupdateBaseline (sorted space-joined lowercase relays). */
dcp_status_t dcp_keyupdate_baseline(const char *const *relays, size_t count, dcp_buf_t *out);

/** Filter (non-special, non-blocked, encryptable, relays non-empty, > now-3y),
 *  shuffle deterministically, and split into chunks of <= 200 recipients. */
dcp_status_t dcp_keyupdate_plan(
    dcp_rng_t                        *rng,
    int64_t                           now,
    const dcp_keyupdate_candidate_t  *candidates,
    size_t                            candidate_count,
    dcp_keyupdate_chunk_t            *out_chunks,
    size_t                            max_chunks,
    size_t                           *out_chunk_count);

/** Build a DCP-0007 Keyupdate envelope (unsigned, uncompressed, non_chat_headers,
 *  multipart/report; report-type=disposition-notification with 0 MIDs). */
dcp_status_t dcp_keyupdate_build_message(
    dcp_rng_t                   *rng,
    int64_t                      now,
    const char                  *from_addr,
    const dcp_keypair_t         *self_key,
    const dcp_keyupdate_chunk_t *chunk,
    bool                         is_bot,
    dcp_buf_t                   *out_rfc5322);

#ifdef __cplusplus
}
#endif

#endif /* DCP_KEYUPDATE_H */
