/**
 * @file dcp_openpgp.c
 * @brief Real RFC 4880 / RFC 6637 / RFC 9580 OpenPGP implementation using
 *        OpenSSL libcrypto (Ed25519, X25519, AES-128-OCB, AES-128-CFB,
 *        AES-KEY-WRAP, HKDF-SHA256, SHA-1, SHA-256) and zlib.
 */
#include "dcp_openpgp.h"
#include "dcp_crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <zlib.h>

/* RFC 6637 OIDs */
static const uint8_t OID_ED25519_LEGACY[] = { 0x2B, 0x06, 0x01, 0x04, 0x01, 0xDA, 0x47, 0x0F, 0x01 };
static const uint8_t OID_CV25519_LEGACY[] = { 0x2B, 0x06, 0x01, 0x04, 0x01, 0x97, 0x55, 0x01, 0x05, 0x01 };

/* -------------------------------------------------------------------------- */
/* Byte helpers                                                               */
/* -------------------------------------------------------------------------- */

static void put_be16(dcp_buf_t *b, uint16_t v) {
    uint8_t x[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xffU) };
    dcp_buf_append(b, x, 2U);
}

static void put_be32(dcp_buf_t *b, uint32_t v) {
    uint8_t x[4] = {
        (uint8_t)(v >> 24), (uint8_t)(v >> 16),
        (uint8_t)(v >> 8),  (uint8_t)(v & 0xffU)
    };
    dcp_buf_append(b, x, 4U);
}

static void put_be64_arr(uint8_t out[8], uint64_t v) {
    for (int i = 0; i < 8; i++) {
        out[i] = (uint8_t)((v >> (56 - i * 8)) & 0xffU);
    }
}

static uint16_t get_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static void put_mpi_raw(dcp_buf_t *b, const uint8_t *data, size_t len) {
    size_t skip = 0;
    while (skip + 1U < len && data[skip] == 0) skip++;
    size_t rem = len - skip;
    uint16_t bits = 0;
    if (rem > 0) {
        uint8_t top = data[skip];
        unsigned int topbits = 0;
        while (top > 0) { topbits++; top >>= 1; }
        bits = (uint16_t)((rem - 1U) * 8U + topbits);
    }
    put_be16(b, bits);
    if (rem > 0) dcp_buf_append(b, data + skip, rem);
}

/* Native 0x40-prefixed 32-byte point MPI for Ed25519Legacy / Curve25519Legacy */
static void put_mpi_040(dcp_buf_t *b, const uint8_t raw32[32]) {
    uint8_t buf[33];
    buf[0] = 0x40U;
    memcpy(buf + 1U, raw32, 32U);
    put_mpi_raw(b, buf, sizeof(buf));
}

/* Write new-format OpenPGP packet */
static void put_packet(dcp_buf_t *out, uint8_t tag, const uint8_t *body, size_t len) {
    uint8_t hdr = (uint8_t)(0xC0U | (tag & 0x3FU));
    dcp_buf_append_char(out, (char)hdr);
    if (len < 192U) {
        uint8_t l = (uint8_t)len;
        dcp_buf_append(out, &l, 1U);
    } else if (len < 8384U) {
        size_t adj = len - 192U;
        uint8_t l[2] = { (uint8_t)((adj >> 8) + 192U), (uint8_t)(adj & 0xffU) };
        dcp_buf_append(out, l, 2U);
    } else {
        uint8_t l[5] = {
            0xFFU,
            (uint8_t)(len >> 24), (uint8_t)(len >> 16),
            (uint8_t)(len >> 8),  (uint8_t)(len & 0xffU)
        };
        dcp_buf_append(out, l, 5U);
    }
    if (len > 0) dcp_buf_append(out, body, len);
}

/* Parse next OpenPGP packet (old & new formats, incl. partial body lengths). */
static bool read_packet(const uint8_t *src, size_t src_len, size_t *io_pos,
                        uint8_t *out_tag, dcp_buf_t *out_body) {
    dcp_buf_clear(out_body);
    if (*io_pos >= src_len) return false;
    uint8_t ctb = src[(*io_pos)++];
    if ((ctb & 0x80U) == 0U) return false;

    if ((ctb & 0x40U) != 0U) {
        /* New format */
        *out_tag = (uint8_t)(ctb & 0x3FU);
        for (;;) {
            if (*io_pos >= src_len) return false;
            uint8_t o1 = src[(*io_pos)++];
            if (o1 < 192U) {
                if (*io_pos + o1 > src_len) return false;
                dcp_buf_append(out_body, src + *io_pos, o1);
                *io_pos += o1;
                break;
            } else if (o1 < 224U) {
                if (*io_pos >= src_len) return false;
                uint8_t o2 = src[(*io_pos)++];
                size_t blen = (((size_t)o1 - 192U) << 8) + (size_t)o2 + 192U;
                if (*io_pos + blen > src_len) return false;
                dcp_buf_append(out_body, src + *io_pos, blen);
                *io_pos += blen;
                break;
            } else if (o1 == 255U) {
                if (*io_pos + 4U > src_len) return false;
                size_t blen = get_be32(src + *io_pos);
                *io_pos += 4U;
                if (*io_pos + blen > src_len) return false;
                dcp_buf_append(out_body, src + *io_pos, blen);
                *io_pos += blen;
                break;
            } else {
                /* Partial body length (224..254) */
                size_t blen = (size_t)1U << (o1 & 0x1FU);
                if (*io_pos + blen > src_len) return false;
                dcp_buf_append(out_body, src + *io_pos, blen);
                *io_pos += blen;
            }
        }
        return true;
    } else {
        /* Old format */
        *out_tag = (uint8_t)((ctb >> 2) & 0x0FU);
        uint8_t lt = (uint8_t)(ctb & 0x03U);
        size_t blen = 0;
        if (lt == 0U) {
            if (*io_pos + 1U > src_len) return false;
            blen = src[(*io_pos)++];
        } else if (lt == 1U) {
            if (*io_pos + 2U > src_len) return false;
            blen = get_be16(src + *io_pos);
            *io_pos += 2U;
        } else if (lt == 2U) {
            if (*io_pos + 4U > src_len) return false;
            blen = get_be32(src + *io_pos);
            *io_pos += 4U;
        } else {
            blen = src_len - *io_pos;
        }
        if (*io_pos + blen > src_len) return false;
        dcp_buf_append(out_body, src + *io_pos, blen);
        *io_pos += blen;
        return true;
    }
}

/* -------------------------------------------------------------------------- */
/* CRC-24 & ASCII Armor (RFC 4880 §6)                                         */
/* -------------------------------------------------------------------------- */

uint32_t dcp_openpgp_crc24(const uint8_t *data, size_t len) {
    uint32_t crc = 0xB704CEU;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i] << 16;
        for (int b = 0; b < 8; b++) {
            crc <<= 1;
            if (crc & 0x1000000U) crc ^= 0x1864CFBU;
        }
    }
    return crc & 0xFFFFFFU;
}

dcp_status_t dcp_openpgp_armor_encode(const char *label, const uint8_t *bin, size_t len, bool with_crc, dcp_buf_t *out) {
    dcp_buf_clear(out);
    dcp_buf_t b64;
    dcp_buf_init(&b64);
    dcp_status_t st = dcp_b64_encode(bin, len, false, true, &b64);
    if (st != DCP_OK) {
        dcp_buf_free(&b64);
        return st;
    }
    dcp_buf_append_printf(out, "-----BEGIN %s-----\r\n\r\n", label);
    const char *s = dcp_buf_cstr(&b64);
    for (size_t i = 0; i < b64.len; i += 76U) {
        size_t chunk = (b64.len - i > 76U) ? 76U : (b64.len - i);
        dcp_buf_append(out, s + i, chunk);
        dcp_buf_append_str(out, "\r\n");
    }
    dcp_buf_free(&b64);
    if (with_crc) {
        uint32_t crc = dcp_openpgp_crc24(bin, len);
        uint8_t cb[3] = { (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)(crc & 0xffU) };
        dcp_buf_t cb64;
        dcp_buf_init(&cb64);
        dcp_b64_encode(cb, 3U, false, true, &cb64);
        dcp_buf_append_printf(out, "=%s\r\n", dcp_buf_cstr(&cb64));
        dcp_buf_free(&cb64);
    }
    return dcp_buf_append_printf(out, "-----END %s-----\r\n", label);
}

dcp_status_t dcp_openpgp_armor_decode(const char *armor, dcp_buf_t *out_bin) {
    if (!armor || !out_bin) return DCP_ERR_INVALID_ARG;
    dcp_buf_clear(out_bin);
    const char *begin = strstr(armor, "-----BEGIN PGP ");
    if (!begin) return DCP_ERR_PARSE;
    const char *end = strstr(begin, "-----END PGP ");
    if (!end) return DCP_ERR_PARSE;
    const char *body = strstr(begin, "\r\n\r\n");
    if (body && body < end) body += 4;
    else {
        body = strstr(begin, "\n\n");
        if (!body || body >= end) return DCP_ERR_PARSE;
        body += 2;
    }
    /* Stop before CRC-24 line starting with '=' at line start */
    const char *crc_line = NULL;
    for (const char *p = body; p < end; ) {
        if (*p == '=') { crc_line = p; break; }
        const char *nl = strchr(p, '\n');
        if (!nl || nl >= end) break;
        p = nl + 1;
    }
    size_t blen = (size_t)((crc_line ? crc_line : end) - body);
    return dcp_b64_decode(body, blen, false, out_bin);
}

/* -------------------------------------------------------------------------- */
/* OpenSSL crypto helpers                                                     */
/* -------------------------------------------------------------------------- */

static bool hkdf_sha256(const uint8_t *ikm, size_t ikm_len,
                        const uint8_t *salt, size_t salt_len,
                        const uint8_t *info, size_t info_len,
                        uint8_t *out, size_t out_len) {
    EVP_KDF *kdf = EVP_KDF_fetch(NULL, "HKDF", NULL);
    if (!kdf) return false;
    EVP_KDF_CTX *kctx = EVP_KDF_CTX_new(kdf);
    EVP_KDF_free(kdf);
    if (!kctx) return false;

    char digest_name[] = "SHA256";
    OSSL_PARAM params[5];
    size_t n = 0;
    params[n++] = OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest_name, 0);
    params[n++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, (void *)ikm, ikm_len);
    if (salt && salt_len > 0) {
        params[n++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, (void *)salt, salt_len);
    }
    if (info && info_len > 0) {
        params[n++] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, (void *)info, info_len);
    }
    params[n] = OSSL_PARAM_construct_end();
    int ok = EVP_KDF_derive(kctx, out, out_len, params);
    EVP_KDF_CTX_free(kctx);
    return ok == 1;
}

static bool ocb128_crypt(bool encrypt, const uint8_t key[16], const uint8_t nonce[15],
                         const uint8_t *aad, size_t aad_len,
                         const uint8_t *in, size_t in_len,
                         uint8_t *out, uint8_t tag[16]) {
    EVP_CIPHER *cipher = EVP_CIPHER_fetch(NULL, "AES-128-OCB", NULL);
    if (!cipher) return false;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { EVP_CIPHER_free(cipher); return false; }

    bool ok = false;
    int len = 0, flen = 0;
    if (EVP_CipherInit_ex2(ctx, cipher, NULL, NULL, encrypt ? 1 : 0, NULL) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 15, NULL) != 1) goto done;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, 16, encrypt ? NULL : (void *)tag) != 1) goto done;
    if (EVP_CipherInit_ex2(ctx, NULL, key, nonce, encrypt ? 1 : 0, NULL) != 1) goto done;
    if (aad && aad_len > 0) {
        if (EVP_CipherUpdate(ctx, NULL, &len, aad, (int)aad_len) != 1) goto done;
    }
    if (in_len > 0) {
        if (EVP_CipherUpdate(ctx, out, &len, in, (int)in_len) != 1) goto done;
    }
    if (EVP_CipherFinal_ex(ctx, out ? (out + len) : NULL, &flen) != 1) goto done;
    if (encrypt) {
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, tag) != 1) goto done;
    }
    ok = true;
done:
    EVP_CIPHER_CTX_free(ctx);
    EVP_CIPHER_free(cipher);
    return ok;
}

static bool aes_kw_crypt(bool encrypt, uint8_t kdf_cipher, const uint8_t *kek,
                         const uint8_t *in, size_t in_len,
                         uint8_t *out, size_t *out_len) {
    const char *name = (kdf_cipher == 9U) ? "AES-256-WRAP" :
                       (kdf_cipher == 8U) ? "AES-192-WRAP" : "AES-128-WRAP";
    EVP_CIPHER *cipher = EVP_CIPHER_fetch(NULL, name, NULL);
    if (!cipher) return false;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) { EVP_CIPHER_free(cipher); return false; }

    bool ok = false;
    int len = 0, flen = 0;
    if (EVP_CipherInit_ex2(ctx, cipher, kek, NULL, encrypt ? 1 : 0, NULL) != 1) goto done;
    EVP_CIPHER_CTX_set_padding(ctx, 0);
    if (EVP_CipherUpdate(ctx, out, &len, in, (int)in_len) != 1) goto done;
    if (EVP_CipherFinal_ex(ctx, out + len, &flen) != 1) goto done;
    *out_len = (size_t)(len + flen);
    ok = true;
done:
    EVP_CIPHER_CTX_free(ctx);
    EVP_CIPHER_free(cipher);
    return ok;
}

static bool ed25519_sign(const uint8_t priv[32], const uint8_t *msg, size_t msg_len, uint8_t sig[64]) {
    EVP_PKEY *pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, priv, 32U);
    if (!pkey) return false;
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    size_t slen = 64U;
    bool ok = (mctx &&
               EVP_DigestSignInit(mctx, NULL, NULL, NULL, pkey) == 1 &&
               EVP_DigestSign(mctx, sig, &slen, msg, msg_len) == 1 &&
               slen == 64U);
    if (mctx) EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    return ok;
}

static bool ed25519_verify(const uint8_t pub[32], const uint8_t *msg, size_t msg_len, const uint8_t sig[64]) {
    EVP_PKEY *pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pub, 32U);
    if (!pkey) return false;
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    bool ok = (mctx &&
               EVP_DigestVerifyInit(mctx, NULL, NULL, NULL, pkey) == 1 &&
               EVP_DigestVerify(mctx, sig, 64U, msg, msg_len) == 1);
    if (mctx) EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    return ok;
}

static bool x25519_derive_shared(const uint8_t my_priv[32], const uint8_t peer_pub[32], uint8_t shared[32]) {
    EVP_PKEY *priv = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, my_priv, 32U);
    EVP_PKEY *pub  = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, peer_pub, 32U);
    EVP_PKEY_CTX *ctx = (priv && pub) ? EVP_PKEY_CTX_new(priv, NULL) : NULL;
    size_t slen = 32U;
    bool ok = (ctx &&
               EVP_PKEY_derive_init(ctx) == 1 &&
               EVP_PKEY_derive_set_peer(ctx, pub) == 1 &&
               EVP_PKEY_derive(ctx, shared, &slen) == 1 &&
               slen == 32U);
    if (ctx) EVP_PKEY_CTX_free(ctx);
    if (priv) EVP_PKEY_free(priv);
    if (pub) EVP_PKEY_free(pub);
    return ok;
}

static void s2k_salted_sha256(const char *passphrase, const uint8_t salt[8], uint8_t out_key[16]) {
    /* RFC 4880 §3.7.1.2 Salted S2K: SHA-256(salt || passphrase), take first 16 bytes */
    dcp_buf_t in;
    dcp_buf_init(&in);
    dcp_buf_append(&in, salt, 8U);
    dcp_buf_append_str(&in, passphrase);
    uint8_t digest[32];
    dcp_sha256(in.data, in.len, digest);
    memcpy(out_key, digest, 16U);
    dcp_buf_free(&in);
}

static void rfc6637_kdf(const uint8_t shared[32], uint8_t kdf_hash, uint8_t kdf_cipher,
                        const uint8_t recipient_fpr[20], uint8_t *out_kek, size_t kek_len) {
    /* Param = oid_len || oid || 0x12 || 0x03 || 0x01 || kdf_hash || kdf_cipher || "Anonymous Sender    " || fpr20 */
    dcp_buf_t in;
    dcp_buf_init(&in);
    uint8_t ctr[4] = { 0x00, 0x00, 0x00, 0x01 };
    dcp_buf_append(&in, ctr, 4U);
    dcp_buf_append(&in, shared, 32U);
    uint8_t oid_len = (uint8_t)sizeof(OID_CV25519_LEGACY);
    dcp_buf_append(&in, &oid_len, 1U);
    dcp_buf_append(&in, OID_CV25519_LEGACY, sizeof(OID_CV25519_LEGACY));
    uint8_t meta[5] = { 18U, 0x03U, 0x01U, kdf_hash, kdf_cipher };
    dcp_buf_append(&in, meta, 5U);
    dcp_buf_append(&in, "Anonymous Sender    ", 20U);
    dcp_buf_append(&in, recipient_fpr, 20U);
    uint8_t digest[64];
    unsigned int dlen = 0;
    const EVP_MD *md = (kdf_hash == 10U) ? EVP_sha512() : (kdf_hash == 9U ? EVP_sha384() : EVP_sha256());
    EVP_Digest(in.data, in.len, digest, &dlen, md, NULL);
    memcpy(out_kek, digest, kek_len);
    dcp_buf_free(&in);
}

static void compute_v4_fpr(const uint8_t *pkt_body, size_t len, uint8_t out_fpr[20]) {
    dcp_buf_t in;
    dcp_buf_init(&in);
    uint8_t hdr[3] = { 0x99U, (uint8_t)(len >> 8), (uint8_t)(len & 0xffU) };
    dcp_buf_append(&in, hdr, 3U);
    dcp_buf_append(&in, pkt_body, len);
    dcp_sha1(in.data, in.len, out_fpr);
    dcp_buf_free(&in);
}

static void compute_v6_fpr(const uint8_t *pkt_body, size_t len, uint8_t out_fpr[32]) {
    dcp_buf_t in;
    dcp_buf_init(&in);
    uint8_t hdr[5] = { 0x9BU, (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)(len & 0xffU) };
    dcp_buf_append(&in, hdr, 5U);
    dcp_buf_append(&in, pkt_body, len);
    dcp_sha256(in.data, in.len, out_fpr);
    dcp_buf_free(&in);
}

static void put_subpacket(dcp_buf_t *dst, uint8_t type, const uint8_t *data, size_t len) {
    uint8_t slen = (uint8_t)(len + 1U);
    dcp_buf_append(dst, &slen, 1U);
    dcp_buf_append(dst, &type, 1U);
    if (len > 0) dcp_buf_append(dst, data, len);
}

static void build_v4_sig(dcp_buf_t *out_sig_pkt, uint8_t sigtype, uint32_t now,
                         const dcp_pgp_keypair_t *signer,
                         const dcp_buf_t *hashed_sub, const dcp_buf_t *data_to_hash) {
    dcp_buf_t sig_hdr;
    dcp_buf_init(&sig_hdr);
    uint8_t meta[4] = { 4U, sigtype, 22U /* EdDSALegacy */, 8U /* SHA-256 */ };
    dcp_buf_append(&sig_hdr, meta, 4U);
    put_be16(&sig_hdr, (uint16_t)hashed_sub->len);
    dcp_buf_append(&sig_hdr, hashed_sub->data, hashed_sub->len);

    dcp_buf_t hash_in;
    dcp_buf_init(&hash_in);
    dcp_buf_append(&hash_in, data_to_hash->data, data_to_hash->len);
    dcp_buf_append(&hash_in, sig_hdr.data, sig_hdr.len);
    uint8_t trailer[6] = { 4U, 0xFFU, 0, 0, 0, 0 };
    uint32_t hlen = (uint32_t)sig_hdr.len;
    trailer[2] = (uint8_t)(hlen >> 24);
    trailer[3] = (uint8_t)(hlen >> 16);
    trailer[4] = (uint8_t)(hlen >> 8);
    trailer[5] = (uint8_t)(hlen & 0xffU);
    dcp_buf_append(&hash_in, trailer, 6U);

    uint8_t digest[32];
    dcp_sha256(hash_in.data, hash_in.len, digest);
    uint8_t ed_sig[64];
    ed25519_sign(signer->primary_priv, digest, 32U, ed_sig);
    (void)now;

    /* Unhashed subpacket: Issuer Key ID (16) */
    dcp_buf_t unhashed;
    dcp_buf_init(&unhashed);
    put_subpacket(&unhashed, 16U, signer->pub.fpr + 12U, 8U);

    dcp_buf_t pkt;
    dcp_buf_init(&pkt);
    dcp_buf_append(&pkt, sig_hdr.data, sig_hdr.len);
    put_be16(&pkt, (uint16_t)unhashed.len);
    dcp_buf_append(&pkt, unhashed.data, unhashed.len);
    dcp_buf_append(&pkt, digest, 2U); /* left 16 bits */
    put_mpi_raw(&pkt, ed_sig, 32U);       /* r */
    put_mpi_raw(&pkt, ed_sig + 32U, 32U); /* s */
    put_packet(out_sig_pkt, 2U, pkt.data, pkt.len);

    dcp_buf_free(&sig_hdr);
    dcp_buf_free(&hash_in);
    dcp_buf_free(&unhashed);
    dcp_buf_free(&pkt);
}

/* -------------------------------------------------------------------------- */
/* Key generation                                                             */
/* -------------------------------------------------------------------------- */

void dcp_pgp_keypair_free(dcp_pgp_keypair_t *kp) {
    if (kp) {
        dcp_buf_free(&kp->tpk_bin);
        memset(kp->primary_priv, 0, sizeof(kp->primary_priv));
        memset(kp->subkey_priv, 0, sizeof(kp->subkey_priv));
    }
}

void dcp_pgp_dec_info_init(dcp_pgp_dec_info_t *d) {
    memset(d, 0, sizeof(*d));
    dcp_buf_init(&d->plaintext);
}

void dcp_pgp_dec_info_free(dcp_pgp_dec_info_t *d) {
    if (d) dcp_buf_free(&d->plaintext);
}

dcp_status_t dcp_openpgp_keypair_load(const char *uid_addr,
                                      const uint8_t primary_priv[32],
                                      const uint8_t subkey_priv[32],
                                      const uint8_t *tpk_bin, size_t tpk_len,
                                      dcp_pgp_keypair_t *out) {
    if (!uid_addr || !primary_priv || !subkey_priv || !tpk_bin || tpk_len == 0U || !out) {
        return DCP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    dcp_buf_init(&out->tpk_bin);
    dcp_status_t st = dcp_openpgp_parse_pubkey(tpk_bin, tpk_len, &out->pub);
    if (st != DCP_OK) return st;
    memcpy(out->primary_priv, primary_priv, 32U);
    memcpy(out->subkey_priv, subkey_priv, 32U);
    dcp_copy_str((char *)out->uid_addr, sizeof(out->uid_addr), uid_addr);
    st = dcp_buf_append(&out->tpk_bin, tpk_bin, tpk_len);
    if (st != DCP_OK) dcp_pgp_keypair_free(out);
    return st;
}

dcp_status_t dcp_openpgp_keygen(const char *addr, const char *relay_addr, uint32_t now, dcp_pgp_keypair_t *out) {
    if (!addr || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    dcp_buf_init(&out->tpk_bin);
    dcp_copy_str((char *)out->uid_addr, sizeof(out->uid_addr), addr);

    /* Generate Ed25519 primary keypair */
    EVP_PKEY_CTX *ed_ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, NULL);
    EVP_PKEY *ed = NULL;
    if (!ed_ctx || EVP_PKEY_keygen_init(ed_ctx) != 1 || EVP_PKEY_keygen(ed_ctx, &ed) != 1) {
        if (ed_ctx) EVP_PKEY_CTX_free(ed_ctx);
        return DCP_ERR_CRYPTO;
    }
    EVP_PKEY_CTX_free(ed_ctx);
    size_t l32 = 32U;
    EVP_PKEY_get_raw_private_key(ed, out->primary_priv, &l32);
    EVP_PKEY_get_raw_public_key(ed, out->pub.primary_pub, &l32);
    EVP_PKEY_free(ed);

    /* Generate X25519 encryption subkey */
    EVP_PKEY_CTX *x_ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, NULL);
    EVP_PKEY *xk = NULL;
    if (!x_ctx || EVP_PKEY_keygen_init(x_ctx) != 1 || EVP_PKEY_keygen(x_ctx, &xk) != 1) {
        if (x_ctx) EVP_PKEY_CTX_free(x_ctx);
        return DCP_ERR_CRYPTO;
    }
    EVP_PKEY_CTX_free(x_ctx);
    l32 = 32U;
    EVP_PKEY_get_raw_private_key(xk, out->subkey_priv, &l32);
    EVP_PKEY_get_raw_public_key(xk, out->pub.subkey_pub, &l32);
    EVP_PKEY_free(xk);

    /* Build Tag 6 Primary Public Key (v4, EdDSALegacy) */
    dcp_buf_t pk_body;
    dcp_buf_init(&pk_body);
    uint8_t v4 = 4U, alg_ed = 22U, olen = (uint8_t)sizeof(OID_ED25519_LEGACY);
    dcp_buf_append(&pk_body, &v4, 1U);
    put_be32(&pk_body, now);
    dcp_buf_append(&pk_body, &alg_ed, 1U);
    dcp_buf_append(&pk_body, &olen, 1U);
    dcp_buf_append(&pk_body, OID_ED25519_LEGACY, sizeof(OID_ED25519_LEGACY));
    put_mpi_040(&pk_body, out->pub.primary_pub);

    out->pub.version = 4U;
    out->pub.primary_alg = 22U;
    out->pub.fpr_len = 20U;
    out->pub.created_at = now;
    out->pub.supports_seipd_v2 = true;
    compute_v4_fpr(pk_body.data, pk_body.len, out->pub.fpr);
    dcp_hex_encode(out->pub.fpr, 20U, true, out->pub.fpr_hex);

    /* Build Tag 14 Subkey (v4, ECDH Curve25519Legacy, SHA-256, AES-128) */
    dcp_buf_t sk_body;
    dcp_buf_init(&sk_body);
    uint8_t alg_ecdh = 18U, olen_cv = (uint8_t)sizeof(OID_CV25519_LEGACY);
    dcp_buf_append(&sk_body, &v4, 1U);
    put_be32(&sk_body, now);
    dcp_buf_append(&sk_body, &alg_ecdh, 1U);
    dcp_buf_append(&sk_body, &olen_cv, 1U);
    dcp_buf_append(&sk_body, OID_CV25519_LEGACY, sizeof(OID_CV25519_LEGACY));
    put_mpi_040(&sk_body, out->pub.subkey_pub);
    uint8_t kdf_params[4] = { 0x03U, 0x01U, 0x08U /* SHA-256 */, 0x07U /* AES-128 */ };
    dcp_buf_append(&sk_body, kdf_params, 4U);

    out->pub.has_subkey = true;
    out->pub.subkey_version = 4U;
    out->pub.subkey_alg = 18U;
    out->pub.subkey_fpr_len = 20U;
    out->pub.kdf_hash = 8U;
    out->pub.kdf_cipher = 7U;
    compute_v4_fpr(sk_body.data, sk_body.len, out->pub.subkey_fpr);

    /* Tag 13 User ID */
    char uid_str[280];
    snprintf(uid_str, sizeof(uid_str), "<%s>", addr);
    size_t uid_len = strlen(uid_str);

    /* Serialize Tag 6 */
    put_packet(&out->tpk_bin, 6U, pk_body.data, pk_body.len);

    /* Serialize Tag 13 */
    put_packet(&out->tpk_bin, 13U, (const uint8_t *)uid_str, uid_len);

    /* Self-certification Signature (sigtype 0x13) */
    dcp_buf_t hsub, sig_in;
    dcp_buf_init(&hsub);
    dcp_buf_init(&sig_in);
    uint8_t ts4[4] = { (uint8_t)(now >> 24), (uint8_t)(now >> 16), (uint8_t)(now >> 8), (uint8_t)(now & 0xffU) };
    put_subpacket(&hsub, 2U, ts4, 4U); /* CreationTime */
    uint8_t ifp[21]; ifp[0] = 4U; memcpy(ifp + 1U, out->pub.fpr, 20U);
    put_subpacket(&hsub, 33U, ifp, 21U); /* IssuerFingerprint */
    uint8_t kf = 0x03U; /* certify | sign */
    put_subpacket(&hsub, 27U, &kf, 1U);
    uint8_t pref_sym[3] = { 9U, 8U, 7U };
    put_subpacket(&hsub, 11U, pref_sym, 3U);
    uint8_t pref_hash[4] = { 8U, 9U, 10U, 11U };
    put_subpacket(&hsub, 21U, pref_hash, 4U);
    uint8_t pref_comp[2] = { 2U, 1U };
    put_subpacket(&hsub, 22U, pref_comp, 2U);
    uint8_t feat = 0x09U; /* MDC (0x01) | SEIPDv2 (0x08) */
    put_subpacket(&hsub, 30U, &feat, 1U);
    uint8_t pref_aead[2] = { 7U, 2U }; /* AES-128, OCB */
    put_subpacket(&hsub, 39U, pref_aead, 2U);
    if (relay_addr && relay_addr[0]) {
        /* Notation relays@chatmail.at */
        static const char NNAME[] = "relays@chatmail.at";
        size_t nnl = sizeof(NNAME) - 1U;
        size_t nvl = strlen(relay_addr);
        dcp_buf_t not;
        dcp_buf_init(&not);
        uint8_t flags[4] = { 0x80U, 0x00U, 0x00U, 0x00U }; /* human-readable */
        dcp_buf_append(&not, flags, 4U);
        put_be16(&not, (uint16_t)nnl);
        put_be16(&not, (uint16_t)nvl);
        dcp_buf_append(&not, NNAME, nnl);
        dcp_buf_append(&not, relay_addr, nvl);
        put_subpacket(&hsub, 20U, not.data, not.len);
        dcp_buf_free(&not);
        dcp_copy_str(out->pub.relays[0], sizeof(out->pub.relays[0]), relay_addr);
        out->pub.relay_count = 1U;
    }
    uint8_t h1 = 0x99U;
    dcp_buf_append(&sig_in, &h1, 1U);
    put_be16(&sig_in, (uint16_t)pk_body.len);
    dcp_buf_append(&sig_in, pk_body.data, pk_body.len);
    uint8_t huid = 0xB4U;
    dcp_buf_append(&sig_in, &huid, 1U);
    put_be32(&sig_in, (uint32_t)uid_len);
    dcp_buf_append(&sig_in, uid_str, uid_len);
    build_v4_sig(&out->tpk_bin, 0x13U, now, out, &hsub, &sig_in);

    /* Serialize Tag 14 */
    put_packet(&out->tpk_bin, 14U, sk_body.data, sk_body.len);

    /* Subkey Binding Signature (sigtype 0x18) */
    dcp_buf_clear(&hsub);
    dcp_buf_clear(&sig_in);
    put_subpacket(&hsub, 2U, ts4, 4U);
    put_subpacket(&hsub, 33U, ifp, 21U);
    uint8_t skf = 0x0CU; /* encrypt_comms | encrypt_storage */
    put_subpacket(&hsub, 27U, &skf, 1U);
    dcp_buf_append(&sig_in, &h1, 1U);
    put_be16(&sig_in, (uint16_t)pk_body.len);
    dcp_buf_append(&sig_in, pk_body.data, pk_body.len);
    dcp_buf_append(&sig_in, &h1, 1U);
    put_be16(&sig_in, (uint16_t)sk_body.len);
    dcp_buf_append(&sig_in, sk_body.data, sk_body.len);
    build_v4_sig(&out->tpk_bin, 0x18U, now, out, &hsub, &sig_in);

    dcp_buf_free(&pk_body);
    dcp_buf_free(&sk_body);
    dcp_buf_free(&hsub);
    dcp_buf_free(&sig_in);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* Public key parser (v4 & v6, alg 18 ECDH / alg 25 X25519)                   */
/* -------------------------------------------------------------------------- */

static bool read_mpi(const uint8_t *src, size_t len, size_t *io_pos, const uint8_t **out_ptr, size_t *out_bytes) {
    if (*io_pos + 2U > len) return false;
    uint16_t bits = get_be16(src + *io_pos);
    *io_pos += 2U;
    size_t nbytes = (size_t)((bits + 7U) / 8U);
    if (*io_pos + nbytes > len) return false;
    *out_ptr = src + *io_pos;
    *out_bytes = nbytes;
    *io_pos += nbytes;
    return true;
}

static bool parse_key_packet_body(const uint8_t *b, size_t len, bool is_subkey, dcp_pgp_pubkey_t *out) {
    if (len < 6U) return false;
    size_t pos = 0;
    uint8_t ver = b[pos++];
    uint32_t created = get_be32(b + pos); pos += 4U;
    uint8_t alg = b[pos++];
    if (ver == 6U) {
        if (pos + 4U > len) return false;
        pos += 4U; /* key material octet count */
    }
    uint8_t raw32[32] = { 0 };
    uint8_t kdf_hash = 8U, kdf_cipher = 7U;
    if (alg == 22U || alg == 18U) {
        if (pos >= len) return false;
        uint8_t olen = b[pos++];
        if (pos + olen > len) return false;
        pos += olen;
        const uint8_t *mp = NULL;
        size_t ml = 0;
        if (!read_mpi(b, len, &pos, &mp, &ml)) return false;
        if (ml == 33U && mp[0] == 0x40U) memcpy(raw32, mp + 1U, 32U);
        else if (ml == 32U) memcpy(raw32, mp, 32U);
        else return false;
        if (alg == 18U && pos + 4U <= len && b[pos] == 3U && b[pos + 1U] == 1U) {
            kdf_hash = b[pos + 2U];
            kdf_cipher = b[pos + 3U];
        }
    } else if (alg == 25U || alg == 27U) {
        if (pos + 32U > len) return false;
        memcpy(raw32, b + pos, 32U);
    } else {
        return false;
    }

    if (!is_subkey) {
        out->version = ver;
        out->primary_alg = alg;
        out->created_at = created;
        memcpy(out->primary_pub, raw32, 32U);
        if (ver == 6U) {
            out->fpr_len = 32U;
            compute_v6_fpr(b, len, out->fpr);
        } else {
            out->fpr_len = 20U;
            compute_v4_fpr(b, len, out->fpr);
        }
        dcp_hex_encode(out->fpr, out->fpr_len, true, out->fpr_hex);
    } else if (alg == 18U || alg == 25U) {
        out->has_subkey = true;
        out->subkey_version = ver;
        out->subkey_alg = alg;
        out->kdf_hash = kdf_hash;
        out->kdf_cipher = kdf_cipher;
        memcpy(out->subkey_pub, raw32, 32U);
        if (ver == 6U) {
            out->subkey_fpr_len = 32U;
            compute_v6_fpr(b, len, out->subkey_fpr);
        } else {
            out->subkey_fpr_len = 20U;
            compute_v4_fpr(b, len, out->subkey_fpr);
        }
    }
    return true;
}

static void scan_sig_features(const uint8_t *b, size_t len, dcp_pgp_pubkey_t *out) {
    if (len < 6U) return;
    uint8_t ver = b[0];
    size_t pos = 4U;
    size_t hlen = 0;
    if (ver == 4U) {
        hlen = get_be16(b + pos); pos += 2U;
    } else if (ver == 6U) {
        if (len < 10U) return;
        hlen = get_be32(b + pos); pos += 4U;
    } else return;
    if (pos + hlen > len) return;
    size_t end = pos + hlen;
    while (pos < end) {
        size_t slen = 0;
        uint8_t o1 = b[pos++];
        if (o1 < 192U) slen = o1;
        else if (o1 < 255U && pos < end) slen = (((size_t)o1 - 192U) << 8) + b[pos++] + 192U;
        else if (o1 == 255U && pos + 4U <= end) { slen = get_be32(b + pos); pos += 4U; }
        else break;
        if (slen == 0 || pos + slen > end) break;
        uint8_t stype = (uint8_t)(b[pos] & 0x7FU);
        const uint8_t *sd = b + pos + 1U;
        size_t sdl = slen - 1U;
        if (stype == 30U && sdl >= 1U) {
            if ((sd[0] & 0x08U) != 0U) out->supports_seipd_v2 = true;
        }
        pos += slen;
    }
}

dcp_status_t dcp_openpgp_parse_pubkey(const uint8_t *tpk, size_t len, dcp_pgp_pubkey_t *out) {
    if (!tpk || !out) return DCP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    size_t pos = 0;
    uint8_t tag = 0;
    dcp_buf_t body;
    dcp_buf_init(&body);
    bool got_primary = false;
    while (read_packet(tpk, len, &pos, &tag, &body)) {
        if (tag == 6U && !got_primary) {
            if (parse_key_packet_body(body.data, body.len, false, out)) got_primary = true;
        } else if (tag == 14U) {
            parse_key_packet_body(body.data, body.len, true, out);
        } else if (tag == 2U) {
            scan_sig_features(body.data, body.len, out);
        }
    }
    dcp_buf_free(&body);
    return (got_primary && out->has_subkey) ? DCP_OK : DCP_ERR_PARSE;
}

dcp_status_t dcp_openpgp_parse_autocrypt_key(const char *b64_keydata, dcp_pgp_pubkey_t *out) {
    if (!b64_keydata || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_t bin;
    dcp_buf_init(&bin);
    dcp_status_t st = dcp_b64_decode(b64_keydata, strlen(b64_keydata), false, &bin);
    if (st == DCP_OK) {
        st = dcp_openpgp_parse_pubkey(bin.data, bin.len, out);
    }
    dcp_buf_free(&bin);
    return st;
}

/* -------------------------------------------------------------------------- */
/* Inner message framing (OPS + Literal Data + Sig, optional ZLIB)            */
/* -------------------------------------------------------------------------- */

static dcp_status_t build_inner_packets(const uint8_t *plain, size_t plain_len,
                                        const dcp_pgp_keypair_t *signer,
                                        const dcp_pgp_pubkey_t *recipients,
                                        size_t recipient_count,
                                        bool compress,
                                        dcp_buf_t *out_inner) {
    dcp_buf_t raw;
    dcp_buf_init(&raw);

    /* Literal Data packet (Tag 11): binary 'b', empty filename, timestamp 0 */
    dcp_buf_t lit;
    dcp_buf_init(&lit);
    uint8_t lhdr[6] = { 'b', 0x00U, 0, 0, 0, 0 };
    dcp_buf_append(&lit, lhdr, 6U);
    dcp_buf_append(&lit, plain, plain_len);

    if (signer) {
        uint32_t now = (uint32_t)time(NULL);
        /* Tag 4: v3 OPS */
        uint8_t ops[13] = { 3U, 0x00U /* binary */, 8U /* SHA-256 */, 22U /* EdDSALegacy */ };
        memcpy(ops + 4U, signer->pub.fpr + 12U, 8U);
        ops[12] = 1U; /* nested = 1 */
        put_packet(&raw, 4U, ops, sizeof(ops));
        put_packet(&raw, 11U, lit.data, lit.len);

        dcp_buf_t hsub, data_to_hash;
        dcp_buf_init(&hsub);
        dcp_buf_init(&data_to_hash);
        uint8_t ts4[4] = { (uint8_t)(now >> 24), (uint8_t)(now >> 16), (uint8_t)(now >> 8), (uint8_t)(now & 0xffU) };
        put_subpacket(&hsub, 2U, ts4, 4U);
        uint8_t ifp[21]; ifp[0] = 4U; memcpy(ifp + 1U, signer->pub.fpr, 20U);
        put_subpacket(&hsub, 33U, ifp, 21U);
        for (size_t i = 0; i < recipient_count; i++) {
            uint8_t rfp[33];
            rfp[0] = recipients[i].version;
            memcpy(rfp + 1U, recipients[i].fpr, recipients[i].fpr_len);
            put_subpacket(&hsub, 35U /* IntendedRecipientFingerprint */, rfp, 1U + recipients[i].fpr_len);
        }
        dcp_buf_append(&data_to_hash, plain, plain_len);
        build_v4_sig(&raw, 0x00U, now, signer, &hsub, &data_to_hash);
        dcp_buf_free(&hsub);
        dcp_buf_free(&data_to_hash);
    } else {
        put_packet(&raw, 11U, lit.data, lit.len);
    }
    dcp_buf_free(&lit);

    if (compress) {
        uLongf ccap = compressBound((uLong)raw.len) + 16UL;
        uint8_t *cbuf = (uint8_t *)malloc(ccap + 1U);
        if (!cbuf) { dcp_buf_free(&raw); return DCP_ERR_NOMEM; }
        cbuf[0] = 2U; /* ZLIB */
        uLongf clen = ccap;
        int zrc = compress2(cbuf + 1U, &clen, raw.data, (uLong)raw.len, Z_DEFAULT_COMPRESSION);
        dcp_buf_free(&raw);
        if (zrc != Z_OK) { free(cbuf); return DCP_ERR_CRYPTO; }
        put_packet(out_inner, 8U, cbuf, (size_t)clen + 1U);
        free(cbuf);
    } else {
        dcp_buf_append(out_inner, raw.data, raw.len);
        dcp_buf_free(&raw);
    }
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* SEIPDv2 (AES-128-OCB, 8 KiB chunks) Encrypt                                */
/* -------------------------------------------------------------------------- */

static dcp_status_t encrypt_seipd_v2(const uint8_t session_key[16], const uint8_t *inner, size_t inner_len,
                                     dcp_buf_t *out_seipd_pkt) {
    uint8_t salt[32];
    if (RAND_bytes(salt, sizeof(salt)) != 1) return DCP_ERR_CRYPTO;
    uint8_t ad[5] = { 0xD2U, 0x02U, 0x07U /* AES-128 */, 0x02U /* OCB */, 0x07U /* 8 KiB */ };
    uint8_t derived[23]; /* 16B msg_key + 7B iv_prefix */
    if (!hkdf_sha256(session_key, 16U, salt, 32U, ad, 5U, derived, sizeof(derived))) return DCP_ERR_CRYPTO;

    dcp_buf_t body;
    dcp_buf_init(&body);
    uint8_t hdr[4] = { 0x02U, 0x07U, 0x02U, 0x07U };
    dcp_buf_append(&body, hdr, 4U);
    dcp_buf_append(&body, salt, 32U);

    const size_t chunk_sz = 8192U;
    uint64_t idx = 0;
    size_t pos = 0;
    while (pos < inner_len || idx == 0) {
        size_t n = (inner_len - pos > chunk_sz) ? chunk_sz : (inner_len - pos);
        uint8_t nonce[15], tag[16];
        memcpy(nonce, derived + 16U, 7U);
        put_be64_arr(nonce + 7U, idx);
        uint8_t *ct = (n > 0) ? (uint8_t *)malloc(n) : NULL;
        if (n > 0 && !ct) { dcp_buf_free(&body); return DCP_ERR_NOMEM; }
        bool ok = ocb128_crypt(true, derived, nonce, ad, 5U, inner + pos, n, ct, tag);
        if (!ok) { free(ct); dcp_buf_free(&body); return DCP_ERR_CRYPTO; }
        if (n > 0) dcp_buf_append(&body, ct, n);
        dcp_buf_append(&body, tag, 16U);
        free(ct);
        pos += n;
        idx++;
        if (inner_len == 0) break;
    }

    /* Final empty-plaintext summary tag */
    uint8_t fnonce[15], ftag[16], fad[13];
    memcpy(fnonce, derived + 16U, 7U);
    put_be64_arr(fnonce + 7U, idx);
    memcpy(fad, ad, 5U);
    put_be64_arr(fad + 5U, (uint64_t)inner_len);
    if (!ocb128_crypt(true, derived, fnonce, fad, 13U, NULL, 0U, NULL, ftag)) {
        dcp_buf_free(&body);
        return DCP_ERR_CRYPTO;
    }
    dcp_buf_append(&body, ftag, 16U);

    put_packet(out_seipd_pkt, 18U, body.data, body.len);
    dcp_buf_free(&body);
    return DCP_OK;
}

/* -------------------------------------------------------------------------- */
/* Symmetric v6 SKESK + v2 SEIPD Encrypt                                      */
/* -------------------------------------------------------------------------- */

dcp_status_t dcp_openpgp_symm_encrypt(const uint8_t *plain, size_t plain_len,
                                      const char *passphrase,
                                      const dcp_pgp_keypair_t *signer,
                                      bool compress,
                                      dcp_buf_t *out_armored) {
    if (!plain || !passphrase || !out_armored) return DCP_ERR_INVALID_ARG;
    uint8_t session_key[16], s2k_salt[8], iv[15], s2k_key[16], kek[16], enc_sk[16], tag[16];
    if (RAND_bytes(session_key, 16) != 1 || RAND_bytes(s2k_salt, 8) != 1 || RAND_bytes(iv, 15) != 1) {
        return DCP_ERR_CRYPTO;
    }
    s2k_salted_sha256(passphrase, s2k_salt, s2k_key);
    uint8_t skesk_ad[4] = { 0xC3U, 0x06U, 0x07U /* AES-128 */, 0x02U /* OCB */ };
    if (!hkdf_sha256(s2k_key, 16U, NULL, 0U, skesk_ad, 4U, kek, 16U)) return DCP_ERR_CRYPTO;
    if (!ocb128_crypt(true, kek, iv, skesk_ad, 4U, session_key, 16U, enc_sk, tag)) return DCP_ERR_CRYPTO;

    /* RFC 9580 §5.3.2 v6 SKESK body */
    dcp_buf_t skesk_body, msg_bin, inner;
    dcp_buf_init(&skesk_body);
    dcp_buf_init(&msg_bin);
    dcp_buf_init(&inner);

    uint8_t s2k_spec[10];
    s2k_spec[0] = 0x01U; /* Salted */
    s2k_spec[1] = 0x08U; /* SHA-256 */
    memcpy(s2k_spec + 2U, s2k_salt, 8U);

    uint8_t hdr[5] = {
        6U,
        (uint8_t)(1U + 1U + 1U + sizeof(s2k_spec) + sizeof(iv)), /* count of next 5 fields */
        7U,  /* AES-128 */
        2U,  /* OCB */
        (uint8_t)sizeof(s2k_spec)
    };
    dcp_buf_append(&skesk_body, hdr, 5U);
    dcp_buf_append(&skesk_body, s2k_spec, sizeof(s2k_spec));
    dcp_buf_append(&skesk_body, iv, sizeof(iv));
    dcp_buf_append(&skesk_body, enc_sk, 16U);
    dcp_buf_append(&skesk_body, tag, 16U);
    put_packet(&msg_bin, 3U, skesk_body.data, skesk_body.len);
    dcp_buf_free(&skesk_body);

    dcp_status_t st = build_inner_packets(plain, plain_len, signer, NULL, 0U, compress, &inner);
    if (st == DCP_OK) {
        st = encrypt_seipd_v2(session_key, inner.data, inner.len, &msg_bin);
    }
    if (st == DCP_OK) {
        st = dcp_openpgp_armor_encode("PGP MESSAGE", msg_bin.data, msg_bin.len, true, out_armored);
    }
    dcp_buf_free(&inner);
    dcp_buf_free(&msg_bin);
    return st;
}

/* -------------------------------------------------------------------------- */
/* Asymmetric v6 / v3 PKESK (ECDH Curve25519Legacy, anonymous) + SEIPDv2 / v1 */
/* -------------------------------------------------------------------------- */

static dcp_status_t build_pkesk_v6(const dcp_pgp_pubkey_t *recip, const uint8_t session_key[16],
                                   dcp_buf_t *out_msg_bin) {
    /* Ephemeral X25519 keypair */
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, NULL);
    EVP_PKEY *eph = NULL;
    if (!ctx || EVP_PKEY_keygen_init(ctx) != 1 || EVP_PKEY_keygen(ctx, &eph) != 1) {
        if (ctx) EVP_PKEY_CTX_free(ctx);
        return DCP_ERR_CRYPTO;
    }
    EVP_PKEY_CTX_free(ctx);
    uint8_t eph_priv[32], eph_pub[32], shared[32];
    size_t l32 = 32U;
    EVP_PKEY_get_raw_private_key(eph, eph_priv, &l32);
    EVP_PKEY_get_raw_public_key(eph, eph_pub, &l32);
    EVP_PKEY_free(eph);

    if (!x25519_derive_shared(eph_priv, recip->subkey_pub, shared)) return DCP_ERR_CRYPTO;

    size_t kek_len = (recip->kdf_cipher == 9U) ? 32U :
                     (recip->kdf_cipher == 8U) ? 24U : 16U;
    uint8_t kek[32];
    rfc6637_kdf(shared, recip->kdf_hash, recip->kdf_cipher, recip->subkey_fpr, kek, kek_len);

    /* RFC 9580 §5.1.2: v6 PKESK omits the leading sym_alg byte.
     * PKCS#5 padded session key: 16B sk + 2B checksum + 6B pad (0x06) = 24B. */
    uint8_t to_wrap[24];
    memcpy(to_wrap, session_key, 16U);
    uint32_t csum = 0;
    for (int i = 0; i < 16; i++) csum += session_key[i];
    to_wrap[16] = (uint8_t)((csum >> 8) & 0xffU);
    to_wrap[17] = (uint8_t)(csum & 0xffU);
    memset(to_wrap + 18U, 6U, 6U);

    uint8_t wrapped[40];
    size_t wlen = 0;
    if (!aes_kw_crypt(true, recip->kdf_cipher, kek, to_wrap, sizeof(to_wrap), wrapped, &wlen)) {
        return DCP_ERR_CRYPTO;
    }

    dcp_buf_t body;
    dcp_buf_init(&body);
    uint8_t hdr[3] = { 6U, 0U /* anonymous/wildcard key info len */, 18U /* ECDH */ };
    dcp_buf_append(&body, hdr, 3U);
    put_mpi_040(&body, eph_pub);
    uint8_t wbyte = (uint8_t)wlen;
    dcp_buf_append(&body, &wbyte, 1U);
    dcp_buf_append(&body, wrapped, wlen);
    put_packet(out_msg_bin, 1U, body.data, body.len);
    dcp_buf_free(&body);
    return DCP_OK;
}

static dcp_status_t build_pkesk_v3(const dcp_pgp_pubkey_t *recip, const uint8_t session_key[16],
                                   dcp_buf_t *out_msg_bin) {
    /* Ephemeral X25519 keypair */
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, NULL);
    EVP_PKEY *eph = NULL;
    if (!ctx || EVP_PKEY_keygen_init(ctx) != 1 || EVP_PKEY_keygen(ctx, &eph) != 1) {
        if (ctx) EVP_PKEY_CTX_free(ctx);
        return DCP_ERR_CRYPTO;
    }
    EVP_PKEY_CTX_free(ctx);
    uint8_t eph_priv[32], eph_pub[32], shared[32];
    size_t l32 = 32U;
    EVP_PKEY_get_raw_private_key(eph, eph_priv, &l32);
    EVP_PKEY_get_raw_public_key(eph, eph_pub, &l32);
    EVP_PKEY_free(eph);

    if (!x25519_derive_shared(eph_priv, recip->subkey_pub, shared)) return DCP_ERR_CRYPTO;

    size_t kek_len = (recip->kdf_cipher == 9U) ? 32U :
                     (recip->kdf_cipher == 8U) ? 24U : 16U;
    uint8_t kek[32];
    rfc6637_kdf(shared, recip->kdf_hash, recip->kdf_cipher, recip->subkey_fpr, kek, kek_len);

    /* PKCS#5 padded session key: 1B sym_alg(7) + 16B sk + 2B checksum + 5B pad (0x05) = 24B */
    uint8_t to_wrap[24];
    to_wrap[0] = 7U; /* AES-128 */
    memcpy(to_wrap + 1U, session_key, 16U);
    uint32_t csum = 0;
    for (int i = 0; i < 16; i++) csum += session_key[i];
    to_wrap[17] = (uint8_t)((csum >> 8) & 0xffU);
    to_wrap[18] = (uint8_t)(csum & 0xffU);
    memset(to_wrap + 19U, 5U, 5U);

    uint8_t wrapped[40];
    size_t wlen = 0;
    if (!aes_kw_crypt(true, recip->kdf_cipher, kek, to_wrap, sizeof(to_wrap), wrapped, &wlen)) {
        return DCP_ERR_CRYPTO;
    }

    dcp_buf_t body;
    dcp_buf_init(&body);
    uint8_t hdr[10] = { 3U, 0, 0, 0, 0, 0, 0, 0, 0, 18U /* ECDH, wildcard KeyID */ };
    dcp_buf_append(&body, hdr, 10U);
    put_mpi_040(&body, eph_pub);
    uint8_t wbyte = (uint8_t)wlen;
    dcp_buf_append(&body, &wbyte, 1U);
    dcp_buf_append(&body, wrapped, wlen);
    put_packet(out_msg_bin, 1U, body.data, body.len);
    dcp_buf_free(&body);
    return DCP_OK;
}

dcp_status_t dcp_openpgp_asym_encrypt(const uint8_t *plain, size_t plain_len,
                                      const dcp_pgp_pubkey_t *recipients,
                                      size_t recipient_count,
                                      const dcp_pgp_keypair_t *signer,
                                      bool compress,
                                      dcp_buf_t *out_armored) {
    if (!plain || !recipients || recipient_count == 0 || !out_armored) return DCP_ERR_INVALID_ARG;
    uint8_t session_key[16];
    if (RAND_bytes(session_key, 16) != 1) return DCP_ERR_CRYPTO;

    bool all_v2 = true;
    for (size_t i = 0; i < recipient_count; i++) {
        if (!recipients[i].supports_seipd_v2) all_v2 = false;
    }

    dcp_buf_t msg_bin, inner;
    dcp_buf_init(&msg_bin);
    dcp_buf_init(&inner);

    dcp_status_t st = DCP_OK;
    for (size_t i = 0; st == DCP_OK && i < recipient_count; i++) {
        st = all_v2
            ? build_pkesk_v6(&recipients[i], session_key, &msg_bin)
            : build_pkesk_v3(&recipients[i], session_key, &msg_bin);
    }
    if (st == DCP_OK) {
        st = build_inner_packets(plain, plain_len, signer, recipients, recipient_count, compress, &inner);
    }
    if (st == DCP_OK && all_v2) {
        st = encrypt_seipd_v2(session_key, inner.data, inner.len, &msg_bin);
    } else if (st == DCP_OK) {
        /* SEIPDv1 fallback: AES-128-CFB with OpenPGP quick-check prefix + SHA-1 MDC */
        uint8_t prefix[18];
        if (RAND_bytes(prefix, 16) != 1) st = DCP_ERR_CRYPTO;
        else {
            prefix[16] = prefix[14];
            prefix[17] = prefix[15];
            dcp_buf_t pt;
            dcp_buf_init(&pt);
            dcp_buf_append(&pt, prefix, 18U);
            dcp_buf_append(&pt, inner.data, inner.len);
            uint8_t mdc_hdr[2] = { 0xD3U, 0x14U };
            dcp_buf_append(&pt, mdc_hdr, 2U);
            uint8_t mdc[20];
            dcp_sha1(pt.data, pt.len, mdc);
            dcp_buf_append(&pt, mdc, 20U);

            uint8_t iv0[16] = { 0 };
            uint8_t *ct = (uint8_t *)malloc(pt.len);
            EVP_CIPHER_CTX *cctx = EVP_CIPHER_CTX_new();
            int cl = 0, fl = 0;
            if (ct && cctx &&
                EVP_EncryptInit_ex(cctx, EVP_aes_128_cfb128(), NULL, session_key, iv0) == 1 &&
                EVP_EncryptUpdate(cctx, ct, &cl, pt.data, (int)pt.len) == 1 &&
                EVP_EncryptFinal_ex(cctx, ct + cl, &fl) == 1) {
                dcp_buf_t body;
                dcp_buf_init(&body);
                uint8_t v1 = 1U;
                dcp_buf_append(&body, &v1, 1U);
                dcp_buf_append(&body, ct, (size_t)(cl + fl));
                put_packet(&msg_bin, 18U, body.data, body.len);
                dcp_buf_free(&body);
            } else {
                st = DCP_ERR_CRYPTO;
            }
            if (cctx) EVP_CIPHER_CTX_free(cctx);
            free(ct);
            dcp_buf_free(&pt);
        }
    }
    if (st == DCP_OK) {
        st = dcp_openpgp_armor_encode("PGP MESSAGE", msg_bin.data, msg_bin.len, true, out_armored);
    }
    dcp_buf_free(&inner);
    dcp_buf_free(&msg_bin);
    return st;
}

/* -------------------------------------------------------------------------- */
/* Decryptor (v6 SKESK + v6/v3 PKESK, v2 SEIPD + v1 SEIPD, ZLIB, Tag 11)      */
/* -------------------------------------------------------------------------- */

static bool try_decrypt_pkesk_v6(const uint8_t *b, size_t len, const dcp_pgp_keypair_t *self_key,
                                 uint8_t out_sk[16]) {
    if (!self_key || len < 3U || b[0] != 6U) return false;
    size_t fp_len = b[1];
    size_t pos = 2U + fp_len;
    if (pos >= len || b[pos++] != 18U) return false;
    const uint8_t *mp = NULL;
    size_t ml = 0;
    if (!read_mpi(b, len, &pos, &mp, &ml)) return false;
    uint8_t eph_pub[32];
    if (ml == 33U && mp[0] == 0x40U) memcpy(eph_pub, mp + 1U, 32U);
    else if (ml == 32U) memcpy(eph_pub, mp, 32U);
    else return false;
    if (pos >= len) return false;
    size_t wlen = b[pos++];
    if (pos + wlen > len || wlen < 24U) return false;

    uint8_t shared[32], kek[32], unwrapped[64];
    if (!x25519_derive_shared(self_key->subkey_priv, eph_pub, shared)) return false;
    size_t kek_len = (self_key->pub.kdf_cipher == 9U) ? 32U :
                     (self_key->pub.kdf_cipher == 8U) ? 24U : 16U;
    rfc6637_kdf(shared, self_key->pub.kdf_hash, self_key->pub.kdf_cipher,
                self_key->pub.subkey_fpr, kek, kek_len);
    size_t ulen = 0;
    if (!aes_kw_crypt(false, self_key->pub.kdf_cipher, kek, b + pos, wlen, unwrapped, &ulen) || ulen < 19U) {
        return false;
    }
    uint8_t pad = unwrapped[ulen - 1U];
    if (pad == 0U || pad > 8U || pad > ulen || ulen - pad != 18U) return false;
    for (size_t i = ulen - pad; i < ulen; i++) {
        if (unwrapped[i] != pad) return false;
    }
    uint32_t csum = 0;
    for (size_t i = 0; i < 16U; i++) csum += unwrapped[i];
    uint32_t got_csum = ((uint32_t)unwrapped[16] << 8) | (uint32_t)unwrapped[17];
    if ((csum & 0xffffU) != got_csum) return false;
    memcpy(out_sk, unwrapped, 16U);
    return true;
}

static bool try_decrypt_pkesk_v3(const uint8_t *b, size_t len, const dcp_pgp_keypair_t *self_key,
                                 uint8_t out_sk[16]) {
    if (!self_key || len < 12U || b[0] != 3U || b[9] != 18U) return false;
    size_t pos = 10U;
    const uint8_t *mp = NULL;
    size_t ml = 0;
    if (!read_mpi(b, len, &pos, &mp, &ml)) return false;
    uint8_t eph_pub[32];
    if (ml == 33U && mp[0] == 0x40U) memcpy(eph_pub, mp + 1U, 32U);
    else if (ml == 32U) memcpy(eph_pub, mp, 32U);
    else return false;
    if (pos >= len) return false;
    size_t wlen = b[pos++];
    if (pos + wlen > len || wlen < 24U) return false;

    uint8_t shared[32], kek[32], unwrapped[64];
    if (!x25519_derive_shared(self_key->subkey_priv, eph_pub, shared)) return false;
    size_t kek_len = (self_key->pub.kdf_cipher == 9U) ? 32U :
                     (self_key->pub.kdf_cipher == 8U) ? 24U : 16U;
    rfc6637_kdf(shared, self_key->pub.kdf_hash, self_key->pub.kdf_cipher,
                self_key->pub.subkey_fpr, kek, kek_len);
    size_t ulen = 0;
    if (!aes_kw_crypt(false, self_key->pub.kdf_cipher, kek, b + pos, wlen, unwrapped, &ulen) || ulen < 19U) return false;
    memcpy(out_sk, unwrapped + 1U, 16U);
    return true;
}

static bool try_decrypt_skesk_v6(const uint8_t *b, size_t len, const char *const *passes, size_t pass_count,
                                 uint8_t out_sk[16]) {
    if (!passes || len < 6U || b[0] != 6U) return false;
    size_t count = b[1];
    if (2U + count + 32U > len) return false;
    uint8_t cipher = b[2], aead = b[3];
    size_t s2k_len = b[4];
    if (cipher != 7U || aead != 2U || s2k_len != 10U || b[5] != 1U || b[6] != 8U) return false;
    const uint8_t *s2k_salt = b + 7U;
    const uint8_t *iv = b + 15U;
    if (30U + 32U > len) return false;
    const uint8_t *enc_sk = b + 30U;
    const uint8_t *tag = b + 46U;
    uint8_t skesk_ad[4] = { 0xC3U, 0x06U, 7U, 2U };

    for (size_t i = 0; i < pass_count; i++) {
        if (!passes[i]) continue;
        uint8_t s2k_key[16], kek[16];
        s2k_salted_sha256(passes[i], s2k_salt, s2k_key);
        if (!hkdf_sha256(s2k_key, 16U, NULL, 0U, skesk_ad, 4U, kek, 16U)) continue;
        uint8_t tcopy[16];
        memcpy(tcopy, tag, 16U);
        if (ocb128_crypt(false, kek, iv, skesk_ad, 4U, enc_sk, 16U, out_sk, tcopy)) {
            return true;
        }
    }
    return false;
}

static bool decrypt_seipd_v2(const uint8_t sk[16], const uint8_t *b, size_t len, dcp_buf_t *out_inner) {
    if (len < 36U + 16U || b[0] != 2U || b[1] != 7U || b[2] != 2U) return false;
    uint8_t cbyte = b[3];
    size_t chunk_sz = (size_t)1U << (cbyte + 6U);
    const uint8_t *salt = b + 4U;
    uint8_t ad[5] = { 0xD2U, 0x02U, 7U, 2U, cbyte };
    uint8_t derived[23];
    if (!hkdf_sha256(sk, 16U, salt, 32U, ad, 5U, derived, sizeof(derived))) return false;

    size_t pos = 36U;
    size_t end = len - 16U; /* reserve final summary tag */
    uint64_t idx = 0;
    dcp_buf_clear(out_inner);
    while (pos < end) {
        size_t rem = end - pos;
        if (rem < 16U) return false;
        size_t ct_len = (rem >= chunk_sz + 16U) ? chunk_sz : (rem - 16U);
        uint8_t nonce[15], tag[16];
        memcpy(nonce, derived + 16U, 7U);
        put_be64_arr(nonce + 7U, idx);
        memcpy(tag, b + pos + ct_len, 16U);
        uint8_t *pt = (ct_len > 0) ? (uint8_t *)malloc(ct_len) : NULL;
        bool ok = ocb128_crypt(false, derived, nonce, ad, 5U, b + pos, ct_len, pt, tag);
        if (!ok) { free(pt); return false; }
        if (ct_len > 0) dcp_buf_append(out_inner, pt, ct_len);
        free(pt);
        pos += ct_len + 16U;
        idx++;
    }
    uint8_t fnonce[15], ftag[16], fad[13];
    memcpy(fnonce, derived + 16U, 7U);
    put_be64_arr(fnonce + 7U, idx);
    memcpy(fad, ad, 5U);
    put_be64_arr(fad + 5U, (uint64_t)out_inner->len);
    memcpy(ftag, b + end, 16U);
    return ocb128_crypt(false, derived, fnonce, fad, 13U, NULL, 0U, NULL, ftag);
}

static bool decrypt_seipd_v1(const uint8_t sk[16], const uint8_t *b, size_t len, dcp_buf_t *out_inner) {
    if (len < 1U + 18U + 22U || b[0] != 1U) return false;
    size_t clen = len - 1U;
    uint8_t *pt = (uint8_t *)malloc(clen);
    if (!pt) return false;
    uint8_t iv0[16] = { 0 };
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int l1 = 0, l2 = 0;
    bool ok = (ctx &&
               EVP_DecryptInit_ex(ctx, EVP_aes_128_cfb128(), NULL, sk, iv0) == 1 &&
               EVP_DecryptUpdate(ctx, pt, &l1, b + 1U, (int)clen) == 1 &&
               EVP_DecryptFinal_ex(ctx, pt + l1, &l2) == 1);
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    size_t plen = (size_t)(l1 + l2);
    if (!ok || plen < 40U || pt[14] != pt[16] || pt[15] != pt[17]) {
        free(pt);
        return false;
    }
    /* Verify trailing SHA-1 MDC packet: 0xD3 0x14 <20-byte sha1> */
    if (pt[plen - 22U] != 0xD3U || pt[plen - 21U] != 0x14U) {
        free(pt);
        return false;
    }
    uint8_t mdc[20];
    dcp_sha1(pt, plen - 20U, mdc);
    if (memcmp(mdc, pt + plen - 20U, 20U) != 0) {
        free(pt);
        return false;
    }
    dcp_buf_clear(out_inner);
    dcp_buf_append(out_inner, pt + 18U, plen - 40U);
    free(pt);
    return true;
}

static void inspect_and_verify_sig(const uint8_t *b, size_t len,
                                   const uint8_t *lit_data, size_t lit_len,
                                   const dcp_pgp_pubkey_t *known_pubs, size_t known_pub_count,
                                   dcp_pgp_dec_info_t *out) {
    if (len < 10U) return;
    uint8_t ver = b[0];
    if (ver != 4U && ver != 6U) return;
    uint8_t pk_alg = b[2];
    uint8_t hash_alg = b[3];
    size_t pos = 4U;
    size_t hlen = 0;
    if (ver == 4U) {
        hlen = get_be16(b + pos);
        pos += 2U;
    } else {
        if (len < 12U) return;
        hlen = get_be32(b + pos);
        pos += 4U;
    }
    size_t hdr_end = pos + hlen;
    if (hdr_end > len) return;

    /* Extract issuer fingerprint (subpacket 33) from hashed subpackets */
    size_t sp = pos;
    uint8_t issuer_fpr[32] = { 0 };
    size_t issuer_fpr_len = 0;
    while (sp < hdr_end) {
        size_t slen = 0;
        uint8_t o1 = b[sp++];
        if (o1 < 192U) slen = o1;
        else if (o1 < 255U && sp < hdr_end) slen = (((size_t)o1 - 192U) << 8) + b[sp++] + 192U;
        else if (o1 == 255U && sp + 4U <= hdr_end) { slen = get_be32(b + sp); sp += 4U; }
        else break;
        if (slen == 0U || sp + slen > hdr_end) break;
        uint8_t stype = (uint8_t)(b[sp] & 0x7FU);
        if (stype == 33U && slen >= 22U) {
            size_t fl = slen - 2U;
            if (fl == 20U || fl == 32U) {
                memcpy(issuer_fpr, b + sp + 2U, fl);
                issuer_fpr_len = fl;
                memcpy(out->signer_fpr, issuer_fpr, fl);
                out->signer_fpr_len = fl;
                dcp_hex_encode(issuer_fpr, fl, true, out->signer_fpr_hex);
            }
        }
        sp += slen;
    }

    if (!known_pubs || known_pub_count == 0U || !lit_data) return;
    /* Skip unhashed subpackets */
    pos = hdr_end;
    size_t uhlen = 0;
    if (ver == 4U) {
        if (pos + 2U > len) return;
        uhlen = get_be16(b + pos);
        pos += 2U;
    } else {
        if (pos + 4U > len) return;
        uhlen = get_be32(b + pos);
        pos += 4U;
    }
    if (pos + uhlen + 2U > len) return;
    pos += uhlen;
    const uint8_t *hash16 = b + pos;
    pos += 2U;
    const uint8_t *salt = NULL;
    size_t salt_len = 0;
    if (ver == 6U) {
        if (pos >= len) return;
        salt_len = b[pos++];
        if (pos + salt_len > len) return;
        salt = b + pos;
        pos += salt_len;
    }

    /* Extract 64-byte Ed25519 signature */
    uint8_t ed_sig[64] = { 0 };
    if (pk_alg == 22U) {
        const uint8_t *r = NULL, *s = NULL;
        size_t rl = 0, sl = 0;
        if (!read_mpi(b, len, &pos, &r, &rl) || !read_mpi(b, len, &pos, &s, &sl)) return;
        if (rl > 32U || sl > 32U) return;
        memcpy(ed_sig + (32U - rl), r, rl);
        memcpy(ed_sig + 32U + (32U - sl), s, sl);
    } else if (pk_alg == 27U) {
        if (pos + 64U > len) return;
        memcpy(ed_sig, b + pos, 64U);
    } else {
        return;
    }

    /* Compute signature digest */
    const EVP_MD *md = (hash_alg == 10U) ? EVP_sha512() :
                       (hash_alg == 9U)  ? EVP_sha384() :
                       (hash_alg == 8U)  ? EVP_sha256() : NULL;
    if (!md) return;
    dcp_buf_t hin;
    dcp_buf_init(&hin);
    if (ver == 6U && salt && salt_len > 0U) dcp_buf_append(&hin, salt, salt_len);
    dcp_buf_append(&hin, lit_data, lit_len);
    dcp_buf_append(&hin, b, hdr_end);
    if (ver == 4U) {
        uint8_t tr[6] = {
            4U, 0xFFU,
            (uint8_t)(hdr_end >> 24), (uint8_t)(hdr_end >> 16),
            (uint8_t)(hdr_end >> 8),  (uint8_t)(hdr_end & 0xffU)
        };
        dcp_buf_append(&hin, tr, 6U);
    } else {
        uint8_t tr[10] = { 6U, 0xFFU, 0, 0, 0, 0, 0, 0, 0, 0 };
        put_be64_arr(tr + 2U, (uint64_t)hdr_end);
        dcp_buf_append(&hin, tr, 10U);
    }
    uint8_t digest[64];
    unsigned int dlen = 0;
    if (EVP_Digest(hin.data, hin.len, digest, &dlen, md, NULL) != 1 ||
        digest[0] != hash16[0] || digest[1] != hash16[1]) {
        dcp_buf_free(&hin);
        return;
    }
    dcp_buf_free(&hin);

    for (size_t i = 0; i < known_pub_count; i++) {
        if (known_pubs[i].primary_alg != 22U && known_pubs[i].primary_alg != 27U) continue;
        if (issuer_fpr_len > 0U &&
            (known_pubs[i].fpr_len != issuer_fpr_len ||
             memcmp(known_pubs[i].fpr, issuer_fpr, issuer_fpr_len) != 0)) {
            continue;
        }
        if (ed25519_verify(known_pubs[i].primary_pub, digest, dlen, ed_sig)) {
            out->sig_verified = true;
            memcpy(out->signer_fpr, known_pubs[i].fpr, known_pubs[i].fpr_len);
            out->signer_fpr_len = known_pubs[i].fpr_len;
            dcp_copy_str(out->signer_fpr_hex, sizeof(out->signer_fpr_hex), known_pubs[i].fpr_hex);
            return;
        }
    }
}

static bool extract_literal(const uint8_t *data, size_t len,
                            const dcp_pgp_pubkey_t *known_pubs, size_t known_pub_count,
                            dcp_pgp_dec_info_t *out, int depth) {
    if (depth > 2) return false;
    size_t pos = 0;
    uint8_t tag = 0;
    dcp_buf_t body;
    dcp_buf_init(&body);
    bool got = false;
    while (read_packet(data, len, &pos, &tag, &body)) {
        if (tag == 8U && body.len > 1U) {
            /* Compressed Data: 1=ZIP (raw deflate), 2=ZLIB */
            uint8_t alg = body.data[0];
            if (alg == 1U || alg == 2U) {
                z_stream zs;
                memset(&zs, 0, sizeof(zs));
                int wbits = (alg == 1U) ? -15 : 15;
                if (inflateInit2(&zs, wbits) == Z_OK) {
                    dcp_buf_t dec;
                    dcp_buf_init(&dec);
                    uint8_t tmp[4096];
                    zs.next_in = body.data + 1U;
                    zs.avail_in = (uInt)(body.len - 1U);
                    int zrc = Z_OK;
                    while (zrc == Z_OK) {
                        zs.next_out = tmp;
                        zs.avail_out = sizeof(tmp);
                        zrc = inflate(&zs, Z_NO_FLUSH);
                        if (zs.avail_out < sizeof(tmp)) {
                            dcp_buf_append(&dec, tmp, sizeof(tmp) - zs.avail_out);
                        }
                    }
                    inflateEnd(&zs);
                    out->compressed = true;
                    got = extract_literal(dec.data, dec.len, known_pubs, known_pub_count, out, depth + 1);
                    dcp_buf_free(&dec);
                }
            }
        } else if (tag == 11U && body.len >= 6U) {
            size_t fn_len = body.data[1];
            if (2U + fn_len + 4U <= body.len) {
                size_t start = 2U + fn_len + 4U;
                dcp_buf_clear(&out->plaintext);
                dcp_buf_append(&out->plaintext, body.data + start, body.len - start);
                got = true;
            }
        } else if (tag == 2U) {
            out->has_signature = true;
            if (got) {
                inspect_and_verify_sig(body.data, body.len, out->plaintext.data, out->plaintext.len,
                                       known_pubs, known_pub_count, out);
            }
        }
    }
    dcp_buf_free(&body);
    return got;
}

dcp_status_t dcp_openpgp_decrypt(const char *armored, const dcp_pgp_keypair_t *self_key,
                                 const char *const *symm_passphrases, size_t symm_pass_count,
                                 const dcp_pgp_pubkey_t *known_pubs, size_t known_pub_count,
                                 dcp_pgp_dec_info_t *out) {
    if (!armored || !out) return DCP_ERR_INVALID_ARG;
    dcp_buf_t bin, body, inner;
    dcp_buf_init(&bin);
    dcp_buf_init(&body);
    dcp_buf_init(&inner);

    dcp_status_t st = dcp_openpgp_armor_decode(armored, &bin);
    if (st != DCP_OK) {
        dcp_buf_free(&bin);
        return st;
    }

    bool have_sk = false;
    uint8_t sk[16] = { 0 };
    size_t pos = 0;
    uint8_t tag = 0;
    st = DCP_ERR_CRYPTO;
    while (read_packet(bin.data, bin.len, &pos, &tag, &body)) {
        if (tag == 1U && !have_sk) {
            if (body.len > 0U && body.data[0] == 6U) {
                if (try_decrypt_pkesk_v6(body.data, body.len, self_key, sk)) have_sk = true;
            } else if (try_decrypt_pkesk_v3(body.data, body.len, self_key, sk)) {
                have_sk = true;
            }
        } else if (tag == 3U && !have_sk) {
            if (try_decrypt_skesk_v6(body.data, body.len, symm_passphrases, symm_pass_count, sk)) have_sk = true;
        } else if (tag == 18U && have_sk) {
            if (body.len > 1U && body.data[0] == 2U) {
                if (decrypt_seipd_v2(sk, body.data, body.len, &inner)) {
                    out->seipd_v2 = true;
                    out->was_encrypted = true;
                    if (extract_literal(inner.data, inner.len, known_pubs, known_pub_count, out, 0)) st = DCP_OK;
                }
            } else if (body.len > 1U && body.data[0] == 1U) {
                if (decrypt_seipd_v1(sk, body.data, body.len, &inner)) {
                    out->seipd_v2 = false;
                    out->was_encrypted = true;
                    if (extract_literal(inner.data, inner.len, known_pubs, known_pub_count, out, 0)) st = DCP_OK;
                }
            }
        }
    }
    dcp_buf_free(&bin);
    dcp_buf_free(&body);
    dcp_buf_free(&inner);
    return st;
}
