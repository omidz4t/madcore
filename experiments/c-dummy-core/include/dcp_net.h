/**
 * @file dcp_net.h
 * @brief Real POSIX TCP + OpenSSL TLS 1.2/1.3 SMTPS, IMAPS, and HTTPS client
 *        for the experimental C core (DCP-0010, DCP-0011, DCP-0012).
 */
#ifndef DCP_NET_H
#define DCP_NET_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcp_imap_msg {
    uint32_t  uid;
    dcp_buf_t raw_rfc5322;
} dcp_imap_msg_t;

void dcp_imap_msg_free(dcp_imap_msg_t *m);

/** Verify/onboard JIT account credentials via IMAPS LOGIN on host:port. */
dcp_status_t dcp_net_imap_check_login(
    const char *host,
    uint16_t    port,
    const char *user,
    const char *password);

/** Send a raw RFC 5322 message via SMTPS (implicit TLS, port 465) or STARTTLS (587). */
dcp_status_t dcp_net_smtp_send(
    const char *host,
    uint16_t    port,
    const char *user,
    const char *password,
    const char *mail_from,
    const char *rcpt_to,
    const char *raw_rfc5322,
    size_t      raw_len,
    char       *out_err,
    size_t      out_err_cap);

/** Fetch messages with UID > min_uid from INBOX via IMAPS (implicit TLS, port 993) or STARTTLS (143). */
dcp_status_t dcp_net_imap_fetch_since(
    const char      *host,
    uint16_t         port,
    const char      *user,
    const char      *password,
    uint32_t         min_uid,
    dcp_imap_msg_t  *out_msgs,
    size_t           max_msgs,
    size_t          *out_count,
    char            *out_err,
    size_t           out_err_cap);

/** Perform an HTTP/HTTPS GET or POST request (handles Content-Length & chunked). */
dcp_status_t dcp_net_http_request(
    const char *method,
    const char *url,
    const char *content_type,
    const char *req_body,
    size_t      req_body_len,
    int        *out_status,
    char       *out_mime,
    size_t      out_mime_cap,
    dcp_buf_t  *out_body,
    char       *out_err,
    size_t      out_err_cap);

#ifdef __cplusplus
}
#endif

#endif /* DCP_NET_H */
