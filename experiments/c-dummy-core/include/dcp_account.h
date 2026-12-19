/**
 * @file dcp_account.h
 * @brief DCP-0022 Multi-Device Sync JSON, DCP-0023 POSIX USTAR Tar Backup &
 *        Transfer Framing, and DCP-0024 Push Token / AppVersions / Statistics.
 */
#ifndef DCP_ACCOUNT_H
#define DCP_ACCOUNT_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_imf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* DCP-0022: Multi-Device Account Synchronization                             */
/* -------------------------------------------------------------------------- */

bool         dcp_sync_is_config_allowed(const char *key);
bool         dcp_sync_transport_remove_wins(int64_t remove_ts, int64_t add_ts);
dcp_status_t dcp_sync_build_config_item(int64_t ts, const char *key, const char *val, dcp_buf_t *out_json);
dcp_status_t dcp_sync_build_delete_msgs_item(int64_t ts, const char *const *mids, size_t count, dcp_buf_t *out_json);
dcp_status_t dcp_sync_build_envelope(dcp_rng_t *rng, int64_t now, const char *self_addr,
                                     const dcp_keypair_t *self_key, const char *items_json,
                                     dcp_buf_t *out_rfc5322);
size_t       dcp_sync_count_known_items(const char *items_json, size_t *out_unknown_skipped);

/* -------------------------------------------------------------------------- */
/* DCP-0023: POSIX USTAR Tar Backup & Direct Transfer Framing                 */
/* -------------------------------------------------------------------------- */

typedef struct dcp_tar_entry {
    char      name[100];
    dcp_buf_t data;
} dcp_tar_entry_t;

dcp_status_t dcp_tar_build(const dcp_tar_entry_t *entries, size_t count, dcp_buf_t *out_tar, uint64_t *out_raw_sum);
dcp_status_t dcp_tar_parse(const uint8_t *tar, size_t tar_len, dcp_tar_entry_t *out_entries, size_t max_entries, size_t *out_count);
dcp_status_t dcp_backup_filename(int64_t now, uint32_t seq_nn, const char *fpr_hex, char *out, size_t out_cap);
dcp_status_t dcp_backup_transfer_header(uint64_t raw_files_sum, uint8_t out_be[8]);
uint64_t     dcp_backup_parse_transfer_header(const uint8_t in_be[8]);
bool         dcp_backup_version_supported(uint32_t ver);

/* -------------------------------------------------------------------------- */
/* DCP-0024: Push Notifications, AppVersions & Optional Statistics            */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_push_pad_token(const char *token, char out[DCP_PUSH_TOKEN_PADDED_LEN + 1U]);
dcp_status_t dcp_push_encrypt_token(const char *token, const dcp_keypair_t *notifiers_pub, dcp_buf_t *out_value);
bool         dcp_push_validate_encoded_token(const char *encoded);
dcp_status_t dcp_appver_sanitize(const char *version_str, char out[17]);

typedef struct dcp_app_source {
    char     client_id[64];
    char     source_id[64];
    uint32_t version_integer;
    char     version_string[32];
    char     download_url[256];
} dcp_app_source_t;

bool dcp_appver_find_latest(const char *json, const char *client_id, const char *source_id, dcp_app_source_t *out);

typedef struct dcp_stats_summary {
    uint32_t number_of_transports;
    uint32_t single_encrypted;
    uint32_t single_unencrypted;
    uint32_t group_encrypted;
    uint32_t out_broadcast_encrypted;
    uint32_t sj_scan;
    uint32_t sj_external_link;
} dcp_stats_summary_t;

dcp_status_t dcp_stats_build_json(const char *core_version, const char *stats_id,
                                  const dcp_stats_summary_t *sum, dcp_buf_t *out_json);

#ifdef __cplusplus
}
#endif

#endif /* DCP_ACCOUNT_H */
