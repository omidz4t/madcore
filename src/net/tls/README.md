# TLS (`src/net/tls/`)

## Philosophy

`net/tls/` encapsulates all TLS handshake configuration, certificate verification policies, session ticket caching, and SPKI public-key pinning so the rest of `net/` and `transport/` never deal with raw `rustls` or `native-tls` details directly.

Security-sensitive bypasses (strict vs. custom certificate checks) are isolated inside `danger.rs` to keep auditing straightforward.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | TLS client config builders, `wrap_tls`, and `TlsSessionStore` |
| `danger.rs` | `CustomCertificateVerifier` for SPKI-pinned or user-configured certificate policies |
| `spki.rs` | `SpkiHashStore` for storing and verifying server SPKI hashes |
