/**
 * @file dcp_net.c
 * @brief Real POSIX TCP + OpenSSL TLS 1.2/1.3 SMTPS and IMAPS client.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_net.h"
#include "dcp_crypto.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

typedef struct tls_conn {
    int      fd;
    SSL_CTX *ctx;
    SSL     *ssl;
    dcp_buf_t rx;
    size_t   rx_pos;
} tls_conn_t;

static void tls_close(tls_conn_t *c) {
    if (c->ssl) { SSL_shutdown(c->ssl); SSL_free(c->ssl); c->ssl = NULL; }
    if (c->ctx) { SSL_CTX_free(c->ctx); c->ctx = NULL; }
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
    dcp_buf_free(&c->rx);
}

static dcp_status_t tls_connect(tls_conn_t *c, const char *host, uint16_t port, char *err, size_t err_cap) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    dcp_buf_init(&c->rx);

    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%u", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    int gai = getaddrinfo(host, port_s, &hints, &res);
    if (gai != 0) {
        if (err) snprintf(err, err_cap, "DNS failed for %s: %s", host, gai_strerror(gai));
        return DCP_ERR_NOT_FOUND;
    }
    int fd = -1;
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { 30, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        if (err) snprintf(err, err_cap, "TCP connect failed to %s:%u", host, port);
        return DCP_ERR_DENIED;
    }
    c->fd = fd;
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (!c->ctx) {
        tls_close(c);
        return DCP_ERR_CRYPTO;
    }
    SSL_CTX_set_default_verify_paths(c->ctx);
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);
    c->ssl = SSL_new(c->ctx);
    if (!c->ssl) {
        tls_close(c);
        return DCP_ERR_CRYPTO;
    }
    SSL_set_tlsext_host_name(c->ssl, host);
    X509_VERIFY_PARAM *vpm = SSL_get0_param(c->ssl);
    if (vpm) {
        X509_VERIFY_PARAM_set1_host(vpm, host, 0);
    }
    SSL_set_fd(c->ssl, fd);
    if (SSL_connect(c->ssl) != 1) {
        if (err) {
            unsigned long e = ERR_get_error();
            ERR_error_string_n(e, err, err_cap);
        }
        tls_close(c);
        return DCP_ERR_CRYPTO;
    }
    return DCP_OK;
}

static bool tls_write_all(tls_conn_t *c, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        int n = SSL_write(c->ssl, p + sent, (int)(len - sent));
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static bool tls_fill(tls_conn_t *c) {
    if (c->rx_pos > 0) {
        size_t rem = c->rx.len - c->rx_pos;
        if (rem > 0) memmove(c->rx.data, c->rx.data + c->rx_pos, rem);
        c->rx.len = rem;
        c->rx_pos = 0;
    }
    uint8_t tmp[4096];
    int n = SSL_read(c->ssl, tmp, sizeof(tmp));
    if (n <= 0) return false;
    return dcp_buf_append(&c->rx, tmp, (size_t)n) == DCP_OK;
}

static bool tls_read_line(tls_conn_t *c, dcp_buf_t *out) {
    dcp_buf_clear(out);
    for (;;) {
        for (size_t i = c->rx_pos; i < c->rx.len; i++) {
            if (c->rx.data[i] == '\n') {
                size_t llen = (i + 1U) - c->rx_pos;
                dcp_buf_append(out, c->rx.data + c->rx_pos, llen);
                c->rx_pos = i + 1U;
                return true;
            }
        }
        if (!tls_fill(c)) return false;
    }
}

static bool tls_read_exact(tls_conn_t *c, size_t nbytes, dcp_buf_t *out) {
    dcp_buf_clear(out);
    while (out->len < nbytes) {
        size_t avail = c->rx.len - c->rx_pos;
        if (avail == 0) {
            if (!tls_fill(c)) return false;
            continue;
        }
        size_t take = nbytes - out->len;
        if (take > avail) take = avail;
        dcp_buf_append(out, c->rx.data + c->rx_pos, take);
        c->rx_pos += take;
    }
    return true;
}

/* -------------------------------------------------------------------------- */
/* SMTPS (RFC 5321, implicit TLS)                                             */
/* -------------------------------------------------------------------------- */

static bool smtp_read_reply(tls_conn_t *c, int *out_code, dcp_buf_t *out_last) {
    dcp_buf_t line;
    dcp_buf_init(&line);
    bool ok = false;
    while (tls_read_line(c, &line)) {
        const char *s = dcp_buf_cstr(&line);
        if (line.len >= 4U) {
            *out_code = atoi(s);
            dcp_buf_clear(out_last);
            dcp_buf_append(out_last, line.data, line.len);
            if (s[3] == ' ') { ok = true; break; }
        }
    }
    dcp_buf_free(&line);
    return ok;
}

dcp_status_t dcp_net_smtp_send(const char *host, uint16_t port, const char *user, const char *password,
                               const char *mail_from, const char *rcpt_to,
                               const char *raw_rfc5322, size_t raw_len, char *out_err, size_t out_err_cap) {
    tls_conn_t c;
    dcp_status_t st = tls_connect(&c, host, port, out_err, out_err_cap);
    if (st != DCP_OK) return st;

    dcp_buf_t last, cmd, b64, auth_raw, stuffed;
    dcp_buf_init(&last);
    dcp_buf_init(&cmd);
    dcp_buf_init(&b64);
    dcp_buf_init(&auth_raw);
    dcp_buf_init(&stuffed);

    int code = 0;
    st = DCP_ERR_DENIED;
    if (!smtp_read_reply(&c, &code, &last) || code != 220) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_str(&cmd, "EHLO [127.0.0.1]\r\n");
    if (!tls_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    /* AUTH PLAIN base64(\0user\0pass) */
    dcp_buf_append_char(&auth_raw, '\0');
    dcp_buf_append_str(&auth_raw, user);
    dcp_buf_append_char(&auth_raw, '\0');
    dcp_buf_append_str(&auth_raw, password);
    dcp_b64_encode(auth_raw.data, auth_raw.len, false, true, &b64);
    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "AUTH PLAIN %s\r\n", dcp_buf_cstr(&b64));
    if (!tls_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 235) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "MAIL FROM:<%s>\r\n", mail_from);
    if (!tls_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "RCPT TO:<%s>\r\n", rcpt_to);
    if (!tls_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || (code != 250 && code != 251)) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_str(&cmd, "DATA\r\n");
    if (!tls_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 354) goto fail;

    /* RFC 5321 dot-stuffing */
    bool line_start = true;
    for (size_t i = 0; i < raw_len; i++) {
        if (line_start && raw_rfc5322[i] == '.') dcp_buf_append_char(&stuffed, '.');
        dcp_buf_append_char(&stuffed, raw_rfc5322[i]);
        line_start = (raw_rfc5322[i] == '\n');
    }
    if (raw_len < 2U || raw_rfc5322[raw_len - 1U] != '\n') dcp_buf_append_str(&stuffed, "\r\n");
    dcp_buf_append_str(&stuffed, ".\r\n");
    if (!tls_write_all(&c, stuffed.data, stuffed.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    tls_write_all(&c, "QUIT\r\n", 6U);
    st = DCP_OK;
    goto done;

fail:
    if (out_err) snprintf(out_err, out_err_cap, "SMTP error %d: %s", code, dcp_buf_cstr(&last));
done:
    dcp_buf_free(&last);
    dcp_buf_free(&cmd);
    dcp_buf_free(&b64);
    dcp_buf_free(&auth_raw);
    dcp_buf_free(&stuffed);
    tls_close(&c);
    return st;
}

/* -------------------------------------------------------------------------- */
/* IMAPS (RFC 3501, implicit TLS)                                             */
/* -------------------------------------------------------------------------- */

void dcp_imap_msg_free(dcp_imap_msg_t *m) {
    if (m) dcp_buf_free(&m->raw_rfc5322);
}

static bool imap_read_until_tag(tls_conn_t *c, const char *tag, dcp_buf_t *out_lines) {
    dcp_buf_t line;
    dcp_buf_init(&line);
    size_t tlen = strlen(tag);
    bool ok = false;
    while (tls_read_line(c, &line)) {
        const char *s = dcp_buf_cstr(&line);
        if (out_lines) dcp_buf_append(out_lines, line.data, line.len);
        if (strncmp(s, tag, tlen) == 0 && s[tlen] == ' ') {
            ok = (strncmp(s + tlen + 1U, "OK", 2U) == 0);
            break;
        }
    }
    dcp_buf_free(&line);
    return ok;
}

dcp_status_t dcp_net_imap_check_login(const char *host, uint16_t port, const char *user, const char *password) {
    tls_conn_t c;
    dcp_status_t st = tls_connect(&c, host, port, NULL, 0);
    if (st != DCP_OK) return st;

    dcp_buf_t line, cmd;
    dcp_buf_init(&line);
    dcp_buf_init(&cmd);
    st = DCP_ERR_DENIED;
    if (!tls_read_line(&c, &line)) goto done;

    dcp_buf_append_printf(&cmd, "A001 LOGIN \"%s\" \"%s\"\r\n", user, password);
    if (!tls_write_all(&c, cmd.data, cmd.len) || !imap_read_until_tag(&c, "A001", NULL)) goto done;
    tls_write_all(&c, "A002 LOGOUT\r\n", 13U);
    st = DCP_OK;
done:
    dcp_buf_free(&line);
    dcp_buf_free(&cmd);
    tls_close(&c);
    return st;
}

dcp_status_t dcp_net_imap_fetch_since(const char *host, uint16_t port, const char *user, const char *password,
                                      uint32_t min_uid, dcp_imap_msg_t *out_msgs, size_t max_msgs,
                                      size_t *out_count, char *out_err, size_t out_err_cap) {
    *out_count = 0;
    tls_conn_t c;
    dcp_status_t st = tls_connect(&c, host, port, out_err, out_err_cap);
    if (st != DCP_OK) return st;

    dcp_buf_t line, cmd, resp;
    dcp_buf_init(&line);
    dcp_buf_init(&cmd);
    dcp_buf_init(&resp);
    st = DCP_ERR_DENIED;

    if (!tls_read_line(&c, &line)) goto fail;
    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "A001 LOGIN \"%s\" \"%s\"\r\n", user, password);
    if (!tls_write_all(&c, cmd.data, cmd.len) || !imap_read_until_tag(&c, "A001", &resp)) goto fail;

    dcp_buf_clear(&resp);
    if (!tls_write_all(&c, "A002 SELECT INBOX\r\n", 19U) || !imap_read_until_tag(&c, "A002", &resp)) goto fail;

    dcp_buf_clear(&resp);
    if (!tls_write_all(&c, "A003 UID SEARCH ALL\r\n", 21U) || !imap_read_until_tag(&c, "A003", &resp)) goto fail;

    uint32_t uids[64];
    size_t nuid = 0;
    const char *srch = strstr(dcp_buf_cstr(&resp), "* SEARCH");
    if (srch) {
        const char *p = srch + 8;
        while (*p && *p != '\r' && *p != '\n' && nuid < 64U) {
            while (*p == ' ') p++;
            if (*p >= '0' && *p <= '9') {
                uint32_t u = (uint32_t)strtoul(p, (char **)&p, 10);
                if (u > min_uid) uids[nuid++] = u;
            } else break;
        }
    }

    for (size_t i = 0; i < nuid && *out_count < max_msgs; i++) {
        char tag[16];
        snprintf(tag, sizeof(tag), "F%03zu", i + 1U);
        dcp_buf_clear(&cmd);
        dcp_buf_append_printf(&cmd, "%s UID FETCH %u (BODY.PEEK[])\r\n", tag, uids[i]);
        if (!tls_write_all(&c, cmd.data, cmd.len)) break;

        while (tls_read_line(&c, &line)) {
            const char *s = dcp_buf_cstr(&line);
            const char *brace = strchr(s, '{');
            if (brace && s[0] == '*') {
                size_t lit_len = (size_t)strtoul(brace + 1, NULL, 10);
                dcp_imap_msg_t *m = &out_msgs[*out_count];
                m->uid = uids[i];
                dcp_buf_init(&m->raw_rfc5322);
                if (tls_read_exact(&c, lit_len, &m->raw_rfc5322)) {
                    (*out_count)++;
                } else {
                    dcp_buf_free(&m->raw_rfc5322);
                }
            } else if (strncmp(s, tag, strlen(tag)) == 0 && s[strlen(tag)] == ' ') {
                break;
            }
        }
    }

    tls_write_all(&c, "A999 LOGOUT\r\n", 13U);
    st = DCP_OK;
    goto done;

fail:
    if (out_err) snprintf(out_err, out_err_cap, "IMAP failed: %s", dcp_buf_cstr(&resp));
done:
    dcp_buf_free(&line);
    dcp_buf_free(&cmd);
    dcp_buf_free(&resp);
    tls_close(&c);
    return st;
}
