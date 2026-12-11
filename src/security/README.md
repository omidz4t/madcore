# Security (`src/security/`)

## Philosophy

`security/` owns all transport-independent cryptography, identity, key lifecycle, and peer verification: OpenPGP encryption/signing via rPGP, keypair storage, Autocrypt headers, proactive key/relay updates, SecureJoin verification handshakes, and QR code parsing/generation.

Keeping cryptography separated from `transport/` and `format/` guarantees that end-to-end encryption and trust verification work identically regardless of which transport carries the encrypted payload.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index; exposes `pgp` publicly when `feature = "internals"` |
| `pgp.rs` | OpenPGP key generation, encryption, decryption, signing, and deterministic signature verification |
| `key.rs` | `DcKey`, `Fingerprint`, `SignedPublicKey`/`SignedSecretKey`, keyring caching, and DB key storage |
| `decrypt.rs` | High-level MIME decryption helpers and detached signature validation |
| `aheader.rs` | Autocrypt header (`Aheader`) parsing and serialization |
| `keyupdate.rs` | Proactive keyupdate messages notifying contacts after relay changes |
| `securejoin/` | SecureJoin v2/v3 verified-contact and verified-group handshake protocols |
| `token.rs` | SecureJoin invite/auth token persistence |
| `qr/` | QR code URI parsing (`OPENPGP4FPR:`, `dcaccount:`, `dclogin:`, `dcbackup:`, etc.) |
| `qr_code_generator.rs` | Branded SVG QR code rendering for invites, backups, and account setup |
