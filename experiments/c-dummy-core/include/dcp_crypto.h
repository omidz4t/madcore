/**
 * @file dcp_crypto.h
 * @brief Pure ISO C11 SHA-1, SHA-256, Base64 (std & URL-safe), Base32,
 *        RFC 2047 B-encoding, and deterministic dummy OpenPGP/Autocrypt
 *        envelope primitives (DCP-0003, DCP-0004, DCP-0006, DCP-0007, DCP-0014,
 *        DCP-0024, DCP-0026, DCP-0029).
 *
 * NOTE: The dummy OpenPGP envelope provides exact protocol-level framing,
 * fingerprint verification, anonymous recipient hiding, SEIPDv2 / Salted-S2K
 * metadata checks, IntendedRecipientFingerprint checks, single-SKESK checks,
 * and anti-spoofing signature verification WITHOUT cryptographic security.
 */
#ifndef DCP_CRYPTO_H
#define DCP_CRYPTO_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------- */
/* SHA-1 (FIPS 180-4) — used by DCP-0029 consistent colors & OpenPGP v4 fpr   */
/* -------------------------------------------------------------------------- */

void dcp_sha1(const uint8_t *data, size_t len, uint8_t out[20]);

/* -------------------------------------------------------------------------- */
/* SHA-256 (FIPS 180-4) — used by DCP-0025 self_addr, DCP-0012 SPKI, dummy sig*/
/* -------------------------------------------------------------------------- */

void dcp_sha256(const uint8_t *data, size_t len, uint8_t out[32]);
void dcp_hex_encode(const uint8_t *data, size_t len, bool upper, char *out);
dcp_status_t dcp_hex_decode(const char *hex, dcp_buf_t *out);

/* -------------------------------------------------------------------------- */
/* Base64 (RFC 4648 std & URL-safe) and Base32 (RFC 4648)                     */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_b64_encode(const uint8_t *in, size_t len, bool url_safe, bool pad, dcp_buf_t *out);
dcp_status_t dcp_b64_decode(const char *in, size_t len, bool url_safe, dcp_buf_t *out);
dcp_status_t dcp_b64_wrap_spaces(const char *b64, size_t first_line_off, size_t width, dcp_buf_t *out);
dcp_status_t dcp_base32_encode(const uint8_t *in, size_t len, bool lower, bool pad, dcp_buf_t *out);
dcp_status_t dcp_base32_decode(const char *in, size_t len, dcp_buf_t *out);

/* Single unbroken RFC 2047 B-encoded word (DCP-0013, DCP-0016, DCP-0027) */
dcp_status_t dcp_rfc2047_b_encode(const char *utf8, dcp_buf_t *out);
dcp_status_t dcp_rfc2047_b_decode(const char *encoded, dcp_buf_t *out);

/* -------------------------------------------------------------------------- */
/* Dummy OpenPGP key & certificate model (DCP-0003, DCP-0007)                 */
/* -------------------------------------------------------------------------- */

#define DCP_FPR_MAX_LEN 64U

typedef struct dcp_keypair {
    char     fingerprint[DCP_FPR_MAX_LEN + 1U]; /* 40 or 64 uppercase hex */
    char     secret_hex[65];                    /* dummy signing key material */
    int64_t  dks_timestamp;                     /* Direct Key Signature ts */
    char     relays[DCP_MAX_RELAYS][128];       /* relays@chatmail.at notation */
    size_t   relay_count;
    bool     supports_seipd_v2;
    bool     has_secret;
} dcp_keypair_t;

void         dcp_keypair_generate(dcp_rng_t *rng, const char *initial_relay, int64_t now, dcp_keypair_t *out);
void         dcp_keypair_public_copy(const dcp_keypair_t *src, dcp_keypair_t *dst);
dcp_status_t dcp_keypair_set_relays(dcp_keypair_t *kp, const char *const *relays, size_t count, int64_t ts);
dcp_status_t dcp_keypair_format_relays(const dcp_keypair_t *kp, char *out, size_t out_cap);
bool         dcp_keypair_covers_all_relays(const dcp_keypair_t *kp, const char *const *relays, size_t count);
dcp_status_t dcp_keypair_encode_b64(const dcp_keypair_t *kp, dcp_buf_t *out_b64);
dcp_status_t dcp_keypair_decode_b64(const char *b64, dcp_keypair_t *out_pub);
dcp_status_t dcp_keypair_armor(const dcp_keypair_t *kp, bool include_secret, dcp_buf_t *out);
dcp_status_t dcp_keypair_merge(dcp_keypair_t *dst, const dcp_keypair_t *incoming);

/* -------------------------------------------------------------------------- */
/* Dummy OpenPGP/MIME encrypted envelope (DCP-0003, DCP-0006, DCP-0007, 0014) */
/* -------------------------------------------------------------------------- */

typedef enum dcp_enc_mode {
    DCP_ENC_NONE = 0,
    DCP_ENC_ASYMMETRIC = 1,
    DCP_ENC_SYMMETRIC = 2
} dcp_enc_mode_t;

typedef struct dcp_enc_options {
    dcp_enc_mode_t mode;
    bool           should_sign;
    bool           should_compress;
    bool           use_seipd_v2;
    const char    *s2k_kind;            /* "salted" (allowed) vs "iterated"/"argon2" (rejected) */
    const dcp_keypair_t *signer;        /* required if should_sign */
    const dcp_keypair_t *recipients;    /* array for asymmetric */
    size_t         recipient_count;
    const char    *passphrase;          /* required for symmetric */
    bool           force_multi_skesk;   /* negative test helper */
} dcp_enc_options_t;

typedef struct dcp_decrypt_result {
    dcp_buf_t plaintext;
    bool      was_encrypted;
    bool      seipd_v2;
    bool      compressed;
    size_t    valid_sig_count;
    char      signer_fprs[4][DCP_FPR_MAX_LEN + 1U];
    char      intended_fprs[16][DCP_FPR_MAX_LEN + 1U];
    size_t    intended_count;
    bool      has_intended_recipient_mismatch;
} dcp_decrypt_result_t;

void dcp_decrypt_result_init(dcp_decrypt_result_t *r);
void dcp_decrypt_result_free(dcp_decrypt_result_t *r);

dcp_status_t dcp_pgp_encrypt(const dcp_enc_options_t *opt, const uint8_t *plain, size_t plain_len, dcp_buf_t *out_armored);
dcp_status_t dcp_pgp_decrypt_asym(const char *armored, const char *self_fpr, const dcp_keypair_t *known_keys, size_t known_count, dcp_decrypt_result_t *out);
dcp_status_t dcp_pgp_decrypt_symm(const char *armored, const char *const *passphrases, size_t pass_count, const char *expected_signer_fpr, const dcp_keypair_t *known_keys, size_t known_count, dcp_decrypt_result_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DCP_CRYPTO_H */
