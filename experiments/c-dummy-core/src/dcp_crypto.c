/**
 * @file dcp_crypto.c
 * @brief Pure ISO C11 SHA-1, SHA-256, Base64 (std & URL-safe), Base32,
 *        RFC 2047 B-encoding, and dummy OpenPGP/Autocrypt envelope framing.
 */
#include "dcp_crypto.h"
#include "dcp_json.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* SHA-1 (FIPS 180-4)                                                         */
/* -------------------------------------------------------------------------- */

static uint32_t rotl32(uint32_t x, unsigned int n) {
    return (x << n) | (x >> (32U - n));
}

static uint32_t rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32U - n));
}

static void sha1_block(uint32_t h[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (size_t i = 0; i < 16U; i++) {
        w[i] = ((uint32_t)block[i * 4U] << 24) |
               ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) |
               ((uint32_t)block[i * 4U + 3U]);
    }
    for (size_t i = 16U; i < 80U; i++) {
        w[i] = rotl32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (size_t i = 0; i < 80U; i++) {
        uint32_t f, k;
        if (i < 20U) {
            f = (b & c) | ((~b) & d);
            k = 0x5a827999U;
        } else if (i < 40U) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1U;
        } else if (i < 60U) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcU;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6U;
        }
        uint32_t tmp = rotl32(a, 5U) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl32(b, 30U);
        b = a;
        a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void dcp_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t h[5] = { 0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U, 0xc3d2e1f0U };
    uint8_t buf[64];
    size_t pos = 0;
    while (pos + 64U <= len) {
        sha1_block(h, data + pos);
        pos += 64U;
    }
    size_t rem = len - pos;
    memset(buf, 0, sizeof(buf));
    if (rem > 0) {
        memcpy(buf, data + pos, rem);
    }
    buf[rem] = 0x80U;
    if (rem >= 56U) {
        sha1_block(h, buf);
        memset(buf, 0, sizeof(buf));
    }
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) {
        buf[56 + i] = (uint8_t)((bits >> (56 - i * 8)) & 0xffU);
    }
    sha1_block(h, buf);
    for (size_t i = 0; i < 5U; i++) {
        out[i * 4U]      = (uint8_t)((h[i] >> 24) & 0xffU);
        out[i * 4U + 1U] = (uint8_t)((h[i] >> 16) & 0xffU);
        out[i * 4U + 2U] = (uint8_t)((h[i] >> 8) & 0xffU);
        out[i * 4U + 3U] = (uint8_t)(h[i] & 0xffU);
    }
}

/* -------------------------------------------------------------------------- */
/* SHA-256 (FIPS 180-4)                                                       */
/* -------------------------------------------------------------------------- */

static const uint32_t SHA256_K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static void sha256_block(uint32_t h[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16U; i++) {
        w[i] = ((uint32_t)block[i * 4U] << 24) |
               ((uint32_t)block[i * 4U + 1U] << 16) |
               ((uint32_t)block[i * 4U + 2U] << 8) |
               ((uint32_t)block[i * 4U + 3U]);
    }
    for (size_t i = 16U; i < 64U; i++) {
        uint32_t s0 = rotr32(w[i - 15U], 7U) ^ rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
        uint32_t s1 = rotr32(w[i - 2U], 17U) ^ rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (size_t i = 0; i < 64U; i++) {
        uint32_t S1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hh + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void dcp_sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    uint8_t buf[64];
    size_t pos = 0;
    while (pos + 64U <= len) {
        sha256_block(h, data + pos);
        pos += 64U;
    }
    size_t rem = len - pos;
    memset(buf, 0, sizeof(buf));
    if (rem > 0) {
        memcpy(buf, data + pos, rem);
    }
    buf[rem] = 0x80U;
    if (rem >= 56U) {
        sha256_block(h, buf);
        memset(buf, 0, sizeof(buf));
    }
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) {
        buf[56 + i] = (uint8_t)((bits >> (56 - i * 8)) & 0xffU);
    }
    sha256_block(h, buf);
    for (size_t i = 0; i < 8U; i++) {
        out[i * 4U]      = (uint8_t)((h[i] >> 24) & 0xffU);
        out[i * 4U + 1U] = (uint8_t)((h[i] >> 16) & 0xffU);
        out[i * 4U + 2U] = (uint8_t)((h[i] >> 8) & 0xffU);
        out[i * 4U + 3U] = (uint8_t)(h[i] & 0xffU);
    }
}

void dcp_hex_encode(const uint8_t *data, size_t len, bool upper, char *out) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2U]      = digits[(data[i] >> 4) & 0xfU];
        out[i * 2U + 1U] = digits[data[i] & 0xfU];
    }
    out[len * 2U] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

dcp_status_t dcp_hex_decode(const char *hex, dcp_buf_t *out) {
    if (!hex || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out);
    size_t len = strlen(hex);
    if ((len & 1U) != 0U) return DCP_ERR_PARSE;
    for (size_t i = 0; i < len; i += 2U) {
        int hi = hex_nibble(hex[i]);
        int lo = hex_nibble(hex[i + 1U]);
        if (hi < 0 || lo < 0) return DCP_ERR_PARSE;
        dcp_status_t st = dcp_buf_append_char(out, (char)((hi << 4) | lo));
        if (st != DCP_OK) return st;
    }
    return dcp_buf_reserve(out, 0);
}

/* -------------------------------------------------------------------------- */
/* Base64 & Base32 (RFC 4648)                                                 */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_b64_encode(const uint8_t *in, size_t len, bool url_safe, bool pad, dcp_buf_t *out) {
    static const char STD[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char URL[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char *tab = url_safe ? URL : STD;
    dcp_buf_clear(out);
    dcp_status_t st = dcp_buf_reserve(out, ((len + 2U) / 3U) * 4U);
    if (st != DCP_OK) return st;
    for (size_t i = 0; i < len; i += 3U) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1U < len) v |= (uint32_t)in[i + 1U] << 8;
        if (i + 2U < len) v |= (uint32_t)in[i + 2U];
        char q[4];
        q[0] = tab[(v >> 18) & 0x3fU];
        q[1] = tab[(v >> 12) & 0x3fU];
        q[2] = (i + 1U < len) ? tab[(v >> 6) & 0x3fU] : '=';
        q[3] = (i + 2U < len) ? tab[v & 0x3fU] : '=';
        size_t emit = pad ? 4U : (i + 2U < len ? 4U : (i + 1U < len ? 3U : 2U));
        st = dcp_buf_append(out, q, emit);
        if (st != DCP_OK) return st;
    }
    return DCP_OK;
}

static int b64_val(unsigned char c, bool url_safe) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (url_safe) {
        if (c == '-') return 62;
        if (c == '_') return 63;
    } else {
        if (c == '+') return 62;
        if (c == '/') return 63;
    }
    return -1;
}

dcp_status_t dcp_b64_decode(const char *in, size_t len, bool url_safe, dcp_buf_t *out) {
    if (!in || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out);
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isspace(c) || c == '=') {
            continue;
        }
        int v = b64_val(c, url_safe);
        if (v < 0) {
            return DCP_ERR_PARSE;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            dcp_status_t st = dcp_buf_append_char(out, (char)((acc >> bits) & 0xffU));
            if (st != DCP_OK) return st;
        }
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_b64_wrap_spaces(const char *b64, size_t first_line_off, size_t width, dcp_buf_t *out) {
    dcp_buf_clear(out);
    if (!b64 || width == 0) return DCP_OK;
    size_t len = strlen(b64);
    for (size_t i = 0; i < len; i++) {
        dcp_status_t st = dcp_buf_append_char(out, b64[i]);
        if (st != DCP_OK) return st;
        if (i + 1U < len && ((i + first_line_off) % width) == (width - 1U)) {
            st = dcp_buf_append_char(out, ' ');
            if (st != DCP_OK) return st;
        }
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_base32_encode(const uint8_t *in, size_t len, bool lower, bool pad, dcp_buf_t *out) {
    const char *tab = lower ? "abcdefghijklmnopqrstuvwxyz234567" : "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    dcp_buf_clear(out);
    uint64_t acc = 0;
    int bits = 0;
    size_t emitted = 0;
    for (size_t i = 0; i < len; i++) {
        acc = (acc << 8) | in[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            dcp_status_t st = dcp_buf_append_char(out, tab[(acc >> bits) & 0x1fU]);
            if (st != DCP_OK) return st;
            emitted++;
        }
    }
    if (bits > 0) {
        dcp_status_t st = dcp_buf_append_char(out, tab[(acc << (5 - bits)) & 0x1fU]);
        if (st != DCP_OK) return st;
        emitted++;
    }
    while (pad && (emitted % 8U) != 0U) {
        dcp_status_t st = dcp_buf_append_char(out, '=');
        if (st != DCP_OK) return st;
        emitted++;
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_base32_decode(const char *in, size_t len, dcp_buf_t *out) {
    if (!in || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out);
    uint64_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)toupper((unsigned char)in[i]);
        if (isspace(c) || c == '=') continue;
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= '2' && c <= '7') v = (c - '2') + 26;
        if (v < 0) return DCP_ERR_PARSE;
        acc = (acc << 5) | (uint64_t)v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            dcp_status_t st = dcp_buf_append_char(out, (char)((acc >> bits) & 0xffU));
            if (st != DCP_OK) return st;
        }
    }
    return dcp_buf_reserve(out, 0);
}

dcp_status_t dcp_rfc2047_b_encode(const char *utf8, dcp_buf_t *out) {
    if (!utf8 || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    dcp_status_t st = dcp_b64_encode((const uint8_t *)utf8, strlen(utf8), false, true, &b64);
    if (st == DCP_OK) {
        dcp_buf_clear(out);
        st = dcp_buf_append_printf(out, "=?utf-8?B?%s?=", dcp_buf_cstr(&b64));
    }
    dcp_buf_free(&b64);
    return st;
}

dcp_status_t dcp_rfc2047_b_decode(const char *encoded, dcp_buf_t *out) {
    if (!encoded || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out);
    const char *p = encoded;
    if (dcp_strncasecmp(p, "=?utf-8?B?", 10U) != 0) {
        return dcp_buf_append_str(out, encoded);
    }
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (dcp_strncasecmp(p, "=?utf-8?B?", 10U) != 0) break;
        p += 10U;
        const char *end = strstr(p, "?=");
        if (!end) return DCP_ERR_PARSE;
        dcp_buf_t chunk;
        dcp_buf_init(&chunk);
        dcp_status_t st = dcp_b64_decode(p, (size_t)(end - p), false, &chunk);
        if (st == DCP_OK) {
            st = dcp_buf_append(out, chunk.data, chunk.len);
        }
        dcp_buf_free(&chunk);
        if (st != DCP_OK) return st;
        p = end + 2U;
    }
    return dcp_buf_reserve(out, 0);
}

/* -------------------------------------------------------------------------- */
/* Dummy OpenPGP Keypair & Certificate Merge (DCP-0003, DCP-0007)             */
/* -------------------------------------------------------------------------- */

void dcp_keypair_generate(dcp_rng_t *rng, const char *initial_relay, int64_t now, dcp_keypair_t *out) {
    memset(out, 0, sizeof(*out));
    uint8_t secret[32];
    dcp_rng_bytes(rng, secret, sizeof(secret));
    dcp_hex_encode(secret, sizeof(secret), false, out->secret_hex);

    uint8_t fp_raw[32];
    dcp_sha256(secret, sizeof(secret), fp_raw);
    /* 64-char uppercase hex (RFC 9580 v6 fingerprint length) */
    dcp_hex_encode(fp_raw, 32U, true, out->fingerprint);

    out->dks_timestamp = now;
    out->supports_seipd_v2 = true;
    out->has_secret = true;
    if (initial_relay && initial_relay[0] != '\0') {
        dcp_copy_str(out->relays[0], sizeof(out->relays[0]), initial_relay);
        dcp_strtolower_inplace(out->relays[0]);
        out->relay_count = 1U;
    }
}

void dcp_keypair_public_copy(const dcp_keypair_t *src, dcp_keypair_t *dst) {
    *dst = *src;
    dst->has_secret = false;
    dst->secret_hex[0] = '\0';
}

dcp_status_t dcp_keypair_set_relays(dcp_keypair_t *kp, const char *const *relays, size_t count, int64_t ts) {
    if (!kp) return DCP_ERR_INVALID_ARG;
    size_t n = count > DCP_MAX_RELAYS ? DCP_MAX_RELAYS : count;
    kp->relay_count = 0;
    for (size_t i = 0; i < n; i++) {
        if (!relays[i] || !relays[i][0]) continue;
        dcp_copy_str(kp->relays[kp->relay_count], sizeof(kp->relays[0]), relays[i]);
        dcp_strtolower_inplace(kp->relays[kp->relay_count]);
        kp->relay_count++;
    }
    if (ts >= kp->dks_timestamp) {
        kp->dks_timestamp = ts;
    }
    return DCP_OK;
}

dcp_status_t dcp_keypair_format_relays(const dcp_keypair_t *kp, char *out, size_t out_cap) {
    if (!kp || !out || out_cap == 0) return DCP_ERR_INVALID_ARG;
    out[0] = '\0';
    size_t pos = 0;
    for (size_t i = 0; i < kp->relay_count; i++) {
        int w = snprintf(out + pos, out_cap - pos, "%s%s", i > 0 ? "," : "", kp->relays[i]);
        if (w < 0 || (size_t)w >= out_cap - pos) return DCP_ERR_LIMIT;
        pos += (size_t)w;
    }
    return DCP_OK;
}

bool dcp_keypair_covers_all_relays(const dcp_keypair_t *kp, const char *const *relays, size_t count) {
    if (!kp || kp->relay_count == 0 || count == 0) {
        return false; /* DCP-0006 shortcut never triggers if notation is absent */
    }
    for (size_t i = 0; i < count; i++) {
        bool found = false;
        for (size_t j = 0; j < kp->relay_count; j++) {
            if (dcp_strcasecmp(kp->relays[j], relays[i]) == 0) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

dcp_status_t dcp_keypair_encode_b64(const dcp_keypair_t *kp, dcp_buf_t *out_b64) {
    if (!kp || !out_b64) return DCP_ERR_INVALID_ARG;
    char relays_buf[700];
    dcp_keypair_format_relays(kp, relays_buf, sizeof(relays_buf));
    dcp_buf_t json;
    dcp_buf_init(&json);
    dcp_status_t st = dcp_buf_append_printf(
        &json,
        "{\"v\":6,\"fpr\":\"%s\",\"dks\":%" PRId64 ",\"seipdv2\":%s,\"relays\":\"%s\"}",
        kp->fingerprint,
        kp->dks_timestamp,
        kp->supports_seipd_v2 ? "true" : "false",
        relays_buf);
    if (st == DCP_OK) {
        st = dcp_b64_encode(json.data, json.len, false, true, out_b64);
    }
    dcp_buf_free(&json);
    return st;
}

dcp_status_t dcp_keypair_decode_b64(const char *b64, dcp_keypair_t *out_pub) {
    if (!b64 || !out_pub) return DCP_ERR_INVALID_ARG;
    memset(out_pub, 0, sizeof(*out_pub));
    dcp_buf_t raw;
    dcp_buf_init(&raw);
    dcp_status_t st = dcp_b64_decode(b64, strlen(b64), false, &raw);
    if (st != DCP_OK) {
        dcp_buf_free(&raw);
        return st;
    }
    dcp_json_val_t *root = NULL;
    st = dcp_json_parse(dcp_buf_cstr(&raw), &root);
    dcp_buf_free(&raw);
    if (st != DCP_OK) {
        return st;
    }
    const char *fpr = dcp_json_get_str(root, "fpr");
    if (!fpr || (strlen(fpr) != 40U && strlen(fpr) != 64U)) {
        dcp_json_free(root);
        return DCP_ERR_PARSE;
    }
    dcp_copy_str(out_pub->fingerprint, sizeof(out_pub->fingerprint), fpr);
    dcp_strtoupper_inplace(out_pub->fingerprint);
    dcp_json_get_i64(root, "dks", &out_pub->dks_timestamp);
    out_pub->supports_seipd_v2 = true;
    dcp_json_get_bool(root, "seipdv2", &out_pub->supports_seipd_v2);
    const char *relays = dcp_json_get_str(root, "relays");
    if (relays && relays[0] != '\0') {
        const char *p = relays;
        while (*p && out_pub->relay_count < DCP_MAX_RELAYS) {
            const char *comma = strchr(p, ',');
            size_t len = comma ? (size_t)(comma - p) : strlen(p);
            if (len > 0 && len < sizeof(out_pub->relays[0])) {
                memcpy(out_pub->relays[out_pub->relay_count], p, len);
                out_pub->relays[out_pub->relay_count][len] = '\0';
                dcp_strtolower_inplace(out_pub->relays[out_pub->relay_count]);
                out_pub->relay_count++;
            }
            if (!comma) break;
            p = comma + 1U;
        }
    }
    dcp_json_free(root);
    return DCP_OK;
}

dcp_status_t dcp_keypair_armor(const dcp_keypair_t *kp, bool include_secret, dcp_buf_t *out) {
    dcp_buf_clear(out);
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    dcp_status_t st = dcp_keypair_encode_b64(kp, &b64);
    if (st == DCP_OK) {
        const char *label = (include_secret && kp->has_secret) ? "PRIVATE" : "PUBLIC";
        st = dcp_buf_append_printf(out, "-----BEGIN PGP %s KEY BLOCK-----\r\n\r\n%s\r\n-----END PGP %s KEY BLOCK-----\r\n",
                                   label, dcp_buf_cstr(&b64), label);
    }
    dcp_buf_free(&b64);
    return st;
}

dcp_status_t dcp_keypair_merge(dcp_keypair_t *dst, const dcp_keypair_t *incoming) {
    if (!dst || !incoming) return DCP_ERR_INVALID_ARG;
    if (dcp_strcasecmp(dst->fingerprint, incoming->fingerprint) != 0) {
        return DCP_ERR_INVALID_ARG;
    }
    /* DCP-0003 §5.2: keep newest Direct Key Signature; new wins ties. */
    if (incoming->dks_timestamp >= dst->dks_timestamp) {
        dst->dks_timestamp = incoming->dks_timestamp;
        dst->supports_seipd_v2 = incoming->supports_seipd_v2;
        if (incoming->relay_count > 0) {
            dst->relay_count = incoming->relay_count;
            memcpy(dst->relays, incoming->relays, sizeof(dst->relays));
        }
    }
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* Dummy OpenPGP/MIME Envelope                                                */
/* -------------------------------------------------------------------------- */

void dcp_decrypt_result_init(dcp_decrypt_result_t *r) {
    memset(r, 0, sizeof(*r));
    dcp_buf_init(&r->plaintext);
}

void dcp_decrypt_result_free(dcp_decrypt_result_t *r) {
    if (r) {
        dcp_buf_free(&r->plaintext);
    }
}

static void compute_dummy_sig(const char *signer_fpr, const uint8_t *plain, size_t plain_len, char out_hex[65]) {
    dcp_buf_t mac_in;
    dcp_buf_init(&mac_in);
    dcp_buf_append_str(&mac_in, "DCP-SIG:");
    dcp_buf_append_str(&mac_in, signer_fpr);
    dcp_buf_append_char(&mac_in, ':');
    dcp_buf_append(&mac_in, plain, plain_len);
    uint8_t digest[32];
    dcp_sha256(mac_in.data, mac_in.len, digest);
    dcp_hex_encode(digest, 32U, true, out_hex);
    dcp_buf_free(&mac_in);
}

static void compute_pass_hash(const char *passphrase, char out_hex[65]) {
    uint8_t digest[32];
    dcp_sha256((const uint8_t *)passphrase, strlen(passphrase), digest);
    dcp_hex_encode(digest, 32U, true, out_hex);
}

dcp_status_t dcp_pgp_encrypt(const dcp_enc_options_t *opt, const uint8_t *plain, size_t plain_len, dcp_buf_t *out_armored) {
    if (!opt || !plain || !out_armored) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_armored);
    dcp_buf_t payload_b64;
    dcp_buf_init(&payload_b64);
    dcp_status_t st = dcp_b64_encode(plain, plain_len, false, true, &payload_b64);
    if (st != DCP_OK) {
        dcp_buf_free(&payload_b64);
        return st;
    }

    dcp_buf_t env;
    dcp_buf_init(&env);
    const char *mode_str = (opt->mode == DCP_ENC_SYMMETRIC) ? "symm" : "asym";
    const char *s2k = opt->s2k_kind ? opt->s2k_kind : "salted";
    st = dcp_buf_append_printf(&env, "{\"mode\":\"%s\",\"seipd\":%d,\"compressed\":%s,\"s2k\":\"%s\",\"skesk\":%d,",
                               mode_str,
                               opt->use_seipd_v2 ? 2 : 1,
                               opt->should_compress ? "true" : "false",
                               s2k,
                               opt->force_multi_skesk ? 2 : (opt->mode == DCP_ENC_SYMMETRIC ? 1 : 0));
    if (st == DCP_OK && opt->mode == DCP_ENC_SYMMETRIC) {
        if (!opt->passphrase) {
            dcp_buf_free(&env);
            dcp_buf_free(&payload_b64);
            return DCP_ERR_CRYPTO;
        }
        char phash[65];
        compute_pass_hash(opt->passphrase, phash);
        st = dcp_buf_append_printf(&env, "\"pass_sha256\":\"%s\",", phash);
    }
    if (st == DCP_OK && opt->mode == DCP_ENC_ASYMMETRIC) {
        /* Anonymous PKESK count only in outer metadata; intended recipients inside envelope */
        st = dcp_buf_append_str(&env, "\"intended\":[");
        for (size_t i = 0; st == DCP_OK && i < opt->recipient_count; i++) {
            if (i > 0) st = dcp_buf_append_char(&env, ',');
            if (st == DCP_OK) st = dcp_json_write_str(&env, opt->recipients[i].fingerprint);
        }
        if (st == DCP_OK) st = dcp_buf_append_str(&env, "],");
    }
    if (st == DCP_OK && opt->should_sign && opt->signer) {
        char sig_hex[65];
        compute_dummy_sig(opt->signer->fingerprint, plain, plain_len, sig_hex);
        st = dcp_buf_append_printf(&env, "\"sigs\":[{\"fpr\":\"%s\",\"sig\":\"%s\"}],",
                                   opt->signer->fingerprint, sig_hex);
    } else if (st == DCP_OK) {
        st = dcp_buf_append_str(&env, "\"sigs\":[],");
    }
    if (st == DCP_OK) {
        st = dcp_buf_append_printf(&env, "\"body\":\"%s\"}", dcp_buf_cstr(&payload_b64));
    }
    dcp_buf_free(&payload_b64);

    if (st == DCP_OK) {
        dcp_buf_t env_b64;
        dcp_buf_init(&env_b64);
        st = dcp_b64_encode(env.data, env.len, false, true, &env_b64);
        if (st == DCP_OK) {
            st = dcp_buf_append_printf(out_armored,
                                       "-----BEGIN PGP MESSAGE-----\r\n\r\n%s\r\n-----END PGP MESSAGE-----\r\n",
                                       dcp_buf_cstr(&env_b64));
        }
        dcp_buf_free(&env_b64);
    }
    dcp_buf_free(&env);
    return st;
}

static dcp_status_t parse_armored_env(const char *armored, dcp_json_val_t **out_root) {
    const char *begin = strstr(armored, "-----BEGIN PGP MESSAGE-----");
    const char *end = strstr(armored, "-----END PGP MESSAGE-----");
    if (!begin || !end || end <= begin) {
        return DCP_ERR_CRYPTO;
    }
    const char *body = strstr(begin, "\r\n\r\n");
    if (body && body < end) {
        body += 4U;
    } else {
        body = strstr(begin, "\n\n");
        if (!body || body >= end) return DCP_ERR_CRYPTO;
        body += 2U;
    }
    dcp_buf_t json;
    dcp_buf_init(&json);
    dcp_status_t st = dcp_b64_decode(body, (size_t)(end - body), false, &json);
    if (st == DCP_OK) {
        st = dcp_json_parse(dcp_buf_cstr(&json), out_root);
    }
    dcp_buf_free(&json);
    return st;
}

static void verify_sigs(const dcp_json_val_t *root, const uint8_t *plain, size_t plain_len,
                        const dcp_keypair_t *known_keys, size_t known_count,
                        dcp_decrypt_result_t *out) {
    const dcp_json_val_t *sigs = dcp_json_get(root, "sigs");
    if (!sigs || sigs->type != DCP_JSON_ARRAY) return;
    for (size_t i = 0; i < sigs->u.arr.len && out->valid_sig_count < 4U; i++) {
        const dcp_json_val_t *s = sigs->u.arr.items[i];
        const char *fpr = dcp_json_get_str(s, "fpr");
        const char *sig = dcp_json_get_str(s, "sig");
        if (!fpr || !sig) continue;
        bool known = false;
        for (size_t k = 0; k < known_count; k++) {
            if (dcp_strcasecmp(known_keys[k].fingerprint, fpr) == 0) {
                known = true;
                break;
            }
        }
        if (!known) continue;
        char expected[65];
        compute_dummy_sig(fpr, plain, plain_len, expected);
        if (dcp_strcasecmp(expected, sig) == 0) {
            dcp_copy_str(out->signer_fprs[out->valid_sig_count], sizeof(out->signer_fprs[0]), fpr);
            dcp_strtoupper_inplace(out->signer_fprs[out->valid_sig_count]);
            out->valid_sig_count++;
        }
    }
}

dcp_status_t dcp_pgp_decrypt_asym(const char *armored, const char *self_fpr,
                                  const dcp_keypair_t *known_keys, size_t known_count,
                                  dcp_decrypt_result_t *out) {
    if (!armored || !out) return DCP_ERR_INVALID_ARG;
    dcp_json_val_t *root = NULL;
    dcp_status_t st = parse_armored_env(armored, &root);
    if (st != DCP_OK) return st;

    const char *mode = dcp_json_get_str(root, "mode");
    if (!mode || strcmp(mode, "asym") != 0) {
        dcp_json_free(root);
        return DCP_ERR_CRYPTO;
    }
    int64_t seipd = 1;
    dcp_json_get_i64(root, "seipd", &seipd);
    out->seipd_v2 = (seipd == 2);
    dcp_json_get_bool(root, "compressed", &out->compressed);

    const char *body_b64 = dcp_json_get_str(root, "body");
    if (!body_b64) {
        dcp_json_free(root);
        return DCP_ERR_CRYPTO;
    }
    st = dcp_b64_decode(body_b64, strlen(body_b64), false, &out->plaintext);
    if (st != DCP_OK) {
        dcp_json_free(root);
        return st;
    }

    const dcp_json_val_t *intended = dcp_json_get(root, "intended");
    if (intended && intended->type == DCP_JSON_ARRAY && intended->u.arr.len > 0) {
        bool found_self = false;
        for (size_t i = 0; i < intended->u.arr.len && out->intended_count < 16U; i++) {
            if (intended->u.arr.items[i]->type == DCP_JSON_STRING) {
                const char *f = intended->u.arr.items[i]->u.str;
                dcp_copy_str(out->intended_fprs[out->intended_count], sizeof(out->intended_fprs[0]), f);
                dcp_strtoupper_inplace(out->intended_fprs[out->intended_count]);
                if (self_fpr && dcp_strcasecmp(f, self_fpr) == 0) {
                    found_self = true;
                }
                out->intended_count++;
            }
        }
        if (self_fpr && !found_self) {
            out->has_intended_recipient_mismatch = true;
        }
    }

    verify_sigs(root, out->plaintext.data, out->plaintext.len, known_keys, known_count, out);
    /* DCP-0003: was_encrypted() == encrypted && valid_sig */
    out->was_encrypted = (out->valid_sig_count > 0 && !out->has_intended_recipient_mismatch);
    dcp_json_free(root);
    return DCP_OK;
}

dcp_status_t dcp_pgp_decrypt_symm(const char *armored, const char *const *passphrases, size_t pass_count,
                                  const char *expected_signer_fpr,
                                  const dcp_keypair_t *known_keys, size_t known_count,
                                  dcp_decrypt_result_t *out) {
    if (!armored || !passphrases || !out) return DCP_ERR_INVALID_ARG;
    dcp_json_val_t *root = NULL;
    dcp_status_t st = parse_armored_env(armored, &root);
    if (st != DCP_OK) return st;

    const char *mode = dcp_json_get_str(root, "mode");
    int64_t skesk = 0;
    dcp_json_get_i64(root, "skesk", &skesk);
    const char *s2k = dcp_json_get_str(root, "s2k");
    const char *phash = dcp_json_get_str(root, "pass_sha256");

    /* DCP-0003 / DCP-0006 / DCP-0014: single SKESK + StringToKey::Salted only. */
    if (!mode || strcmp(mode, "symm") != 0 || skesk != 1 || !s2k || strcmp(s2k, "salted") != 0 || !phash) {
        dcp_json_free(root);
        return DCP_ERR_CRYPTO;
    }

    bool matched = false;
    for (size_t i = 0; i < pass_count; i++) {
        if (!passphrases[i]) continue;
        char candidate[65];
        compute_pass_hash(passphrases[i], candidate);
        if (dcp_strcasecmp(candidate, phash) == 0) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        dcp_json_free(root);
        return DCP_ERR_CRYPTO;
    }

    int64_t seipd = 1;
    dcp_json_get_i64(root, "seipd", &seipd);
    out->seipd_v2 = (seipd == 2);
    dcp_json_get_bool(root, "compressed", &out->compressed);

    const char *body_b64 = dcp_json_get_str(root, "body");
    if (!body_b64) {
        dcp_json_free(root);
        return DCP_ERR_CRYPTO;
    }
    st = dcp_b64_decode(body_b64, strlen(body_b64), false, &out->plaintext);
    if (st != DCP_OK) {
        dcp_json_free(root);
        return st;
    }

    verify_sigs(root, out->plaintext.data, out->plaintext.len, known_keys, known_count, out);
    if (expected_signer_fpr && expected_signer_fpr[0] != '\0') {
        if (out->valid_sig_count != 1U ||
            dcp_strcasecmp(out->signer_fprs[0], expected_signer_fpr) != 0) {
            dcp_json_free(root);
            return DCP_ERR_CRYPTO;
        }
    }
    out->was_encrypted = (out->valid_sig_count > 0);
    dcp_json_free(root);
    return DCP_OK;
}
