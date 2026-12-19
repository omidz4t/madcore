/**
 * @file dcp_jsonrpc.h
 * @brief Full multi-account, persistent, multi-threaded Delta Chat JSON-RPC 2.0
 *        server for the experimental C core (compatible with DeltaGram and
 *        real OpenPGP RFC 4880/6637/9580 + TLS IMAPS/SMTPS).
 */
#ifndef DCP_JSONRPC_H
#define DCP_JSONRPC_H

#include "dcp_types.h"
#include "dcp_openpgp.h"

#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DCP_RPC_VERSION_STR     "v2.70.0-c-experimental"
#define DCP_RPC_MAX_ACCOUNTS    16
#define DCP_RPC_MAX_CONTACTS    128
#define DCP_RPC_MAX_CHATS       128
#define DCP_RPC_MAX_MSGS        512
#define DCP_RPC_MAX_CONFIGS     128
#define DCP_RPC_MAX_REACTIONS   16
#define DCP_RPC_MAX_SJ_TOKENS   16
#define DCP_RPC_MAX_SJ_PENDING  16
#define DCP_RPC_MAX_WEBXDC_UPD  128
#define DCP_RPC_MAX_EVENTS      512
#define DCP_RPC_MAX_MEMBERS     64

typedef enum dcp_rpc_chat_type {
    DCP_RPC_CHAT_SINGLE = 0,
    DCP_RPC_CHAT_GROUP,
    DCP_RPC_CHAT_MAILINGLIST,
    DCP_RPC_CHAT_OUT_BROADCAST,
    DCP_RPC_CHAT_IN_BROADCAST
} dcp_rpc_chat_type_t;

typedef enum dcp_rpc_chat_vis {
    DCP_RPC_VIS_NORMAL = 0,
    DCP_RPC_VIS_ARCHIVED,
    DCP_RPC_VIS_PINNED
} dcp_rpc_chat_vis_t;

typedef struct dcp_rpc_kv {
    char key[96];
    char val[512];
} dcp_rpc_kv_t;

typedef struct dcp_rpc_contact {
    uint32_t         id;
    char             addr[256];
    char             name[128];
    char             auth_name[128];
    char             status[256];
    char             profile_image[512];
    char             color[16];
    bool             blocked;
    bool             is_key_contact;
    bool             verified;
    bool             deleted;
    bool             has_pubkey;
    dcp_pgp_pubkey_t pubkey;
    dcp_buf_t        pubkey_b64;
    int64_t          last_seen;
} dcp_rpc_contact_t;

typedef struct dcp_rpc_chat {
    uint32_t            id;
    dcp_rpc_chat_type_t type;
    dcp_rpc_chat_vis_t  visibility;
    char                name[256];
    char                description[512];
    char                grpid[128];
    char                profile_image[512];
    char                color[16];
    bool                is_encrypted;
    bool                is_self_talk;
    bool                is_device_talk;
    bool                is_contact_request;
    bool                is_unpromoted;
    bool                blocked;
    bool                deleted;
    bool                self_in_group;
    int64_t             mute_until; /* 0=not muted, -1=forever, >0=unix ts */
    uint32_t            ephemeral_timer;
    uint32_t            members[DCP_RPC_MAX_MEMBERS];
    size_t              member_count;
    uint32_t            past_members[DCP_RPC_MAX_MEMBERS];
    size_t              past_member_count;
    int64_t             last_updated;
    /* Draft */
    bool                has_draft;
    char                draft_text[2048];
    char                draft_file[512];
    uint32_t            draft_quote_id;
} dcp_rpc_chat_t;

typedef struct dcp_rpc_reaction {
    uint32_t contact_id;
    char     emoji[64];
} dcp_rpc_reaction_t;

typedef struct dcp_rpc_webxdc_upd {
    uint32_t serial;
    char     json[2048]; /* full serialized update object */
} dcp_rpc_webxdc_upd_t;

typedef struct dcp_rpc_msg {
    uint32_t           id;
    uint32_t           chat_id;
    uint32_t           from_id;
    char               rfc724_mid[160];
    char               view_type[32]; /* "Text", "Image", "File", "Webxdc", "Vcard", ... */
    char               system_msg_type[48];
    uint32_t           state;         /* 10=InFresh, 13=InNoticed, 16=InSeen, 24=OutPending, 28=OutDelivered, 29=OutMdnRcvd */
    char              *text;
    char              *html;
    char               subject[256];
    char               file[512];
    char               file_mime[128];
    char               file_name[256];
    uint64_t           file_bytes;
    char               override_sender_name[128];
    char               error[256];
    uint32_t           quote_msg_id;
    char               quote_text[512];
    bool               is_edited;
    bool               is_info;
    bool               is_forwarded;
    bool               show_padlock;
    bool               is_pinned;
    bool               deleted;
    bool               has_location;
    double             lat;
    double             lon;
    int64_t            timestamp;
    int64_t            received_timestamp;
    uint32_t           read_receipt_count;
    /* vCard cache (if view_type == "Vcard") */
    bool               has_vcard;
    char               vcard_addr[256];
    char               vcard_name[128];
    char               vcard_color[16];
    char              *vcard_key_b64;
    char              *vcard_photo_b64;
    int64_t            vcard_ts;
    /* Reactions */
    dcp_rpc_reaction_t reactions[DCP_RPC_MAX_REACTIONS];
    size_t             reaction_count;
    /* WebXDC updates */
    char               webxdc_summary[256];
    char               webxdc_document[256];
    char               webxdc_href[256];
    dcp_rpc_webxdc_upd_t *webxdc_updates;
    size_t             webxdc_update_count;
    size_t             webxdc_update_cap;
    /* Outgoing pending send queue flag */
    bool               needs_smtp_send;
} dcp_rpc_msg_t;

/* Active inviter-side SecureJoin token generated by get_chat_securejoin_qr_code */
typedef struct dcp_rpc_sj_token {
    bool     active;
    uint32_t chat_id; /* 0 for 1:1 contact invite */
    char     inv[64];
    char     auth[64];
    char     grpid[128];
} dcp_rpc_sj_token_t;

/* Active joiner-side SecureJoin v3 handshake */
typedef struct dcp_rpc_sj_pending {
    bool     active;
    uint32_t chat_id;
    uint32_t contact_id;
    char     peer_addr[256];
    char     expected_fpr[65];
    char     inv[64];
    char     auth[64];
    char     secret[256];
    char     grpid[128];
    int      stage; /* 1=sent vc-request-pubkey, 2=sent vc-request-with-auth, 3=confirmed */
} dcp_rpc_sj_pending_t;

typedef struct dcp_rpc_transport {
    char     addr[256];
    char     password[128];
    char     imap_server[128];
    uint16_t imap_port;
    char     imap_user[256];
    char     smtp_server[128];
    uint16_t smtp_port;
    char     smtp_user[256];
    char     smtp_password[128];
    bool     is_chatmail;
} dcp_rpc_transport_t;

typedef struct dcp_rpc_account {
    uint32_t             id;
    bool                 active;
    bool                 configured;
    bool                 io_running;
    bool                 has_key;
    dcp_pgp_keypair_t    self_key;
    dcp_rpc_transport_t  transports[4];
    size_t               transport_count;
    uint32_t             last_uid;
    dcp_rpc_kv_t         configs[DCP_RPC_MAX_CONFIGS];
    size_t               config_count;
    dcp_rpc_contact_t    contacts[DCP_RPC_MAX_CONTACTS];
    size_t               contact_count;
    uint32_t             next_contact_id;
    dcp_rpc_chat_t       chats[DCP_RPC_MAX_CHATS];
    size_t               chat_count;
    uint32_t             next_chat_id;
    dcp_rpc_msg_t        msgs[DCP_RPC_MAX_MSGS];
    size_t               msg_count;
    uint32_t             next_msg_id;
    dcp_rpc_sj_token_t   sj_tokens[DCP_RPC_MAX_SJ_TOKENS];
    size_t               sj_token_count;
    dcp_rpc_sj_pending_t sj_pending[DCP_RPC_MAX_SJ_PENDING];
    size_t               sj_pending_count;
} dcp_rpc_account_t;

typedef struct dcp_rpc_event {
    uint32_t context_id;
    char     json_payload[1024]; /* serialized EventType object */
} dcp_rpc_event_t;

typedef struct dcp_rpc_server {
    char               accounts_dir[512];
    dcp_rpc_account_t *accounts[DCP_RPC_MAX_ACCOUNTS];
    size_t             account_count;
    uint32_t           next_account_id;
    uint32_t           selected_account_id;
    dcp_rng_t          rng;

    /* Thread safety */
    pthread_mutex_t    state_mu;
    pthread_mutex_t    stdout_mu;

    /* Event queue */
    pthread_mutex_t    ev_mu;
    pthread_cond_t     ev_cv;
    dcp_rpc_event_t    ev_ring[DCP_RPC_MAX_EVENTS];
    size_t             ev_head;
    size_t             ev_tail;
    size_t             ev_count;

    /* Background IO thread */
    bool               shutting_down;
    bool               io_thread_started;
    pthread_t          io_thread;
} dcp_rpc_server_t;

/* Lifecycle */
void         dcp_rpc_server_init(dcp_rpc_server_t *srv, const char *accounts_dir);
void         dcp_rpc_server_free(dcp_rpc_server_t *srv);
int          dcp_rpc_server_run_stdio(dcp_rpc_server_t *srv);
dcp_status_t dcp_rpc_handle_line(dcp_rpc_server_t *srv, const char *json_line, dcp_buf_t *out_response);

/* Internal store helpers (src/dcp_rpc_store.c) */
void               dcp_rpc_emit_event(dcp_rpc_server_t *srv, uint32_t ctx_id, const char *event_json);
dcp_rpc_account_t *dcp_rpc_find_account(dcp_rpc_server_t *srv, uint32_t id);
dcp_rpc_account_t *dcp_rpc_create_account(dcp_rpc_server_t *srv, uint32_t forced_id);
void               dcp_rpc_account_free(dcp_rpc_account_t *acc);
const char        *dcp_rpc_get_cfg(const dcp_rpc_account_t *acc, const char *key);
void               dcp_rpc_set_cfg(dcp_rpc_account_t *acc, const char *key, const char *val);
void               dcp_rpc_ensure_account_dirs(const dcp_rpc_server_t *srv, uint32_t acc_id, char *out_blob_dir, size_t cap);
void               dcp_rpc_save_index(const dcp_rpc_server_t *srv);
void               dcp_rpc_save_account(const dcp_rpc_server_t *srv, const dcp_rpc_account_t *acc);
void               dcp_rpc_load_all(dcp_rpc_server_t *srv);

dcp_rpc_contact_t *dcp_rpc_find_contact(dcp_rpc_account_t *acc, uint32_t id);
dcp_rpc_contact_t *dcp_rpc_find_contact_by_addr(dcp_rpc_account_t *acc, const char *addr);
dcp_rpc_contact_t *dcp_rpc_upsert_contact(dcp_rpc_account_t *acc, const char *addr, const char *name, bool key_contact);
dcp_rpc_chat_t    *dcp_rpc_find_chat(dcp_rpc_account_t *acc, uint32_t id);
dcp_rpc_chat_t    *dcp_rpc_find_dm_chat(dcp_rpc_account_t *acc, uint32_t contact_id);
dcp_rpc_chat_t    *dcp_rpc_find_chat_by_grpid(dcp_rpc_account_t *acc, const char *grpid);
dcp_rpc_chat_t    *dcp_rpc_create_chat(dcp_rpc_account_t *acc, dcp_rpc_chat_type_t type, const char *name);
void               dcp_rpc_ensure_device_chat(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc);
dcp_rpc_msg_t     *dcp_rpc_find_msg(dcp_rpc_account_t *acc, uint32_t id);
dcp_rpc_msg_t     *dcp_rpc_find_msg_by_mid(dcp_rpc_account_t *acc, const char *mid);
dcp_rpc_msg_t     *dcp_rpc_append_msg(dcp_rpc_account_t *acc, uint32_t chat_id, uint32_t from_id, const char *text);
bool               dcp_rpc_copy_file_to_blobs(const dcp_rpc_server_t *srv, uint32_t acc_id, const char *src_path,
                                              const char *opt_name, char *out_dest, size_t out_cap, uint64_t *out_bytes);
void               dcp_rpc_detect_viewtype(const char *path, char *out_vt, size_t vt_cap, char *out_mime, size_t mime_cap);
bool               dcp_rpc_parse_vcard_str(const char *vcard, char *addr, size_t acap, char *name, size_t ncap,
                                           char **out_key_b64, char **out_photo_b64, int64_t *out_ts);
bool               dcp_rpc_read_zip_entry(const char *zip_path, const char *entry_name, dcp_buf_t *out_data);
void               dcp_rpc_parse_webxdc_manifest(const char *zip_path, char *name, size_t ncap, char *icon, size_t icap,
                                                 char *source_url, size_t scap);

/* JSON serializers (src/dcp_rpc_store.c) */
void dcp_rpc_ser_account(const dcp_rpc_account_t *acc, dcp_buf_t *out);
void dcp_rpc_ser_contact(const dcp_rpc_account_t *acc, uint32_t contact_id, dcp_buf_t *out);
void dcp_rpc_ser_full_chat(const dcp_rpc_account_t *acc, const dcp_rpc_chat_t *ch, dcp_buf_t *out);
void dcp_rpc_ser_basic_chat(const dcp_rpc_account_t *acc, const dcp_rpc_chat_t *ch, dcp_buf_t *out);
void dcp_rpc_ser_chatlist_item(const dcp_rpc_account_t *acc, uint32_t chat_id, dcp_buf_t *out);
void dcp_rpc_ser_reactions(const dcp_rpc_msg_t *m, dcp_buf_t *out);
void dcp_rpc_ser_message(const dcp_rpc_account_t *acc, const dcp_rpc_msg_t *m, dcp_buf_t *out);
void dcp_rpc_ser_transport(const dcp_rpc_transport_t *t, dcp_buf_t *out);

/* Real mail & SecureJoin IO (src/dcp_rpc_io.c) */
void         dcp_rpc_io_start_thread(dcp_rpc_server_t *srv);
void         dcp_rpc_io_stop_thread(dcp_rpc_server_t *srv);
dcp_status_t dcp_rpc_io_onboard_qr(dcp_rpc_server_t *srv, uint32_t acc_id, const char *qr, char *err, size_t err_cap);
dcp_status_t dcp_rpc_io_start_securejoin(dcp_rpc_server_t *srv, uint32_t acc_id, const char *qr,
                                         uint32_t *out_chat_id, char *err, size_t err_cap);
dcp_status_t dcp_rpc_io_send_chat_msg(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id,
                                      const char *extra_hdrs, char *err, size_t err_cap);
dcp_status_t dcp_rpc_io_send_edit(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id, char *err, size_t err_cap);
dcp_status_t dcp_rpc_io_send_reaction(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t msg_id,
                                      const char *reaction, char *err, size_t err_cap);
dcp_status_t dcp_rpc_io_send_delete(dcp_rpc_server_t *srv, uint32_t acc_id, uint32_t chat_id,
                                    const char *target_mid, char *err, size_t err_cap);
void         dcp_rpc_io_poll_account_once(dcp_rpc_server_t *srv, uint32_t acc_id);

#ifdef __cplusplus
}
#endif

#endif /* DCP_JSONRPC_H */
