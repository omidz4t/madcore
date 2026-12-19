/**
 * @file dcp_qr.c
 * @brief DCP-0008 Ordered 14-scheme QR/URI parser and DCP-0006/0023 builders.
 */
#include "dcp_qr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool is_hex_str(const char *s, size_t len) {
    if (len != 40U && len != 64U) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static void add_relay(dcp_qr_result_t *out, const char *addr) {
    if (!addr || !addr[0] || out->relay_count >= DCP_MAX_RELAYS) return;
    dcp_copy_str(out->relays[out->relay_count], sizeof(out->relays[0]), addr);
    dcp_strtolower_inplace(out->relays[out->relay_count]);
    out->relay_count++;
}

static const char *map_security(const char *s) {
    if (!s) return "default";
    if (dcp_strcasecmp(s, "ssl") == 0) return "ssl";
    if (dcp_strcasecmp(s, "starttls") == 0) return "starttls";
    if (dcp_strcasecmp(s, "plain") == 0) return "plain";
    return "default";
}

static void parse_openpgp4fpr_body(const char *body, const char *self_addr, dcp_qr_result_t *out) {
    const char *sep = strchr(body, '#');
    size_t sep_len = 1U;
    if (!sep) {
        sep = dcp_strcasestr(body, "%23");
        sep_len = 3U;
    }
    size_t fpr_len = sep ? (size_t)(sep - body) : strlen(body);
    if (!is_hex_str(body, fpr_len)) {
        out->kind = DCP_QR_TEXT;
        dcp_copy_str(out->text, sizeof(out->text), body);
        return;
    }
    memcpy(out->fpr, body, fpr_len);
    out->fpr[fpr_len] = '\0';
    dcp_strtoupper_inplace(out->fpr);

    if (!sep) {
        out->kind = DCP_QR_FPR_WITHOUT_ADDR;
        return;
    }

    const char *p = sep + sep_len;
    bool has_i = false, has_j = false, has_s = false, has_v3 = false;
    bool has_g = false, has_b = false;

    while (*p) {
        const char *amp = strchr(p, '&');
        size_t slen = amp ? (size_t)(amp - p) : strlen(p);
        char *pair = dcp_strndup(p, slen);
        if (!pair) break;
        char *eq = strchr(pair, '=');
        if (eq) {
            *eq = '\0';
            dcp_buf_t dec;
            dcp_buf_init(&dec);
            dcp_percent_decode(eq + 1, strcmp(pair, "n") == 0 || strcmp(pair, "g") == 0 || strcmp(pair, "b") == 0, &dec);
            const char *val = dcp_buf_cstr(&dec);

            if (strcmp(pair, "a") == 0) {
                dcp_copy_str(out->addr, sizeof(out->addr), val);
                dcp_strtolower_inplace(out->addr);
                add_relay(out, val);
            } else if (strcmp(pair, "r") == 0) {
                const char *rp = val;
                while (*rp && out->relay_count < DCP_MAX_RELAYS) {
                    const char *cm = strchr(rp, ',');
                    size_t rl = cm ? (size_t)(cm - rp) : strlen(rp);
                    char *ra = dcp_strndup(rp, rl);
                    if (ra) {
                        add_relay(out, dcp_trim_inplace(ra));
                        free(ra);
                    }
                    if (!cm) break;
                    rp = cm + 1;
                }
            } else if (strcmp(pair, "n") == 0) {
                dcp_copy_str(out->name, sizeof(out->name), val);
            } else if (strcmp(pair, "g") == 0) {
                dcp_copy_str(out->group_name, sizeof(out->group_name), val);
                has_g = true;
            } else if (strcmp(pair, "b") == 0) {
                dcp_copy_str(out->group_name, sizeof(out->group_name), val);
                has_b = true;
            } else if (strcmp(pair, "x") == 0) {
                dcp_copy_str(out->grpid, sizeof(out->grpid), val);
            } else if (strcmp(pair, "i") == 0 && dcp_validate_id(val)) {
                dcp_copy_str(out->invitenumber, sizeof(out->invitenumber), val);
                has_i = true;
            } else if (strcmp(pair, "j") == 0 && dcp_validate_id(val)) {
                dcp_copy_str(out->invitenumber, sizeof(out->invitenumber), val);
                has_j = true;
            } else if (strcmp(pair, "s") == 0 && dcp_validate_id(val)) {
                dcp_copy_str(out->auth, sizeof(out->auth), val);
                has_s = true;
            } else if (strcmp(pair, "v") == 0 && strcmp(val, "3") == 0) {
                has_v3 = true;
            }
            dcp_buf_free(&dec);
        }
        free(pair);
        if (!amp) break;
        p = amp + 1;
    }

    out->is_v3 = has_v3 || (has_s && !has_i && !has_j);
    bool is_self = (self_addr && out->addr[0] && dcp_strcasecmp(self_addr, out->addr) == 0);

    if (out->addr[0] == '\0') {
        out->kind = DCP_QR_FPR_WITHOUT_ADDR;
    } else if (has_s && out->grpid[0] && has_b) {
        out->kind = is_self ? DCP_QR_WITHDRAW_JOIN_BROADCAST : DCP_QR_ASK_JOIN_BROADCAST;
    } else if (has_s && out->grpid[0] && has_g) {
        out->kind = is_self ? DCP_QR_WITHDRAW_VERIFY_GROUP : DCP_QR_ASK_VERIFY_GROUP;
    } else if (has_s) {
        out->kind = is_self ? DCP_QR_WITHDRAW_VERIFY_CONTACT : DCP_QR_ASK_VERIFY_CONTACT;
    } else {
        out->kind = DCP_QR_FPR_OK;
    }
}

static void parse_dclogin(const char *body, dcp_qr_result_t *out) {
    if (strncmp(body, "//", 2U) == 0) body += 2U;
    const char *q = strchr(body, '?');
    if (!q) {
        out->kind = DCP_QR_TEXT;
        return;
    }
    const char *slash = (const char *)memchr(body, '/', (size_t)(q - body));
    size_t alen = slash ? (size_t)(slash - body) : (size_t)(q - body);
    char *raw_addr = dcp_strndup(body, alen);
    if (raw_addr) {
        dcp_buf_t dec;
        dcp_buf_init(&dec);
        dcp_percent_decode(raw_addr, false, &dec);
        dcp_copy_str(out->addr, sizeof(out->addr), dcp_buf_cstr(&dec));
        dcp_strtolower_inplace(out->addr);
        dcp_buf_free(&dec);
        free(raw_addr);
    }

    out->version = 1U;
    dcp_copy_str(out->imap_security, sizeof(out->imap_security), "default");
    dcp_copy_str(out->smtp_security, sizeof(out->smtp_security), "default");

    const char *p = q + 1;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t slen = amp ? (size_t)(amp - p) : strlen(p);
        char *pair = dcp_strndup(p, slen);
        if (!pair) break;
        char *eq = strchr(pair, '=');
        if (eq) {
            *eq = '\0';
            dcp_buf_t dec;
            dcp_buf_init(&dec);
            dcp_percent_decode(eq + 1, false, &dec);
            const char *val = dcp_buf_cstr(&dec);
            if (strcmp(pair, "v") == 0) out->version = (uint32_t)strtoul(val, NULL, 10);
            else if (strcmp(pair, "p") == 0) dcp_copy_str(out->password, sizeof(out->password), val);
            else if (strcmp(pair, "ih") == 0) dcp_copy_str(out->imap_host, sizeof(out->imap_host), val);
            else if (strcmp(pair, "ip") == 0) out->imap_port = (uint16_t)strtoul(val, NULL, 10);
            else if (strcmp(pair, "iu") == 0) dcp_copy_str(out->imap_user, sizeof(out->imap_user), val);
            else if (strcmp(pair, "is") == 0) dcp_copy_str(out->imap_security, sizeof(out->imap_security), map_security(val));
            else if (strcmp(pair, "sh") == 0) dcp_copy_str(out->smtp_host, sizeof(out->smtp_host), val);
            else if (strcmp(pair, "sp") == 0) out->smtp_port = (uint16_t)strtoul(val, NULL, 10);
            else if (strcmp(pair, "su") == 0) dcp_copy_str(out->smtp_user, sizeof(out->smtp_user), val);
            else if (strcmp(pair, "ss") == 0) dcp_copy_str(out->smtp_security, sizeof(out->smtp_security), map_security(val));
            else if (strcmp(pair, "ic") == 0) out->cert_checks = (int)strtol(val, NULL, 10);
            dcp_buf_free(&dec);
        }
        free(pair);
        if (!amp) break;
        p = amp + 1;
    }

    if (out->version != 1U) {
        out->kind = DCP_QR_ERROR_UNSUPPORTED_VERSION;
    } else {
        out->kind = DCP_QR_LOGIN;
    }
}

static bool is_proxy_http_url(const char *s) {
    const char *rest = NULL;
    if (dcp_strncasecmp(s, "http://", 7U) == 0) rest = s + 7U;
    else if (dcp_strncasecmp(s, "https://", 8U) == 0) rest = s + 8U;
    else return false;
    if (strchr(rest, '?') != NULL) return false;
    const char *slash = strchr(rest, '/');
    if (slash && slash[1] != '\0') return false;
    /* Must have explicit :port */
    const char *host_end = slash ? slash : (rest + strlen(rest));
    const char *at = (const char *)memchr(rest, '@', (size_t)(host_end - rest));
    const char *hp = at ? (at + 1) : rest;
    const char *last_colon = NULL;
    for (const char *p = hp; p < host_end; p++) {
        if (*p == ':') last_colon = p;
    }
    if (!last_colon || last_colon + 1 >= host_end) return false;
    for (const char *p = last_colon + 1; p < host_end; p++) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return true;
}

dcp_status_t dcp_qr_parse(const char *input, const char *self_addr, dcp_qr_result_t *out) {
    if (!input || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    char *copy = dcp_strdup(input);
    if (!copy) return DCP_ERR_NOMEM;
    char *s = dcp_trim_inplace(copy);

    /* 1. OPENPGP4FPR: (case-insensitive) */
    if (dcp_strncasecmp(s, "OPENPGP4FPR:", 12U) == 0) {
        parse_openpgp4fpr_body(s + 12U, self_addr, out);
    }
    /* 2. https://i.delta.chat/# or https://i.delta.chat# (case-sensitive) */
    else if (strncmp(s, "https://i.delta.chat/#", 22U) == 0 ||
             strncmp(s, "https://i.delta.chat#", 21U) == 0) {
        const char *payload = (s[21] == '#') ? (s + 22) : (s + 21);
        char *rewritten = dcp_strdup(payload);
        if (rewritten) {
            char *amp = strchr(rewritten, '&');
            if (amp) *amp = '#';
            parse_openpgp4fpr_body(rewritten, self_addr, out);
            free(rewritten);
        }
    }
    /* 3. DCACCOUNT: (case-insensitive) */
    else if (dcp_strncasecmp(s, "DCACCOUNT:", 10U) == 0) {
        const char *val = s + 10U;
        if (val[0] == '\0' || val[0] == '/') {
            out->kind = DCP_QR_TEXT;
            dcp_copy_str(out->text, sizeof(out->text), s);
        } else {
            out->kind = DCP_QR_ACCOUNT;
            dcp_copy_str(out->url, sizeof(out->url), val);
        }
    }
    /* 4. DCLOGIN: (case-insensitive) */
    else if (dcp_strncasecmp(s, "DCLOGIN:", 8U) == 0) {
        parse_dclogin(s + 8U, out);
    }
    /* 5. https://t.me/socks (case-insensitive) */
    else if (dcp_strncasecmp(s, "https://t.me/socks", 18U) == 0) {
        out->kind = DCP_QR_PROXY;
        dcp_copy_str(out->url, sizeof(out->url), s);
    }
    /* 6. ss:// (case-sensitive) */
    else if (strncmp(s, "ss://", 5U) == 0) {
        out->kind = DCP_QR_PROXY;
        dcp_copy_str(out->url, sizeof(out->url), s);
    }
    /* 7. DCBACKUP<ver>: (DCP-0023) */
    else if (dcp_strncasecmp(s, "DCBACKUP", 8U) == 0) {
        const char *p = s + 8U;
        char *colon = NULL;
        unsigned long ver = strtoul(p, &colon, 10);
        if (colon && colon > p && *colon == ':') {
            out->version = (uint32_t)ver;
            if (ver > DCP_BACKUP_VERSION) {
                out->kind = DCP_QR_BACKUP_TOO_NEW;
            } else {
                const char *payload = colon + 1;
                const char *amp = strchr(payload, '&');
                if (amp) {
                    size_t tlen = (size_t)(amp - payload);
                    if (tlen < sizeof(out->auth_token)) {
                        memcpy(out->auth_token, payload, tlen);
                        out->auth_token[tlen] = '\0';
                    }
                    dcp_copy_str(out->node_addr_json, sizeof(out->node_addr_json), amp + 1);
                    out->kind = DCP_QR_BACKUP;
                } else {
                    out->kind = DCP_QR_TEXT;
                }
            }
        } else {
            out->kind = DCP_QR_TEXT;
        }
    }
    /* 8. mailto: (case-sensitive) */
    else if (strncmp(s, "mailto:", 7U) == 0) {
        const char *body = s + 7U;
        const char *q = strchr(body, '?');
        size_t alen = q ? (size_t)(q - body) : strlen(body);
        char *addr = dcp_strndup(body, alen);
        if (addr) {
            dcp_copy_str(out->addr, sizeof(out->addr), addr);
            dcp_strtolower_inplace(out->addr);
            free(addr);
        }
        out->kind = DCP_QR_ADDR;
        if (q) {
            dcp_copy_str(out->draft, sizeof(out->draft), q + 1);
        }
    }
    /* 9. SMTP: (case-sensitive) */
    else if (strncmp(s, "SMTP:", 5U) == 0) {
        const char *body = s + 5U;
        const char *colon = strchr(body, ':');
        size_t alen = colon ? (size_t)(colon - body) : strlen(body);
        char *addr = dcp_strndup(body, alen);
        if (addr) {
            dcp_copy_str(out->addr, sizeof(out->addr), addr);
            dcp_strtolower_inplace(out->addr);
            free(addr);
        }
        out->kind = DCP_QR_ADDR;
    }
    /* 10. MATMSG: (case-sensitive) */
    else if (strncmp(s, "MATMSG:", 7U) == 0) {
        const char *to = dcp_strcasestr(s + 7U, "TO:");
        if (to) {
            to += 3;
            const char *semi = strchr(to, ';');
            size_t alen = semi ? (size_t)(semi - to) : strlen(to);
            char *addr = dcp_strndup(to, alen);
            if (addr) {
                dcp_copy_str(out->addr, sizeof(out->addr), addr);
                dcp_strtolower_inplace(out->addr);
                free(addr);
            }
            out->kind = DCP_QR_ADDR;
        } else {
            out->kind = DCP_QR_TEXT;
        }
    }
    /* 11. BEGIN:VCARD (case-sensitive) */
    else if (strncmp(s, "BEGIN:VCARD", 11U) == 0) {
        const char *em = dcp_strcasestr(s, "EMAIL");
        if (em) {
            const char *colon = strchr(em, ':');
            if (colon) {
                colon++;
                const char *nl = strpbrk(colon, "\r\n");
                size_t alen = nl ? (size_t)(nl - colon) : strlen(colon);
                char *addr = dcp_strndup(colon, alen);
                if (addr) {
                    dcp_copy_str(out->addr, sizeof(out->addr), dcp_trim_inplace(addr));
                    dcp_strtolower_inplace(out->addr);
                    free(addr);
                }
            }
        }
        out->kind = out->addr[0] ? DCP_QR_ADDR : DCP_QR_TEXT;
    }
    /* 12. socks5:// (case-insensitive) */
    else if (dcp_strncasecmp(s, "socks5://", 9U) == 0) {
        out->kind = DCP_QR_PROXY;
        dcp_copy_str(out->url, sizeof(out->url), s);
    }
    /* 13. http(s):// proxy vs URL */
    else if (dcp_strncasecmp(s, "http://", 7U) == 0 || dcp_strncasecmp(s, "https://", 8U) == 0) {
        out->kind = is_proxy_http_url(s) ? DCP_QR_PROXY : DCP_QR_URL;
        dcp_copy_str(out->url, sizeof(out->url), s);
    }
    /* 14. Other URL or plain text */
    else if (strstr(s, "://") != NULL) {
        out->kind = DCP_QR_URL;
        dcp_copy_str(out->url, sizeof(out->url), s);
    } else {
        out->kind = DCP_QR_TEXT;
        dcp_copy_str(out->text, sizeof(out->text), s);
    }

    free(copy);
    return DCP_OK;
}

dcp_status_t dcp_qr_shorten_name(const char *name, size_t max_chars, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!name) return DCP_OK;
    size_t chars = 0;
    size_t i = 0;
    size_t len = strlen(name);
    while (i < len) {
        size_t clen = 1U;
        unsigned char c = (unsigned char)name[i];
        if ((c & 0xe0U) == 0xc0U) clen = 2U;
        else if ((c & 0xf0U) == 0xe0U) clen = 3U;
        else if ((c & 0xf8U) == 0xf0U) clen = 4U;
        if (chars >= max_chars) {
            return dcp_buf_append_char(out, '_');
        }
        if (i + clen > len) break;
        dcp_buf_append(out, name + i, clen);
        i += clen;
        chars++;
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_qr_format_securejoin_v3(
    const char        *fpr_upper,
    const char        *invitenumber,
    const char        *auth,
    const char *const *relays,
    size_t             relay_count,
    const char        *self_name,
    const char        *grpid,
    const char        *chat_name,
    bool               is_broadcast,
    dcp_buf_t         *out_url) {
    if (!fpr_upper || !invitenumber || !auth || !relays || relay_count == 0 || !out_url) {
        return DCP_ERR_INVALID_ARG;
    }
    dcp_buf_clear(out_url);

    dcp_buf_t a_enc, n_short, n_enc, g_short, g_enc;
    dcp_buf_init(&a_enc);
    dcp_buf_init(&n_short);
    dcp_buf_init(&n_enc);
    dcp_buf_init(&g_short);
    dcp_buf_init(&g_enc);

    dcp_percent_encode(relays[0], false, false, &a_enc);
    dcp_qr_shorten_name(self_name ? self_name : "", grpid ? 16U : 25U, &n_short);
    dcp_percent_encode(dcp_buf_cstr(&n_short), false, true, &n_enc);

    dcp_status_t st = DCP_OK;
    if (grpid && grpid[0]) {
        dcp_qr_shorten_name(chat_name ? chat_name : "", 25U, &g_short);
        dcp_percent_encode(dcp_buf_cstr(&g_short), false, true, &g_enc);
        st = dcp_buf_append_printf(out_url, "https://i.delta.chat/#%s&v=3&x=%s&%c=%s&s=%s&a=%s",
                                   fpr_upper, grpid, is_broadcast ? 'j' : 'i',
                                   invitenumber, auth, dcp_buf_cstr(&a_enc));
    } else {
        st = dcp_buf_append_printf(out_url, "https://i.delta.chat/#%s&v=3&i=%s&s=%s&a=%s",
                                   fpr_upper, invitenumber, auth, dcp_buf_cstr(&a_enc));
    }

    if (st == DCP_OK && relay_count > 1U) {
        size_t lim = relay_count > DCP_MAX_RELAYS ? DCP_MAX_RELAYS : relay_count;
        st = dcp_buf_append_str(out_url, "&r=");
        for (size_t i = 1U; st == DCP_OK && i < lim; i++) {
            dcp_buf_t r_enc;
            dcp_buf_init(&r_enc);
            dcp_percent_encode(relays[i], false, false, &r_enc);
            st = dcp_buf_append_printf(out_url, "%s%s", i > 1U ? "," : "", dcp_buf_cstr(&r_enc));
            dcp_buf_free(&r_enc);
        }
    }

    if (st == DCP_OK) {
        st = dcp_buf_append_printf(out_url, "&n=%s", dcp_buf_cstr(&n_enc));
    }
    if (st == DCP_OK && grpid && grpid[0]) {
        st = dcp_buf_append_printf(out_url, "&%c=%s", is_broadcast ? 'b' : 'g', dcp_buf_cstr(&g_enc));
    }

    dcp_buf_free(&a_enc);
    dcp_buf_free(&n_short);
    dcp_buf_free(&n_enc);
    dcp_buf_free(&g_short);
    dcp_buf_free(&g_enc);
    return st;
}

dcp_status_t dcp_qr_format_backup(const char *auth_token, const char *node_addr_json, dcp_buf_t *out_qr) {
    if (!auth_token || !node_addr_json || !out_qr) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_qr);
    return dcp_buf_append_printf(out_qr, "DCBACKUP%u:%s&%s", DCP_BACKUP_VERSION, auth_token, node_addr_json);
}
