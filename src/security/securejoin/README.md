# SecureJoin (`src/security/securejoin/`)

## Philosophy

`security/securejoin/` implements the cryptographic out-of-band verification handshake (SecureJoin) that upgrades contacts and groups to verified end-to-end encrypted status via QR code scanning.

Inviter (Alice) and joiner (Bob) state machines are separated cleanly from invite parsing (`qrinvite.rs`) so each protocol role is easy to audit.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Inviter-side handshake, QR generation (`get_securejoin_qr`), and incoming handshake dispatch |
| `bob.rs` | Joiner-side (`join_securejoin`) state machine and handshake message handling |
| `qrinvite.rs` | `QrInvite` type parsing and validation from scanned QR data |
