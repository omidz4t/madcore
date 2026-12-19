/**
 * @file dcp_imf.c
 * @brief Autocrypt (DCP-0003), Autocrypt-Gossip (DCP-0004), Protected Headers
 *        (DCP-0005), and Chat-over-Email IMF/MIME engine (DCP-0009).
 */
#include "dcp_imf.h"
#include "dcp_headers.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* Header list helpers                                                        */
/* -------------------------------------------------------------------------- */

void dcp_headers_init(dcp_header_list_t *list) {
    list->items = NULL;
    list->len = 0;
    list->cap = 0;
}

void dcp_headers_free(dcp_header_list_t *list) {
    if (!list) return;
    for (size_t i = 0; i < list->len; i++) {
        free(list->items[i].name);
        free(list->items[i].value);
    }
    free(list->items);
    list->items = NULL;
    list->len = 0;
    list->cap = 0;
}

dcp_status_t dcp_headers_add(dcp_header_list_t *list, const char *name, const char *value) {
    if (!list || !name || !value) return DCP_ERR_INVALID_ARG;
    if (list->len == list->cap) {
        size_t nc = list->cap ? list->cap * 2U : 8U;
        dcp_header_t *ni = (dcp_header_t *)realloc(list->items, nc * sizeof(*ni));
        if (!ni) return DCP_ERR_NOMEM;
        list->items = ni;
        list->cap = nc;
    }
    char *kn = dcp_strdup(name);
    char *vn = dcp_strdup(value);
    if (!kn || !vn) {
        free(kn);
        free(vn);
        return DCP_ERR_NOMEM;
    }
    list->items[list->len].name = kn;
    list->items[list->len].value = vn;
    list->len++;
    return DCP_OK;
}

dcp_status_t dcp_headers_set(dcp_header_list_t *list, const char *name, const char *value) {
    dcp_headers_remove(list, name);
    return dcp_headers_add(list, name, value);
}

const char *dcp_headers_get(const dcp_header_list_t *list, const char *name) {
    if (!list || !name) return NULL;
    for (size_t i = 0; i < list->len; i++) {
        if (dcp_strcasecmp(list->items[i].name, name) == 0) {
            return list->items[i].value;
        }
    }
    return NULL;
}

void dcp_headers_remove(dcp_header_list_t *list, const char *name) {
    if (!list || !name) return;
    size_t w = 0;
    for (size_t i = 0; i < list->len; i++) {
        if (dcp_strcasecmp(list->items[i].name, name) == 0) {
            free(list->items[i].name);
            free(list->items[i].value);
        } else {
            list->items[w++] = list->items[i];
        }
    }
    list->len = w;
}

/* -------------------------------------------------------------------------- */
/* DCP-0003 / DCP-0004: Autocrypt & Autocrypt-Gossip headers                  */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_aheader_render(const dcp_aheader_t *ah, bool is_gossip, dcp_buf_t *out_value) {
    if (!ah || !out_value) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_value);
    char addr_low[256];
    dcp_copy_str(addr_low, sizeof(addr_low), ah->addr);
    dcp_strtolower_inplace(addr_low);

    dcp_buf_t key_b64, wrapped;
    dcp_buf_init(&key_b64);
    dcp_buf_init(&wrapped);
    dcp_status_t st = dcp_keypair_encode_b64(&ah->key, &key_b64);
    if (st == DCP_OK) {
        /* DCP-0003: space wrap at i % 78 == 70 (78 - strlen("keydata=")) */
        st = dcp_b64_wrap_spaces(dcp_buf_cstr(&key_b64), 8U, 78U, &wrapped);
    }
    if (st == DCP_OK) {
        if (!is_gossip && ah->prefer_encrypt == DCP_PREFER_MUTUAL) {
            st = dcp_buf_append_printf(out_value, "addr=%s; prefer-encrypt=mutual; keydata=%s",
                                       addr_low, dcp_buf_cstr(&wrapped));
        } else {
            st = dcp_buf_append_printf(out_value, "addr=%s; keydata=%s",
                                       addr_low, dcp_buf_cstr(&wrapped));
        }
    }
    dcp_buf_free(&key_b64);
    dcp_buf_free(&wrapped);
    if (st == DCP_OK && out_value->len > 10240U) {
        return DCP_ERR_LIMIT;
    }
    return st;
}

dcp_status_t dcp_aheader_parse(const char *value, bool is_gossip, dcp_aheader_t *out) {
    if (!value || !out) return DCP_ERR_INVALID_ARG;
    if (strlen(value) > 10240U) return DCP_ERR_LIMIT;
    memset(out, 0, sizeof(*out));
    bool got_addr = false;
    bool got_key = false;

    const char *p = value;
    while (*p) {
        const char *semi = strchr(p, ';');
        size_t slen = semi ? (size_t)(semi - p) : strlen(p);
        char *seg = dcp_strndup(p, slen);
        if (!seg) return DCP_ERR_NOMEM;
        char *t = dcp_trim_inplace(seg);
        char *eq = strchr(t, '=');
        if (eq) {
            *eq = '\0';
            char *k = dcp_trim_inplace(t);
            char *v = dcp_trim_inplace(eq + 1);
            if (strcmp(k, "addr") == 0) {
                dcp_copy_str(out->addr, sizeof(out->addr), v);
                dcp_strtolower_inplace(out->addr);
                got_addr = (out->addr[0] != '\0');
            } else if (strcmp(k, "prefer-encrypt") == 0) {
                if (!is_gossip) {
                    out->has_prefer_encrypt = true;
                    if (strcmp(v, "mutual") == 0) {
                        out->prefer_encrypt = DCP_PREFER_MUTUAL;
                    } else {
                        out->prefer_encrypt = DCP_PREFER_NOPREFERENCE;
                    }
                }
            } else if (strcmp(k, "keydata") == 0) {
                if (dcp_keypair_decode_b64(v, &out->key) == DCP_OK) {
                    got_key = true;
                }
            } else if (k[0] == '_') {
                /* DCP-0003: underscore extension attributes ignored. */
            } else {
                /* DCP-0003: unknown non-underscore attribute rejects header. */
                free(seg);
                return DCP_ERR_PARSE;
            }
        }
        free(seg);
        if (!semi) break;
        p = semi + 1;
    }
    return (got_addr && got_key) ? DCP_OK : DCP_ERR_PARSE;
}

/* -------------------------------------------------------------------------- */
/* DCP-0005 / DCP-0009: IMF Render                                            */
/* -------------------------------------------------------------------------- */

static dcp_status_t append_inner_body(const dcp_mail_build_t *spec, const char *hp_suffix, dcp_buf_t *out) {
    if (spec->part_count > 0 || spec->multipart_subtype) {
        const char *sub = spec->multipart_subtype ? spec->multipart_subtype : "mixed";
        char boundary[48];
        snprintf(boundary, sizeof(boundary), "dcp-bnd-%08x", (unsigned int)(spec->date_ts & 0xffffffff));
        dcp_status_t st = dcp_buf_append_printf(out, "Content-Type: multipart/%s;%s boundary=\"%s\"\r\n\r\n",
                                                sub, hp_suffix, boundary);
        for (size_t i = 0; st == DCP_OK && i < spec->part_count; i++) {
            const dcp_mime_part_t *pt = &spec->parts[i];
            st = dcp_buf_append_printf(out, "--%s\r\nContent-Type: %s\r\n", boundary,
                                       pt->content_type[0] ? pt->content_type : "application/octet-stream");
            if (st == DCP_OK && pt->disposition[0]) {
                if (pt->filename[0]) {
                    st = dcp_buf_append_printf(out, "Content-Disposition: %s; filename=\"%s\"\r\n",
                                               pt->disposition, pt->filename);
                } else {
                    st = dcp_buf_append_printf(out, "Content-Disposition: %s\r\n", pt->disposition);
                }
            }
            if (st == DCP_OK) {
                st = dcp_buf_append_str(out, "\r\n");
            }
            if (st == DCP_OK && pt->data.len > 0) {
                st = dcp_buf_append(out, pt->data.data, pt->data.len);
            }
            if (st == DCP_OK) {
                st = dcp_buf_append_str(out, "\r\n");
            }
        }
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(out, "--%s--\r\n", boundary);
        }
        return st;
    }

    const char *ct = spec->content_type ? spec->content_type : "text/plain; charset=utf-8";
    dcp_status_t st = dcp_buf_append_printf(out, "Content-Type: %s%s\r\n\r\n", ct, hp_suffix);
    if (st == DCP_OK && spec->body && spec->body_len > 0) {
        st = dcp_buf_append(out, spec->body, spec->body_len);
    }
    return st;
}

dcp_status_t dcp_imf_render(const dcp_mail_build_t *spec, dcp_buf_t *out_raw_rfc5322) {
    if (!spec || !out_raw_rfc5322) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_raw_rfc5322);

    char date_real[64];
    dcp_format_rfc2822_utc(spec->date_ts, date_real, sizeof(date_real));

    char mid_wrapped[300];
    if (spec->message_id[0] == '<') {
        dcp_copy_str(mid_wrapped, sizeof(mid_wrapped), spec->message_id);
    } else {
        snprintf(mid_wrapped, sizeof(mid_wrapped), "<%s>", spec->message_id);
    }

    dcp_buf_t ac_val;
    dcp_buf_init(&ac_val);
    dcp_status_t st = DCP_OK;
    if (spec->attach_autocrypt && spec->autocrypt) {
        st = dcp_aheader_render(spec->autocrypt, false, &ac_val);
        if (st != DCP_OK) {
            dcp_buf_free(&ac_val);
            return st;
        }
    }

    if (!spec->is_encrypted) {
        if (spec->from_name[0]) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "From: %s <%s>\r\n", spec->from_name, spec->from_addr);
        } else {
            st = dcp_buf_append_printf(out_raw_rfc5322, "From: %s\r\n", spec->from_addr);
        }
        if (st == DCP_OK && spec->to_header[0]) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "To: %s\r\n", spec->to_header);
        }
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "Date: %s\r\nMessage-ID: %s\r\nMIME-Version: 1.0\r\n",
                                       date_real, mid_wrapped);
        }
        if (st == DCP_OK && spec->subject[0]) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "Subject: %s\r\n", spec->subject);
        }
        if (st == DCP_OK && ac_val.len > 0) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "Autocrypt: %s\r\n", dcp_buf_cstr(&ac_val));
        }
        for (size_t i = 0; st == DCP_OK && i < spec->extra_headers.len; i++) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "%s: %s\r\n",
                                       spec->extra_headers.items[i].name,
                                       spec->extra_headers.items[i].value);
        }
        if (st == DCP_OK) {
            st = append_inner_body(spec, "", out_raw_rfc5322);
        }
        dcp_buf_free(&ac_val);
        return st;
    }

    /* DCP-0005 hcp_chat encrypted envelope */
    int64_t skew = spec->rng ? (int64_t)(dcp_rng_next_u64(spec->rng) % (uint64_t)DCP_OUTER_DATE_SKEW_SEC) : 0;
    char date_outer[64];
    dcp_format_rfc2822_utc(spec->date_ts - skew, date_outer, sizeof(date_outer));
    const char *post_val = dcp_headers_get(&spec->extra_headers, "chat-is-post-message");
    const char *inner_to = spec->hide_recipients ? "\"hidden-recipients\": ;" : spec->to_header;

    dcp_buf_t inner;
    dcp_buf_init(&inner);
    if (spec->from_name[0]) {
        st = dcp_buf_append_printf(&inner, "From: %s <%s>\r\n", spec->from_name, spec->from_addr);
    } else {
        st = dcp_buf_append_printf(&inner, "From: %s\r\n", spec->from_addr);
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(&inner, "HP-Outer: From: %s\r\n", spec->from_addr);
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(&inner, "HP-Outer: Date: %s\r\n", date_outer);
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(&inner, "Message-ID: %s\r\nHP-Outer: Message-ID: %s\r\n",
                                   mid_wrapped, mid_wrapped);
    }
    if (st == DCP_OK && ac_val.len > 0) {
        st = dcp_buf_append_printf(&inner, "Autocrypt: %s\r\n", dcp_buf_cstr(&ac_val));
    }
    if (st == DCP_OK && post_val) {
        st = dcp_buf_append_printf(&inner, "HP-Outer: Chat-Is-Post-Message: %s\r\n", post_val);
    }
    if (st == DCP_OK && spec->subject[0]) {
        st = dcp_buf_append_printf(&inner, "HP-Outer: Subject: [...]\r\nSubject: %s\r\n", spec->subject);
    }
    if (st == DCP_OK && inner_to && inner_to[0]) {
        st = dcp_buf_append_printf(&inner, "HP-Outer: To: \"hidden-recipients\": ;\r\nTo: %s\r\n", inner_to);
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(&inner, "Date: %s\r\n", date_real);
    }
    for (size_t i = 0; st == DCP_OK && i < spec->gossip_count; i++) {
        dcp_buf_t gval;
        dcp_buf_init(&gval);
        st = dcp_aheader_render(&spec->gossip[i], true, &gval);
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(&inner, "Autocrypt-Gossip: %s\r\n", dcp_buf_cstr(&gval));
        }
        dcp_buf_free(&gval);
    }
    for (size_t i = 0; st == DCP_OK && i < spec->extra_headers.len; i++) {
        st = dcp_buf_append_printf(&inner, "%s: %s\r\n",
                                   spec->extra_headers.items[i].name,
                                   spec->extra_headers.items[i].value);
    }
    if (st == DCP_OK) {
        st = append_inner_body(spec, "; protected-headers=\"v1\"; hp=\"cipher\"", &inner);
    }
    dcp_buf_free(&ac_val);

    dcp_buf_t armored;
    dcp_buf_init(&armored);
    if (st == DCP_OK) {
        st = dcp_pgp_encrypt(&spec->enc_opt, inner.data, inner.len, &armored);
    }
    dcp_buf_free(&inner);

    if (st == DCP_OK) {
        char enc_bnd[48];
        snprintf(enc_bnd, sizeof(enc_bnd), "dcp-enc-%08x", (unsigned int)(spec->date_ts & 0xffffffff));
        st = dcp_buf_append_printf(out_raw_rfc5322, "From: %s\r\n", spec->from_addr);
        if (st == DCP_OK && inner_to && inner_to[0]) {
            st = dcp_buf_append_str(out_raw_rfc5322, "To: \"hidden-recipients\": ;\r\n");
        }
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "Date: %s\r\nMessage-ID: %s\r\n",
                                       date_outer, mid_wrapped);
        }
        if (st == DCP_OK && spec->subject[0]) {
            st = dcp_buf_append_str(out_raw_rfc5322, "Subject: [...]\r\n");
        }
        if (st == DCP_OK && post_val) {
            st = dcp_buf_append_printf(out_raw_rfc5322, "Chat-Is-Post-Message: %s\r\n", post_val);
        }
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(out_raw_rfc5322,
                "MIME-Version: 1.0\r\n"
                "Content-Type: multipart/encrypted; protocol=\"application/pgp-encrypted\"; boundary=\"%s\"\r\n\r\n"
                "--%s\r\nContent-Type: application/pgp-encrypted\r\n\r\nVersion: 1\r\n"
                "--%s\r\nContent-Type: application/octet-stream\r\n\r\n%s--%s--\r\n",
                enc_bnd, enc_bnd, enc_bnd, dcp_buf_cstr(&armored), enc_bnd);
        }
    }
    dcp_buf_free(&armored);
    return st;
}

/* -------------------------------------------------------------------------- */
/* DCP-0005 / DCP-0009: IMF Parse                                             */
/* -------------------------------------------------------------------------- */

void dcp_parsed_mail_init(dcp_parsed_mail_t *m) {
    memset(m, 0, sizeof(*m));
    dcp_headers_init(&m->outer_headers);
    dcp_headers_init(&m->headers);
    dcp_buf_init(&m->text_body);
    dcp_buf_init(&m->mdn_report_body);
    for (size_t i = 0; i < 8U; i++) {
        dcp_buf_init(&m->parts[i].data);
    }
}

void dcp_parsed_mail_free(dcp_parsed_mail_t *m) {
    if (!m) return;
    dcp_headers_free(&m->outer_headers);
    dcp_headers_free(&m->headers);
    dcp_buf_free(&m->text_body);
    dcp_buf_free(&m->mdn_report_body);
    for (size_t i = 0; i < 8U; i++) {
        dcp_buf_free(&m->parts[i].data);
    }
}

static dcp_status_t parse_header_block(const char *src, const char **out_body, dcp_header_list_t *list) {
    const char *p = src;
    char *cur_name = NULL;
    dcp_buf_t cur_val;
    dcp_buf_init(&cur_val);

    while (*p) {
        if (p[0] == '\r' && p[1] == '\n') {
            p += 2;
            break;
        }
        if (p[0] == '\n') {
            p += 1;
            break;
        }
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        size_t trimmed = llen;
        while (trimmed > 0 && p[trimmed - 1U] == '\r') trimmed--;

        if (trimmed > 0 && (p[0] == ' ' || p[0] == '\t') && cur_name) {
            dcp_buf_append_char(&cur_val, ' ');
            size_t s = 0;
            while (s < trimmed && (p[s] == ' ' || p[s] == '\t')) s++;
            dcp_buf_append(&cur_val, p + s, trimmed - s);
        } else {
            if (cur_name) {
                dcp_headers_add(list, cur_name, dcp_buf_cstr(&cur_val));
                free(cur_name);
                cur_name = NULL;
                dcp_buf_clear(&cur_val);
            }
            const char *colon = (const char *)memchr(p, ':', trimmed);
            if (colon) {
                cur_name = dcp_strndup(p, (size_t)(colon - p));
                const char *vs = colon + 1;
                while ((size_t)(vs - p) < trimmed && (*vs == ' ' || *vs == '\t')) vs++;
                dcp_buf_append(&cur_val, vs, trimmed - (size_t)(vs - p));
            }
        }
        p = eol ? (eol + 1) : (p + llen);
    }
    if (cur_name) {
        dcp_headers_add(list, cur_name, dcp_buf_cstr(&cur_val));
        free(cur_name);
    }
    dcp_buf_free(&cur_val);
    *out_body = p;
    return DCP_OK;
}

static bool extract_param(const char *ct, const char *param_name, char *out, size_t out_cap) {
    if (!ct || !param_name) return false;
    size_t nlen = strlen(param_name);
    const char *p = ct;
    while (*p) {
        const char *hit = dcp_strcasestr(p, param_name);
        if (!hit) return false;
        if (hit > ct && isalnum((unsigned char)hit[-1])) {
            p = hit + 1;
            continue;
        }
        const char *q = hit + nlen;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') {
            p = hit + 1;
            continue;
        }
        q++;
        while (*q == ' ' || *q == '\t') q++;
        size_t idx = 0;
        if (*q == '"') {
            q++;
            while (*q && *q != '"' && idx + 1U < out_cap) {
                out[idx++] = *q++;
            }
        } else {
            while (*q && *q != ';' && !isspace((unsigned char)*q) && idx + 1U < out_cap) {
                out[idx++] = *q++;
            }
        }
        out[idx] = '\0';
        return true;
    }
    return false;
}

void dcp_remove_secured_headers(dcp_header_list_t *headers, bool encrypted) {
    dcp_headers_remove(headers, "secure-join-fingerprint");
    dcp_headers_remove(headers, "chat-verified");
    dcp_headers_remove(headers, "autocrypt-gossip");
    const char *sj = dcp_headers_get(headers, "secure-join");
    bool keep_auth = (encrypted && sj && dcp_strcasecmp(sj, "vc-request-pubkey") == 0);
    if (!keep_auth) {
        dcp_headers_remove(headers, "secure-join-auth");
    }
    if (sj && dcp_strcasecmp(sj, "vc-request") != 0 && dcp_strcasecmp(sj, "vg-request") != 0) {
        if (!keep_auth) {
            dcp_headers_remove(headers, "secure-join");
        }
    }
}

void dcp_imf_strip_angle_brackets(const char *mid, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    if (!mid) { out[0] = '\0'; return; }
    while (*mid && (isspace((unsigned char)*mid) || *mid == '<')) mid++;
    size_t len = strlen(mid);
    while (len > 0 && (isspace((unsigned char)mid[len - 1U]) || mid[len - 1U] == '>')) len--;
    if (len >= out_cap) len = out_cap - 1U;
    memcpy(out, mid, len);
    out[len] = '\0';
}

dcp_status_t dcp_imf_extract_addr(const char *raw_header, char *out_addr, size_t out_cap) {
    if (!raw_header || !out_addr || out_cap == 0) return DCP_ERR_INVALID_ARG;
    const char *lt = strchr(raw_header, '<');
    const char *gt = lt ? strchr(lt + 1, '>') : NULL;
    if (lt && gt && gt > lt + 1) {
        size_t len = (size_t)(gt - lt - 1);
        if (len >= out_cap) len = out_cap - 1U;
        memcpy(out_addr, lt + 1, len);
        out_addr[len] = '\0';
    } else {
        dcp_copy_str(out_addr, out_cap, raw_header);
    }
    char *t = dcp_trim_inplace(out_addr);
    if (t != out_addr) memmove(out_addr, t, strlen(t) + 1U);
    dcp_strtolower_inplace(out_addr);
    return DCP_OK;
}

static void parse_multipart_parts(const char *ct, const char *body, dcp_parsed_mail_t *out) {
    char boundary[128];
    if (!extract_param(ct, "boundary", boundary, sizeof(boundary))) {
        dcp_buf_append_str(&out->text_body, body);
        return;
    }
    char delim[140];
    snprintf(delim, sizeof(delim), "--%s", boundary);
    size_t dlen = strlen(delim);

    const char *p = strstr(body, delim);
    while (p && out->part_count < 8U) {
        p += dlen;
        if (p[0] == '-' && p[1] == '-') break;
        if (p[0] == '\r' && p[1] == '\n') p += 2;
        else if (p[0] == '\n') p += 1;

        const char *next = strstr(p, delim);
        if (!next) break;
        size_t plen = (size_t)(next - p);
        while (plen > 0 && (p[plen - 1U] == '\n' || p[plen - 1U] == '\r')) plen--;

        char *part_str = dcp_strndup(p, plen);
        if (!part_str) break;
        dcp_header_list_t ph;
        dcp_headers_init(&ph);
        const char *pbody = NULL;
        parse_header_block(part_str, &pbody, &ph);

        dcp_mime_part_t *pt = &out->parts[out->part_count];
        const char *pct = dcp_headers_get(&ph, "content-type");
        dcp_copy_str(pt->content_type, sizeof(pt->content_type), pct ? pct : "text/plain");
        const char *disp = dcp_headers_get(&ph, "content-disposition");
        if (disp) {
            const char *semi = strchr(disp, ';');
            size_t dn = semi ? (size_t)(semi - disp) : strlen(disp);
            if (dn >= sizeof(pt->disposition)) dn = sizeof(pt->disposition) - 1U;
            memcpy(pt->disposition, disp, dn);
            pt->disposition[dn] = '\0';
            char *dt = dcp_trim_inplace(pt->disposition);
            if (dt != pt->disposition) memmove(pt->disposition, dt, strlen(dt) + 1U);
            extract_param(disp, "filename", pt->filename, sizeof(pt->filename));
        }
        if (pbody) {
            dcp_buf_append_str(&pt->data, pbody);
            if (dcp_strcasestr(pt->content_type, "message/disposition-notification")) {
                dcp_buf_append_str(&out->mdn_report_body, pbody);
            } else if (out->text_body.len == 0 && dcp_strncasecmp(pt->content_type, "text/plain", 10U) == 0 &&
                       pt->filename[0] == '\0') {
                dcp_buf_append_str(&out->text_body, pbody);
            }
        }
        dcp_headers_free(&ph);
        free(part_str);
        out->part_count++;
        p = next;
    }
}

static void decide_chat_assignment(dcp_parsed_mail_t *m) {
    /* DCP-0009 §4.4: early Trash rules */
    if (dcp_headers_get(&m->headers, "x-mozilla-draft-info")) {
        m->assignment = DCP_ASSIGN_TRASH;
        return;
    }
    if (dcp_headers_get(&m->headers, "chat-edit") || dcp_headers_get(&m->headers, "chat-delete") ||
        dcp_headers_get(&m->headers, "iroh-node-addr")) {
        m->assignment = DCP_ASSIGN_TRASH;
        return;
    }
    const char *cc = dcp_headers_get(&m->headers, "chat-content");
    if (cc && (dcp_strcasecmp(cc, "call-accepted") == 0 || dcp_strcasecmp(cc, "call-ended") == 0)) {
        m->assignment = DCP_ASSIGN_TRASH;
        return;
    }
    if (dcp_strcasestr(m->content_type, "multipart/report")) {
        m->assignment = DCP_ASSIGN_TRASH;
        return;
    }
    bool is_sj = (dcp_headers_get(&m->headers, "secure-join") != NULL ||
                  dcp_headers_get(&m->headers, "secure-join-invitenumber") != NULL);
    if (!m->was_encrypted && !is_sj) {
        m->assignment = DCP_ASSIGN_TRASH;
        return;
    }
    /* Non-trash priority: (1) MailingListOrBroadcast, (2) Group, (3) Single */
    if (dcp_headers_get(&m->headers, "list-id") || dcp_headers_get(&m->headers, "chat-list-id")) {
        m->assignment = DCP_ASSIGN_MAILINGLIST;
        const char *lid = dcp_headers_get(&m->headers, "chat-list-id");
        if (!lid) lid = dcp_headers_get(&m->headers, "list-id");
        const char *lt = lid ? strrchr(lid, '<') : NULL;
        const char *gt = lt ? strchr(lt, '>') : NULL;
        if (lt && gt && gt > lt + 1) {
            size_t len = (size_t)(gt - lt - 1);
            if (len >= sizeof(m->assigned_grpid)) len = sizeof(m->assigned_grpid) - 1U;
            memcpy(m->assigned_grpid, lt + 1, len);
            m->assigned_grpid[len] = '\0';
        }
        return;
    }
    const char *prec = dcp_headers_get(&m->headers, "precedence");
    if (dcp_headers_get(&m->headers, "sender") && prec &&
        (dcp_strcasecmp(prec, "list") == 0 || dcp_strcasecmp(prec, "bulk") == 0)) {
        m->assignment = DCP_ASSIGN_MAILINGLIST;
        return;
    }
    const char *grpid = dcp_headers_get(&m->headers, "chat-group-id");
    if (grpid && dcp_validate_id(grpid)) {
        m->assignment = DCP_ASSIGN_GROUP;
        dcp_copy_str(m->assigned_grpid, sizeof(m->assigned_grpid), grpid);
        return;
    }
    m->assignment = DCP_ASSIGN_SINGLE;
}

dcp_status_t dcp_imf_parse(
    const char          *raw_rfc5322,
    int64_t              timestamp_rcvd,
    const char          *self_fpr,
    const dcp_keypair_t *known_keys,
    size_t               known_count,
    const char *const   *symm_passphrases,
    size_t               symm_pass_count,
    const char          *expected_symm_signer_fpr,
    dcp_parsed_mail_t   *out) {
    if (!raw_rfc5322 || !out) return DCP_ERR_INVALID_ARG;
    const char *body = NULL;
    dcp_status_t st = parse_header_block(raw_rfc5322, &body, &out->outer_headers);
    if (st != DCP_OK) return st;

    const char *outer_ct = dcp_headers_get(&out->outer_headers, "content-type");
    bool is_pgp_mime = (outer_ct && dcp_strcasestr(outer_ct, "multipart/encrypted") != NULL);

    dcp_header_list_t inner_headers;
    dcp_headers_init(&inner_headers);
    dcp_decrypt_result_t dec;
    dcp_decrypt_result_init(&dec);
    const char *eff_body = body;
    const char *eff_ct = outer_ct ? outer_ct : "text/plain; charset=utf-8";

    if (is_pgp_mime) {
        const char *armor = strstr(body, "-----BEGIN PGP MESSAGE-----");
        if (armor) {
            st = dcp_pgp_decrypt_asym(armor, self_fpr, known_keys, known_count, &dec);
            if (st != DCP_OK && symm_passphrases && symm_pass_count > 0) {
                dcp_decrypt_result_free(&dec);
                dcp_decrypt_result_init(&dec);
                st = dcp_pgp_decrypt_symm(armor, symm_passphrases, symm_pass_count,
                                          expected_symm_signer_fpr, known_keys, known_count, &dec);
            }
            if (st == DCP_OK && dec.plaintext.len > 0) {
                out->was_encrypted = dec.was_encrypted;
                out->valid_sig_count = dec.valid_sig_count;
                memcpy(out->signer_fprs, dec.signer_fprs, sizeof(out->signer_fprs));
                parse_header_block(dcp_buf_cstr(&dec.plaintext), &eff_body, &inner_headers);
                const char *ict = dcp_headers_get(&inner_headers, "content-type");
                if (ict) eff_ct = ict;
            }
        }
    }

    /* DCP-0005 merge_headers */
    char hp_val[32];
    bool inner_has_hp = (inner_headers.len > 0 && extract_param(eff_ct, "hp", hp_val, sizeof(hp_val)));
    out->has_hp = inner_has_hp;

    if (!inner_has_hp) {
        for (size_t i = 0; i < out->outer_headers.len; i++) {
            const char *k = out->outer_headers.items[i].name;
            const char *v = out->outer_headers.items[i].value;
            if (out->valid_sig_count > 0 &&
                (dcp_strcasecmp(k, "subject") == 0 || dcp_strcasecmp(k, "list-id") == 0)) {
                continue;
            }
            if (dcp_header_is_hidden(k)) continue;
            if (inner_headers.len > 0 && dcp_header_is_protected(k)) continue;
            dcp_headers_add(&out->headers, k, v);
        }
    }

    if (inner_headers.len > 0) {
        for (size_t i = 0; i < inner_headers.len; i++) {
            const char *k = inner_headers.items[i].name;
            const char *v = inner_headers.items[i].value;
            if (dcp_strcasecmp(k, "chat-disposition-notification-to") == 0) {
                out->wants_mdn = true; /* DCP-0005/0017: not inserted into header map */
                continue;
            }
            if (dcp_strcasecmp(k, "autocrypt-gossip") == 0) {
                if (out->was_encrypted && out->gossiped_count < 16U) {
                    if (dcp_aheader_parse(v, true, &out->gossiped_keys[out->gossiped_count]) == DCP_OK) {
                        out->gossiped_count++;
                    }
                }
                continue;
            }
            dcp_headers_add(&out->headers, k, v);
        }
    } else {
        dcp_remove_secured_headers(&out->headers, is_pgp_mime);
        dcp_headers_remove(&out->headers, "chat-disposition-notification-to");
    }

    const char *ac = dcp_headers_get(&out->headers, "autocrypt");
    if (ac && dcp_aheader_parse(ac, false, &out->autocrypt) == DCP_OK) {
        out->has_autocrypt = true;
    }

    const char *from_hdr = dcp_headers_get(&out->headers, "from");
    if (from_hdr) dcp_imf_extract_addr(from_hdr, out->from_addr, sizeof(out->from_addr));

    const char *mid_hdr = dcp_headers_get(&out->headers, "message-id");
    const char *ms_mid = dcp_headers_get(&out->outer_headers, "x-microsoft-original-message-id");
    if (inner_has_hp && mid_hdr) {
        dcp_imf_strip_angle_brackets(mid_hdr, out->message_id, sizeof(out->message_id));
    } else if (ms_mid) {
        dcp_imf_strip_angle_brackets(ms_mid, out->message_id, sizeof(out->message_id));
    } else if (mid_hdr) {
        dcp_imf_strip_angle_brackets(mid_hdr, out->message_id, sizeof(out->message_id));
    }

    const char *subj = dcp_headers_get(&out->headers, "subject");
    if (subj) dcp_copy_str(out->subject, sizeof(out->subject), subj);

    /* DCP-0009 / DCP-0030: clamp timestamp_sent <= timestamp_rcvd + 60 */
    out->timestamp_sent = timestamp_rcvd;
    const char *date_hdr = dcp_headers_get(&out->headers, "date");
    if (date_hdr && date_hdr[0]) {
        /* Note: RFC 2822 dates are produced by our own formatters; fallback is timestamp_rcvd */
        int d = 0, y = 0, hh = 0, mm = 0, ss = 0;
        char wday[8], mon[8];
        if (sscanf(date_hdr, "%3s, %d %3s %d %d:%d:%d", wday, &d, mon, &y, &hh, &mm, &ss) == 7) {
            static const char *MONS[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
            int m = 0;
            for (int i = 0; i < 12; i++) {
                if (dcp_strcasecmp(mon, MONS[i]) == 0) { m = i + 1; break; }
            }
            if (m > 0) {
                char iso[32];
                snprintf(iso, sizeof(iso), "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, hh, mm, ss);
                int64_t parsed = 0;
                if (dcp_parse_iso8601_utc(iso, &parsed)) {
                    int64_t limit = timestamp_rcvd + DCP_TIMESTAMP_SENT_TOLERANCE;
                    out->timestamp_sent = parsed > limit ? limit : parsed;
                }
            }
        }
    }

    dcp_copy_str(out->content_type, sizeof(out->content_type), eff_ct);
    if (dcp_strcasestr(eff_ct, "multipart/")) {
        parse_multipart_parts(eff_ct, eff_body, out);
    } else if (eff_body) {
        dcp_buf_append_str(&out->text_body, eff_body);
    }

    decide_chat_assignment(out);
    dcp_headers_free(&inner_headers);
    dcp_decrypt_result_free(&dec);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* DCP-0009 Body codecs                                                       */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_imf_escape_footer(const char *text, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!text) return DCP_OK;
    const char *p = text;
    bool line_start = true;
    while (*p) {
        if (line_start && strncmp(p, "-- ", 3U) == 0) {
            dcp_buf_append_str(out, "-\xE2\x80\x8B- ");
            p += 3U;
            line_start = false;
            continue;
        }
        char c = *p++;
        dcp_buf_append_char(out, c);
        line_start = (c == '\n');
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_imf_remove_footers(const char *text, bool keep_mailinglist_footer, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!text) return DCP_OK;
    if (keep_mailinglist_footer) {
        return dcp_buf_append_str(out, text);
    }
    const char *p = text;
    bool line_start = true;
    while (*p) {
        if (line_start && (strncmp(p, "-- \r\n", 5U) == 0 || strncmp(p, "-- \n", 4U) == 0 ||
                           strncmp(p, "--  \r\n", 6U) == 0 || strncmp(p, "--  \n", 5U) == 0 ||
                           strcmp(p, "-- ") == 0)) {
            break;
        }
        if (line_start && (strncmp(p, "--\r\n", 4U) == 0 || strncmp(p, "--\n", 3U) == 0)) {
            bool prev_blank = (out->len == 0) ||
                              (out->len >= 2U && out->data[out->len - 1U] == '\n' && out->data[out->len - 2U] == '\n') ||
                              (out->len >= 3U && out->data[out->len - 1U] == '\n' && out->data[out->len - 2U] == '\r' && out->data[out->len - 3U] == '\n');
            if (prev_blank) break;
        }
        char c = *p++;
        dcp_buf_append_char(out, c);
        line_start = (c == '\n');
    }
    while (out->len > 0 && (out->data[out->len - 1U] == '\n' || out->data[out->len - 1U] == '\r' || out->data[out->len - 1U] == ' ')) {
        out->len--;
        out->data[out->len] = '\0';
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_imf_strip_forward_header(const char *text, bool *is_forwarded, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (is_forwarded) *is_forwarded = false;
    if (!text) return DCP_OK;
    static const char MARK[] = "---------- Forwarded message ----------";
    if (strncmp(text, MARK, sizeof(MARK) - 1U) == 0) {
        const char *p = text + sizeof(MARK) - 1U;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
        if (dcp_strncasecmp(p, "From:", 5U) == 0) {
            const char *nl = strchr(p, '\n');
            if (nl) {
                p = nl + 1;
                while (*p == '\r' || *p == '\n') p++;
                if (is_forwarded) *is_forwarded = true;
                return dcp_buf_append_str(out, p);
            }
        }
    }
    return dcp_buf_append_str(out, text);
}

dcp_status_t dcp_imf_dehtml(const char *html, dcp_buf_t *out_plain) {
    dcp_buf_clear(out_plain);
    if (!html) return DCP_OK;
    bool in_tag = false;
    char href[512] = { 0 };
    dcp_buf_t tag;
    dcp_buf_init(&tag);
    for (const char *p = html; *p; p++) {
        if (*p == '<') {
            in_tag = true;
            dcp_buf_clear(&tag);
            continue;
        }
        if (in_tag) {
            if (*p == '>') {
                in_tag = false;
                const char *ts = dcp_buf_cstr(&tag);
                if (dcp_strcasecmp(ts, "b") == 0 || dcp_strcasecmp(ts, "/b") == 0 ||
                    dcp_strcasecmp(ts, "strong") == 0 || dcp_strcasecmp(ts, "/strong") == 0) {
                    dcp_buf_append_char(out_plain, '*');
                } else if (dcp_strcasecmp(ts, "i") == 0 || dcp_strcasecmp(ts, "/i") == 0 ||
                           dcp_strcasecmp(ts, "em") == 0 || dcp_strcasecmp(ts, "/em") == 0) {
                    dcp_buf_append_char(out_plain, '_');
                } else if (dcp_strncasecmp(ts, "a ", 2U) == 0) {
                    extract_param(ts + 2, "href", href, sizeof(href));
                    dcp_buf_append_char(out_plain, '[');
                } else if (dcp_strcasecmp(ts, "/a") == 0) {
                    dcp_buf_append_printf(out_plain, "](%s)", href);
                    href[0] = '\0';
                } else if (dcp_strncasecmp(ts, "br", 2U) == 0 || dcp_strcasecmp(ts, "/p") == 0) {
                    dcp_buf_append_char(out_plain, '\n');
                }
            } else {
                dcp_buf_append_char(&tag, *p);
            }
            continue;
        }
        if (strncmp(p, "&lt;", 4U) == 0) { dcp_buf_append_char(out_plain, '<'); p += 3; }
        else if (strncmp(p, "&gt;", 4U) == 0) { dcp_buf_append_char(out_plain, '>'); p += 3; }
        else if (strncmp(p, "&amp;", 5U) == 0) { dcp_buf_append_char(out_plain, '&'); p += 4; }
        else { dcp_buf_append_char(out_plain, *p); }
    }
    dcp_buf_free(&tag);
    return dcp_buf_reserve(out_plain, 0);
}

dcp_status_t dcp_imf_build_references(const char *parent_refs, const char *parent_mid, const char *own_mid, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!parent_mid || !parent_mid[0]) {
        if (own_mid && own_mid[0]) {
            char clean[256];
            dcp_imf_strip_angle_brackets(own_mid, clean, sizeof(clean));
            return dcp_buf_append_printf(out, "<%s>", clean);
        }
        return DCP_OK;
    }
    /* DCP-0009: up to last 2 parent References + parent_mid (max 3 total). */
    char tokens[16][256];
    size_t count = 0;
    if (parent_refs && parent_refs[0]) {
        const char *p = parent_refs;
        while (*p && count < 16U) {
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) break;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            char *tmp = dcp_strndup(s, (size_t)(p - s));
            if (tmp) {
                dcp_imf_strip_angle_brackets(tmp, tokens[count], sizeof(tokens[0]));
                free(tmp);
                if (tokens[count][0]) count++;
            }
        }
    }
    size_t start = count > 2U ? (count - 2U) : 0U;
    for (size_t i = start; i < count; i++) {
        dcp_buf_append_printf(out, "%s<%s>", out->len > 0 ? " " : "", tokens[i]);
    }
    char pm[256];
    dcp_imf_strip_angle_brackets(parent_mid, pm, sizeof(pm));
    return dcp_buf_append_printf(out, "%s<%s>", out->len > 0 ? " " : "", pm);
}

dcp_status_t dcp_imf_strip_subject_prefix(const char *subject, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!subject) return DCP_OK;
    const char *p = subject;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (dcp_strncasecmp(p, "re:", 3U) == 0 || dcp_strncasecmp(p, "fw:", 3U) == 0) {
            p += 3U;
        } else if (dcp_strncasecmp(p, "fwd:", 4U) == 0) {
            p += 4U;
        } else {
            break;
        }
    }
    return dcp_buf_append_str(out, p);
}
