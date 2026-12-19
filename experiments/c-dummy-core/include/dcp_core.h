/**
 * @file dcp_core.h
 * @brief High-level in-memory DCP dummy core (dcp_core_t) and relay bus
 *        (dcp_bus_t) exercising DCP-0001..DCP-0030 end-to-end.
 */
#ifndef DCP_CORE_H
#define DCP_CORE_H

#include "dcp_types.h"
#include "dcp_crypto.h"
#include "dcp_color.h"
#include "dcp_headers.h"
#include "dcp_imf.h"
#include "dcp_qr.h"
#include "dcp_securejoin.h"
#include "dcp_keyupdate.h"
#include "dcp_transport.h"
#include "dcp_messaging.h"
#include "dcp_account.h"
#include "dcp_extensions.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DCP_CORE_MAX_CONTACTS  32U
#define DCP_CORE_MAX_CHATS     16U
#define DCP_CORE_MAX_MSGS      64U
#define DCP_CORE_MAX_TOKENS    16U
#define DCP_CORE_MAX_BUS_MSGS  64U

typedef enum dcp_chat_type {
    DCP_CHAT_SINGLE = 100,
    DCP_CHAT_GROUP = 120,
    DCP_CHAT_OUT_BROADCAST = 160,
    DCP_CHAT_IN_BROADCAST = 165
} dcp_chat_type_t;

typedef struct dcp_contact {
    uint32_t      id;
    char          addr[256];
    char          name[128];
    dcp_keypair_t pubkey;
    int64_t       last_seen;
    bool          blocked;
    bool          verified;
    uint32_t      color;
} dcp_contact_t;

typedef struct dcp_chat {
    uint32_t          id;
    dcp_chat_type_t   type;
    char              grpid[64];
    char              name[256];
    char              broadcast_secret[64];
    char              owner_fpr[65];
    uint32_t          ephemeral_timer;
    int64_t           ephemeral_ts;
    bool              archived;
    bool              muted_forever;
    dcp_group_state_t group;
    uint32_t          color;
} dcp_chat_t;

typedef struct dcp_msg {
    uint32_t id;
    uint32_t chat_id;
    char     rfc724_mid[256];
    char     from_addr[256];
    bool     is_incoming;
    bool     is_encrypted;
    bool     is_info;
    bool     is_edited;
    bool     is_deleted;
    bool     is_pinned;
    bool     seen;
    bool     wants_mdn;
    uint32_t mdn_count;
    int64_t  timestamp_sent;
    int64_t  ephemeral_ts;
    char     text[1024];
    char     reaction_by_peer[32];
} dcp_msg_t;

typedef struct dcp_core {
    char             addr[256];
    char             display_name[128];
    char             self_status[256];
    dcp_keypair_t    self_key;
    dcp_rng_t        rng;
    int64_t          now;
    bool             bcc_self;
    bool             sync_msgs;
    bool             mdns_enabled;
    dcp_contact_t    contacts[DCP_CORE_MAX_CONTACTS];
    size_t           contact_count;
    dcp_chat_t       chats[DCP_CORE_MAX_CHATS];
    size_t           chat_count;
    dcp_msg_t        msgs[DCP_CORE_MAX_MSGS];
    size_t           msg_count;
    dcp_sj_token_t   tokens[DCP_CORE_MAX_TOKENS];
    size_t           token_count;
    dcp_sj_bobstate_t bobstate;
    uint32_t         next_contact_id;
    uint32_t         next_chat_id;
    uint32_t         next_msg_id;
    char             tombstones[16][256];
    size_t           tombstone_count;
    dcp_ratelimit_t  smtp_rl;
} dcp_core_t;

/* In-memory relay bus connecting multiple dcp_core_t instances */
typedef struct dcp_bus_envelope {
    char      to_addr[256];
    char      from_addr[256];
    dcp_buf_t raw_rfc5322;
} dcp_bus_envelope_t;

typedef struct dcp_bus {
    dcp_bus_envelope_t queue[DCP_CORE_MAX_BUS_MSGS];
    size_t             count;
} dcp_bus_t;

void dcp_bus_init(dcp_bus_t *bus);
void dcp_bus_free(dcp_bus_t *bus);
dcp_status_t dcp_bus_enqueue(dcp_bus_t *bus, const char *from_addr, const char *to_addr, const dcp_buf_t *raw);
size_t       dcp_bus_deliver_to(dcp_bus_t *bus, dcp_core_t *core);

void dcp_core_init(dcp_core_t *c, const char *addr, const char *display_name, uint64_t seed, int64_t now);
void dcp_core_free(dcp_core_t *c);

dcp_contact_t *dcp_core_find_contact(dcp_core_t *c, const char *addr);
dcp_contact_t *dcp_core_upsert_contact(dcp_core_t *c, const char *addr, const char *name, const dcp_keypair_t *pub);
dcp_chat_t    *dcp_core_find_chat_by_grpid(dcp_core_t *c, const char *grpid);
dcp_msg_t     *dcp_core_find_msg_by_mid(dcp_core_t *c, const char *mid);

dcp_status_t dcp_core_create_securejoin_qr(dcp_core_t *c, uint32_t chat_id, dcp_buf_t *out_qr);
dcp_status_t dcp_core_join_qr(dcp_core_t *c, const char *qr, dcp_bus_t *bus);
dcp_status_t dcp_core_send_text(dcp_core_t *c, uint32_t chat_id, const char *text, dcp_bus_t *bus, char out_mid[256]);
dcp_status_t dcp_core_send_edit(dcp_core_t *c, const char *target_mid, const char *new_text, dcp_bus_t *bus);
dcp_status_t dcp_core_send_delete(dcp_core_t *c, const char *target_mid, dcp_bus_t *bus);
dcp_status_t dcp_core_send_reaction(dcp_core_t *c, const char *target_mid, const char *emoji, dcp_bus_t *bus);
dcp_status_t dcp_core_send_pin(dcp_core_t *c, const char *target_mid, bool pinned, dcp_bus_t *bus);
dcp_status_t dcp_core_mark_seen(dcp_core_t *c, const char *target_mid, dcp_bus_t *bus);
dcp_status_t dcp_core_send_sync_config(dcp_core_t *c, const char *key, const char *val, dcp_bus_t *bus);
dcp_status_t dcp_core_receive_imf(dcp_core_t *c, const char *raw_rfc5322, dcp_bus_t *reply_bus);

uint32_t dcp_core_create_chat_single(dcp_core_t *c, const char *peer_addr);
uint32_t dcp_core_create_chat_group(dcp_core_t *c, const char *name);
uint32_t dcp_core_create_broadcast(dcp_core_t *c, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* DCP_CORE_H */
