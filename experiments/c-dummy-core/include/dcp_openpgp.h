/**
 * @file dcp_openpgp.h
 * @brief Real RFC 4880 / RFC 6637 / RFC 9580 OpenPGP engine backed by OpenSSL
 *        libcrypto + zlib for the experimental C core (DCP-0003, DCP-0006).
 *
 * Supports:
 * - Ed25519Legacy (alg 22) + ECDH Curve25519Legacy (alg 18) v4 key generation
 *   with self-cert, subkey binding, Features (MDC | SEIPDv2), and
 *   relays@chatmail.at notation.
 * - Transferable Public Key parsing (v4 & v6 primary keys, alg 18 & alg 25
 *   encryption subkeys).
 * - ASCII armor encode/decode with CRC-24.
 * - Symmetric v6 SKESK (Salted SHA-256) + v2 SEIPD (AES-128-OCB, 8 KiB chunks).
 * - Asymmetric v6 PKESK (RFC 9580, anonymous) + v2 SEIPD (AES-128-OCB) or
 *   v3 PKESK (ECDH Curve25519Legacy, anonymous) + v1 SEIPD (AES-128-CFB + MDC)
 *   with inline Ed25519 signatures (OPS + Literal Data + Signature), signature
 *   verification, and optional ZLIB/ZIP compression.
 */
#ifndef DCP_OPENPGP_H
#define DCP_OPENPGP_H

#include "dcp_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dcp_pgp_pubkey {
    uint8_t  version;                /* 4 or 6 */
    uint8_t  fpr[32];                /* 20B for v4, 32B for v6 */
    size_t   fpr_len;
    char     fpr_hex[65];            /* uppercase hex */
    uint8_t  primary_alg;            /* 22=EdDSALegacy, 27=Ed25519 */
    uint8_t  primary_pub[32];
    uint8_t  subkey_version;
    uint8_t  subkey_alg;             /* 18=ECDH, 25=X25519 */
    uint8_t  subkey_fpr[32];
    size_t   subkey_fpr_len;
    uint8_t  subkey_pub[32];
    uint8_t  kdf_hash;               /* default 8 (SHA-256) */
    uint8_t  kdf_cipher;             /* default 7 (AES-128) or 9 (AES-256) */
    bool     has_subkey;
    bool     supports_seipd_v2;
    uint32_t created_at;
    char     relays[DCP_MAX_RELAYS][128];
    size_t   relay_count;
} dcp_pgp_pubkey_t;

typedef struct dcp_pgp_keypair {
    dcp_pgp_pubkey_t pub;
    uint8_t          primary_priv[32]; /* Ed25519 seed */
    uint8_t          subkey_priv[32];  /* X25519 raw private key */
    uint8_t          uid_addr[256];
    dcp_buf_t        tpk_bin;          /* serialized Transferable Public Key */
} dcp_pgp_keypair_t;

typedef struct dcp_pgp_dec_info {
    dcp_buf_t plaintext;
    bool      was_encrypted;
    bool      seipd_v2;
    bool      compressed;
    bool      has_signature;
    bool      sig_verified;
    uint8_t   signer_fpr[32];
    size_t    signer_fpr_len;
    char      signer_fpr_hex[65];
} dcp_pgp_dec_info_t;

void dcp_pgp_keypair_free(dcp_pgp_keypair_t *kp);
void dcp_pgp_dec_info_init(dcp_pgp_dec_info_t *d);
void dcp_pgp_dec_info_free(dcp_pgp_dec_info_t *d);

/** Generate a real OpenPGP v4 Ed25519Legacy + ECDH Curve25519Legacy keypair. */
dcp_status_t dcp_openpgp_keygen(
    const char        *addr,
    const char        *relay_addr,
    uint32_t           now,
    dcp_pgp_keypair_t *out);

/** Restore a persisted keypair from raw Ed25519/X25519 private keys and binary TPK. */
dcp_status_t dcp_openpgp_keypair_load(
    const char        *uid_addr,
    const uint8_t      primary_priv[32],
    const uint8_t      subkey_priv[32],
    const uint8_t     *tpk_bin,
    size_t             tpk_len,
    dcp_pgp_keypair_t *out);

/** Encode/decode ASCII armor (PGP MESSAGE / PGP PUBLIC KEY BLOCK) with CRC-24. */
dcp_status_t dcp_openpgp_armor_encode(const char *label, const uint8_t *bin, size_t len, bool with_crc, dcp_buf_t *out);
dcp_status_t dcp_openpgp_armor_decode(const char *armor, dcp_buf_t *out_bin);

/** Parse a binary Transferable Public Key (v4 or v6). */
dcp_status_t dcp_openpgp_parse_pubkey(const uint8_t *tpk, size_t len, dcp_pgp_pubkey_t *out);

/** Extract Autocrypt keydata base64 -> parsed public key. */
dcp_status_t dcp_openpgp_parse_autocrypt_key(const char *b64_keydata, dcp_pgp_pubkey_t *out);

/** Symmetric v6 SKESK (Salted SHA-256) + v2 SEIPD (AES-128-OCB, 8 KiB chunks). */
dcp_status_t dcp_openpgp_symm_encrypt(
    const uint8_t           *plain,
    size_t                   plain_len,
    const char              *passphrase,
    const dcp_pgp_keypair_t *signer, /* NULL for unsigned vc-request-pubkey */
    bool                     compress,
    dcp_buf_t               *out_armored);

/** Asymmetric v3 PKESK (ECDH Curve25519Legacy, anonymous) + SEIPDv2/v1. */
dcp_status_t dcp_openpgp_asym_encrypt(
    const uint8_t           *plain,
    size_t                   plain_len,
    const dcp_pgp_pubkey_t  *recipients,
    size_t                   recipient_count,
    const dcp_pgp_keypair_t *signer,
    bool                     compress,
    dcp_buf_t               *out_armored);

/** Decrypt armored OpenPGP message using symmetric passphrase and/or own secret key. */
dcp_status_t dcp_openpgp_decrypt(
    const char              *armored,
    const dcp_pgp_keypair_t *self_key,
    const char *const       *symm_passphrases,
    size_t                   symm_pass_count,
    const dcp_pgp_pubkey_t  *known_pubs,
    size_t                   known_pub_count,
    dcp_pgp_dec_info_t      *out);

/** Helper: compute CRC-24 (RFC 4880 §6.1). */
uint32_t dcp_openpgp_crc24(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* DCP_OPENPGP_H */
