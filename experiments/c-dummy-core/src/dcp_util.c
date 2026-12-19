/**
 * @file dcp_util.c
 * @brief Buffer, PRNG, rate-limiter, sanitization, percent-codec, and UTC
 *        date helpers (pure ISO C11).
 */
#include "dcp_types.h"
#include "dcp_crypto.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *dcp_status_str(dcp_status_t st) {
    switch (st) {
        case DCP_OK:              return "ok";
        case DCP_ERR_INVALID_ARG: return "invalid argument";
        case DCP_ERR_PARSE:       return "parse error";
        case DCP_ERR_NOMEM:       return "out of memory";
        case DCP_ERR_NOT_FOUND:   return "not found";
        case DCP_ERR_DENIED:      return "denied";
        case DCP_ERR_CRYPTO:      return "crypto error";
        case DCP_ERR_UNSUPPORTED: return "unsupported";
        case DCP_ERR_LIMIT:       return "limit exceeded";
    }
    return "unknown";
}

/* -------------------------------------------------------------------------- */
/* SplitMix64 PRNG (deterministic, pure C11)                                  */
/* -------------------------------------------------------------------------- */

void dcp_rng_seed(dcp_rng_t *rng, uint64_t seed) {
    if (rng) {
        rng->state = seed ? seed : 0x9e3779b97f4a7c15ULL;
    }
}

uint64_t dcp_rng_next_u64(dcp_rng_t *rng) {
    uint64_t z = (rng->state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

void dcp_rng_bytes(dcp_rng_t *rng, uint8_t *out, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint64_t v = dcp_rng_next_u64(rng);
        for (size_t b = 0; b < 8 && i < len; b++, i++) {
            out[i] = (uint8_t)(v & 0xffU);
            v >>= 8;
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Growable buffer                                                            */
/* -------------------------------------------------------------------------- */

void dcp_buf_init(dcp_buf_t *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void dcp_buf_free(dcp_buf_t *b) {
    if (b) {
        free(b->data);
        b->data = NULL;
        b->len = 0;
        b->cap = 0;
    }
}

void dcp_buf_clear(dcp_buf_t *b) {
    b->len = 0;
    if (b->data && b->cap > 0) {
        b->data[0] = '\0';
    }
}

dcp_status_t dcp_buf_reserve(dcp_buf_t *b, size_t extra) {
    if (extra > SIZE_MAX - b->len - 1U) {
        return DCP_ERR_LIMIT;
    }
    size_t needed = b->len + extra + 1U;
    if (needed <= b->cap) {
        return DCP_OK;
    }
    size_t new_cap = b->cap ? b->cap : 64U;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2U) {
            new_cap = needed;
            break;
        }
        new_cap *= 2U;
    }
    uint8_t *p = (uint8_t *)realloc(b->data, new_cap);
    if (!p) {
        return DCP_ERR_NOMEM;
    }
    b->data = p;
    b->cap = new_cap;
    return DCP_OK;
}

dcp_status_t dcp_buf_append(dcp_buf_t *b, const void *src, size_t len) {
    if (len == 0) {
        return dcp_buf_reserve(b, 0);
    }
    dcp_status_t st = dcp_buf_reserve(b, len);
    if (st != DCP_OK) {
        return st;
    }
    memcpy(b->data + b->len, src, len);
    b->len += len;
    b->data[b->len] = '\0';
    return DCP_OK;
}

dcp_status_t dcp_buf_append_str(dcp_buf_t *b, const char *s) {
    if (!s) {
        return DCP_OK;
    }
    return dcp_buf_append(b, s, strlen(s));
}

dcp_status_t dcp_buf_append_char(dcp_buf_t *b, char c) {
    return dcp_buf_append(b, &c, 1U);
}

dcp_status_t dcp_buf_append_printf(dcp_buf_t *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return DCP_ERR_INVALID_ARG;
    }
    dcp_status_t st = dcp_buf_reserve(b, (size_t)n);
    if (st != DCP_OK) {
        va_end(ap2);
        return st;
    }
    vsnprintf((char *)(b->data + b->len), (size_t)n + 1U, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
    return DCP_OK;
}

const char *dcp_buf_cstr(const dcp_buf_t *b) {
    if (!b || !b->data) {
        return "";
    }
    return (const char *)b->data;
}

/* -------------------------------------------------------------------------- */
/* Token bucket rate limiter                                                  */
/* -------------------------------------------------------------------------- */

void dcp_ratelimit_init(dcp_ratelimit_t *rl, double burst, double refill_sec, int64_t now) {
    rl->tokens = burst;
    rl->burst = burst;
    rl->refill_sec = refill_sec > 0.0 ? refill_sec : 1.0;
    rl->last_ts = now;
}

bool dcp_ratelimit_take(dcp_ratelimit_t *rl, int64_t now) {
    if (now < rl->last_ts) {
        rl->last_ts = now;
    } else {
        double elapsed = (double)(now - rl->last_ts);
        double added = elapsed / rl->refill_sec;
        rl->tokens += added;
        if (rl->tokens > rl->burst) {
            rl->tokens = rl->burst;
        }
        rl->last_ts = now;
    }
    if (rl->tokens >= 1.0) {
        rl->tokens -= 1.0;
        return true;
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* Safe string helpers                                                        */
/* -------------------------------------------------------------------------- */

char *dcp_strndup(const char *s, size_t n) {
    if (!s) {
        return NULL;
    }
    size_t len = 0;
    while (len < n && s[len] != '\0') {
        len++;
    }
    char *copy = (char *)malloc(len + 1U);
    if (!copy) {
        return NULL;
    }
    if (len > 0) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

char *dcp_strdup(const char *s) {
    if (!s) {
        return NULL;
    }
    return dcp_strndup(s, strlen(s));
}

int dcp_strcasecmp(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    while (*pa && *pb) {
        int ca = tolower(*pa);
        int cb = tolower(*pb);
        if (ca != cb) {
            return ca - cb;
        }
        pa++;
        pb++;
    }
    return tolower(*pa) - tolower(*pb);
}

int dcp_strncasecmp(const char *a, const char *b, size_t n) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) {
        int ca = tolower(pa[i]);
        int cb = tolower(pb[i]);
        if (ca != cb || ca == 0) {
            return ca - cb;
        }
    }
    return 0;
}

const char *dcp_strcasestr(const char *haystack, const char *needle) {
    if (!haystack || !needle) {
        return NULL;
    }
    size_t nlen = strlen(needle);
    if (nlen == 0) {
        return haystack;
    }
    for (const char *p = haystack; *p != '\0'; p++) {
        if (dcp_strncasecmp(p, needle, nlen) == 0) {
            return p;
        }
    }
    return NULL;
}

dcp_status_t dcp_copy_str(char *dst, size_t dst_cap, const char *src) {
    if (!dst || dst_cap == 0) {
        return DCP_ERR_INVALID_ARG;
    }
    if (!src) {
        dst[0] = '\0';
        return DCP_OK;
    }
    size_t len = strlen(src);
    if (len >= dst_cap) {
        memcpy(dst, src, dst_cap - 1U);
        dst[dst_cap - 1U] = '\0';
        return DCP_ERR_LIMIT;
    }
    memcpy(dst, src, len + 1U);
    return DCP_OK;
}

void dcp_strtolower_inplace(char *s) {
    if (!s) {
        return;
    }
    for (; *s; s++) {
        *s = (char)tolower((unsigned char)*s);
    }
}

void dcp_strtoupper_inplace(char *s) {
    if (!s) {
        return;
    }
    for (; *s; s++) {
        *s = (char)toupper((unsigned char)*s);
    }
}

char *dcp_trim_inplace(char *s) {
    if (!s) {
        return s;
    }
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1U])) {
        s[--len] = '\0';
    }
    return s;
}

bool dcp_is_url_safe_b64_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_';
}

bool dcp_validate_id(const char *id) {
    if (!id) {
        return false;
    }
    size_t len = strlen(id);
    if (len < DCP_ID_MIN_LEN || len > DCP_ID_MAX_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!dcp_is_url_safe_b64_char((unsigned char)id[i])) {
            return false;
        }
    }
    return true;
}

bool dcp_validate_broadcast_secret(const char *secret) {
    if (!secret) {
        return false;
    }
    size_t len = strlen(secret);
    if (len < DCP_BROADCAST_SECRET_MIN_LEN || len > DCP_BROADCAST_SECRET_MAX_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!dcp_is_url_safe_b64_char((unsigned char)secret[i])) {
            return false;
        }
    }
    return true;
}

bool dcp_may_be_valid_addr(const char *addr) {
    if (!addr || !*addr) {
        return false;
    }
    const char *at = strchr(addr, '@');
    if (!at || at == addr || at[1] == '\0') {
        return false;
    }
    if (strchr(at + 1, '@') != NULL) {
        return false;
    }
    const char *dot = strchr(at + 1, '.');
    if (!dot || dot == at + 1 || dot[1] == '\0') {
        return false;
    }
    for (const char *p = addr; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (isspace(c) || c == '<' || c == '>' || c == ',' || c == ';') {
            return false;
        }
    }
    return true;
}

/* UTF-8 helper for 3-byte sequences matching U+202A..U+202E and U+2066..U+2069 */
static bool is_rtlo_utf8(const uint8_t *p, size_t rem) {
    return rem >= 3U && p[0] == 0xE2U && p[1] == 0x80U && p[2] >= 0xAAU && p[2] <= 0xAEU;
}

static int isolate_kind_utf8(const uint8_t *p, size_t rem) {
    if (rem >= 3U && p[0] == 0xE2U && p[1] == 0x81U) {
        if (p[2] >= 0xA6U && p[2] <= 0xA8U) {
            return 1; /* LRI, RLI, FSI */
        }
        if (p[2] == 0xA9U) {
            return -1; /* PDI */
        }
    }
    return 0;
}

dcp_status_t dcp_sanitize_bidi(const char *in, dcp_buf_t *out) {
    if (!in || !out) {
        return DCP_ERR_INVALID_ARG;
    }
    dcp_buf_clear(out);
    const uint8_t *p = (const uint8_t *)in;
    size_t len = strlen(in);

    /* Step 1: check isolate nesting validity (max depth 125, ending at 0). */
    int32_t depth = 0;
    bool isolates_valid = true;
    for (size_t i = 0; i < len;) {
        int k = isolate_kind_utf8(p + i, len - i);
        if (k != 0) {
            depth += k;
            if (depth < 0 || depth > 125) {
                isolates_valid = false;
                break;
            }
            i += 3U;
        } else {
            i++;
        }
    }
    if (depth != 0) {
        isolates_valid = false;
    }

    /* Step 2: drop U+202A..U+202E unconditionally; drop isolates if unbalanced. */
    for (size_t i = 0; i < len;) {
        if (is_rtlo_utf8(p + i, len - i)) {
            i += 3U;
            continue;
        }
        if (!isolates_valid && isolate_kind_utf8(p + i, len - i) != 0) {
            i += 3U;
            continue;
        }
        dcp_status_t st = dcp_buf_append_char(out, (char)p[i]);
        if (st != DCP_OK) {
            return st;
        }
        i++;
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_sanitize_single_line(const char *in, dcp_buf_t *out) {
    if (!in || !out) {
        return DCP_ERR_INVALID_ARG;
    }
    dcp_buf_t tmp;
    dcp_buf_init(&tmp);
    size_t len = strlen(in);
    for (size_t i = 0; i < len; i++) {
        char c = (in[i] == '\r' || in[i] == '\n') ? ' ' : in[i];
        dcp_status_t st = dcp_buf_append_char(&tmp, c);
        if (st != DCP_OK) {
            dcp_buf_free(&tmp);
            return st;
        }
    }
    const char *s = dcp_buf_cstr(&tmp);
    size_t start = 0;
    size_t end = tmp.len;
    while (start < end && isspace((unsigned char)s[start])) {
        start++;
    }
    while (end > start && isspace((unsigned char)s[end - 1U])) {
        end--;
    }
    dcp_buf_t trimmed;
    dcp_buf_init(&trimmed);
    dcp_status_t st = dcp_buf_append(&trimmed, s + start, end - start);
    if (st == DCP_OK) {
        st = dcp_sanitize_bidi(dcp_buf_cstr(&trimmed), out);
    }
    dcp_buf_free(&trimmed);
    dcp_buf_free(&tmp);
    return st;
}

static bool is_unreserved(unsigned char c, bool encode_dot) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        return true;
    }
    if (c == '-' || c == '_' || c == '~') {
        return true;
    }
    if (!encode_dot && c == '.') {
        return true;
    }
    return false;
}

dcp_status_t dcp_percent_encode(const char *in, bool encode_dot, bool space_as_plus, dcp_buf_t *out) {
    static const char HEX[] = "0123456789ABCDEF";
    dcp_buf_clear(out);
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        dcp_status_t st;
        if (space_as_plus && *p == ' ') {
            st = dcp_buf_append_char(out, '+');
        } else if (is_unreserved(*p, encode_dot)) {
            st = dcp_buf_append_char(out, (char)*p);
        } else {
            char seq[3] = { '%', HEX[(*p >> 4) & 0xfU], HEX[*p & 0xfU] };
            st = dcp_buf_append(out, seq, 3U);
        }
        if (st != DCP_OK) {
            return st;
        }
    }
    return dcp_buf_reserve(out, 0);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

dcp_status_t dcp_percent_decode(const char *in, bool plus_as_space, dcp_buf_t *out) {
    dcp_buf_clear(out);
    for (size_t i = 0; in[i] != '\0'; i++) {
        dcp_status_t st;
        if (plus_as_space && in[i] == '+') {
            st = dcp_buf_append_char(out, ' ');
        } else if (in[i] == '%' && in[i + 1U] != '\0' && in[i + 2U] != '\0') {
            int hi = hex_val(in[i + 1U]);
            int lo = hex_val(in[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                st = dcp_buf_append_char(out, (char)((hi << 4) | lo));
                i += 2U;
            } else {
                st = dcp_buf_append_char(out, in[i]);
            }
        } else {
            st = dcp_buf_append_char(out, in[i]);
        }
        if (st != DCP_OK) {
            return st;
        }
    }
    return dcp_buf_reserve(out, 0);
}

int64_t dcp_saturating_sub_i64(int64_t a, int64_t b) {
    return a > b ? (a - b) : 0;
}

/* Civil date from Unix days (Howard Hinnant's algorithm, pure integer math). */
static void unix_to_ymdhms(int64_t ts, int *y, int *m, int *d, int *hh, int *mm, int *ss, int *wday) {
    int64_t days = ts / 86400;
    int64_t rem = ts % 86400;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    *hh = (int)(rem / 3600);
    rem %= 3600;
    *mm = (int)(rem / 60);
    *ss = (int)(rem % 60);
    int wd = (int)((days + 4) % 7);
    if (wd < 0) wd += 7;
    *wday = wd;

    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yr = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t day = doy - (153 * mp + 2) / 5 + 1;
    int64_t mon = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yr + (mon <= 2 ? 1 : 0));
    *m = (int)mon;
    *d = (int)day;
}

static int64_t ymdhms_to_unix(int y, int m, int d, int hh, int mm, int ss) {
    int64_t yr = (int64_t)y - (m <= 2 ? 1 : 0);
    int64_t era = (yr >= 0 ? yr : yr - 399) / 400;
    int64_t yoe = yr - era * 400;
    int64_t mp = (int64_t)m + (m > 2 ? -3 : 9);
    int64_t doy = (153 * mp + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + (int64_t)hh * 3600 + (int64_t)mm * 60 + ss;
}

int64_t dcp_format_rfc2822_utc(int64_t ts, char *out, size_t out_cap) {
    static const char *WDAYS[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *MONS[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int y, m, d, hh, mm, ss, wd;
    unix_to_ymdhms(ts, &y, &m, &d, &hh, &mm, &ss, &wd);
    snprintf(out, out_cap, "%s, %02d %s %04d %02d:%02d:%02d +0000",
             WDAYS[wd], d, MONS[m - 1], y, hh, mm, ss);
    return ts;
}

void dcp_format_iso8601_utc(int64_t ts, char *out, size_t out_cap) {
    int y, m, d, hh, mm, ss, wd;
    unix_to_ymdhms(ts, &y, &m, &d, &hh, &mm, &ss, &wd);
    snprintf(out, out_cap, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, hh, mm, ss);
}

void dcp_format_compact_utc(int64_t ts, char *out, size_t out_cap) {
    int y, m, d, hh, mm, ss, wd;
    unix_to_ymdhms(ts, &y, &m, &d, &hh, &mm, &ss, &wd);
    snprintf(out, out_cap, "%04d%02d%02dT%02d%02d%02dZ", y, m, d, hh, mm, ss);
}

bool dcp_parse_iso8601_utc(const char *s, int64_t *out_ts) {
    if (!s || strlen(s) < 19U) {
        return false;
    }
    int y = 0, m = 0, d = 0, hh = 0, mm = 0, ss = 0;
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &m, &d, &hh, &mm, &ss) != 6) {
        return false;
    }
    if (m < 1 || m > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 ||
        mm < 0 || mm > 59 || ss < 0 || ss > 60) {
        return false;
    }
    if (s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != 't') ||
        s[13] != ':' || s[16] != ':') {
        return false;
    }
    *out_ts = ymdhms_to_unix(y, m, d, hh, mm, ss);
    return true;
}

void dcp_create_id(dcp_rng_t *rng, char out[25]) {
    uint8_t raw[18];
    dcp_rng_bytes(rng, raw, sizeof(raw));
    dcp_buf_t b;
    dcp_buf_init(&b);
    if (dcp_b64_encode(raw, sizeof(raw), true, false, &b) == DCP_OK && b.len == 24U) {
        memcpy(out, b.data, 24U);
        out[24] = '\0';
    } else {
        out[0] = '\0';
    }
    dcp_buf_free(&b);
}

void dcp_create_broadcast_secret(dcp_rng_t *rng, char out[44]) {
    /* DCP-0014: 33 CSPRNG bytes -> 44 URL-safe Base64 chars, truncated to 43. */
    uint8_t raw[33];
    dcp_rng_bytes(rng, raw, sizeof(raw));
    dcp_buf_t b;
    dcp_buf_init(&b);
    if (dcp_b64_encode(raw, sizeof(raw), true, false, &b) == DCP_OK && b.len >= 43U) {
        memcpy(out, b.data, 43U);
        out[43] = '\0';
    } else {
        out[0] = '\0';
    }
    dcp_buf_free(&b);
}

void dcp_create_uuid_mid(dcp_rng_t *rng, char *out, size_t out_cap) {
    uint8_t u[16];
    dcp_rng_bytes(rng, u, sizeof(u));
    u[6] = (uint8_t)((u[6] & 0x0fU) | 0x40U); /* UUID v4 */
    u[8] = (uint8_t)((u[8] & 0x3fU) | 0x80U); /* RFC 4122 variant */
    snprintf(out, out_cap,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x@localhost",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}
