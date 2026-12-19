/**
 * @file dcp_qr.h
 * @brief DCP-0008 Ordered 14-scheme QR Code & URI parser and DCP-0006 v3
 *        invite generator / DCP-0023 DCBACKUP5 generator.
 */
#ifndef DCP_QR_H
#define DCP_QR_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum dcp_qr_kind {
    DCP_QR_ASK_VERIFY_CONTACT = 0,
    DCP_QR_ASK_VERIFY_GROUP,
    DCP_QR_ASK_JOIN_BROADCAST,
    DCP_QR_WITHDRAW_VERIFY_CONTACT,
    DCP_QR_WITHDRAW_VERIFY_GROUP,
    DCP_QR_WITHDRAW_JOIN_BROADCAST,
    DCP_QR_FPR_OK,
    DCP_QR_FPR_WITHOUT_ADDR,
    DCP_QR_ACCOUNT,
    DCP_QR_LOGIN,
    DCP_QR_PROXY,
    DCP_QR_BACKUP,
    DCP_QR_BACKUP_TOO_NEW,
    DCP_QR_ADDR,
    DCP_QR_URL,
    DCP_QR_TEXT,
    DCP_QR_ERROR_UNSUPPORTED_VERSION
} dcp_qr_kind_t;

typedef struct dcp_qr_result {
    dcp_qr_kind_t kind;
    char          fpr[65];
    char          addr[256];
    char          relays[DCP_MAX_RELAYS][128];
    size_t        relay_count;
    char          name[256];
    char          group_name[256];
    char          grpid[64];
    char          invitenumber[64];
    char          auth[64];
    bool          is_v3;
    char          password[256];
    char          imap_host[128];
    uint16_t      imap_port;
    char          imap_user[128];
    char          imap_security[32];
    char          smtp_host[128];
    uint16_t      smtp_port;
    char          smtp_user[128];
    char          smtp_security[32];
    int           cert_checks;
    uint32_t      version;
    char          url[512];
    char          draft[512];
    char          auth_token[64];
    char          node_addr_json[512];
    char          text[512];
} dcp_qr_result_t;

/** Parse QR/URI payload strictly following DCP-0008 14-step priority order. */
dcp_status_t dcp_qr_parse(const char *input, const char *self_addr, dcp_qr_result_t *out);

/** DCP-0006 §4.1: shorten display name (max chars, trailing '_' marker, space -> '+'). */
dcp_status_t dcp_qr_shorten_name(const char *name, size_t max_chars, dcp_buf_t *out);

/** DCP-0006 §4.1: format v3 SecureJoin invite URL (contact, group, or broadcast). */
dcp_status_t dcp_qr_format_securejoin_v3(
    const char        *fpr_upper,
    const char        *invitenumber,
    const char        *auth,
    const char *const *relays,
    size_t             relay_count,
    const char        *self_name,
    const char        *grpid,       /* NULL for 1:1 contact */
    const char        *chat_name,   /* NULL for 1:1 contact */
    bool               is_broadcast,
    dcp_buf_t         *out_url);

/** DCP-0023 §5.1: format DCBACKUP5:<token>&<node_addr_json>. */
dcp_status_t dcp_qr_format_backup(const char *auth_token, const char *node_addr_json, dcp_buf_t *out_qr);

#ifdef __cplusplus
}
#endif

#endif /* DCP_QR_H */
