/**
 * @file dcp_jsonrpc.h
 * @brief Real JSON-RPC 2.0 stdio server wrapping the experimental C core
 *        with real OpenPGP (RFC 4880/6637/9580) + TLS IMAPS/SMTPS.
 */
#ifndef DCP_JSONRPC_H
#define DCP_JSONRPC_H

#include "dcp_types.h"
#include "dcp_openpgp.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcp_rpc_contact {
    uint32_t         id;
    char             addr[256];
    dcp_pgp_pubkey_t pubkey;
    bool             verified;
} dcp_rpc_contact_t;

typedef struct dcp_rpc_chat {
    uint32_t id;
    char     peer_addr[256];
    char     name[256];
} dcp_rpc_chat_t;

typedef struct dcp_rpc_state {
    bool              account_added;
    bool              configured;
    char              relay_host[128];
    char              addr[256];
    char              user[128];
    char              password[128];
    char              display_name[128];
    dcp_pgp_keypair_t self_key;
    bool              has_key;
    uint32_t          last_uid;
    dcp_rpc_contact_t contacts[16];
    size_t            contact_count;
    dcp_rpc_chat_t    chats[16];
    size_t            chat_count;
    uint32_t          next_msg_id;
    dcp_rng_t         rng;
} dcp_rpc_state_t;

void         dcp_rpc_init(dcp_rpc_state_t *st);
void         dcp_rpc_free(dcp_rpc_state_t *st);
dcp_status_t dcp_rpc_handle_line(dcp_rpc_state_t *st, const char *json_line, dcp_buf_t *out_response);

#ifdef __cplusplus
}
#endif

#endif /* DCP_JSONRPC_H */
