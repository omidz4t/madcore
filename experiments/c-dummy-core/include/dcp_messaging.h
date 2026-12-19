/**
 * @file dcp_messaging.h
 * @brief DCP-0013 Group CRDT, DCP-0014 Broadcasts, DCP-0015 Edit/Delete,
 *        DCP-0016 Reactions & Broadcast States, DCP-0017 MDNs,
 *        DCP-0018 Ephemeral, DCP-0019 Pre/Post, DCP-0020 Media/vCard 4.0,
 *        DCP-0021 Pinned Messages, and DCP-0030 Contact Freshness.
 */
#ifndef DCP_MESSAGING_H
#define DCP_MESSAGING_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* DCP-0013: Group Chats CRDT & LWW Metadata                                  */
/* -------------------------------------------------------------------------- */

typedef struct dcp_group_member {
    char    addr[256];
    char    fpr[65];
    int64_t add_timestamp;
    int64_t remove_timestamp;
} dcp_group_member_t;

typedef struct dcp_group_state {
    char               grpid[64];
    char               name[256];
    int64_t            name_timestamp;
    char               description[1024];
    int64_t            description_timestamp;
    int64_t            avatar_timestamp;
    char               avatar_b64[4096];
    dcp_group_member_t members[32];
    size_t             member_count;
} dcp_group_state_t;

bool dcp_group_member_is_active(const dcp_group_member_t *m);
bool dcp_group_member_is_past_visible(const dcp_group_member_t *m, int64_t now);
bool dcp_group_is_member_active(const dcp_group_state_t *g, const char *addr);
bool dcp_group_merge_name(dcp_group_state_t *g, const char *new_name, int64_t msg_ts);
bool dcp_group_merge_description(dcp_group_state_t *g, const char *new_desc, int64_t msg_ts);
void dcp_group_local_add(dcp_group_state_t *g, const char *addr, const char *fpr, int64_t now);
void dcp_group_local_remove(dcp_group_state_t *g, const char *addr, int64_t now);
void dcp_group_merge_member_vector(dcp_group_state_t *g, const char *const *addrs, const char *const *fprs,
                                   const int64_t *timestamps, size_t active_count, size_t total_count, int64_t now);
dcp_status_t dcp_avatar_encode_header(const uint8_t *img_bytes, size_t len, bool is_delete, dcp_buf_t *out);
dcp_status_t dcp_avatar_decode_header(const char *hdr_val, bool *is_delete, dcp_buf_t *out_bytes);

/* -------------------------------------------------------------------------- */
/* DCP-0014: Broadcast Channels & Mailing Lists                               */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_broadcast_format_list_id(const char *chat_name, const char *grpid, char *out, size_t out_cap);
bool         dcp_mailinglist_detect(const dcp_header_list_t *headers, char *out_id, size_t out_cap, bool *keep_footer);

/* -------------------------------------------------------------------------- */
/* DCP-0015: Edit & Delete for Everyone                                       */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_edit_format_body(const char *orig_text, const char *new_text, dcp_buf_t *out);
dcp_status_t dcp_edit_strip_prefix(const char *body, dcp_buf_t *out);
dcp_status_t dcp_delete_format_header(const char *const *mids, size_t count, dcp_buf_t *out);
size_t       dcp_delete_parse_header(const char *hdr, char out_mids[][256], size_t max_mids);

/* -------------------------------------------------------------------------- */
/* DCP-0016: Reactions & Chat-Broadcast-States                                */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_reaction_parse(const char *body, char out_emoji[32]);
bool         dcp_reaction_is_broadcast_allowed(const char *emoji);

typedef struct dcp_reaction_freq {
    char     emoji[32];
    uint32_t count;
} dcp_reaction_freq_t;

void dcp_reaction_sort_freqs(dcp_reaction_freq_t *freqs, size_t count);

typedef struct dcp_broadcast_msg_state {
    char                rfc724_mid[256];
    dcp_reaction_freq_t reactions[16];
    size_t              reaction_count;
    bool                pinned;
} dcp_broadcast_msg_state_t;

dcp_status_t dcp_broadcast_states_encode(const dcp_broadcast_msg_state_t *items, size_t count, dcp_buf_t *out_hdr_val);
dcp_status_t dcp_broadcast_states_decode(const char *hdr_val, dcp_broadcast_msg_state_t *out_items, size_t max_items, size_t *out_count);

/* -------------------------------------------------------------------------- */
/* DCP-0017: Read Receipts (MDNs)                                             */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_mdn_build_report(dcp_rng_t *rng, int64_t now, const char *from_addr, const dcp_keypair_t *from_key,
                                  const char *to_addr, const dcp_keypair_t *to_key, bool attach_autocrypt,
                                  const char *const *mids, size_t mid_count, dcp_buf_t *out_rfc5322);
size_t       dcp_mdn_parse_report(const char *mdn_body, const char *fallback_in_reply_to, char out_mids[][256], size_t max_mids);
bool         dcp_mdn_should_attach_autocrypt(int64_t attached_ts, int64_t own_dks_ts, int64_t now);

/* -------------------------------------------------------------------------- */
/* DCP-0018: Ephemeral Disappearing Messages                                  */
/* -------------------------------------------------------------------------- */

uint32_t dcp_ephemeral_parse_header(const char *val);
bool     dcp_ephemeral_should_apply_timer(bool is_explicit_notice, bool prev_msg_same_timer,
                                          int64_t old_settings_ts, int64_t msg_ts);
int64_t  dcp_ephemeral_start_timestamp(int64_t existing_ts, int64_t now, uint32_t duration_sec);

/* -------------------------------------------------------------------------- */
/* DCP-0019: Pre-Messages & Post-Messages                                     */
/* -------------------------------------------------------------------------- */

typedef enum dcp_download_state {
    DCP_DL_DONE = 0,
    DCP_DL_AVAILABLE = 10,
    DCP_DL_FAILURE = 20,
    DCP_DL_UNDECIPHERABLE = 30,
    DCP_DL_IN_PROGRESS = 1000
} dcp_download_state_t;

typedef struct dcp_post_msg_metadata {
    uint64_t size;
    char     viewtype[32];
    char     filename[256];
    bool     has_wh;
    int32_t  width;
    int32_t  height;
    bool     has_duration;
    int32_t  duration_ms;
} dcp_post_msg_metadata_t;

bool         dcp_pre_msg_should_split(bool has_file, uint64_t filebytes, bool will_encrypt);
dcp_status_t dcp_post_msg_metadata_encode(const dcp_post_msg_metadata_t *m, dcp_buf_t *out_json);
dcp_status_t dcp_post_msg_metadata_decode(const char *json, dcp_post_msg_metadata_t *out);

/* -------------------------------------------------------------------------- */
/* DCP-0020: Media durations & vCard 4.0 (RFC 6350)                           */
/* -------------------------------------------------------------------------- */

bool dcp_media_duration_valid(int64_t duration_ms);
bool dcp_media_image_pixels_safe(uint64_t width, uint64_t height);

typedef struct dcp_vcard {
    char      addr[256];
    char      display_name[256];
    char      note[512];
    char      rev[32];
    dcp_buf_t pgp_key_der;
    dcp_buf_t photo_jpeg;
} dcp_vcard_t;

void         dcp_vcard_init(dcp_vcard_t *v);
void         dcp_vcard_free(dcp_vcard_t *v);
dcp_status_t dcp_vcard_make(const dcp_vcard_t *v, int64_t now, dcp_buf_t *out_vcf);
dcp_status_t dcp_vcard_parse(const char *vcf, dcp_vcard_t *out);

/* -------------------------------------------------------------------------- */
/* DCP-0021: Pinned Messages                                                  */
/* -------------------------------------------------------------------------- */

bool dcp_msg_is_pinnable(bool is_special_msg, bool is_info, bool hidden, bool is_draft, bool is_failed, bool is_special_chat);

/* -------------------------------------------------------------------------- */
/* DCP-0030: Contact Last-Seen & Freshness                                    */
/* -------------------------------------------------------------------------- */

typedef enum dcp_freshness {
    DCP_FRESHNESS_NORMAL = 0,
    DCP_FRESHNESS_RECENTLY_SEEN = 1,
    DCP_FRESHNESS_OLD = 2
} dcp_freshness_t;

dcp_freshness_t dcp_contact_freshness(uint32_t contact_id, bool is_key_contact, bool is_blocked,
                                      int64_t last_seen, int64_t now);
const char     *dcp_freshness_str(dcp_freshness_t f);

#ifdef __cplusplus
}
#endif

#endif /* DCP_MESSAGING_H */
