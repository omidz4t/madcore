# SMTP (`src/transport/email/smtp/`)

## Philosophy

`transport/email/smtp/` implements reliable outgoing email delivery using `async-smtp` backed by a persistent SQLite send queue (`smtp2`), ensuring messages survive offline periods, retries, and rate limits without losing state.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Smtp` client state, candidate failover, and `send_smtp_messages` queue drain loop |
| `connect.rs` | SMTP TCP/TLS/STARTTLS connection setup and authentication |
| `queue.rs` | Persistent outgoing queue (`ToBeQueuedMail`, `QueuedMail`, `enqueue_mail`, `SideEffects`) |
| `send.rs` | Wire envelope transmission and structured `smtp::send::Error` classification |
