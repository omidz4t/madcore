/**
 * @file dcp_types.h
 * @brief Common status codes, constants, dynamic buffer, PRNG, and UTF-8 string
 *        utilities for the pure ISO C11 DCP dummy core.
 *
 * Strictly uses ISO C11 standard library headers only.
 */
#ifndef DCP_TYPES_H
#define DCP_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* Status codes                                                               */
/* -------------------------------------------------------------------------- */

typedef enum dcp_status {
    DCP_OK = 0,
    DCP_ERR_INVALID_ARG = 1,
    DCP_ERR_PARSE = 2,
    DCP_ERR_NOMEM = 3,
    DCP_ERR_NOT_FOUND = 4,
    DCP_ERR_DENIED = 5,
    DCP_ERR_CRYPTO = 6,
    DCP_ERR_UNSUPPORTED = 7,
    DCP_ERR_LIMIT = 8
} dcp_status_t;

const char *dcp_status_str(dcp_status_t st);

/* -------------------------------------------------------------------------- */
/* Protocol-wide constants (DCP-0001..DCP-0030)                               */
/* -------------------------------------------------------------------------- */

#define DCP_VERSION_STR                 "1.0.0-c-dummy"
#define DCP_CHAT_VERSION                "1.0"
#define DCP_MAX_RELAYS                  5U
#define DCP_GOSSIP_PERIOD_SEC           172800   /* 2 days (DCP-0004) */
#define DCP_OUTER_DATE_SKEW_SEC         518400   /* 6 days (DCP-0005) */
#define DCP_TIMESTAMP_SENT_TOLERANCE    60       /* 1 min (DCP-0009, DCP-0030) */
#define DCP_RECOMMENDED_FILE_SIZE       22806528U
#define DCP_MAX_RCVD_IMAGE_PIXELS       50000000U
#define DCP_DESIRED_TEXT_LEN            3800U
#define DCP_PRE_MSG_THRESHOLD_BYTES     140000U  /* DCP-0019 */
#define DCP_TOMBSTONE_RETENTION_SEC     5184000  /* 60 days (DCP-0013) */
#define DCP_SEEN_RECENTLY_SEC           600      /* 10 min (DCP-0030) */
#define DCP_CONTACT_OLD_SEC             5184000  /* 60 days (DCP-0030) */
#define DCP_REACTION_MAX_BYTES          30U      /* strictly < 30 (DCP-0016) */
#define DCP_REACTION_BROADCAST_SEC      600      /* 10 min (DCP-0016) */
#define DCP_KEYUPDATE_CHUNK_CONTACTS    200U     /* DCP-0007 */
#define DCP_KEYUPDATE_MAX_SILENCE_SEC   94608000 /* 3 years (DCP-0007) */
#define DCP_KEYUPDATE_MAX_RECIPIENTS    5000U    /* DCP-0007 */
#define DCP_BACKUP_VERSION              5U       /* DCP-0023 */
#define DCP_PUSH_TOKEN_PADDED_LEN       512U     /* DCP-0024 */
#define DCP_PUSH_TOKEN_MAX_ENCODED      4096U    /* DCP-0024 */
#define DCP_WEBXDC_API_VERSION          1U       /* DCP-0025 */
#define DCP_WEBXDC_BATCH_SOFT_CAP       102400U  /* 100 KiB (DCP-0025) */
#define DCP_GOSSIP_MAX_MSG_SIZE         131072U  /* 128 KiB (DCP-0026) */
#define DCP_GOSSIP_ALPN                 "/iroh-gossip/0"
#define DCP_BACKUP_ALPN                 "/deltachat/backup"
#define DCP_CALL_RINGING_SEC            120      /* DCP-0027 */
#define DCP_KML_MAX_BYTES               1048576U /* 1 MiB (DCP-0028) */
#define DCP_LOCATION_MIN_INTERVAL_SEC   60       /* DCP-0028 */
#define DCP_BROADCAST_BACKFILL_LIMIT    10U      /* DCP-0014 */
#define DCP_DURATION_MAX_MS             86400000 /* 24h exclusive (DCP-0020) */
#define DCP_GROUP_NAME_MAX_BYTES        200U     /* strictly < 200 (DCP-0013) */
#define DCP_AVATAR_RESEND_SEC           1209600  /* 14 days (DCP-0013) */
#define DCP_ID_MIN_LEN                  11U      /* DCP-0006, DCP-0013 */
#define DCP_ID_MAX_LEN                  32U
#define DCP_BROADCAST_SECRET_LEN        43U      /* DCP-0014 */
#define DCP_BROADCAST_SECRET_MIN_LEN    43U
#define DCP_BROADCAST_SECRET_MAX_LEN    100U
#define DCP_SMTP_MAX_RETRIES            6U       /* DCP-0010 */
#define DCP_SMTP_DEFAULT_MAX_RCPT       50U      /* DCP-0010 */
#define DCP_IMAP_PREFETCH_BATCH         500U     /* DCP-0010 */
#define DCP_IMAP_SET_MAX_CHARS          990U     /* DCP-0010 */
#define DCP_TURN_REFRESH_MARGIN_SEC     43200    /* 12h (DCP-0024, DCP-0027) */

/* Special contact IDs (DCP-0030) */
#define DCP_CONTACT_ID_UNDEFINED        0U
#define DCP_CONTACT_ID_SELF             1U
#define DCP_CONTACT_ID_INFO             2U
#define DCP_CONTACT_ID_DEVICE           5U
#define DCP_CONTACT_ID_LAST_SPECIAL     9U

/* Special chat IDs */
#define DCP_CHAT_ID_UNDEFINED           0U
#define DCP_CHAT_ID_TRASH               3U
#define DCP_CHAT_ID_LAST_SPECIAL        9U

/* -------------------------------------------------------------------------- */
/* Deterministic PRNG (SplitMix64 + xoshiro128** style, pure C11)             */
/* -------------------------------------------------------------------------- */

typedef struct dcp_rng {
    uint64_t state;
} dcp_rng_t;

void     dcp_rng_seed(dcp_rng_t *rng, uint64_t seed);
uint64_t dcp_rng_next_u64(dcp_rng_t *rng);
void     dcp_rng_bytes(dcp_rng_t *rng, uint8_t *out, size_t len);

/* -------------------------------------------------------------------------- */
/* Growable byte/string buffer (always NUL-terminated when non-empty)         */
/* -------------------------------------------------------------------------- */

typedef struct dcp_buf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} dcp_buf_t;

void         dcp_buf_init(dcp_buf_t *b);
void         dcp_buf_free(dcp_buf_t *b);
void         dcp_buf_clear(dcp_buf_t *b);
dcp_status_t dcp_buf_reserve(dcp_buf_t *b, size_t extra);
dcp_status_t dcp_buf_append(dcp_buf_t *b, const void *src, size_t len);
dcp_status_t dcp_buf_append_str(dcp_buf_t *b, const char *s);
dcp_status_t dcp_buf_append_char(dcp_buf_t *b, char c);
dcp_status_t dcp_buf_append_printf(dcp_buf_t *b, const char *fmt, ...);
const char  *dcp_buf_cstr(const dcp_buf_t *b);

/* -------------------------------------------------------------------------- */
/* Token bucket rate limiter (DCP-0010, DCP-0017, DCP-0022, DCP-0025)         */
/* -------------------------------------------------------------------------- */

typedef struct dcp_ratelimit {
    double  tokens;
    double  burst;
    double  refill_sec;
    int64_t last_ts;
} dcp_ratelimit_t;

void dcp_ratelimit_init(dcp_ratelimit_t *rl, double burst, double refill_sec, int64_t now);
bool dcp_ratelimit_take(dcp_ratelimit_t *rl, int64_t now);

/* -------------------------------------------------------------------------- */
/* Safe string helpers                                                        */
/* -------------------------------------------------------------------------- */

char        *dcp_strdup(const char *s);
char        *dcp_strndup(const char *s, size_t n);
int          dcp_strcasecmp(const char *a, const char *b);
int          dcp_strncasecmp(const char *a, const char *b, size_t n);
const char  *dcp_strcasestr(const char *haystack, const char *needle);
dcp_status_t dcp_copy_str(char *dst, size_t dst_cap, const char *src);
void         dcp_strtolower_inplace(char *s);
void         dcp_strtoupper_inplace(char *s);
char        *dcp_trim_inplace(char *s);
bool         dcp_is_url_safe_b64_char(unsigned char c);
bool         dcp_validate_id(const char *id);
bool         dcp_validate_broadcast_secret(const char *secret);
bool         dcp_may_be_valid_addr(const char *addr);
dcp_status_t dcp_sanitize_bidi(const char *in, dcp_buf_t *out);
dcp_status_t dcp_sanitize_single_line(const char *in, dcp_buf_t *out);
dcp_status_t dcp_percent_encode(const char *in, bool encode_dot, bool space_as_plus, dcp_buf_t *out);
dcp_status_t dcp_percent_decode(const char *in, bool plus_as_space, dcp_buf_t *out);
int64_t      dcp_saturating_sub_i64(int64_t a, int64_t b);
int64_t      dcp_format_rfc2822_utc(int64_t ts, char *out, size_t out_cap);
bool         dcp_parse_iso8601_utc(const char *s, int64_t *out_ts);
void         dcp_format_iso8601_utc(int64_t ts, char *out, size_t out_cap);
void         dcp_format_compact_utc(int64_t ts, char *out, size_t out_cap);
void         dcp_create_id(dcp_rng_t *rng, char out[25]);
void         dcp_create_broadcast_secret(dcp_rng_t *rng, char out[44]);
void         dcp_create_uuid_mid(dcp_rng_t *rng, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* DCP_TYPES_H */
