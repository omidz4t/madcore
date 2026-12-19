/**
 * @file dcp_transport.h
 * @brief DCP-0010 IMAP/SMTP state & command codecs, DCP-0011 Autoconfig /
 *        Autodiscover / DCACCOUNT, and DCP-0012 Proxy/TLS/SPKI policy.
 *
 * Pure ISO C11: no OS sockets or external TLS libraries.
 */
#ifndef DCP_TRANSPORT_H
#define DCP_TRANSPORT_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* DCP-0010: IMAP4rev1                                                        */
/* -------------------------------------------------------------------------- */

typedef struct dcp_imap_caps {
    bool compress_deflate;
    bool id;
    bool idle;
    bool metadata;
    bool quota;
} dcp_imap_caps_t;

void dcp_imap_parse_caps(const char *cap_line, dcp_imap_caps_t *out);
dcp_status_t dcp_imap_build_id_cmd(const char *tag, dcp_buf_t *out);
dcp_status_t dcp_imap_build_prefetch_cmd(const char *tag, uint32_t uid_start, uint32_t uid_end, dcp_buf_t *out);
dcp_status_t dcp_imap_build_uid_sets(const uint32_t *uids, size_t count, size_t max_chars, char out_sets[][1024], size_t max_sets, size_t *out_count);
int dcp_imap_quota_level(uint64_t usage, uint64_t limit); /* 0=ok, 1=warn(>=80%), 2=error(>=95%) */
uint32_t dcp_imap_backoff_ms(uint32_t attempt, dcp_rng_t *rng);

/* -------------------------------------------------------------------------- */
/* DCP-0010: SMTP & Multi-Relay                                               */
/* -------------------------------------------------------------------------- */

typedef enum dcp_smtp_err_kind {
    DCP_SMTP_OK = 0,
    DCP_SMTP_RETRY = 1,
    DCP_SMTP_PERMANENT = 2
} dcp_smtp_err_kind_t;

bool                dcp_smtp_parse_greeting_done(const char *line);
dcp_smtp_err_kind_t dcp_smtp_classify_reply(int code, const char *text);
uint32_t            dcp_smtp_max_rcpt_to(uint32_t metadata_val, const char *domain);
uint32_t            dcp_smtp_retry_delay_sec(uint32_t prev_sleep_sec, dcp_rng_t *rng);
bool                dcp_smtp_should_give_up(uint32_t retries);

typedef struct dcp_relay_rank {
    uint32_t transport_id;
    char     addr[256];
    int64_t  last_success_id;
    int64_t  last_failure_id;
} dcp_relay_rank_t;

void dcp_smtp_sort_relays(dcp_relay_rank_t *relays, size_t count);
void dcp_smtp_order_bcc_self(const char *const *all_relays, size_t count, const char *active_from, char out_ordered[][256], size_t *out_count);

/* -------------------------------------------------------------------------- */
/* DCP-0011: Autoconfig / Autodiscover / DCACCOUNT                            */
/* -------------------------------------------------------------------------- */

typedef enum dcp_socket_sec {
    DCP_SOCKET_AUTO = 0,
    DCP_SOCKET_SSL = 1,
    DCP_SOCKET_STARTTLS = 2,
    DCP_SOCKET_PLAIN = 3
} dcp_socket_sec_t;

typedef struct dcp_server_cand {
    bool             is_smtp;
    char             host[128];
    uint16_t         port;
    dcp_socket_sec_t security;
    char             user[256];
} dcp_server_cand_t;

typedef struct dcp_autoconfig_result {
    dcp_server_cand_t servers[16];
    size_t            server_count;
    char              redirect_url[512];
    uint32_t          max_smtp_rcpt_to;
    bool              disable_strict_tls;
    bool              worse_media_quality;
} dcp_autoconfig_result_t;

bool         dcp_autoconfig_legacy_override(const char *addr, dcp_autoconfig_result_t *out);
dcp_status_t dcp_autoconfig_build_urls(const char *addr, char out_urls[5][512]);
dcp_status_t dcp_autoconfig_parse_mozilla_xml(const char *xml, const char *addr, dcp_autoconfig_result_t *out);
dcp_status_t dcp_autoconfig_parse_outlook_xml(const char *xml, dcp_autoconfig_result_t *out);
void         dcp_dcaccount_gen_creds(dcp_rng_t *rng, bool is_autorelay, char out_user[10], char out_pass[24]);

/* -------------------------------------------------------------------------- */
/* DCP-0012: Proxy, TLS, SPKI Pinning & Staggered Racing Policy               */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_proxy_socks5_connect_req(const char *host, uint16_t port, dcp_buf_t *out_frame);
dcp_status_t dcp_proxy_http_connect_req(const char *host, uint16_t port, const char *user, const char *pass, dcp_buf_t *out_http);
int          dcp_proxy_parse_http_connect_resp(const char *resp); /* 0=ok(2xx), 407=auth, -1=err */

typedef struct dcp_tls_policy {
    bool        enable_sni;
    const char *alpn;
    bool        skip_trust_anchor;
    bool        verify_hostname;
} dcp_tls_policy_t;

void dcp_tls_compute_policy(const char *proto, const char *host, uint16_t port, bool is_starttls, bool strict_tls, bool spki_matched, dcp_tls_policy_t *out);
dcp_status_t dcp_tls_compute_spki_pin(const uint8_t *spki_der, size_t len, dcp_buf_t *out_b64);
bool dcp_tls_spki_is_fresh(int64_t stored_ts, int64_t now);
bool dcp_tls_spki_should_update(int64_t stored_ts, int64_t now);
size_t dcp_net_race_delays_ms(uint32_t out_delays[5]);

#ifdef __cplusplus
}
#endif

#endif /* DCP_TRANSPORT_H */
