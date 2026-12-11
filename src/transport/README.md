# Transport (`src/transport/`)

## Philosophy

`transport/` is the **delivery and IO scheduling layer** — responsible for *how* encoded message envelopes move over the wire, how relay configurations are persisted, and how background send/receive loops run.

It is structured to support **pluggable transport backends**: `mod.rs` owns the transport registry, `scheduler/` orchestrates background IO loops and connectivity status, and `email/` encapsulates the complete Email/Chatmail backend. Future transports (e.g. `iroh/`, `jmap/`, `ws/`) plug in directly beside `email/`.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Transport registry, `ConfiguredLoginParam`, `ConnectionSecurity`, and `transports` table persistence |
| `scheduler/` | Background IO scheduler (`start_io` / `stop_io`) and connectivity reporting |
| `email/` | Email/Chatmail transport backend (IMAP, SMTP, autoconfiguration, autorelay, provider, quota) |
