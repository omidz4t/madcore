/**
 * @file dcp_net.c
 * @brief Real POSIX TCP + OpenSSL TLS 1.2/1.3 SMTPS, IMAPS, and HTTPS client.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_net.h"
#include "dcp_crypto.h"

#include <ctype.h>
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
#include <openssl/x509v3.h>

typedef struct net_conn {
    int       fd;
    SSL_CTX  *ctx;
    SSL      *ssl;
    bool      use_tls;
    dcp_buf_t rx;
    size_t    rx_pos;
} net_conn_t;

static void conn_close(net_conn_t *c) {
    if (c->ssl) { SSL_shutdown(c->ssl); SSL_free(c->ssl); c->ssl = NULL; }
    if (c->ctx) { SSL_CTX_free(c->ctx); c->ctx = NULL; }
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
    c->use_tls = false;
    dcp_buf_free(&c->rx);
}

static dcp_status_t tcp_connect(net_conn_t *c, const char *host, uint16_t port, char *err, size_t err_cap) {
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
        struct timeval tv = { 20, 0 };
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
    return DCP_OK;
}

static dcp_status_t conn_upgrade_tls(net_conn_t *c, const char *host, char *err, size_t err_cap) {
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (!c->ctx) return DCP_ERR_CRYPTO;
    SSL_CTX_set_default_verify_paths(c->ctx);
    /* Portable CA bundle fallback for static musl/macOS binaries across distros */
    static const char *const CA_PATHS[] = {
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/ssl/cert.pem",
        "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/ca-bundle.pem",
        NULL
    };
    const char *env_ca = getenv("SSL_CERT_FILE");
    if (env_ca && env_ca[0]) {
        (void)SSL_CTX_load_verify_locations(c->ctx, env_ca, NULL);
    }
    for (size_t i = 0; CA_PATHS[i]; i++) {
        if (access(CA_PATHS[i], R_OK) == 0) {
            (void)SSL_CTX_load_verify_locations(c->ctx, CA_PATHS[i], NULL);
            break;
        }
    }
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);
    c->ssl = SSL_new(c->ctx);
    if (!c->ssl) return DCP_ERR_CRYPTO;
    SSL_set_tlsext_host_name(c->ssl, host);
    X509_VERIFY_PARAM *vpm = SSL_get0_param(c->ssl);
    if (vpm) {
        X509_VERIFY_PARAM_set1_host(vpm, host, 0);
    }
    SSL_set_fd(c->ssl, c->fd);
    if (SSL_connect(c->ssl) != 1) {
        if (err) {
            unsigned long e = ERR_get_error();
            ERR_error_string_n(e, err, err_cap);
        }
        return DCP_ERR_CRYPTO;
    }
    c->use_tls = true;
    c->rx.len = 0;
    c->rx_pos = 0;
    return DCP_OK;
}

static dcp_status_t tls_connect(net_conn_t *c, const char *host, uint16_t port, char *err, size_t err_cap) {
    dcp_status_t st = tcp_connect(c, host, port, err, err_cap);
    if (st != DCP_OK) return st;
    st = conn_upgrade_tls(c, host, err, err_cap);
    if (st != DCP_OK) conn_close(c);
    return st;
}

static bool conn_write_all(net_conn_t *c, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = c->use_tls
            ? (ssize_t)SSL_write(c->ssl, p + sent, (int)(len - sent))
            : send(c->fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static bool conn_fill(net_conn_t *c) {
    if (c->rx_pos > 0) {
        size_t rem = c->rx.len - c->rx_pos;
        if (rem > 0) memmove(c->rx.data, c->rx.data + c->rx_pos, rem);
        c->rx.len = rem;
        c->rx_pos = 0;
    }
    uint8_t tmp[4096];
    ssize_t n = c->use_tls
        ? (ssize_t)SSL_read(c->ssl, tmp, sizeof(tmp))
        : recv(c->fd, tmp, sizeof(tmp), 0);
    if (n <= 0) return false;
    return dcp_buf_append(&c->rx, tmp, (size_t)n) == DCP_OK;
}

static bool conn_read_line(net_conn_t *c, dcp_buf_t *out) {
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
        if (!conn_fill(c)) return false;
    }
}

static bool conn_read_exact(net_conn_t *c, size_t nbytes, dcp_buf_t *out) {
    dcp_buf_clear(out);
    while (out->len < nbytes) {
        size_t avail = c->rx.len - c->rx_pos;
        if (avail == 0) {
            if (!conn_fill(c)) return false;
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
/* SMTPS / SMTP STARTTLS (RFC 5321)                                           */
/* -------------------------------------------------------------------------- */

static bool smtp_read_reply(net_conn_t *c, int *out_code, dcp_buf_t *out_last) {
    dcp_buf_t line;
    dcp_buf_init(&line);
    bool ok = false;
    while (conn_read_line(c, &line)) {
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
    net_conn_t c;
    bool use_starttls = (port == 587U || port == 25U);
    dcp_status_t st = use_starttls
        ? tcp_connect(&c, host, port, out_err, out_err_cap)
        : tls_connect(&c, host, port, out_err, out_err_cap);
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
    if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    if (use_starttls) {
        if (!conn_write_all(&c, "STARTTLS\r\n", 10U) || !smtp_read_reply(&c, &code, &last) || code != 220) goto fail;
        if (conn_upgrade_tls(&c, host, out_err, out_err_cap) != DCP_OK) { st = DCP_ERR_CRYPTO; goto done; }
        if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;
    }

    /* AUTH PLAIN base64(\0user\0pass) */
    dcp_buf_append_char(&auth_raw, '\0');
    dcp_buf_append_str(&auth_raw, user);
    dcp_buf_append_char(&auth_raw, '\0');
    dcp_buf_append_str(&auth_raw, password);
    dcp_b64_encode(auth_raw.data, auth_raw.len, false, true, &b64);
    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "AUTH PLAIN %s\r\n", dcp_buf_cstr(&b64));
    if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 235) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "MAIL FROM:<%s>\r\n", mail_from);
    if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_printf(&cmd, "RCPT TO:<%s>\r\n", rcpt_to);
    if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || (code != 250 && code != 251)) goto fail;

    dcp_buf_clear(&cmd);
    dcp_buf_append_str(&cmd, "DATA\r\n");
    if (!conn_write_all(&c, cmd.data, cmd.len) || !smtp_read_reply(&c, &code, &last) || code != 354) goto fail;

    /* RFC 5321 dot-stuffing */
    bool line_start = true;
    for (size_t i = 0; i < raw_len; i++) {
        if (line_start && raw_rfc5322[i] == '.') dcp_buf_append_char(&stuffed, '.');
        dcp_buf_append_char(&stuffed, raw_rfc5322[i]);
        line_start = (raw_rfc5322[i] == '\n');
    }
    if (raw_len < 2U || raw_rfc5322[raw_len - 1U] != '\n') dcp_buf_append_str(&stuffed, "\r\n");
    dcp_buf_append_str(&stuffed, ".\r\n");
    if (!conn_write_all(&c, stuffed.data, stuffed.len) || !smtp_read_reply(&c, &code, &last) || code != 250) goto fail;

    conn_write_all(&c, "QUIT\r\n", 6U);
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
    conn_close(&c);
    return st;
}

/* -------------------------------------------------------------------------- */
/* IMAPS / IMAP STARTTLS (RFC 3501)                                           */
/* -------------------------------------------------------------------------- */

void dcp_imap_msg_free(dcp_imap_msg_t *m) {
    if (m) dcp_buf_free(&m->raw_rfc5322);
}

static bool imap_read_until_tag(net_conn_t *c, const char *tag, dcp_buf_t *out_lines) {
    dcp_buf_t line;
    dcp_buf_init(&line);
    size_t tlen = strlen(tag);
    bool ok = false;
    while (conn_read_line(c, &line)) {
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

static dcp_status_t imap_open_and_login(net_conn_t *c, const char *host, uint16_t port,
                                        const char *user, const char *password,
                                        char *out_err, size_t out_err_cap) {
    bool use_starttls = (port == 143U);
    dcp_status_t st = use_starttls
        ? tcp_connect(c, host, port, out_err, out_err_cap)
        : tls_connect(c, host, port, out_err, out_err_cap);
    if (st != DCP_OK) return st;

    dcp_buf_t line, cmd, resp;
    dcp_buf_init(&line);
    dcp_buf_init(&cmd);
    dcp_buf_init(&resp);
    st = DCP_ERR_DENIED;
    if (!conn_read_line(c, &line)) goto fail;

    if (use_starttls) {
        if (!conn_write_all(c, "A000 STARTTLS\r\n", 15U) || !imap_read_until_tag(c, "A000", &resp)) goto fail;
        if (conn_upgrade_tls(c, host, out_err, out_err_cap) != DCP_OK) { st = DCP_ERR_CRYPTO; goto fail_no_msg; }
    }

    dcp_buf_clear(&resp);
    dcp_buf_append_printf(&cmd, "A001 LOGIN \"%s\" \"%s\"\r\n", user, password);
    if (!conn_write_all(c, cmd.data, cmd.len) || !imap_read_until_tag(c, "A001", &resp)) goto fail;

    st = DCP_OK;
    goto cleanup;

fail:
    if (out_err) snprintf(out_err, out_err_cap, "IMAP login failed: %s", dcp_buf_cstr(&resp));
fail_no_msg:
    conn_close(c);
cleanup:
    dcp_buf_free(&line);
    dcp_buf_free(&cmd);
    dcp_buf_free(&resp);
    return st;
}

dcp_status_t dcp_net_imap_check_login(const char *host, uint16_t port, const char *user, const char *password) {
    net_conn_t c;
    dcp_status_t st = imap_open_and_login(&c, host, port, user, password, NULL, 0);
    if (st != DCP_OK) return st;
    conn_write_all(&c, "A002 LOGOUT\r\n", 13U);
    conn_close(&c);
    return DCP_OK;
}

dcp_status_t dcp_net_imap_fetch_since(const char *host, uint16_t port, const char *user, const char *password,
                                      uint32_t min_uid, dcp_imap_msg_t *out_msgs, size_t max_msgs,
                                      size_t *out_count, char *out_err, size_t out_err_cap) {
    *out_count = 0;
    net_conn_t c;
    dcp_status_t st = imap_open_and_login(&c, host, port, user, password, out_err, out_err_cap);
    if (st != DCP_OK) return st;

    dcp_buf_t line, cmd, resp;
    dcp_buf_init(&line);
    dcp_buf_init(&cmd);
    dcp_buf_init(&resp);
    st = DCP_ERR_DENIED;

    if (!conn_write_all(&c, "A002 SELECT INBOX\r\n", 19U) || !imap_read_until_tag(&c, "A002", &resp)) goto fail;

    dcp_buf_clear(&resp);
    if (!conn_write_all(&c, "A003 UID SEARCH ALL\r\n", 21U) || !imap_read_until_tag(&c, "A003", &resp)) goto fail;

    uint32_t uids[128];
    size_t nuid = 0;
    const char *srch = strstr(dcp_buf_cstr(&resp), "* SEARCH");
    if (srch) {
        const char *p = srch + 8;
        while (*p && *p != '\r' && *p != '\n' && nuid < 128U) {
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
        if (!conn_write_all(&c, cmd.data, cmd.len)) break;

        while (conn_read_line(&c, &line)) {
            const char *s = dcp_buf_cstr(&line);
            const char *brace = strchr(s, '{');
            if (brace && s[0] == '*') {
                size_t lit_len = (size_t)strtoul(brace + 1, NULL, 10);
                dcp_imap_msg_t *m = &out_msgs[*out_count];
                m->uid = uids[i];
                dcp_buf_init(&m->raw_rfc5322);
                if (conn_read_exact(&c, lit_len, &m->raw_rfc5322)) {
                    (*out_count)++;
                } else {
                    dcp_buf_free(&m->raw_rfc5322);
                }
            } else if (strncmp(s, tag, strlen(tag)) == 0 && s[strlen(tag)] == ' ') {
                break;
            }
        }
    }

    conn_write_all(&c, "A999 LOGOUT\r\n", 13U);
    st = DCP_OK;
    goto done;

fail:
    if (out_err) snprintf(out_err, out_err_cap, "IMAP failed: %s", dcp_buf_cstr(&resp));
done:
    dcp_buf_free(&line);
    dcp_buf_free(&cmd);
    dcp_buf_free(&resp);
    conn_close(&c);
    return st;
}

/* -------------------------------------------------------------------------- */
/* HTTP / HTTPS Client                                                        */
/* -------------------------------------------------------------------------- */

static bool parse_http_url(const char *url, bool *out_https, char *host, size_t hcap,
                           uint16_t *out_port, char *path, size_t pcap) {
    const char *p = url;
    if (dcp_strncasecmp(p, "https://", 8U) == 0) {
        *out_https = true;
        *out_port = 443U;
        p += 8;
    } else if (dcp_strncasecmp(p, "http://", 7U) == 0) {
        *out_https = false;
        *out_port = 80U;
        p += 7;
    } else {
        return false;
    }
    const char *sl = strchr(p, '/');
    const char *hp_end = sl ? sl : (p + strlen(p));
    const char *colon = NULL;
    for (const char *q = p; q < hp_end; q++) {
        if (*q == ':') colon = q;
    }
    size_t hlen = (size_t)((colon ? colon : hp_end) - p);
    if (hlen == 0U || hlen >= hcap) return false;
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    if (colon && colon + 1 < hp_end) {
        *out_port = (uint16_t)atoi(colon + 1);
    }
    dcp_copy_str(path, pcap, sl ? sl : "/");
    return true;
}

dcp_status_t dcp_net_http_request(const char *method, const char *url,
                                  const char *content_type,
                                  const char *req_body, size_t req_body_len,
                                  int *out_status, char *out_mime, size_t out_mime_cap,
                                  dcp_buf_t *out_body, char *out_err, size_t out_err_cap) {
    if (!method || !url || !out_body) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_body);
    if (out_status) *out_status = 0;
    if (out_mime && out_mime_cap > 0) out_mime[0] = '\0';

    char cur_url[1024];
    dcp_copy_str(cur_url, sizeof(cur_url), url);

    for (int hop = 0; hop < 4; hop++) {
        bool is_https = true;
        char host[256], path[768];
        uint16_t port = 443U;
        if (!parse_http_url(cur_url, &is_https, host, sizeof(host), &port, path, sizeof(path))) {
            if (out_err) snprintf(out_err, out_err_cap, "Invalid URL: %s", cur_url);
            return DCP_ERR_PARSE;
        }
        net_conn_t c;
        dcp_status_t st = is_https
            ? tls_connect(&c, host, port, out_err, out_err_cap)
            : tcp_connect(&c, host, port, out_err, out_err_cap);
        if (st != DCP_OK) return st;

        dcp_buf_t req, line;
        dcp_buf_init(&req);
        dcp_buf_init(&line);
        dcp_buf_append_printf(&req, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: madcore-c/0.1\r\nConnection: close\r\n",
                              method, path, host);
        if (content_type && content_type[0]) {
            dcp_buf_append_printf(&req, "Content-Type: %s\r\n", content_type);
        }
        if (req_body && req_body_len > 0U) {
            dcp_buf_append_printf(&req, "Content-Length: %zu\r\n", req_body_len);
        }
        dcp_buf_append_str(&req, "\r\n");
        if (req_body && req_body_len > 0U) {
            dcp_buf_append(&req, req_body, req_body_len);
        }
        if (!conn_write_all(&c, req.data, req.len)) {
            dcp_buf_free(&req);
            dcp_buf_free(&line);
            conn_close(&c);
            return DCP_ERR_DENIED;
        }
        dcp_buf_free(&req);

        int status = 0;
        if (!conn_read_line(&c, &line)) {
            dcp_buf_free(&line);
            conn_close(&c);
            return DCP_ERR_PARSE;
        }
        const char *sp = strchr(dcp_buf_cstr(&line), ' ');
        if (sp) status = atoi(sp + 1);
        if (out_status) *out_status = status;

        bool chunked = false;
        long content_len = -1;
        char location[1024] = { 0 };
        while (conn_read_line(&c, &line)) {
            const char *s = dcp_buf_cstr(&line);
            if (strcmp(s, "\r\n") == 0 || strcmp(s, "\n") == 0) break;
            if (dcp_strncasecmp(s, "Content-Length:", 15U) == 0) {
                content_len = strtol(s + 15, NULL, 10);
            } else if (dcp_strncasecmp(s, "Transfer-Encoding:", 18U) == 0 && dcp_strcasestr(s, "chunked")) {
                chunked = true;
            } else if (dcp_strncasecmp(s, "Content-Type:", 13U) == 0 && out_mime && out_mime_cap > 0) {
                const char *v = s + 13;
                while (*v == ' ' || *v == '\t') v++;
                dcp_copy_str(out_mime, out_mime_cap, v);
                char *cr = strpbrk(out_mime, "\r\n;");
                if (cr) *cr = '\0';
            } else if (dcp_strncasecmp(s, "Location:", 9U) == 0) {
                const char *v = s + 9;
                while (*v == ' ' || *v == '\t') v++;
                dcp_copy_str(location, sizeof(location), v);
                char *cr = strpbrk(location, "\r\n");
                if (cr) *cr = '\0';
            }
        }

        if ((status == 301 || status == 302 || status == 307 || status == 308) && location[0]) {
            dcp_copy_str(cur_url, sizeof(cur_url), location);
            dcp_buf_free(&line);
            conn_close(&c);
            continue;
        }

        dcp_buf_clear(out_body);
        if (chunked) {
            for (;;) {
                if (!conn_read_line(&c, &line)) break;
                size_t clen = (size_t)strtoul(dcp_buf_cstr(&line), NULL, 16);
                if (clen == 0U) break;
                dcp_buf_t chunk;
                dcp_buf_init(&chunk);
                if (conn_read_exact(&c, clen, &chunk)) {
                    dcp_buf_append(out_body, chunk.data, chunk.len);
                }
                dcp_buf_free(&chunk);
                conn_read_line(&c, &line); /* trailing CRLF */
            }
        } else if (content_len >= 0) {
            conn_read_exact(&c, (size_t)content_len, out_body);
        } else {
            /* Read until EOF */
            for (;;) {
                if (c.rx_pos < c.rx.len) {
                    dcp_buf_append(out_body, c.rx.data + c.rx_pos, c.rx.len - c.rx_pos);
                    c.rx_pos = c.rx.len;
                }
                if (!conn_fill(&c)) break;
            }
        }

        dcp_buf_free(&line);
        conn_close(&c);
        return DCP_OK;
    }
    return DCP_ERR_DENIED;
}
