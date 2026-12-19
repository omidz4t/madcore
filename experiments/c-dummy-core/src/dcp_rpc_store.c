/**
 * @file dcp_rpc_store.c
 * @brief Persistent account/chat/contact/message store, ZIP/WebXDC & vCard
 *        parsers, and JSON-RPC type serializers matching Delta Chat & DeltaGram.
 */
#define _POSIX_C_SOURCE 200809L

#include "dcp_jsonrpc.h"
#include "dcp_color.h"
#include "dcp_crypto.h"
#include "dcp_json.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

static void mkdir_p(const char *path) {
    char tmp[1024];
    dcp_copy_str(tmp, sizeof(tmp), path);
    size_t len = strlen(tmp);
    while (len > 1U && tmp[len - 1U] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0700);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0700);
}

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1U);
    if (p) memcpy(p, s, n + 1U);
    return p;
}

static void color_for_str(const char *s, char out_hex[16]) {
    uint32_t rgb = dcp_color_str_to_color(s && s[0] ? s : "unknown");
    snprintf(out_hex, 16U, "#%06x", (unsigned int)(rgb & 0xFFFFFFU));
}

static const char *chat_type_str(dcp_rpc_chat_type_t t) {
    switch (t) {
    case DCP_RPC_CHAT_SINGLE:        return "Single";
    case DCP_RPC_CHAT_GROUP:         return "Group";
    case DCP_RPC_CHAT_MAILINGLIST:   return "Mailinglist";
    case DCP_RPC_CHAT_OUT_BROADCAST: return "OutBroadcast";
    case DCP_RPC_CHAT_IN_BROADCAST:  return "InBroadcast";
    default:                         return "Single";
    }
}

static dcp_rpc_chat_type_t parse_chat_type(const char *s) {
    if (!s) return DCP_RPC_CHAT_SINGLE;
    if (strcmp(s, "Group") == 0) return DCP_RPC_CHAT_GROUP;
    if (strcmp(s, "Mailinglist") == 0) return DCP_RPC_CHAT_MAILINGLIST;
    if (strcmp(s, "OutBroadcast") == 0) return DCP_RPC_CHAT_OUT_BROADCAST;
    if (strcmp(s, "InBroadcast") == 0) return DCP_RPC_CHAT_IN_BROADCAST;
    return DCP_RPC_CHAT_SINGLE;
}

static const char *freshness_str(int64_t last_seen) {
    if (last_seen <= 0) return "Normal";
    int64_t now = (int64_t)time(NULL);
    if (now - last_seen < 10 * 60) return "RecentlySeen";
    if (now - last_seen > 7 * 86400) return "Old";
    return "Normal";
}

/* -------------------------------------------------------------------------- */
/* Event Queue                                                                */
/* -------------------------------------------------------------------------- */

void dcp_rpc_emit_event(dcp_rpc_server_t *srv, uint32_t ctx_id, const char *event_json) {
    if (!srv || !event_json) return;
    pthread_mutex_lock(&srv->ev_mu);
    if (srv->ev_count == DCP_RPC_MAX_EVENTS) {
        /* Drop oldest event on overflow */
        srv->ev_head = (srv->ev_head + 1U) % DCP_RPC_MAX_EVENTS;
        srv->ev_count--;
    }
    dcp_rpc_event_t *slot = &srv->ev_ring[srv->ev_tail];
    slot->context_id = ctx_id;
    dcp_copy_str(slot->json_payload, sizeof(slot->json_payload), event_json);
    srv->ev_tail = (srv->ev_tail + 1U) % DCP_RPC_MAX_EVENTS;
    srv->ev_count++;
    pthread_cond_broadcast(&srv->ev_cv);
    pthread_mutex_unlock(&srv->ev_mu);
}

/* -------------------------------------------------------------------------- */
/* Account & Entity Helpers                                                   */
/* -------------------------------------------------------------------------- */

dcp_rpc_account_t *dcp_rpc_find_account(dcp_rpc_server_t *srv, uint32_t id) {
    for (size_t i = 0; i < srv->account_count; i++) {
        if (srv->accounts[i] && srv->accounts[i]->active && srv->accounts[i]->id == id) {
            return srv->accounts[i];
        }
    }
    return NULL;
}

dcp_rpc_account_t *dcp_rpc_create_account(dcp_rpc_server_t *srv, uint32_t forced_id) {
    if (srv->account_count >= DCP_RPC_MAX_ACCOUNTS) return NULL;
    dcp_rpc_account_t *acc = (dcp_rpc_account_t *)calloc(1U, sizeof(dcp_rpc_account_t));
    if (!acc) return NULL;
    acc->id = forced_id ? forced_id : srv->next_account_id++;
    if (acc->id >= srv->next_account_id) srv->next_account_id = acc->id + 1U;
    acc->active = true;
    acc->next_contact_id = 10U;
    acc->next_chat_id = 10U;
    acc->next_msg_id = 10U;
    srv->accounts[srv->account_count++] = acc;
    if (srv->selected_account_id == 0U) srv->selected_account_id = acc->id;
    dcp_rpc_ensure_account_dirs(srv, acc->id, NULL, 0U);
    return acc;
}

void dcp_rpc_account_free(dcp_rpc_account_t *acc) {
    if (!acc) return;
    if (acc->has_key) dcp_pgp_keypair_free(&acc->self_key);
    for (size_t i = 0; i < acc->contact_count; i++) {
        dcp_buf_free(&acc->contacts[i].pubkey_b64);
    }
    for (size_t i = 0; i < acc->msg_count; i++) {
        free(acc->msgs[i].text);
        free(acc->msgs[i].html);
        free(acc->msgs[i].vcard_key_b64);
        free(acc->msgs[i].vcard_photo_b64);
        free(acc->msgs[i].webxdc_updates);
    }
    free(acc);
}

const char *dcp_rpc_get_cfg(const dcp_rpc_account_t *acc, const char *key) {
    if (!acc || !key) return NULL;
    for (size_t i = 0; i < acc->config_count; i++) {
        if (strcmp(acc->configs[i].key, key) == 0) return acc->configs[i].val;
    }
    return NULL;
}

void dcp_rpc_set_cfg(dcp_rpc_account_t *acc, const char *key, const char *val) {
    if (!acc || !key) return;
    for (size_t i = 0; i < acc->config_count; i++) {
        if (strcmp(acc->configs[i].key, key) == 0) {
            if (!val) {
                memmove(&acc->configs[i], &acc->configs[i + 1U],
                        (acc->config_count - i - 1U) * sizeof(dcp_rpc_kv_t));
                acc->config_count--;
            } else {
                dcp_copy_str(acc->configs[i].val, sizeof(acc->configs[i].val), val);
            }
            return;
        }
    }
    if (val && acc->config_count < DCP_RPC_MAX_CONFIGS) {
        dcp_copy_str(acc->configs[acc->config_count].key, sizeof(acc->configs[0].key), key);
        dcp_copy_str(acc->configs[acc->config_count].val, sizeof(acc->configs[0].val), val);
        acc->config_count++;
    }
}

void dcp_rpc_ensure_account_dirs(const dcp_rpc_server_t *srv, uint32_t acc_id, char *out_blob_dir, size_t cap) {
    char dir[768];
    snprintf(dir, sizeof(dir), "%s/acc-%u/blobs", srv->accounts_dir, acc_id);
    mkdir_p(dir);
    if (out_blob_dir && cap > 0U) dcp_copy_str(out_blob_dir, cap, dir);
}

dcp_rpc_contact_t *dcp_rpc_find_contact(dcp_rpc_account_t *acc, uint32_t id) {
    for (size_t i = 0; i < acc->contact_count; i++) {
        if (acc->contacts[i].id == id) return &acc->contacts[i];
    }
    return NULL;
}

dcp_rpc_contact_t *dcp_rpc_find_contact_by_addr(dcp_rpc_account_t *acc, const char *addr) {
    if (!addr || !addr[0]) return NULL;
    for (size_t i = 0; i < acc->contact_count; i++) {
        if (!acc->contacts[i].deleted && dcp_strcasecmp(acc->contacts[i].addr, addr) == 0) {
            return &acc->contacts[i];
        }
    }
    return NULL;
}

dcp_rpc_contact_t *dcp_rpc_upsert_contact(dcp_rpc_account_t *acc, const char *addr, const char *name, bool key_contact) {
    dcp_rpc_contact_t *c = dcp_rpc_find_contact_by_addr(acc, addr);
    if (c) {
        if (name && name[0]) dcp_copy_str(c->name, sizeof(c->name), name);
        if (key_contact) c->is_key_contact = true;
        c->deleted = false;
        return c;
    }
    if (acc->contact_count >= DCP_RPC_MAX_CONTACTS) return NULL;
    c = &acc->contacts[acc->contact_count++];
    memset(c, 0, sizeof(*c));
    c->id = acc->next_contact_id++;
    dcp_copy_str(c->addr, sizeof(c->addr), addr ? addr : "");
    if (name && name[0]) dcp_copy_str(c->name, sizeof(c->name), name);
    c->is_key_contact = key_contact;
    color_for_str(addr, c->color);
    dcp_buf_init(&c->pubkey_b64);
    return c;
}

dcp_rpc_chat_t *dcp_rpc_find_chat(dcp_rpc_account_t *acc, uint32_t id) {
    for (size_t i = 0; i < acc->chat_count; i++) {
        if (!acc->chats[i].deleted && acc->chats[i].id == id) return &acc->chats[i];
    }
    return NULL;
}

dcp_rpc_chat_t *dcp_rpc_find_dm_chat(dcp_rpc_account_t *acc, uint32_t contact_id) {
    for (size_t i = 0; i < acc->chat_count; i++) {
        dcp_rpc_chat_t *ch = &acc->chats[i];
        if (ch->deleted || ch->type != DCP_RPC_CHAT_SINGLE) continue;
        if (contact_id == 1U && ch->is_self_talk) return ch;
        if (contact_id == 5U && ch->is_device_talk) return ch;
        if (!ch->is_self_talk && !ch->is_device_talk && ch->member_count >= 1U && ch->members[0] == contact_id) {
            return ch;
        }
    }
    return NULL;
}

dcp_rpc_chat_t *dcp_rpc_find_chat_by_grpid(dcp_rpc_account_t *acc, const char *grpid) {
    if (!grpid || !grpid[0]) return NULL;
    for (size_t i = 0; i < acc->chat_count; i++) {
        if (!acc->chats[i].deleted && strcmp(acc->chats[i].grpid, grpid) == 0) {
            return &acc->chats[i];
        }
    }
    return NULL;
}

dcp_rpc_chat_t *dcp_rpc_create_chat(dcp_rpc_account_t *acc, dcp_rpc_chat_type_t type, const char *name) {
    if (acc->chat_count >= DCP_RPC_MAX_CHATS) return NULL;
    dcp_rpc_chat_t *ch = &acc->chats[acc->chat_count++];
    memset(ch, 0, sizeof(*ch));
    ch->id = acc->next_chat_id++;
    ch->type = type;
    dcp_copy_str(ch->name, sizeof(ch->name), name ? name : "");
    color_for_str(name && name[0] ? name : "chat", ch->color);
    ch->last_updated = (int64_t)time(NULL);
    ch->self_in_group = (type == DCP_RPC_CHAT_GROUP || type == DCP_RPC_CHAT_OUT_BROADCAST);
    return ch;
}

void dcp_rpc_ensure_device_chat(dcp_rpc_server_t *srv, dcp_rpc_account_t *acc) {
    (void)srv;
    if (dcp_rpc_find_dm_chat(acc, 5U)) return;
    dcp_rpc_chat_t *dev = dcp_rpc_create_chat(acc, DCP_RPC_CHAT_SINGLE, "Device messages");
    if (!dev) return;
    dev->is_device_talk = true;
    dev->is_encrypted = false;
    dev->members[0] = 5U;
    dev->member_count = 1U;
    dcp_rpc_msg_t *m = dcp_rpc_append_msg(acc, dev->id, 5U,
        "Welcome to the experimental C11 madcore JSON-RPC Core! "
        "OpenPGP RFC 9580 (Ed25519 + Curve25519 + AES-128-OCB) and TLS IMAPS/SMTPS are active.");
    if (m) m->state = 10U; /* InFresh */
}

dcp_rpc_msg_t *dcp_rpc_find_msg(dcp_rpc_account_t *acc, uint32_t id) {
    for (size_t i = 0; i < acc->msg_count; i++) {
        if (!acc->msgs[i].deleted && acc->msgs[i].id == id) return &acc->msgs[i];
    }
    return NULL;
}

dcp_rpc_msg_t *dcp_rpc_find_msg_by_mid(dcp_rpc_account_t *acc, const char *mid) {
    if (!mid || !mid[0]) return NULL;
    for (size_t i = 0; i < acc->msg_count; i++) {
        if (!acc->msgs[i].deleted && strcmp(acc->msgs[i].rfc724_mid, mid) == 0) {
            return &acc->msgs[i];
        }
    }
    return NULL;
}

dcp_rpc_msg_t *dcp_rpc_append_msg(dcp_rpc_account_t *acc, uint32_t chat_id, uint32_t from_id, const char *text) {
    if (acc->msg_count >= DCP_RPC_MAX_MSGS) return NULL;
    dcp_rpc_msg_t *m = &acc->msgs[acc->msg_count++];
    memset(m, 0, sizeof(*m));
    m->id = acc->next_msg_id++;
    m->chat_id = chat_id;
    m->from_id = from_id;
    m->text = dup_str(text ? text : "");
    dcp_copy_str(m->view_type, sizeof(m->view_type), "Text");
    dcp_copy_str(m->system_msg_type, sizeof(m->system_msg_type), "Unknown");
    m->timestamp = (int64_t)time(NULL);
    m->received_timestamp = (from_id == 1U) ? 0 : m->timestamp;
    m->state = (from_id == 1U) ? 28U : 10U; /* OutDelivered / InFresh */
    dcp_rpc_chat_t *ch = dcp_rpc_find_chat(acc, chat_id);
    if (ch) ch->last_updated = m->timestamp;
    return m;
}

/* -------------------------------------------------------------------------- */
/* Blob Copy, Viewtype Detection, vCard 4.0 & ZIP/WebXDC                      */
/* -------------------------------------------------------------------------- */

static bool ends_with_ci(const char *s, const char *suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    return sl >= fl && dcp_strcasecmp(s + sl - fl, suf) == 0;
}

void dcp_rpc_detect_viewtype(const char *path, char *out_vt, size_t vt_cap, char *out_mime, size_t mime_cap) {
    if (!path || !path[0]) {
        dcp_copy_str(out_vt, vt_cap, "Text");
        if (out_mime) out_mime[0] = '\0';
        return;
    }
    if (ends_with_ci(path, ".png"))       { dcp_copy_str(out_vt, vt_cap, "Image");  dcp_copy_str(out_mime, mime_cap, "image/png"); }
    else if (ends_with_ci(path, ".jpg") || ends_with_ci(path, ".jpeg")) { dcp_copy_str(out_vt, vt_cap, "Image"); dcp_copy_str(out_mime, mime_cap, "image/jpeg"); }
    else if (ends_with_ci(path, ".webp")) { dcp_copy_str(out_vt, vt_cap, "Image");  dcp_copy_str(out_mime, mime_cap, "image/webp"); }
    else if (ends_with_ci(path, ".gif"))  { dcp_copy_str(out_vt, vt_cap, "Gif");    dcp_copy_str(out_mime, mime_cap, "image/gif"); }
    else if (ends_with_ci(path, ".mp4") || ends_with_ci(path, ".webm")) { dcp_copy_str(out_vt, vt_cap, "Video"); dcp_copy_str(out_mime, mime_cap, "video/mp4"); }
    else if (ends_with_ci(path, ".mp3") || ends_with_ci(path, ".ogg") || ends_with_ci(path, ".wav") || ends_with_ci(path, ".aac")) {
        dcp_copy_str(out_vt, vt_cap, "Audio");
        dcp_copy_str(out_mime, mime_cap, "audio/ogg");
    } else if (ends_with_ci(path, ".xdc")) {
        dcp_copy_str(out_vt, vt_cap, "Webxdc");
        dcp_copy_str(out_mime, mime_cap, "application/octet-stream");
    } else if (ends_with_ci(path, ".vcf")) {
        dcp_copy_str(out_vt, vt_cap, "Vcard");
        dcp_copy_str(out_mime, mime_cap, "text/vcard");
    } else {
        dcp_copy_str(out_vt, vt_cap, "File");
        dcp_copy_str(out_mime, mime_cap, "application/octet-stream");
    }
}

bool dcp_rpc_copy_file_to_blobs(const dcp_rpc_server_t *srv, uint32_t acc_id, const char *src_path,
                                const char *opt_name, char *out_dest, size_t out_cap, uint64_t *out_bytes) {
    if (!src_path || !src_path[0]) return false;
    FILE *in = fopen(src_path, "rb");
    if (!in) return false;
    char blob_dir[768];
    dcp_rpc_ensure_account_dirs(srv, acc_id, blob_dir, sizeof(blob_dir));

    const char *base = (opt_name && opt_name[0]) ? opt_name : strrchr(src_path, '/');
    if (base && *base == '/') base++;
    if (!base || !*base) base = "file.bin";

    char clean_base[160];
    size_t bi = 0;
    for (const char *p = base; *p && bi + 1U < sizeof(clean_base); p++) {
        clean_base[bi++] = (*p == '/' || *p == '\\') ? '_' : *p;
    }
    clean_base[bi] = '\0';

    char dest[1024];
    snprintf(dest, sizeof(dest), "%s/%s", blob_dir, clean_base);
    /* Avoid clobbering existing distinct file */
    if (strcmp(dest, src_path) != 0) {
        struct stat st;
        if (stat(dest, &st) == 0) {
            snprintf(dest, sizeof(dest), "%s/%lld-%s", blob_dir, (long long)time(NULL), clean_base);
        }
        FILE *out = fopen(dest, "wb");
        if (!out) { fclose(in); return false; }
        uint8_t buf[8192];
        size_t n;
        uint64_t total = 0;
        while ((n = fread(buf, 1U, sizeof(buf), in)) > 0U) {
            if (fwrite(buf, 1U, n, out) != n) { fclose(in); fclose(out); return false; }
            total += n;
        }
        fclose(out);
        if (out_bytes) *out_bytes = total;
    } else {
        fseek(in, 0, SEEK_END);
        long sz = ftell(in);
        if (out_bytes) *out_bytes = (sz > 0) ? (uint64_t)sz : 0U;
    }
    fclose(in);
    dcp_copy_str(out_dest, out_cap, dest);
    return true;
}

bool dcp_rpc_parse_vcard_str(const char *vcard, char *addr, size_t acap, char *name, size_t ncap,
                             char **out_key_b64, char **out_photo_b64, int64_t *out_ts) {
    if (!vcard) return false;
    addr[0] = '\0';
    name[0] = '\0';
    if (out_key_b64) *out_key_b64 = NULL;
    if (out_photo_b64) *out_photo_b64 = NULL;
    if (out_ts) *out_ts = 0;

    /* Unfold CRLF/LF + space/tab */
    dcp_buf_t unf;
    dcp_buf_init(&unf);
    for (size_t i = 0; vcard[i]; i++) {
        if (vcard[i] == '\r' && vcard[i + 1U] == '\n' && (vcard[i + 2U] == ' ' || vcard[i + 2U] == '\t')) {
            i += 2U;
            continue;
        }
        if (vcard[i] == '\n' && (vcard[i + 1U] == ' ' || vcard[i + 1U] == '\t')) {
            i += 1U;
            continue;
        }
        dcp_buf_append_char(&unf, vcard[i]);
    }

    const char *p = dcp_buf_cstr(&unf);
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        while (len > 0U && p[len - 1U] == '\r') len--;
        if (len > 0U) {
            const char *colon = (const char *)memchr(p, ':', len);
            if (colon) {
                size_t klen = (size_t)(colon - p);
                const char *val = colon + 1;
                size_t vlen = len - klen - 1U;
                if (klen >= 5U && dcp_strncasecmp(p, "EMAIL", 5U) == 0 && addr[0] == '\0') {
                    size_t n = vlen < acap - 1U ? vlen : acap - 1U;
                    memcpy(addr, val, n);
                    addr[n] = '\0';
                } else if (klen >= 2U && dcp_strncasecmp(p, "FN", 2U) == 0 && (klen == 2U || p[2] == ';')) {
                    size_t n = vlen < ncap - 1U ? vlen : ncap - 1U;
                    memcpy(name, val, n);
                    name[n] = '\0';
                } else if (klen >= 3U && dcp_strncasecmp(p, "KEY", 3U) == 0 && out_key_b64) {
                    const char *b64 = dcp_strcasestr(val, "base64,");
                    if (b64) b64 += 7;
                    else {
                        b64 = dcp_strcasestr(val, "base64\\,");
                        if (b64) b64 += 8;
                        else b64 = val;
                    }
                    size_t bl = (size_t)((val + vlen) - b64);
                    char *s = (char *)malloc(bl + 1U);
                    if (s) { memcpy(s, b64, bl); s[bl] = '\0'; free(*out_key_b64); *out_key_b64 = s; }
                } else if (klen >= 5U && dcp_strncasecmp(p, "PHOTO", 5U) == 0 && out_photo_b64) {
                    const char *b64 = dcp_strcasestr(val, "base64\\,");
                    if (b64) b64 += 8;
                    else {
                        b64 = dcp_strcasestr(val, "base64,");
                        if (b64) b64 += 7;
                        else b64 = val;
                    }
                    size_t bl = (size_t)((val + vlen) - b64);
                    char *s = (char *)malloc(bl + 1U);
                    if (s) { memcpy(s, b64, bl); s[bl] = '\0'; free(*out_photo_b64); *out_photo_b64 = s; }
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    dcp_buf_free(&unf);
    return addr[0] != '\0';
}

static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool dcp_rpc_read_zip_entry(const char *zip_path, const char *entry_name, dcp_buf_t *out_data) {
    if (!zip_path || !entry_name || !out_data) return false;
    dcp_buf_clear(out_data);
    FILE *f = fopen(zip_path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    if (fsz < 22 || fsz > 16 * 1024 * 1024) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
    if (!buf) { fclose(f); return false; }
    size_t nr = fread(buf, 1U, (size_t)fsz, f);
    fclose(f);
    if (nr != (size_t)fsz) { free(buf); return false; }

    /* Locate End of Central Directory (0x06054b50) */
    size_t len = (size_t)fsz;
    size_t eocd = SIZE_MAX;
    size_t min_off = (len > 65557U) ? (len - 65557U) : 0U;
    for (size_t i = len - 22U; ; i--) {
        if (rd_le32(buf + i) == 0x06054B50U) { eocd = i; break; }
        if (i == min_off) break;
    }
    if (eocd == SIZE_MAX) { free(buf); return false; }

    uint16_t entries = rd_le16(buf + eocd + 10U);
    uint32_t cd_off = rd_le32(buf + eocd + 16U);
    size_t pos = cd_off;
    bool found = false;

    for (uint16_t e = 0; e < entries && pos + 46U <= len; e++) {
        if (rd_le32(buf + pos) != 0x02014B50U) break;
        uint16_t method = rd_le16(buf + pos + 10U);
        uint32_t comp_sz = rd_le32(buf + pos + 20U);
        uint32_t uncomp_sz = rd_le32(buf + pos + 24U);
        uint16_t nlen = rd_le16(buf + pos + 28U);
        uint16_t xlen = rd_le16(buf + pos + 30U);
        uint16_t clen = rd_le16(buf + pos + 32U);
        uint32_t lfh_off = rd_le32(buf + pos + 42U);
        if (pos + 46U + nlen > len) break;

        if (nlen == strlen(entry_name) && memcmp(buf + pos + 46U, entry_name, nlen) == 0) {
            if (lfh_off + 30U <= len && rd_le32(buf + lfh_off) == 0x04034B50U) {
                uint16_t ln = rd_le16(buf + lfh_off + 26U);
                uint16_t lx = rd_le16(buf + lfh_off + 28U);
                size_t data_off = (size_t)lfh_off + 30U + ln + lx;
                if (data_off + comp_sz <= len) {
                    if (method == 0U) {
                        dcp_buf_append(out_data, buf + data_off, comp_sz);
                        found = true;
                    } else if (method == 8U) {
                        z_stream zs;
                        memset(&zs, 0, sizeof(zs));
                        if (inflateInit2(&zs, -15) == Z_OK) {
                            zs.next_in = buf + data_off;
                            zs.avail_in = comp_sz;
                            uint8_t tmp[4096];
                            int zrc = Z_OK;
                            while (zrc == Z_OK) {
                                zs.next_out = tmp;
                                zs.avail_out = sizeof(tmp);
                                zrc = inflate(&zs, Z_NO_FLUSH);
                                if (zs.avail_out < sizeof(tmp)) {
                                    dcp_buf_append(out_data, tmp, sizeof(tmp) - zs.avail_out);
                                }
                            }
                            inflateEnd(&zs);
                            found = (zrc == Z_STREAM_END || out_data->len == uncomp_sz);
                        }
                    }
                }
            }
            break;
        }
        pos += 46U + nlen + xlen + clen;
    }
    free(buf);
    return found;
}

void dcp_rpc_parse_webxdc_manifest(const char *zip_path, char *name, size_t ncap, char *icon, size_t icap,
                                   char *source_url, size_t scap) {
    name[0] = '\0';
    icon[0] = '\0';
    source_url[0] = '\0';
    dcp_buf_t mf;
    dcp_buf_init(&mf);
    if (dcp_rpc_read_zip_entry(zip_path, "manifest.toml", &mf)) {
        const char *p = dcp_buf_cstr(&mf);
        while (*p) {
            const char *nl = strchr(p, '\n');
            size_t ll = nl ? (size_t)(nl - p) : strlen(p);
            while (ll > 0U && p[ll - 1U] == '\r') ll--;
            const char *eq = (const char *)memchr(p, '=', ll);
            if (eq) {
                const char *ks = p;
                while (ks < eq && isspace((unsigned char)*ks)) ks++;
                const char *ke = eq;
                while (ke > ks && isspace((unsigned char)ke[-1])) ke--;
                const char *vs = eq + 1;
                const char *ve = p + ll;
                while (vs < ve && isspace((unsigned char)*vs)) vs++;
                while (ve > vs && isspace((unsigned char)ve[-1])) ve--;
                if (ve - vs >= 2 && (*vs == '"' || *vs == '\'') && ve[-1] == *vs) { vs++; ve--; }
                size_t kl = (size_t)(ke - ks), vl = (size_t)(ve - vs);
                if (kl == 4U && memcmp(ks, "name", 4U) == 0 && vl < ncap) {
                    memcpy(name, vs, vl); name[vl] = '\0';
                } else if (kl == 15U && memcmp(ks, "source_code_url", 15U) == 0 && vl < scap) {
                    memcpy(source_url, vs, vl); source_url[vl] = '\0';
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    dcp_buf_free(&mf);

    dcp_buf_t test;
    dcp_buf_init(&test);
    if (dcp_rpc_read_zip_entry(zip_path, "icon.png", &test)) dcp_copy_str(icon, icap, "icon.png");
    else if (dcp_rpc_read_zip_entry(zip_path, "icon.jpg", &test)) dcp_copy_str(icon, icap, "icon.jpg");
    dcp_buf_free(&test);
}

/* -------------------------------------------------------------------------- */
/* JSON Serializers (Exact Delta Chat / DeltaGram JSON-RPC schemas)           */
/* -------------------------------------------------------------------------- */

static void ser_opt_str(dcp_buf_t *out, const char *s) {
    if (s && s[0]) dcp_json_write_str(out, s);
    else dcp_buf_append_str(out, "null");
}

void dcp_rpc_ser_account(const dcp_rpc_account_t *acc, dcp_buf_t *out) {
    if (!acc->configured) {
        dcp_buf_append_printf(out, "{\"kind\":\"Unconfigured\",\"id\":%u}", acc->id);
        return;
    }
    const char *dn = dcp_rpc_get_cfg(acc, "displayname");
    const char *av = dcp_rpc_get_cfg(acc, "selfavatar");
    const char *pt = dcp_rpc_get_cfg(acc, "private_tag");
    const char *addr = (acc->transport_count > 0U) ? acc->transports[0].addr : dcp_rpc_get_cfg(acc, "configured_addr");
    char col[16];
    color_for_str(addr ? addr : "self", col);

    dcp_buf_append_printf(out, "{\"kind\":\"Configured\",\"id\":%u,\"displayName\":", acc->id);
    ser_opt_str(out, dn);
    dcp_buf_append_str(out, ",\"profileImage\":");
    ser_opt_str(out, av);
    dcp_buf_append_str(out, ",\"color\":");
    dcp_json_write_str(out, col);
    dcp_buf_append_str(out, ",\"privateTag\":");
    ser_opt_str(out, pt);
    dcp_buf_append_char(out, '}');
}

void dcp_rpc_ser_contact(const dcp_rpc_account_t *acc, uint32_t contact_id, dcp_buf_t *out) {
    if (contact_id == 1U) {
        const char *addr = (acc->transport_count > 0U) ? acc->transports[0].addr : dcp_rpc_get_cfg(acc, "configured_addr");
        const char *dn = dcp_rpc_get_cfg(acc, "displayname");
        const char *st = dcp_rpc_get_cfg(acc, "selfstatus");
        const char *av = dcp_rpc_get_cfg(acc, "selfavatar");
        char col[16];
        color_for_str(addr ? addr : "self", col);
        dcp_buf_append_str(out, "{\"id\":1,\"address\":");
        dcp_json_write_str(out, addr ? addr : "");
        dcp_buf_append_str(out, ",\"name\":");
        dcp_json_write_str(out, (dn && dn[0]) ? dn : "Me");
        dcp_buf_append_str(out, ",\"authName\":");
        dcp_json_write_str(out, dn ? dn : "");
        dcp_buf_append_str(out, ",\"displayName\":");
        dcp_json_write_str(out, (dn && dn[0]) ? dn : "Me");
        dcp_buf_append_str(out, ",\"status\":");
        dcp_json_write_str(out, st ? st : "");
        dcp_buf_append_str(out, ",\"color\":");
        dcp_json_write_str(out, col);
        dcp_buf_append_str(out, ",\"profileImage\":");
        ser_opt_str(out, av);
        dcp_buf_append_str(out, ",\"isBlocked\":false,\"isKeyContact\":true,\"e2eeAvail\":true,\"lastSeen\":0,\"freshness\":\"Normal\",\"isBot\":false}");
        return;
    }
    if (contact_id == 2U || contact_id == 5U) {
        const char *nm = (contact_id == 5U) ? "Device messages" : "Info";
        dcp_buf_append_printf(out,
            "{\"id\":%u,\"address\":\"device@localhost\",\"name\":\"%s\",\"authName\":\"\",\"displayName\":\"%s\","
            "\"status\":\"\",\"color\":\"#505050\",\"profileImage\":null,\"isBlocked\":false,"
            "\"isKeyContact\":false,\"e2eeAvail\":false,\"lastSeen\":0,\"freshness\":\"Normal\",\"isBot\":false}",
            contact_id, nm, nm);
        return;
    }
    const dcp_rpc_contact_t *c = NULL;
    for (size_t i = 0; i < acc->contact_count; i++) {
        if (acc->contacts[i].id == contact_id) { c = &acc->contacts[i]; break; }
    }
    if (!c) {
        dcp_buf_append_printf(out,
            "{\"id\":%u,\"address\":\"\",\"name\":\"\",\"authName\":\"\",\"displayName\":\"Unknown\","
            "\"status\":\"\",\"color\":\"#808080\",\"profileImage\":null,\"isBlocked\":false,"
            "\"isKeyContact\":false,\"e2eeAvail\":false,\"lastSeen\":0,\"freshness\":\"Normal\",\"isBot\":false}",
            contact_id);
        return;
    }
    const char *disp = c->name[0] ? c->name : (c->auth_name[0] ? c->auth_name : c->addr);
    dcp_buf_append_printf(out, "{\"id\":%u,\"address\":", c->id);
    dcp_json_write_str(out, c->addr);
    dcp_buf_append_str(out, ",\"name\":");
    dcp_json_write_str(out, c->name);
    dcp_buf_append_str(out, ",\"authName\":");
    dcp_json_write_str(out, c->auth_name);
    dcp_buf_append_str(out, ",\"displayName\":");
    dcp_json_write_str(out, disp);
    dcp_buf_append_str(out, ",\"status\":");
    dcp_json_write_str(out, c->status);
    dcp_buf_append_str(out, ",\"color\":");
    dcp_json_write_str(out, c->color[0] ? c->color : "#4060c0");
    dcp_buf_append_str(out, ",\"profileImage\":");
    ser_opt_str(out, c->profile_image);
    dcp_buf_append_printf(out,
        ",\"isBlocked\":%s,\"isKeyContact\":%s,\"e2eeAvail\":%s,\"lastSeen\":%" PRId64 ",\"freshness\":\"%s\",\"isBot\":false}",
        c->blocked ? "true" : "false",
        c->is_key_contact ? "true" : "false",
        c->has_pubkey ? "true" : "false",
        c->last_seen,
        freshness_str(c->last_seen));
}

static size_t count_fresh_msgs(const dcp_rpc_account_t *acc, uint32_t chat_id) {
    size_t n = 0;
    for (size_t i = 0; i < acc->msg_count; i++) {
        if (!acc->msgs[i].deleted && acc->msgs[i].chat_id == chat_id && acc->msgs[i].state == 10U) n++;
    }
    return n;
}

static bool chat_is_muted(const dcp_rpc_chat_t *ch) {
    if (ch->mute_until < 0) return true;
    if (ch->mute_until > 0 && ch->mute_until > (int64_t)time(NULL)) return true;
    return false;
}

static bool chat_can_send(const dcp_rpc_chat_t *ch) {
    if (ch->is_device_talk) return false;
    if (ch->type == DCP_RPC_CHAT_IN_BROADCAST) return false;
    if (ch->type == DCP_RPC_CHAT_GROUP && !ch->self_in_group) return false;
    if (ch->is_contact_request || ch->blocked) return false;
    return true;
}

void dcp_rpc_ser_full_chat(const dcp_rpc_account_t *acc, const dcp_rpc_chat_t *ch, dcp_buf_t *out) {
    int64_t ls = 0;
    if (ch->type == DCP_RPC_CHAT_SINGLE && !ch->is_self_talk && !ch->is_device_talk && ch->member_count > 0U) {
        for (size_t i = 0; i < acc->contact_count; i++) {
            if (acc->contacts[i].id == ch->members[0]) { ls = acc->contacts[i].last_seen; break; }
        }
    }
    dcp_buf_append_printf(out, "{\"id\":%u,\"name\":", ch->id);
    dcp_json_write_str(out, ch->name);
    dcp_buf_append_printf(out, ",\"isEncrypted\":%s,\"profileImage\":", ch->is_encrypted ? "true" : "false");
    ser_opt_str(out, ch->profile_image);
    dcp_buf_append_printf(out,
        ",\"archived\":%s,\"pinned\":%s,\"chatType\":\"%s\",\"isUnpromoted\":%s,\"isSelfTalk\":%s,\"contactIds\":[",
        ch->visibility == DCP_RPC_VIS_ARCHIVED ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_PINNED ? "true" : "false",
        chat_type_str(ch->type),
        ch->is_unpromoted ? "true" : "false",
        ch->is_self_talk ? "true" : "false");
    for (size_t i = 0; i < ch->member_count; i++) {
        if (i > 0U) dcp_buf_append_char(out, ',');
        dcp_buf_append_printf(out, "%u", ch->members[i]);
    }
    dcp_buf_append_str(out, "],\"pastContactIds\":[");
    for (size_t i = 0; i < ch->past_member_count; i++) {
        if (i > 0U) dcp_buf_append_char(out, ',');
        dcp_buf_append_printf(out, "%u", ch->past_members[i]);
    }
    dcp_buf_append_str(out, "],\"color\":");
    dcp_json_write_str(out, ch->color[0] ? ch->color : "#4060c0");
    dcp_buf_append_printf(out,
        ",\"freshMessageCounter\":%zu,\"isContactRequest\":%s,\"isDeviceChat\":%s,\"selfInGroup\":%s,"
        "\"isMuted\":%s,\"ephemeralTimer\":%u,\"canSend\":%s,\"freshness\":\"%s\",\"mailingListAddress\":null}",
        count_fresh_msgs(acc, ch->id),
        ch->is_contact_request ? "true" : "false",
        ch->is_device_talk ? "true" : "false",
        ch->self_in_group ? "true" : "false",
        chat_is_muted(ch) ? "true" : "false",
        ch->ephemeral_timer,
        chat_can_send(ch) ? "true" : "false",
        freshness_str(ls));
}

void dcp_rpc_ser_basic_chat(const dcp_rpc_account_t *acc, const dcp_rpc_chat_t *ch, dcp_buf_t *out) {
    (void)acc;
    dcp_buf_append_printf(out, "{\"id\":%u,\"name\":", ch->id);
    dcp_json_write_str(out, ch->name);
    dcp_buf_append_printf(out, ",\"isEncrypted\":%s,\"profileImage\":", ch->is_encrypted ? "true" : "false");
    ser_opt_str(out, ch->profile_image);
    dcp_buf_append_printf(out,
        ",\"archived\":%s,\"pinned\":%s,\"chatType\":\"%s\",\"isUnpromoted\":%s,\"isSelfTalk\":%s,\"color\":",
        ch->visibility == DCP_RPC_VIS_ARCHIVED ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_PINNED ? "true" : "false",
        chat_type_str(ch->type),
        ch->is_unpromoted ? "true" : "false",
        ch->is_self_talk ? "true" : "false");
    dcp_json_write_str(out, ch->color[0] ? ch->color : "#4060c0");
    dcp_buf_append_printf(out,
        ",\"isContactRequest\":%s,\"isDeviceChat\":%s,\"isDeviceTalk\":%s,\"isMuted\":%s}",
        ch->is_contact_request ? "true" : "false",
        ch->is_device_talk ? "true" : "false",
        ch->is_device_talk ? "true" : "false",
        chat_is_muted(ch) ? "true" : "false");
}

void dcp_rpc_ser_chatlist_item(const dcp_rpc_account_t *acc, uint32_t chat_id, dcp_buf_t *out) {
    if (chat_id == 6U) {
        size_t archived_unread = 0;
        for (size_t i = 0; i < acc->chat_count; i++) {
            if (!acc->chats[i].deleted && acc->chats[i].visibility == DCP_RPC_VIS_ARCHIVED) {
                archived_unread += count_fresh_msgs(acc, acc->chats[i].id);
            }
        }
        dcp_buf_append_printf(out, "{\"kind\":\"ArchiveLink\",\"freshMessageCounter\":%zu}", archived_unread);
        return;
    }
    const dcp_rpc_chat_t *ch = NULL;
    for (size_t i = 0; i < acc->chat_count; i++) {
        if (!acc->chats[i].deleted && acc->chats[i].id == chat_id) { ch = &acc->chats[i]; break; }
    }
    if (!ch) {
        dcp_buf_append_printf(out, "{\"kind\":\"Error\",\"id\":%u,\"error\":\"Chat not found\"}", chat_id);
        return;
    }
    const dcp_rpc_msg_t *last = NULL;
    for (size_t i = acc->msg_count; i > 0U; i--) {
        if (!acc->msgs[i - 1U].deleted && acc->msgs[i - 1U].chat_id == chat_id) {
            last = &acc->msgs[i - 1U];
            break;
        }
    }
    const char *s1 = "";
    const char *s2 = "";
    uint32_t sstat = 0U;
    if (ch->has_draft) {
        s1 = "Draft";
        s2 = ch->draft_text;
        sstat = 22U;
    } else if (last) {
        if (last->from_id == 1U && !last->is_info) s1 = "Me";
        s2 = (last->text && last->text[0]) ? last->text : (last->file_name[0] ? last->file_name : last->view_type);
        sstat = last->state;
    }
    bool is_grp = (ch->type == DCP_RPC_CHAT_GROUP || ch->type == DCP_RPC_CHAT_OUT_BROADCAST || ch->type == DCP_RPC_CHAT_IN_BROADCAST);
    dcp_buf_append_printf(out, "{\"kind\":\"ChatListItem\",\"id\":%u,\"name\":", ch->id);
    dcp_json_write_str(out, ch->name);
    dcp_buf_append_str(out, ",\"avatarPath\":");
    ser_opt_str(out, ch->profile_image);
    dcp_buf_append_str(out, ",\"profileImage\":");
    ser_opt_str(out, ch->profile_image);
    dcp_buf_append_str(out, ",\"color\":");
    dcp_json_write_str(out, ch->color[0] ? ch->color : "#4060c0");
    dcp_buf_append_printf(out, ",\"chatType\":\"%s\",\"lastUpdated\":%" PRId64 ",\"summaryText1\":",
                          chat_type_str(ch->type), ch->last_updated);
    dcp_json_write_str(out, s1);
    dcp_buf_append_str(out, ",\"summaryText2\":");
    dcp_json_write_str(out, s2);
    dcp_buf_append_printf(out,
        ",\"summaryStatus\":%u,\"isEncrypted\":%s,\"isGroup\":%s,\"freshMessageCounter\":%zu,"
        "\"isSelfTalk\":%s,\"isDeviceTalk\":%s,\"isSendingLocation\":false,\"isSelfInGroup\":%s,"
        "\"isArchived\":%s,\"archived\":%s,\"isPinned\":%s,\"pinned\":%s,\"isMuted\":%s,"
        "\"isContactRequest\":%s,\"dmChatContact\":",
        sstat,
        ch->is_encrypted ? "true" : "false",
        is_grp ? "true" : "false",
        count_fresh_msgs(acc, ch->id),
        ch->is_self_talk ? "true" : "false",
        ch->is_device_talk ? "true" : "false",
        ch->self_in_group ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_ARCHIVED ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_ARCHIVED ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_PINNED ? "true" : "false",
        ch->visibility == DCP_RPC_VIS_PINNED ? "true" : "false",
        chat_is_muted(ch) ? "true" : "false",
        ch->is_contact_request ? "true" : "false");
    if (ch->type == DCP_RPC_CHAT_SINGLE && !ch->is_self_talk && !ch->is_device_talk && ch->member_count > 0U) {
        dcp_buf_append_printf(out, "%u", ch->members[0]);
    } else {
        dcp_buf_append_str(out, "null");
    }
    dcp_buf_append_str(out, ",\"freshness\":\"Normal\",\"lastMessageType\":");
    if (last) dcp_json_write_str(out, last->view_type);
    else dcp_buf_append_str(out, "null");
    dcp_buf_append_str(out, ",\"lastMessageId\":");
    if (last) dcp_buf_append_printf(out, "%u", last->id);
    else dcp_buf_append_str(out, "null");
    dcp_buf_append_char(out, '}');
}

void dcp_rpc_ser_reactions(const dcp_rpc_msg_t *m, dcp_buf_t *out) {
    if (!m || m->reaction_count == 0U) {
        dcp_buf_append_str(out, "null");
        return;
    }
    dcp_buf_append_str(out, "{\"reactionsByContact\":{");
    for (size_t i = 0; i < m->reaction_count; i++) {
        if (i > 0U) dcp_buf_append_char(out, ',');
        dcp_buf_append_printf(out, "\"%u\":[", m->reactions[i].contact_id);
        dcp_json_write_str(out, m->reactions[i].emoji);
        dcp_buf_append_char(out, ']');
    }
    dcp_buf_append_str(out, "},\"reactions\":[");
    /* Aggregate frequencies */
    char seen[DCP_RPC_MAX_REACTIONS][64];
    uint32_t counts[DCP_RPC_MAX_REACTIONS];
    bool from_self[DCP_RPC_MAX_REACTIONS];
    size_t ucnt = 0;
    for (size_t i = 0; i < m->reaction_count; i++) {
        size_t idx = SIZE_MAX;
        for (size_t j = 0; j < ucnt; j++) {
            if (strcmp(seen[j], m->reactions[i].emoji) == 0) { idx = j; break; }
        }
        if (idx == SIZE_MAX) {
            idx = ucnt++;
            dcp_copy_str(seen[idx], sizeof(seen[idx]), m->reactions[i].emoji);
            counts[idx] = 0;
            from_self[idx] = false;
        }
        counts[idx]++;
        if (m->reactions[i].contact_id == 1U) from_self[idx] = true;
    }
    for (size_t i = 0; i < ucnt; i++) {
        if (i > 0U) dcp_buf_append_char(out, ',');
        dcp_buf_append_str(out, "{\"emoji\":");
        dcp_json_write_str(out, seen[i]);
        dcp_buf_append_printf(out, ",\"count\":%u,\"isFromSelf\":%s}", counts[i], from_self[i] ? "true" : "false");
    }
    dcp_buf_append_str(out, "]}");
}

void dcp_rpc_ser_message(const dcp_rpc_account_t *acc, const dcp_rpc_msg_t *m, dcp_buf_t *out) {
    dcp_buf_append_printf(out, "{\"id\":%u,\"chatId\":%u,\"fromId\":%u,\"quote\":", m->id, m->chat_id, m->from_id);
    if (m->quote_msg_id > 0U) {
        const dcp_rpc_msg_t *qm = NULL;
        for (size_t i = 0; i < acc->msg_count; i++) {
            if (acc->msgs[i].id == m->quote_msg_id) { qm = &acc->msgs[i]; break; }
        }
        if (qm) {
            dcp_buf_append_str(out, "{\"kind\":\"WithMessage\",\"text\":");
            dcp_json_write_str(out, qm->text ? qm->text : "");
            dcp_buf_append_printf(out, ",\"messageId\":%u,\"chatId\":%u,\"authorDisplayName\":\"User\",\"authorDisplayColor\":\"#4060c0\",\"overrideSenderName\":null,\"image\":null,\"isForwarded\":false,\"viewType\":", qm->id, qm->chat_id);
            dcp_json_write_str(out, qm->view_type);
            dcp_buf_append_char(out, '}');
        } else {
            dcp_buf_append_str(out, "null");
        }
    } else if (m->quote_text[0]) {
        dcp_buf_append_str(out, "{\"kind\":\"JustText\",\"text\":");
        dcp_json_write_str(out, m->quote_text);
        dcp_buf_append_char(out, '}');
    } else {
        dcp_buf_append_str(out, "null");
    }
    dcp_buf_append_str(out, ",\"parentId\":");
    if (m->quote_msg_id > 0U) dcp_buf_append_printf(out, "%u", m->quote_msg_id);
    else dcp_buf_append_str(out, "null");
    dcp_buf_append_str(out, ",\"text\":");
    dcp_json_write_str(out, m->text ? m->text : "");
    dcp_buf_append_printf(out,
        ",\"isEdited\":%s,\"hasLocation\":%s,\"hasHtml\":%s,\"viewType\":",
        m->is_edited ? "true" : "false",
        m->has_location ? "true" : "false",
        (m->html && m->html[0]) ? "true" : "false");
    dcp_json_write_str(out, m->view_type);
    dcp_buf_append_printf(out, ",\"state\":%u,\"error\":", m->state);
    ser_opt_str(out, m->error);
    dcp_buf_append_printf(out,
        ",\"timestamp\":%" PRId64 ",\"sortTimestamp\":%" PRId64 ",\"receivedTimestamp\":%" PRId64 ",\"hasDeviatingTimestamp\":false,\"subject\":",
        m->timestamp, m->timestamp, m->received_timestamp);
    dcp_json_write_str(out, m->subject);
    dcp_buf_append_printf(out,
        ",\"showPadlock\":%s,\"isInfo\":%s,\"isForwarded\":%s,\"isBot\":false,\"systemMessageType\":",
        m->show_padlock ? "true" : "false",
        m->is_info ? "true" : "false",
        m->is_forwarded ? "true" : "false");
    dcp_json_write_str(out, m->system_msg_type);
    dcp_buf_append_str(out, ",\"infoContactId\":null,\"duration\":0,\"dimensionsHeight\":0,\"dimensionsWidth\":0,\"overrideSenderName\":");
    ser_opt_str(out, m->override_sender_name);
    dcp_buf_append_str(out, ",\"sender\":");
    dcp_rpc_ser_contact(acc, m->from_id, out);
    dcp_buf_append_str(out, ",\"file\":");
    ser_opt_str(out, m->file);
    dcp_buf_append_str(out, ",\"fileMime\":");
    ser_opt_str(out, m->file_mime);
    dcp_buf_append_printf(out, ",\"fileBytes\":%" PRIu64 ",\"fileName\":", m->file_bytes);
    ser_opt_str(out, m->file_name);
    dcp_buf_append_str(out, ",\"webxdcHref\":");
    ser_opt_str(out, m->webxdc_href);
    dcp_buf_append_printf(out, ",\"downloadState\":\"Done\",\"originalMsgId\":null,\"savedMessageId\":null,\"isPinned\":%s,\"reactions\":",
                          m->is_pinned ? "true" : "false");
    dcp_rpc_ser_reactions(m, out);
    dcp_buf_append_str(out, ",\"vcardContact\":");
    if (m->has_vcard) {
        dcp_buf_append_str(out, "{\"addr\":");
        dcp_json_write_str(out, m->vcard_addr);
        dcp_buf_append_str(out, ",\"displayName\":");
        dcp_json_write_str(out, m->vcard_name[0] ? m->vcard_name : m->vcard_addr);
        dcp_buf_append_str(out, ",\"key\":");
        ser_opt_str(out, m->vcard_key_b64);
        dcp_buf_append_str(out, ",\"profileImage\":");
        ser_opt_str(out, m->vcard_photo_b64);
        dcp_buf_append_str(out, ",\"color\":");
        dcp_json_write_str(out, m->vcard_color[0] ? m->vcard_color : "#4060c0");
        dcp_buf_append_printf(out, ",\"timestamp\":%" PRId64 "}", m->vcard_ts);
    } else {
        dcp_buf_append_str(out, "null");
    }
    dcp_buf_append_char(out, '}');
}

void dcp_rpc_ser_transport(const dcp_rpc_transport_t *t, dcp_buf_t *out) {
    dcp_buf_append_str(out, "{\"addr\":");
    dcp_json_write_str(out, t->addr);
    dcp_buf_append_str(out, ",\"password\":");
    dcp_json_write_str(out, t->password);
    dcp_buf_append_str(out, ",\"imapServer\":");
    ser_opt_str(out, t->imap_server);
    dcp_buf_append_printf(out, ",\"imapPort\":%u,\"imapFolder\":\"INBOX\",\"imapSecurity\":\"ssl\",\"imapUser\":",
                          t->imap_port ? t->imap_port : 993U);
    ser_opt_str(out, t->imap_user);
    dcp_buf_append_str(out, ",\"smtpServer\":");
    ser_opt_str(out, t->smtp_server);
    dcp_buf_append_printf(out, ",\"smtpPort\":%u,\"smtpSecurity\":\"ssl\",\"smtpUser\":",
                          t->smtp_port ? t->smtp_port : 465U);
    ser_opt_str(out, t->smtp_user);
    dcp_buf_append_str(out, ",\"smtpPassword\":");
    ser_opt_str(out, t->smtp_password);
    dcp_buf_append_str(out, ",\"certificateChecks\":\"automatic\"}");
}

/* -------------------------------------------------------------------------- */
/* Atomic Disk Persistence (JSON files inside DC_ACCOUNTS_PATH)               */
/* -------------------------------------------------------------------------- */

static void write_file_atomic(const char *path, const uint8_t *data, size_t len) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    if (len > 0U) (void)fwrite(data, 1U, len, f);
    fclose(f);
    (void)rename(tmp, path);
}

static char *read_whole_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz > 32 * 1024 * 1024) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1U);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1U, (size_t)sz, f);
    fclose(f);
    buf[nr] = '\0';
    return buf;
}

void dcp_rpc_save_index(const dcp_rpc_server_t *srv) {
    mkdir_p(srv->accounts_dir);
    dcp_buf_t b;
    dcp_buf_init(&b);
    dcp_buf_append_printf(&b, "{\"next_account_id\":%u,\"selected_account_id\":%u,\"accounts\":[",
                          srv->next_account_id, srv->selected_account_id);
    bool first = true;
    for (size_t i = 0; i < srv->account_count; i++) {
        if (!srv->accounts[i] || !srv->accounts[i]->active) continue;
        if (!first) dcp_buf_append_char(&b, ',');
        dcp_buf_append_printf(&b, "%u", srv->accounts[i]->id);
        first = false;
    }
    dcp_buf_append_str(&b, "]}");
    char path[768];
    snprintf(path, sizeof(path), "%s/accounts.json", srv->accounts_dir);
    write_file_atomic(path, b.data, b.len);
    dcp_buf_free(&b);
}

void dcp_rpc_save_account(const dcp_rpc_server_t *srv, const dcp_rpc_account_t *acc) {
    dcp_rpc_ensure_account_dirs(srv, acc->id, NULL, 0U);
    dcp_buf_t b;
    dcp_buf_init(&b);
    dcp_buf_append_printf(&b,
        "{\"id\":%u,\"configured\":%s,\"last_uid\":%u,\"next_contact_id\":%u,\"next_chat_id\":%u,\"next_msg_id\":%u",
        acc->id, acc->configured ? "true" : "false", acc->last_uid,
        acc->next_contact_id, acc->next_chat_id, acc->next_msg_id);

    /* Keypair */
    if (acc->has_key) {
        char phex[65], shex[65];
        dcp_hex_encode(acc->self_key.primary_priv, 32U, false, phex);
        dcp_hex_encode(acc->self_key.subkey_priv, 32U, false, shex);
        dcp_buf_t tpk64;
        dcp_buf_init(&tpk64);
        dcp_b64_encode(acc->self_key.tpk_bin.data, acc->self_key.tpk_bin.len, false, true, &tpk64);
        dcp_buf_append_str(&b, ",\"key\":{\"uid\":");
        dcp_json_write_str(&b, (const char *)acc->self_key.uid_addr);
        dcp_buf_append_str(&b, ",\"primary_priv\":");
        dcp_json_write_str(&b, phex);
        dcp_buf_append_str(&b, ",\"subkey_priv\":");
        dcp_json_write_str(&b, shex);
        dcp_buf_append_str(&b, ",\"tpk_b64\":");
        dcp_json_write_str(&b, dcp_buf_cstr(&tpk64));
        dcp_buf_append_char(&b, '}');
        dcp_buf_free(&tpk64);
    }

    /* Transports */
    dcp_buf_append_str(&b, ",\"transports\":[");
    for (size_t i = 0; i < acc->transport_count; i++) {
        if (i > 0U) dcp_buf_append_char(&b, ',');
        dcp_rpc_ser_transport(&acc->transports[i], &b);
    }
    dcp_buf_append_str(&b, "],\"configs\":{");
    for (size_t i = 0; i < acc->config_count; i++) {
        if (i > 0U) dcp_buf_append_char(&b, ',');
        dcp_json_write_str(&b, acc->configs[i].key);
        dcp_buf_append_char(&b, ':');
        dcp_json_write_str(&b, acc->configs[i].val);
    }

    /* Contacts */
    dcp_buf_append_str(&b, "},\"contacts\":[");
    for (size_t i = 0; i < acc->contact_count; i++) {
        const dcp_rpc_contact_t *c = &acc->contacts[i];
        if (i > 0U) dcp_buf_append_char(&b, ',');
        dcp_buf_append_printf(&b, "{\"id\":%u,\"addr\":", c->id);
        dcp_json_write_str(&b, c->addr);
        dcp_buf_append_str(&b, ",\"name\":");
        dcp_json_write_str(&b, c->name);
        dcp_buf_append_str(&b, ",\"auth_name\":");
        dcp_json_write_str(&b, c->auth_name);
        dcp_buf_append_str(&b, ",\"status\":");
        dcp_json_write_str(&b, c->status);
        dcp_buf_append_str(&b, ",\"profile_image\":");
        dcp_json_write_str(&b, c->profile_image);
        dcp_buf_append_printf(&b,
            ",\"blocked\":%s,\"key_contact\":%s,\"verified\":%s,\"deleted\":%s,\"last_seen\":%" PRId64 ",\"pubkey_b64\":",
            c->blocked ? "true" : "false", c->is_key_contact ? "true" : "false",
            c->verified ? "true" : "false", c->deleted ? "true" : "false", c->last_seen);
        dcp_json_write_str(&b, dcp_buf_cstr(&c->pubkey_b64));
        dcp_buf_append_char(&b, '}');
    }

    /* Chats */
    dcp_buf_append_str(&b, "],\"chats\":[");
    for (size_t i = 0; i < acc->chat_count; i++) {
        const dcp_rpc_chat_t *ch = &acc->chats[i];
        if (i > 0U) dcp_buf_append_char(&b, ',');
        dcp_buf_append_printf(&b, "{\"id\":%u,\"type\":\"%s\",\"vis\":%d,\"name\":",
                              ch->id, chat_type_str(ch->type), (int)ch->visibility);
        dcp_json_write_str(&b, ch->name);
        dcp_buf_append_str(&b, ",\"desc\":");
        dcp_json_write_str(&b, ch->description);
        dcp_buf_append_str(&b, ",\"grpid\":");
        dcp_json_write_str(&b, ch->grpid);
        dcp_buf_append_str(&b, ",\"img\":");
        dcp_json_write_str(&b, ch->profile_image);
        dcp_buf_append_printf(&b,
            ",\"enc\":%s,\"self\":%s,\"dev\":%s,\"req\":%s,\"blk\":%s,\"del\":%s,\"ingrp\":%s,"
            "\"mute\":%" PRId64 ",\"eph\":%u,\"upd\":%" PRId64 ",\"has_draft\":%s,\"draft_text\":",
            ch->is_encrypted ? "true" : "false", ch->is_self_talk ? "true" : "false",
            ch->is_device_talk ? "true" : "false", ch->is_contact_request ? "true" : "false",
            ch->blocked ? "true" : "false", ch->deleted ? "true" : "false",
            ch->self_in_group ? "true" : "false", ch->mute_until, ch->ephemeral_timer,
            ch->last_updated, ch->has_draft ? "true" : "false");
        dcp_json_write_str(&b, ch->draft_text);
        dcp_buf_append_str(&b, ",\"members\":[");
        for (size_t j = 0; j < ch->member_count; j++) {
            if (j > 0U) dcp_buf_append_char(&b, ',');
            dcp_buf_append_printf(&b, "%u", ch->members[j]);
        }
        dcp_buf_append_str(&b, "]}");
    }

    /* Messages */
    dcp_buf_append_str(&b, "],\"msgs\":[");
    for (size_t i = 0; i < acc->msg_count; i++) {
        const dcp_rpc_msg_t *m = &acc->msgs[i];
        if (i > 0U) dcp_buf_append_char(&b, ',');
        dcp_buf_append_printf(&b, "{\"id\":%u,\"chat_id\":%u,\"from_id\":%u,\"mid\":", m->id, m->chat_id, m->from_id);
        dcp_json_write_str(&b, m->rfc724_mid);
        dcp_buf_append_str(&b, ",\"vt\":");
        dcp_json_write_str(&b, m->view_type);
        dcp_buf_append_printf(&b, ",\"state\":%u,\"text\":", m->state);
        dcp_json_write_str(&b, m->text ? m->text : "");
        dcp_buf_append_str(&b, ",\"file\":");
        dcp_json_write_str(&b, m->file);
        dcp_buf_append_str(&b, ",\"mime\":");
        dcp_json_write_str(&b, m->file_mime);
        dcp_buf_append_str(&b, ",\"fname\":");
        dcp_json_write_str(&b, m->file_name);
        dcp_buf_append_printf(&b,
            ",\"fbytes\":%" PRIu64 ",\"edited\":%s,\"info\":%s,\"padlock\":%s,\"del\":%s,\"ts\":%" PRId64 ",\"rts\":%" PRId64 ",\"rr\":%u,\"ws\":",
            m->file_bytes, m->is_edited ? "true" : "false", m->is_info ? "true" : "false",
            m->show_padlock ? "true" : "false", m->deleted ? "true" : "false",
            m->timestamp, m->received_timestamp, m->read_receipt_count);
        dcp_json_write_str(&b, m->webxdc_summary);
        dcp_buf_append_str(&b, ",\"reactions\":[");
        for (size_t j = 0; j < m->reaction_count; j++) {
            if (j > 0U) dcp_buf_append_char(&b, ',');
            dcp_buf_append_printf(&b, "{\"c\":%u,\"e\":", m->reactions[j].contact_id);
            dcp_json_write_str(&b, m->reactions[j].emoji);
            dcp_buf_append_char(&b, '}');
        }
        dcp_buf_append_str(&b, "]}");
    }
    dcp_buf_append_str(&b, "]}");

    char path[768];
    snprintf(path, sizeof(path), "%s/acc-%u/state.json", srv->accounts_dir, acc->id);
    write_file_atomic(path, b.data, b.len);
    dcp_buf_free(&b);
}

static bool hex_decode_32(const char *hex, uint8_t out[32]) {
    if (!hex || strlen(hex) != 64U) return false;
    for (int i = 0; i < 32; i++) {
        char pair[3] = { hex[i * 2], hex[i * 2 + 1], '\0' };
        out[i] = (uint8_t)strtoul(pair, NULL, 16);
    }
    return true;
}

static void load_account_file(dcp_rpc_server_t *srv, uint32_t acc_id) {
    char path[768];
    snprintf(path, sizeof(path), "%s/acc-%u/state.json", srv->accounts_dir, acc_id);
    char *raw = read_whole_file(path);
    dcp_rpc_account_t *acc = dcp_rpc_create_account(srv, acc_id);
    if (!acc) { free(raw); return; }
    if (!raw) return;

    dcp_json_val_t *root = NULL;
    if (dcp_json_parse(raw, &root) != DCP_OK || !root) { free(raw); return; }
    free(raw);

    int64_t v = 0;
    bool b = false;
    if (dcp_json_get_bool(root, "configured", &b)) acc->configured = b;
    if (dcp_json_get_i64(root, "last_uid", &v)) acc->last_uid = (uint32_t)v;
    if (dcp_json_get_i64(root, "next_contact_id", &v)) acc->next_contact_id = (uint32_t)v;
    if (dcp_json_get_i64(root, "next_chat_id", &v)) acc->next_chat_id = (uint32_t)v;
    if (dcp_json_get_i64(root, "next_msg_id", &v)) acc->next_msg_id = (uint32_t)v;

    const dcp_json_val_t *key = dcp_json_get(root, "key");
    if (key && key->type == DCP_JSON_OBJECT) {
        const char *uid = dcp_json_get_str(key, "uid");
        const char *pp = dcp_json_get_str(key, "primary_priv");
        const char *sp = dcp_json_get_str(key, "subkey_priv");
        const char *tpk = dcp_json_get_str(key, "tpk_b64");
        uint8_t p32[32], s32[32];
        if (uid && tpk && hex_decode_32(pp, p32) && hex_decode_32(sp, s32)) {
            dcp_buf_t bin;
            dcp_buf_init(&bin);
            if (dcp_b64_decode(tpk, strlen(tpk), false, &bin) == DCP_OK &&
                dcp_openpgp_keypair_load(uid, p32, s32, bin.data, bin.len, &acc->self_key) == DCP_OK) {
                acc->has_key = true;
            }
            dcp_buf_free(&bin);
        }
    }

    const dcp_json_val_t *trs = dcp_json_get(root, "transports");
    if (trs && trs->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < trs->u.arr.len && acc->transport_count < 4U; i++) {
            const dcp_json_val_t *tv = trs->u.arr.items[i];
            dcp_rpc_transport_t *t = &acc->transports[acc->transport_count++];
            memset(t, 0, sizeof(*t));
            const char *s;
            if ((s = dcp_json_get_str(tv, "addr"))) dcp_copy_str(t->addr, sizeof(t->addr), s);
            if ((s = dcp_json_get_str(tv, "password"))) dcp_copy_str(t->password, sizeof(t->password), s);
            if ((s = dcp_json_get_str(tv, "imapServer"))) dcp_copy_str(t->imap_server, sizeof(t->imap_server), s);
            if (dcp_json_get_i64(tv, "imapPort", &v)) t->imap_port = (uint16_t)v;
            if ((s = dcp_json_get_str(tv, "imapUser"))) dcp_copy_str(t->imap_user, sizeof(t->imap_user), s);
            if ((s = dcp_json_get_str(tv, "smtpServer"))) dcp_copy_str(t->smtp_server, sizeof(t->smtp_server), s);
            if (dcp_json_get_i64(tv, "smtpPort", &v)) t->smtp_port = (uint16_t)v;
            if ((s = dcp_json_get_str(tv, "smtpUser"))) dcp_copy_str(t->smtp_user, sizeof(t->smtp_user), s);
            if ((s = dcp_json_get_str(tv, "smtpPassword"))) dcp_copy_str(t->smtp_password, sizeof(t->smtp_password), s);
        }
    }

    const dcp_json_val_t *cfgs = dcp_json_get(root, "configs");
    if (cfgs && cfgs->type == DCP_JSON_OBJECT) {
        for (size_t i = 0; i < cfgs->u.obj.len; i++) {
            if (cfgs->u.obj.items[i].val && cfgs->u.obj.items[i].val->type == DCP_JSON_STRING) {
                dcp_rpc_set_cfg(acc, cfgs->u.obj.items[i].key, cfgs->u.obj.items[i].val->u.str);
            }
        }
    }

    const dcp_json_val_t *cts = dcp_json_get(root, "contacts");
    if (cts && cts->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < cts->u.arr.len && acc->contact_count < DCP_RPC_MAX_CONTACTS; i++) {
            const dcp_json_val_t *cv = cts->u.arr.items[i];
            dcp_rpc_contact_t *c = &acc->contacts[acc->contact_count++];
            memset(c, 0, sizeof(*c));
            dcp_buf_init(&c->pubkey_b64);
            if (dcp_json_get_i64(cv, "id", &v)) c->id = (uint32_t)v;
            const char *s;
            if ((s = dcp_json_get_str(cv, "addr"))) dcp_copy_str(c->addr, sizeof(c->addr), s);
            if ((s = dcp_json_get_str(cv, "name"))) dcp_copy_str(c->name, sizeof(c->name), s);
            if ((s = dcp_json_get_str(cv, "auth_name"))) dcp_copy_str(c->auth_name, sizeof(c->auth_name), s);
            if ((s = dcp_json_get_str(cv, "status"))) dcp_copy_str(c->status, sizeof(c->status), s);
            if ((s = dcp_json_get_str(cv, "profile_image"))) dcp_copy_str(c->profile_image, sizeof(c->profile_image), s);
            if (dcp_json_get_bool(cv, "blocked", &b)) c->blocked = b;
            if (dcp_json_get_bool(cv, "key_contact", &b)) c->is_key_contact = b;
            if (dcp_json_get_bool(cv, "verified", &b)) c->verified = b;
            if (dcp_json_get_bool(cv, "deleted", &b)) c->deleted = b;
            if (dcp_json_get_i64(cv, "last_seen", &v)) c->last_seen = v;
            color_for_str(c->addr, c->color);
            if ((s = dcp_json_get_str(cv, "pubkey_b64")) && s[0]) {
                dcp_buf_append_str(&c->pubkey_b64, s);
                if (dcp_openpgp_parse_autocrypt_key(s, &c->pubkey) == DCP_OK) c->has_pubkey = true;
            }
        }
    }

    const dcp_json_val_t *chs = dcp_json_get(root, "chats");
    if (chs && chs->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < chs->u.arr.len && acc->chat_count < DCP_RPC_MAX_CHATS; i++) {
            const dcp_json_val_t *cv = chs->u.arr.items[i];
            dcp_rpc_chat_t *ch = &acc->chats[acc->chat_count++];
            memset(ch, 0, sizeof(*ch));
            if (dcp_json_get_i64(cv, "id", &v)) ch->id = (uint32_t)v;
            ch->type = parse_chat_type(dcp_json_get_str(cv, "type"));
            if (dcp_json_get_i64(cv, "vis", &v)) ch->visibility = (dcp_rpc_chat_vis_t)v;
            const char *s;
            if ((s = dcp_json_get_str(cv, "name"))) dcp_copy_str(ch->name, sizeof(ch->name), s);
            if ((s = dcp_json_get_str(cv, "desc"))) dcp_copy_str(ch->description, sizeof(ch->description), s);
            if ((s = dcp_json_get_str(cv, "grpid"))) dcp_copy_str(ch->grpid, sizeof(ch->grpid), s);
            if ((s = dcp_json_get_str(cv, "img"))) dcp_copy_str(ch->profile_image, sizeof(ch->profile_image), s);
            if (dcp_json_get_bool(cv, "enc", &b)) ch->is_encrypted = b;
            if (dcp_json_get_bool(cv, "self", &b)) ch->is_self_talk = b;
            if (dcp_json_get_bool(cv, "dev", &b)) ch->is_device_talk = b;
            if (dcp_json_get_bool(cv, "req", &b)) ch->is_contact_request = b;
            if (dcp_json_get_bool(cv, "blk", &b)) ch->blocked = b;
            if (dcp_json_get_bool(cv, "del", &b)) ch->deleted = b;
            if (dcp_json_get_bool(cv, "ingrp", &b)) ch->self_in_group = b;
            if (dcp_json_get_i64(cv, "mute", &v)) ch->mute_until = v;
            if (dcp_json_get_i64(cv, "eph", &v)) ch->ephemeral_timer = (uint32_t)v;
            if (dcp_json_get_i64(cv, "upd", &v)) ch->last_updated = v;
            if (dcp_json_get_bool(cv, "has_draft", &b)) ch->has_draft = b;
            if ((s = dcp_json_get_str(cv, "draft_text"))) dcp_copy_str(ch->draft_text, sizeof(ch->draft_text), s);
            color_for_str(ch->name[0] ? ch->name : "chat", ch->color);
            const dcp_json_val_t *mems = dcp_json_get(cv, "members");
            if (mems && mems->type == DCP_JSON_ARRAY) {
                for (size_t j = 0; j < mems->u.arr.len && ch->member_count < DCP_RPC_MAX_MEMBERS; j++) {
                    if (mems->u.arr.items[j]->type == DCP_JSON_NUMBER) {
                        ch->members[ch->member_count++] = (uint32_t)mems->u.arr.items[j]->u.number;
                    }
                }
            }
        }
    }

    const dcp_json_val_t *msgs = dcp_json_get(root, "msgs");
    if (msgs && msgs->type == DCP_JSON_ARRAY) {
        for (size_t i = 0; i < msgs->u.arr.len && acc->msg_count < DCP_RPC_MAX_MSGS; i++) {
            const dcp_json_val_t *mv = msgs->u.arr.items[i];
            dcp_rpc_msg_t *m = &acc->msgs[acc->msg_count++];
            memset(m, 0, sizeof(*m));
            if (dcp_json_get_i64(mv, "id", &v)) m->id = (uint32_t)v;
            if (dcp_json_get_i64(mv, "chat_id", &v)) m->chat_id = (uint32_t)v;
            if (dcp_json_get_i64(mv, "from_id", &v)) m->from_id = (uint32_t)v;
            const char *s;
            if ((s = dcp_json_get_str(mv, "mid"))) dcp_copy_str(m->rfc724_mid, sizeof(m->rfc724_mid), s);
            if ((s = dcp_json_get_str(mv, "vt"))) dcp_copy_str(m->view_type, sizeof(m->view_type), s);
            else dcp_copy_str(m->view_type, sizeof(m->view_type), "Text");
            dcp_copy_str(m->system_msg_type, sizeof(m->system_msg_type), "Unknown");
            if (dcp_json_get_i64(mv, "state", &v)) m->state = (uint32_t)v;
            m->text = dup_str(dcp_json_get_str(mv, "text") ? dcp_json_get_str(mv, "text") : "");
            if ((s = dcp_json_get_str(mv, "file"))) dcp_copy_str(m->file, sizeof(m->file), s);
            if ((s = dcp_json_get_str(mv, "mime"))) dcp_copy_str(m->file_mime, sizeof(m->file_mime), s);
            if ((s = dcp_json_get_str(mv, "fname"))) dcp_copy_str(m->file_name, sizeof(m->file_name), s);
            if (dcp_json_get_i64(mv, "fbytes", &v)) m->file_bytes = (uint64_t)v;
            if (dcp_json_get_bool(mv, "edited", &b)) m->is_edited = b;
            if (dcp_json_get_bool(mv, "info", &b)) m->is_info = b;
            if (dcp_json_get_bool(mv, "padlock", &b)) m->show_padlock = b;
            if (dcp_json_get_bool(mv, "del", &b)) m->deleted = b;
            if (dcp_json_get_i64(mv, "ts", &v)) m->timestamp = v;
            if (dcp_json_get_i64(mv, "rts", &v)) m->received_timestamp = v;
            if (dcp_json_get_i64(mv, "rr", &v)) m->read_receipt_count = (uint32_t)v;
            if ((s = dcp_json_get_str(mv, "ws"))) dcp_copy_str(m->webxdc_summary, sizeof(m->webxdc_summary), s);
            const dcp_json_val_t *rs = dcp_json_get(mv, "reactions");
            if (rs && rs->type == DCP_JSON_ARRAY) {
                for (size_t j = 0; j < rs->u.arr.len && m->reaction_count < DCP_RPC_MAX_REACTIONS; j++) {
                    const dcp_json_val_t *rv = rs->u.arr.items[j];
                    int64_t cid = 0;
                    const char *em = dcp_json_get_str(rv, "e");
                    if (dcp_json_get_i64(rv, "c", &cid) && em) {
                        m->reactions[m->reaction_count].contact_id = (uint32_t)cid;
                        dcp_copy_str(m->reactions[m->reaction_count].emoji, sizeof(m->reactions[0].emoji), em);
                        m->reaction_count++;
                    }
                }
            }
        }
    }

    dcp_json_free(root);
}

void dcp_rpc_load_all(dcp_rpc_server_t *srv) {
    mkdir_p(srv->accounts_dir);
    char path[768];
    snprintf(path, sizeof(path), "%s/accounts.json", srv->accounts_dir);
    char *raw = read_whole_file(path);
    if (!raw) return;
    dcp_json_val_t *root = NULL;
    if (dcp_json_parse(raw, &root) == DCP_OK && root) {
        int64_t v = 0;
        if (dcp_json_get_i64(root, "next_account_id", &v) && v > 0) srv->next_account_id = (uint32_t)v;
        if (dcp_json_get_i64(root, "selected_account_id", &v)) srv->selected_account_id = (uint32_t)v;
        const dcp_json_val_t *accs = dcp_json_get(root, "accounts");
        if (accs && accs->type == DCP_JSON_ARRAY) {
            for (size_t i = 0; i < accs->u.arr.len; i++) {
                if (accs->u.arr.items[i]->type == DCP_JSON_NUMBER) {
                    load_account_file(srv, (uint32_t)accs->u.arr.items[i]->u.number);
                }
            }
        }
        dcp_json_free(root);
    }
    free(raw);
}
