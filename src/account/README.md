# Account (`src/account/`)

## Philosophy

`account/` manages the top-level runtime lifecycle of user profiles: multi-account management (`Accounts`), the central per-account `Context`, key-value configuration (`Config`), the event bus, encrypted backup import/export (`imex/`), multi-device sync, push notification registration, anonymous statistics, and client version checks.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index; re-exports `Event`, `EventEmitter`, `EventType`, `Events`, and stats enums |
| `accounts.rs` | `Accounts` manager for creating, opening, migrating, selecting, and removing multiple profiles |
| `context.rs` | Central `Context` and `ContextBuilder` wiring SQL, blobs, scheduler, events, and caches |
| `config.rs` | `Config` enum and key-value account settings persistence |
| `events/` | Broadcast event channel (`Events`, `EventEmitter`), `EventType` payloads, and chatlist event helpers |
| `imex/` | Backup export/import, key export/import, and second-device Iroh transfer |
| `sync.rs` | Multi-device synchronization (`SyncData`, `SyncItems`) across a user's own devices |
| `push.rs` | APNS / FCM push notification token management and heartbeat |
| `stats.rs` | Optional anonymous weekly usage statistics collection and reporting |
| `appversions.rs` | Parsing client version metadata received via IMAP METADATA |
