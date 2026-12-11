# Storage (`src/storage/`)

## Philosophy

`storage/` owns all local durable state on disk: the encrypted SQLite/SQLCipher database, schema migrations, connection pooling, `$BLOBDIR` attachment files, serialized key-value `Params`, disk usage reporting, and monotonic DB timestamp helpers.

`storage/` is declared **second** in `src/lib.rs` with `#[macro_use]` so `params_slice!` is available across every domain. All persistence changes should preserve backwards compatibility for backup imports and downgrades.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index; exposes `sql` behind `#[macro_use]` (`pub` when `feature = "internals"`) |
| `sql/` | SQLite wrapper, schema (`tables.sql`), migrations, connection pool, and WAL checkpointing |
| `blob.rs` | `$BLOBDIR` file creation, content-hash deduplication, and housekeeping helpers |
| `param.rs` | Key-value `Param` enum and `Params` serialization stored in chat/contact/message rows |
| `storage_usage.rs` | Profile disk space usage breakdown across DB tables and blobs |
| `update_helper.rs` | Monotonic timestamp update helpers for `Context`, `ChatId`, and `Params` |
