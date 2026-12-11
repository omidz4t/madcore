# IMAP (`src/transport/email/imap/`)

## Philosophy

`transport/email/imap/` implements the incoming email client using `async-imap`: connecting, negotiating capabilities/ID, selecting folders, idling for push-like updates, fetching new messages into the IMF receive pipeline, and syncing seen/deleted flags back to the server.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Imap` client orchestration, message fetching, UID tracking, resync, and flag/delete operations |
| `client.rs` | Low-level IMAP TCP/TLS/STARTTLS connection establishment and authentication |
| `session.rs` | Authenticated `Session` wrapper and selected-folder state |
| `capabilities.rs` | `Capabilities` struct (IDLE, QUOTA, METADATA, COMPRESS=DEFLATE, deterministic `server_id`) |
| `idle.rs` | IMAP IDLE wait loop with timeout and wake-up channel handling |
| `select_folder.rs` | Folder selection, UIDVALIDITY tracking, and structured `select_folder::Error` |
