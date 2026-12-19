/**
 * @file dcp_transport.c
 * @brief DCP-0010 IMAP/SMTP, DCP-0011 Autoconfig/DCACCOUNT, and DCP-0012
 *        Proxy/TLS/SPKI policy implementations (pure ISO C11).
 */
#include "dcp_transport.h"
#include "dcp_crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* DCP-0010: IMAP4rev1                                                        */
/* -------------------------------------------------------------------------- */

static bool cap_has_token(const char *line, const char *tok) {
    size_t tlen = strlen(tok);
    const char *p = line;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if ((size_t)(p - s) == tlen && dcp_strncasecmp(s, tok, tlen) == 0) {
            return true;
        }
    }
    return false;
}

void dcp_imap_parse_caps(const char *cap_line, dcp_imap_caps_t *out) {
    memset(out, 0, sizeof(*out));
    if (!cap_line) return;
    out->compress_deflate = cap_has_token(cap_line, "COMPRESS=DEFLATE");
    out->id = cap_has_token(cap_line, "ID");
    out->idle = cap_has_token(cap_line, "IDLE");
    out->metadata = cap_has_token(cap_line, "METADATA");
    out->quota = cap_has_token(cap_line, "QUOTA");
}

dcp_status_t dcp_imap_build_id_cmd(const char *tag, dcp_buf_t *out) {
    dcp_buf_clear(out);
    return dcp_buf_append_printf(out, "%s ID (\"name\" \"Delta Chat\")\r\n", tag ? tag : "A001");
}

dcp_status_t dcp_imap_build_prefetch_cmd(const char *tag, uint32_t uid_start, uint32_t uid_end, dcp_buf_t *out) {
    dcp_buf_clear(out);
    return dcp_buf_append_printf(
        out,
        "%s UID FETCH %u:%u (UID RFC822.SIZE BODY.PEEK[HEADER.FIELDS "
        "(MESSAGE-ID DATE X-MICROSOFT-ORIGINAL-MESSAGE-ID FROM CONTENT-TYPE "
        "SECURE-JOIN CHAT-VERSION CHAT-IS-POST-MESSAGE AUTOCRYPT-SETUP-MESSAGE)])\r\n",
        tag ? tag : "A002", uid_start, uid_end);
}

dcp_status_t dcp_imap_build_uid_sets(const uint32_t *uids, size_t count, size_t max_chars,
                                     char out_sets[][1024], size_t max_sets, size_t *out_count) {
    if (!out_sets || !out_count) return DCP_ERR_INVALID_ARG;
    *out_count = 0;
    if (!uids || count == 0) return DCP_OK;
    if (max_chars == 0 || max_chars > 1020U) max_chars = DCP_IMAP_SET_MAX_CHARS;

    size_t set_idx = 0;
    size_t pos = 0;
    out_sets[0][0] = '\0';
    for (size_t i = 0; i < count; i++) {
        char num[24];
        int n = snprintf(num, sizeof(num), "%s%u", pos > 0 ? "," : "", uids[i]);
        if (pos > 0 && pos + (size_t)n > max_chars) {
            set_idx++;
            if (set_idx >= max_sets) return DCP_ERR_LIMIT;
            pos = 0;
            out_sets[set_idx][0] = '\0';
            n = snprintf(num, sizeof(num), "%u", uids[i]);
        }
        memcpy(out_sets[set_idx] + pos, num, (size_t)n + 1U);
        pos += (size_t)n;
    }
    *out_count = set_idx + 1U;
    return DCP_OK;
}

int dcp_imap_quota_level(uint64_t usage, uint64_t limit) {
    if (limit == 0) return 0;
    double pct = ((double)usage / (double)limit) * 100.0;
    if (pct >= 95.0) return 2;
    if (pct >= 80.0) return 1;
    return 0;
}

uint32_t dcp_imap_backoff_ms(uint32_t attempt, dcp_rng_t *rng) {
    uint32_t shift = attempt > 10U ? 10U : attempt;
    uint64_t base = 2000ULL << shift;
    if (base > 300000ULL) base = 300000ULL;
    uint32_t jitter = rng ? (uint32_t)(dcp_rng_next_u64(rng) % (base / 4ULL + 1ULL)) : 0U;
    uint64_t total = base + jitter;
    return total > 300000ULL ? 300000U : (uint32_t)total;
}

/* -------------------------------------------------------------------------- */
/* DCP-0010: SMTP & Multi-Relay                                               */
/* -------------------------------------------------------------------------- */

bool dcp_smtp_parse_greeting_done(const char *line) {
    if (!line || strlen(line) < 4U) return false;
    return strncmp(line, "220 ", 4U) == 0;
}

dcp_smtp_err_kind_t dcp_smtp_classify_reply(int code, const char *text) {
    if (code >= 200 && code < 400) return DCP_SMTP_OK;
    if (code >= 400 && code < 500) return DCP_SMTP_RETRY;
    if (code == 550 && text) {
        while (*text && isspace((unsigned char)*text)) text++;
        if (strncmp(text, "5.5.0", 5U) == 0 && (text[5] == '\0' || isspace((unsigned char)text[5]))) {
            return DCP_SMTP_RETRY; /* DCP-0010: special retry rule */
        }
    }
    return DCP_SMTP_PERMANENT;
}

uint32_t dcp_smtp_max_rcpt_to(uint32_t metadata_val, const char *domain) {
    if (metadata_val > 0) return metadata_val;
    if (domain && dcp_strcasecmp(domain, "nauta.cu") == 0) return 20U;
    return DCP_SMTP_DEFAULT_MAX_RCPT;
}

uint32_t dcp_smtp_retry_delay_sec(uint32_t prev_sleep_sec, dcp_rng_t *rng) {
    uint32_t base = prev_sleep_sec == 0 ? 30U : prev_sleep_sec;
    uint32_t half = base / 2U;
    uint32_t span = base - half + 1U;
    uint32_t add = half + (rng ? (uint32_t)(dcp_rng_next_u64(rng) % span) : 0U);
    return base + add;
}

bool dcp_smtp_should_give_up(uint32_t retries) {
    return retries > DCP_SMTP_MAX_RETRIES;
}

static int cmp_relay_rank(const void *a, const void *b) {
    const dcp_relay_rank_t *ra = (const dcp_relay_rank_t *)a;
    const dcp_relay_rank_t *rb = (const dcp_relay_rank_t *)b;
    if (rb->last_success_id != ra->last_success_id) {
        return rb->last_success_id > ra->last_success_id ? 1 : -1;
    }
    if (ra->last_failure_id != rb->last_failure_id) {
        return ra->last_failure_id > rb->last_failure_id ? 1 : -1;
    }
    if (ra->transport_id != rb->transport_id) {
        return ra->transport_id > rb->transport_id ? 1 : -1;
    }
    return 0;
}

void dcp_smtp_sort_relays(dcp_relay_rank_t *relays, size_t count) {
    if (relays && count > 1U) {
        qsort(relays, count, sizeof(*relays), cmp_relay_rank);
    }
}

void dcp_smtp_order_bcc_self(const char *const *all_relays, size_t count, const char *active_from,
                             char out_ordered[][256], size_t *out_count) {
    *out_count = 0;
    bool saw_active = false;
    for (size_t i = 0; i < count; i++) {
        if (active_from && dcp_strcasecmp(all_relays[i], active_from) == 0) {
            saw_active = true;
            continue;
        }
        dcp_copy_str(out_ordered[(*out_count)++], 256U, all_relays[i]);
    }
    if (saw_active && active_from) {
        dcp_copy_str(out_ordered[(*out_count)++], 256U, active_from);
    }
}

/* -------------------------------------------------------------------------- */
/* DCP-0011: Autoconfig / Autodiscover / DCACCOUNT                            */
/* -------------------------------------------------------------------------- */

bool dcp_autoconfig_legacy_override(const char *addr, dcp_autoconfig_result_t *out) {
    if (!addr || !out) return false;
    const char *at = strchr(addr, '@');
    if (!at) return false;
    if (dcp_strcasecmp(at + 1, "nauta.cu") != 0) return false;
    memset(out, 0, sizeof(*out));
    out->servers[0].is_smtp = false;
    dcp_copy_str(out->servers[0].host, sizeof(out->servers[0].host), "imap.nauta.cu");
    out->servers[0].port = 143U;
    out->servers[0].security = DCP_SOCKET_STARTTLS;
    dcp_copy_str(out->servers[0].user, sizeof(out->servers[0].user), addr);

    out->servers[1].is_smtp = true;
    dcp_copy_str(out->servers[1].host, sizeof(out->servers[1].host), "smtp.nauta.cu");
    out->servers[1].port = 25U;
    out->servers[1].security = DCP_SOCKET_STARTTLS;
    dcp_copy_str(out->servers[1].user, sizeof(out->servers[1].user), addr);

    out->server_count = 2U;
    out->max_smtp_rcpt_to = 20U;
    out->disable_strict_tls = true;
    out->worse_media_quality = true;
    return true;
}

dcp_status_t dcp_autoconfig_build_urls(const char *addr, char out_urls[5][512]) {
    if (!addr || !out_urls) return DCP_ERR_INVALID_ARG;
    const char *at = strchr(addr, '@');
    if (!at || at == addr || !at[1]) return DCP_ERR_INVALID_ARG;
    const char *domain = at + 1;
    dcp_buf_t enc;
    dcp_buf_init(&enc);
    dcp_percent_encode(addr, false, false, &enc);
    snprintf(out_urls[0], 512U, "https://autoconfig.%s/mail/config-v1.1.xml?emailaddress=%s", domain, dcp_buf_cstr(&enc));
    snprintf(out_urls[1], 512U, "https://%s/.well-known/autoconfig/mail/config-v1.1.xml", domain);
    snprintf(out_urls[2], 512U, "https://%s/autodiscover/autodiscover.xml", domain);
    snprintf(out_urls[3], 512U, "https://autodiscover.%s/autodiscover/autodiscover.xml", domain);
    snprintf(out_urls[4], 512U, "https://autoconfig.thunderbird.net/v1.1/%s", domain);
    dcp_buf_free(&enc);
    return DCP_OK;
}

static bool extract_xml_tag(const char *block, const char *end, const char *tag, char *out, size_t out_cap) {
    char open[64], close[64];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *s = dcp_strcasestr(block, open);
    if (!s || (end && s >= end)) return false;
    s += strlen(open);
    const char *e = dcp_strcasestr(s, close);
    if (!e || (end && e > end)) return false;
    size_t len = (size_t)(e - s);
    if (len >= out_cap) len = out_cap - 1U;
    memcpy(out, s, len);
    out[len] = '\0';
    char *t = dcp_trim_inplace(out);
    if (t != out) memmove(out, t, strlen(t) + 1U);
    return true;
}

static void expand_template(const char *tmpl, const char *addr, char *out, size_t out_cap) {
    const char *at = strchr(addr, '@');
    char local[128] = { 0 };
    const char *domain = at ? (at + 1) : "";
    if (at) {
        size_t ll = (size_t)(at - addr);
        if (ll >= sizeof(local)) ll = sizeof(local) - 1U;
        memcpy(local, addr, ll);
    }
    dcp_buf_t b;
    dcp_buf_init(&b);
    for (const char *p = tmpl; *p; ) {
        if (strncmp(p, "%EMAILADDRESS%", 14U) == 0) { dcp_buf_append_str(&b, addr); p += 14; }
        else if (strncmp(p, "%EMAILLOCALPART%", 16U) == 0) { dcp_buf_append_str(&b, local); p += 16; }
        else if (strncmp(p, "%EMAILDOMAIN%", 13U) == 0) { dcp_buf_append_str(&b, domain); p += 13; }
        else { dcp_buf_append_char(&b, *p++); }
    }
    dcp_copy_str(out, out_cap, dcp_buf_cstr(&b));
    dcp_buf_free(&b);
}

static dcp_socket_sec_t parse_socket_type(const char *s) {
    if (dcp_strcasecmp(s, "SSL") == 0) return DCP_SOCKET_SSL;
    if (dcp_strcasecmp(s, "STARTTLS") == 0) return DCP_SOCKET_STARTTLS;
    if (dcp_strcasecmp(s, "PLAIN") == 0) return DCP_SOCKET_PLAIN;
    return DCP_SOCKET_AUTO;
}

static void parse_mozilla_blocks(const char *xml, const char *addr, const char *open_pfx, const char *close_tag,
                                 bool is_smtp, dcp_autoconfig_result_t *out) {
    const char *p = xml;
    while (p && out->server_count < 16U) {
        const char *s = dcp_strcasestr(p, open_pfx);
        if (!s) break;
        const char *e = dcp_strcasestr(s, close_tag);
        if (!e) break;
        char host[128] = { 0 }, port_s[16] = { 0 }, sock[32] = { 0 }, user_t[256] = { 0 };
        if (extract_xml_tag(s, e, "hostname", host, sizeof(host)) &&
            extract_xml_tag(s, e, "port", port_s, sizeof(port_s))) {
            extract_xml_tag(s, e, "socketType", sock, sizeof(sock));
            extract_xml_tag(s, e, "username", user_t, sizeof(user_t));
            dcp_server_cand_t *c = &out->servers[out->server_count++];
            c->is_smtp = is_smtp;
            dcp_copy_str(c->host, sizeof(c->host), host);
            c->port = (uint16_t)strtoul(port_s, NULL, 10);
            c->security = parse_socket_type(sock);
            expand_template(user_t[0] ? user_t : "%EMAILADDRESS%", addr, c->user, sizeof(c->user));
        }
        p = e + strlen(close_tag);
    }
}

dcp_status_t dcp_autoconfig_parse_mozilla_xml(const char *xml, const char *addr, dcp_autoconfig_result_t *out) {
    if (!xml || !addr || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    parse_mozilla_blocks(xml, addr, "<incomingServer type=\"imap\"", "</incomingServer>", false, out);
    parse_mozilla_blocks(xml, addr, "<outgoingServer type=\"smtp\"", "</outgoingServer>", true, out);
    return out->server_count > 0 ? DCP_OK : DCP_ERR_PARSE;
}

dcp_status_t dcp_autoconfig_parse_outlook_xml(const char *xml, dcp_autoconfig_result_t *out) {
    if (!xml || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (extract_xml_tag(xml, NULL, "RedirectUrl", out->redirect_url, sizeof(out->redirect_url))) {
        return DCP_OK;
    }
    const char *p = xml;
    while (p && out->server_count < 16U) {
        const char *s = dcp_strcasestr(p, "<Protocol>");
        if (!s) break;
        const char *e = dcp_strcasestr(s, "</Protocol>");
        if (!e) break;
        char typ[16] = { 0 }, srv[128] = { 0 }, port_s[16] = { 0 }, ssl[16] = { 0 };
        if (extract_xml_tag(s, e, "Type", typ, sizeof(typ)) &&
            extract_xml_tag(s, e, "Server", srv, sizeof(srv)) &&
            extract_xml_tag(s, e, "Port", port_s, sizeof(port_s))) {
            extract_xml_tag(s, e, "SSL", ssl, sizeof(ssl));
            if (dcp_strcasecmp(typ, "IMAP") == 0 || dcp_strcasecmp(typ, "SMTP") == 0) {
                dcp_server_cand_t *c = &out->servers[out->server_count++];
                c->is_smtp = (dcp_strcasecmp(typ, "SMTP") == 0);
                dcp_copy_str(c->host, sizeof(c->host), srv);
                c->port = (uint16_t)strtoul(port_s, NULL, 10);
                c->security = (dcp_strcasecmp(ssl, "off") == 0) ? DCP_SOCKET_PLAIN : DCP_SOCKET_AUTO;
            }
        }
        p = e + 11;
    }
    return out->server_count > 0 ? DCP_OK : DCP_ERR_PARSE;
}

void dcp_dcaccount_gen_creds(dcp_rng_t *rng, bool is_autorelay, char out_user[10], char out_pass[24]) {
    static const char USER_ALPHA[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    static const char PASS_ALPHA[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    for (size_t i = 0; i < 9U; i++) {
        out_user[i] = USER_ALPHA[dcp_rng_next_u64(rng) % (sizeof(USER_ALPHA) - 1U)];
    }
    out_user[9] = '\0';
    size_t plen = is_autorelay ? 23U : 22U; /* 23-char signals autorelay operator opt-out */
    for (size_t i = 0; i < plen; i++) {
        out_pass[i] = PASS_ALPHA[dcp_rng_next_u64(rng) % (sizeof(PASS_ALPHA) - 1U)];
    }
    out_pass[plen] = '\0';
}

/* -------------------------------------------------------------------------- */
/* DCP-0012: Proxy, TLS, SPKI Pinning & Racing                                */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_proxy_socks5_connect_req(const char *host, uint16_t port, dcp_buf_t *out_frame) {
    if (!host || !out_frame) return DCP_ERR_INVALID_ARG;
    size_t hlen = strlen(host);
    if (hlen == 0 || hlen > 255U) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_frame);
    /* RFC 1928 CONNECT with remote DNS ATYP=0x03 (socks5h) */
    uint8_t hdr[5] = { 0x05U, 0x01U, 0x00U, 0x03U, (uint8_t)hlen };
    dcp_buf_append(out_frame, hdr, sizeof(hdr));
    dcp_buf_append(out_frame, host, hlen);
    uint8_t port_be[2] = { (uint8_t)(port >> 8), (uint8_t)(port & 0xffU) };
    return dcp_buf_append(out_frame, port_be, 2U);
}

dcp_status_t dcp_proxy_http_connect_req(const char *host, uint16_t port, const char *user, const char *pass, dcp_buf_t *out_http) {
    if (!host || !out_http) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_http);
    bool is_v6 = (strchr(host, ':') != NULL && host[0] != '[');
    char target[300];
    if (is_v6) snprintf(target, sizeof(target), "[%s]:%u", host, port);
    else snprintf(target, sizeof(target), "%s:%u", host, port);
    dcp_status_t st = dcp_buf_append_printf(out_http, "CONNECT %s HTTP/1.1\r\nHost: %s\r\n", target, target);
    if (st == DCP_OK && user && pass) {
        dcp_buf_t cred, b64;
        dcp_buf_init(&cred);
        dcp_buf_init(&b64);
        dcp_buf_append_printf(&cred, "%s:%s", user, pass);
        dcp_b64_encode(cred.data, cred.len, false, true, &b64);
        st = dcp_buf_append_printf(out_http, "Proxy-Authorization: Basic %s\r\n", dcp_buf_cstr(&b64));
        dcp_buf_free(&cred);
        dcp_buf_free(&b64);
    }
    if (st == DCP_OK) st = dcp_buf_append_str(out_http, "\r\n");
    return st;
}

int dcp_proxy_parse_http_connect_resp(const char *resp) {
    if (!resp) return -1;
    int code = 0;
    if (sscanf(resp, "HTTP/%*d.%*d %d", &code) != 1) return -1;
    if (code >= 200 && code < 300) return 0;
    if (code == 407) return 407;
    return -1;
}

void dcp_tls_compute_policy(const char *proto, const char *host, uint16_t port, bool is_starttls,
                            bool strict_tls, bool spki_matched, dcp_tls_policy_t *out) {
    memset(out, 0, sizeof(*out));
    out->enable_sni = !is_starttls; /* DCP-0012: false on STARTTLS */
    if (is_starttls || (proto && dcp_strcasecmp(proto, "https") == 0)) {
        out->alpn = "";
    } else if (proto && dcp_strcasecmp(proto, "imap") == 0) {
        out->alpn = (port == 993U) ? "" : "imap";
    } else if (proto && dcp_strcasecmp(proto, "smtp") == 0) {
        out->alpn = (port == 465U) ? "" : "smtp";
    } else {
        out->alpn = "";
    }
    bool underscore = (host && host[0] == '_');
    out->skip_trust_anchor = (!strict_tls || underscore || spki_matched);
    out->verify_hostname = strict_tls; /* Still enforced on underscore & SPKI match! */
}

dcp_status_t dcp_tls_compute_spki_pin(const uint8_t *spki_der, size_t len, dcp_buf_t *out_b64) {
    if (!spki_der || !out_b64) return DCP_ERR_INVALID_ARG;
    uint8_t digest[32];
    dcp_sha256(spki_der, len, digest);
    return dcp_b64_encode(digest, sizeof(digest), false, true, out_b64);
}

bool dcp_tls_spki_is_fresh(int64_t stored_ts, int64_t now) {
    return stored_ts > 0 && dcp_saturating_sub_i64(now, stored_ts) <= 30 * 86400;
}

bool dcp_tls_spki_should_update(int64_t stored_ts, int64_t now) {
    return stored_ts <= 0 || dcp_saturating_sub_i64(now, stored_ts) >= 86400;
}

size_t dcp_net_race_delays_ms(uint32_t out_delays[5]) {
    out_delays[0] = 0U;
    out_delays[1] = 300U;
    out_delays[2] = 1000U;
    out_delays[3] = 5000U;
    out_delays[4] = 10000U;
    return 5U;
}
