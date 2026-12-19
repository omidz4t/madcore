/**
 * @file dcp_headers.c
 * @brief Complete 66-entry HeaderDef registry synchronized with
 *        docs/specs/registry.yml and src/format/imf/headerdef.rs (DCP-0002).
 */
#include "dcp_headers.h"

#include <string.h>

static const dcp_header_def_t HEADER_REGISTRY[] = {
    { "additional-message-ids",           "DCP-0017",                  false, true  },
    { "authentication-results",           "RFC 8601",                  false, false },
    { "auto-submitted",                   "RFC 3834",                  false, true  },
    { "autocrypt",                        "DCP-0003",                  false, true  },
    { "autocrypt-gossip",                 "DCP-0004",                  false, true  },
    { "cc",                               "RFC 5322",                  false, true  },
    { "chat-broadcast-secret",            "DCP-0014",                  false, true  },
    { "chat-broadcast-states",            "DCP-0016",                  false, true  },
    { "chat-content",                     "DCP-0009",                  false, true  },
    { "chat-delete",                      "DCP-0015",                  true,  true  },
    { "chat-disposition-notification-to", "DCP-0017",                  false, true  },
    { "chat-duration",                    "DCP-0020",                  false, true  },
    { "chat-edit",                        "DCP-0015",                  true,  true  },
    { "chat-group-avatar",                "DCP-0013",                  true,  true  },
    { "chat-group-description",           "DCP-0013",                  false, true  },
    { "chat-group-description-changed",   "DCP-0013",                  false, true  },
    { "chat-group-description-timestamp", "DCP-0013",                  false, true  },
    { "chat-group-id",                    "DCP-0013",                  false, true  },
    { "chat-group-member-added",          "DCP-0013",                  false, true  },
    { "chat-group-member-added-fpr",      "DCP-0013",                  false, true  },
    { "chat-group-member-fpr",            "DCP-0013",                  false, true  },
    { "chat-group-member-removed",        "DCP-0013",                  false, true  },
    { "chat-group-member-removed-fpr",    "DCP-0013",                  false, true  },
    { "chat-group-member-timestamps",     "DCP-0013",                  false, true  },
    { "chat-group-name",                  "DCP-0013",                  false, true  },
    { "chat-group-name-changed",          "DCP-0013",                  false, true  },
    { "chat-group-name-timestamp",        "DCP-0013",                  false, true  },
    { "chat-group-past-members",          "DCP-0013",                  false, true  },
    { "chat-is-post-message",             "DCP-0019",                  false, false },
    { "chat-list-id",                     "DCP-0014",                  false, true  },
    { "chat-post-message-id",             "DCP-0019",                  false, true  },
    { "chat-post-message-metadata",       "DCP-0019",                  false, true  },
    { "chat-user-avatar",                 "DCP-0013",                  true,  true  },
    { "chat-version",                     "DCP-0009",                  false, true  },
    { "chat-voice-message",               "DCP-0020",                  false, true  },
    { "chat-webrtc-accepted",             "DCP-0027",                  false, true  },
    { "chat-webrtc-has-video-initially",  "DCP-0027",                  false, true  },
    { "chat-webrtc-room",                 "DCP-0027",                  false, true  },
    { "content-id",                       "RFC 2045",                  false, false },
    { "content-type",                     "RFC 2045",                  false, false },
    { "date",                             "RFC 5322",                  false, true  },
    { "disposition",                      "RFC 8098",                  false, false },
    { "ephemeral-timer",                  "DCP-0018",                  false, true  },
    { "from",                             "RFC 5322",                  false, true  },
    { "hp-outer",                         "DCP-0005",                  false, true  },
    { "in-reply-to",                      "RFC 5322",                  false, true  },
    { "iroh-gossip-topic",                "DCP-0026",                  false, true  },
    { "iroh-node-addr",                   "DCP-0026",                  false, true  },
    { "list-help",                        "RFC 2369",                  false, false },
    { "list-id",                          "RFC 2919",                  false, false },
    { "list-post",                        "RFC 2369",                  false, false },
    { "message-id",                       "RFC 5322",                  false, true  },
    { "original-message-id",              "RFC 8098",                  false, false },
    { "precedence",                       "RFC 3834",                  false, false },
    { "received",                         "RFC 5322",                  false, false },
    { "references",                       "RFC 5322",                  false, true  },
    { "secure-join",                      "DCP-0006",                  false, true  },
    { "secure-join-auth",                 "DCP-0006",                  false, true  },
    { "secure-join-fingerprint",          "DCP-0006",                  false, true  },
    { "secure-join-group",                "DCP-0006",                  false, true  },
    { "secure-join-invitenumber",         "DCP-0006",                  false, false },
    { "sender",                           "RFC 5322",                  false, true  },
    { "subject",                          "RFC 5322",                  false, true  },
    { "to",                               "RFC 5322",                  false, true  },
    { "x-microsoft-original-message-id",  "DCP-0009 (Outlook interop)",false, false },
    { "x-mozilla-draft-info",             "DCP-0009 (Thunderbird interop)", false, false }
};

static const char *const CHAT_CONTENT_TOKENS[] = {
    "group-avatar-changed",
    "ephemeral-timer-changed",
    "sticker",
    "message-pinned",
    "message-unpinned",
    "call",
    "call-accepted",
    "call-ended",
    "location-streaming-enabled"
};

size_t dcp_header_registry_count(void) {
    return sizeof(HEADER_REGISTRY) / sizeof(HEADER_REGISTRY[0]);
}

const dcp_header_def_t *dcp_header_registry_get(size_t idx) {
    if (idx >= dcp_header_registry_count()) {
        return NULL;
    }
    return &HEADER_REGISTRY[idx];
}

const dcp_header_def_t *dcp_header_find(const char *name) {
    if (!name) return NULL;
    for (size_t i = 0; i < dcp_header_registry_count(); i++) {
        if (dcp_strcasecmp(HEADER_REGISTRY[i].name, name) == 0) {
            return &HEADER_REGISTRY[i];
        }
    }
    return NULL;
}

bool dcp_header_is_hidden(const char *name) {
    if (!name) return false;
    return dcp_strcasecmp(name, "chat-user-avatar") == 0 ||
           dcp_strcasecmp(name, "chat-group-avatar") == 0 ||
           dcp_strcasecmp(name, "chat-delete") == 0 ||
           dcp_strcasecmp(name, "chat-edit") == 0;
}

bool dcp_header_is_protected(const char *name) {
    if (!name) return false;
    if (dcp_strncasecmp(name, "chat-", 5U) == 0) {
        return dcp_strcasecmp(name, "chat-is-post-message") != 0;
    }
    static const char *const EXACT[] = {
        "return-path", "auto-submitted", "autocrypt-setup-message",
        "date", "from", "sender", "reply-to", "to", "cc", "bcc",
        "message-id", "in-reply-to", "references", "secure-join"
    };
    for (size_t i = 0; i < sizeof(EXACT) / sizeof(EXACT[0]); i++) {
        if (dcp_strcasecmp(name, EXACT[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool dcp_header_is_hp_outer_mirrored(const char *name) {
    if (!name) return false;
    return dcp_strcasecmp(name, "from") == 0 ||
           dcp_strcasecmp(name, "date") == 0 ||
           dcp_strcasecmp(name, "message-id") == 0 ||
           dcp_strcasecmp(name, "subject") == 0 ||
           dcp_strcasecmp(name, "to") == 0 ||
           dcp_strcasecmp(name, "chat-is-post-message") == 0;
}

bool dcp_is_valid_chat_content_token(const char *token) {
    if (!token) return false;
    for (size_t i = 0; i < sizeof(CHAT_CONTENT_TOKENS) / sizeof(CHAT_CONTENT_TOKENS[0]); i++) {
        if (dcp_strcasecmp(token, CHAT_CONTENT_TOKENS[i]) == 0) {
            return true;
        }
    }
    return false;
}
