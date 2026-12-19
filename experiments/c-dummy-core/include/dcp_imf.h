/**
 * @file dcp_imf.h
 * @brief DCP-0003 Autocrypt, DCP-0004 Autocrypt-Gossip, DCP-0005 Protected
 *        Headers (hcp_chat / HP-Outer), and DCP-0009 Chat-over-Email IMF/MIME
 *        parsing, rendering, footer escaping, forward detection, and dehtml.
 */
#ifndef DCP_IMF_H
#define DCP_IMF_H

#include "dcp_types.h"
#include "dcp_crypto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* DCP-0003: Autocrypt header                                                 */
/* -------------------------------------------------------------------------- */

typedef enum dcp_prefer_encrypt {
    DCP_PREFER_NOPREFERENCE = 0,
    DCP_PREFER_MUTUAL = 1
} dcp_prefer_encrypt_t;

typedef struct dcp_aheader {
    char                 addr[256];
    dcp_prefer_encrypt_t prefer_encrypt;
    dcp_keypair_t        key;
    bool                 has_prefer_encrypt;
} dcp_aheader_t;

dcp_status_t dcp_aheader_render(const dcp_aheader_t *ah, bool is_gossip, dcp_buf_t *out_value);
dcp_status_t dcp_aheader_parse(const char *value, bool is_gossip, dcp_aheader_t *out);

/* -------------------------------------------------------------------------- */
/* IMF Header list (case-insensitive, preserves order)                        */
/* -------------------------------------------------------------------------- */

typedef struct dcp_header {
    char *name;
    char *value;
} dcp_header_t;

typedef struct dcp_header_list {
    dcp_header_t *items;
    size_t        len;
    size_t        cap;
} dcp_header_list_t;

void         dcp_headers_init(dcp_header_list_t *list);
void         dcp_headers_free(dcp_header_list_t *list);
dcp_status_t dcp_headers_add(dcp_header_list_t *list, const char *name, const char *value);
dcp_status_t dcp_headers_set(dcp_header_list_t *list, const char *name, const char *value);
const char  *dcp_headers_get(const dcp_header_list_t *list, const char *name);
void         dcp_headers_remove(dcp_header_list_t *list, const char *name);

/* -------------------------------------------------------------------------- */
/* DCP-0005 / DCP-0009: Message envelope build & parse                        */
/* -------------------------------------------------------------------------- */

typedef struct dcp_mime_part {
    char      content_type[128];
    char      disposition[64];
    char      filename[256];
    dcp_buf_t data;
} dcp_mime_part_t;

typedef struct dcp_mail_build {
    char                 from_addr[256];
    char                 from_name[256];
    char                 to_header[1024];     /* inner To: header */
    char                 subject[512];
    char                 message_id[256];
    int64_t              date_ts;
    bool                 is_encrypted;
    bool                 hide_recipients;     /* To: "hidden-recipients": ; on inner too */
    bool                 attach_autocrypt;
    const dcp_aheader_t *autocrypt;
    const dcp_aheader_t *gossip;
    size_t               gossip_count;
    dcp_header_list_t    extra_headers;
    const char          *content_type;        /* defaults to text/plain; charset=utf-8 */
    const uint8_t       *body;
    size_t               body_len;
    dcp_mime_part_t     *parts;               /* optional multipart children */
    size_t               part_count;
    const char          *multipart_subtype;   /* e.g. "mixed", "report; report-type=..." */
    dcp_enc_options_t    enc_opt;
    dcp_rng_t           *rng;
} dcp_mail_build_t;

dcp_status_t dcp_imf_render(const dcp_mail_build_t *spec, dcp_buf_t *out_raw_rfc5322);

typedef enum dcp_chat_assignment {
    DCP_ASSIGN_TRASH = 0,
    DCP_ASSIGN_MAILINGLIST = 1,
    DCP_ASSIGN_GROUP = 2,
    DCP_ASSIGN_SINGLE = 3
} dcp_chat_assignment_t;

typedef struct dcp_parsed_mail {
    dcp_header_list_t    outer_headers;
    dcp_header_list_t    headers;             /* merged effective headers */
    char                 from_addr[256];
    char                 message_id[256];
    char                 subject[512];
    int64_t              timestamp_sent;      /* clamped to timestamp_rcvd + 60 */
    bool                 was_encrypted;
    bool                 has_hp;
    bool                 wants_mdn;
    bool                 has_autocrypt;
    dcp_aheader_t        autocrypt;
    dcp_aheader_t        gossiped_keys[16];
    size_t               gossiped_count;
    size_t               valid_sig_count;
    char                 signer_fprs[4][DCP_FPR_MAX_LEN + 1U];
    char                 content_type[256];
    dcp_buf_t            text_body;
    dcp_mime_part_t      parts[8];
    size_t               part_count;
    dcp_buf_t            mdn_report_body;
    dcp_chat_assignment_t assignment;
    char                 assigned_grpid[64];
} dcp_parsed_mail_t;

void         dcp_parsed_mail_init(dcp_parsed_mail_t *m);
void         dcp_parsed_mail_free(dcp_parsed_mail_t *m);

dcp_status_t dcp_imf_parse(
    const char          *raw_rfc5322,
    int64_t              timestamp_rcvd,
    const char          *self_fpr,
    const dcp_keypair_t *known_keys,
    size_t               known_count,
    const char *const   *symm_passphrases,
    size_t               symm_pass_count,
    const char          *expected_symm_signer_fpr,
    dcp_parsed_mail_t   *out);

/* DCP-0005 helper: remove_secured_headers(encrypted) */
void dcp_remove_secured_headers(dcp_header_list_t *headers, bool encrypted);

/* DCP-0009 codecs */
dcp_status_t dcp_imf_escape_footer(const char *text, dcp_buf_t *out);
dcp_status_t dcp_imf_remove_footers(const char *text, bool keep_mailinglist_footer, dcp_buf_t *out);
dcp_status_t dcp_imf_strip_forward_header(const char *text, bool *is_forwarded, dcp_buf_t *out);
dcp_status_t dcp_imf_dehtml(const char *html, dcp_buf_t *out_plain);
dcp_status_t dcp_imf_build_references(const char *parent_refs, const char *parent_mid, const char *own_mid, dcp_buf_t *out);
dcp_status_t dcp_imf_strip_subject_prefix(const char *subject, dcp_buf_t *out);
dcp_status_t dcp_imf_extract_addr(const char *raw_header, char *out_addr, size_t out_cap);
void         dcp_imf_strip_angle_brackets(const char *mid, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* DCP_IMF_H */
