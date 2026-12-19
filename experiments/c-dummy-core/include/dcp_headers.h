/**
 * @file dcp_headers.h
 * @brief DCP-0002 Wire Header Registry (all 66 HeaderDef entries from
 *        src/format/imf/headerdef.rs) plus DCP-0005 protection helpers.
 */
#ifndef DCP_HEADERS_H
#define DCP_HEADERS_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcp_header_def {
    const char *name;         /* lowercase kebab-case matching HeaderDef */
    const char *owner;        /* DCP-NNNN or RFC NNNN */
    bool        is_hidden;    /* DCP-0005 §5: chat-user-avatar, chat-group-avatar, chat-delete, chat-edit */
    bool        is_protected; /* DCP-0005: stripped from outer unprotected IMF */
} dcp_header_def_t;

/** Number of registered HeaderDef entries (matches docs/specs/registry.yml). */
size_t dcp_header_registry_count(void);

/** Access entry by index [0, dcp_header_registry_count()). */
const dcp_header_def_t *dcp_header_registry_get(size_t idx);

/** Case-insensitive lookup in HeaderDef registry. */
const dcp_header_def_t *dcp_header_find(const char *name);

/** DCP-0005: true if header must never appear on outer envelope. */
bool dcp_header_is_hidden(const char *name);

/** DCP-0005: true if header is protected (legacy outer stripping). */
bool dcp_header_is_protected(const char *name);

/** DCP-0005: true if header is mirrored in HP-Outer when present on outer. */
bool dcp_header_is_hp_outer_mirrored(const char *name);

/**
 * DCP-0002: validate Chat-Content token against the 9 registered tokens.
 */
bool dcp_is_valid_chat_content_token(const char *token);

#ifdef __cplusplus
}
#endif

#endif /* DCP_HEADERS_H */
