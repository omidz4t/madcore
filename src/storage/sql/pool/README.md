# SQL Pool (`src/storage/sql/pool/`)

## Philosophy

`storage/sql/pool/` manages a bounded pool of SQLite connections with WAL-mode concurrency so concurrent readers do not block each other while writers remain serialized and safe.

Checkpointing is isolated here so WAL growth is bounded without stalling active foreground queries.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Pool` and `PooledConnection` lifecycle, connection acquisition, and drop-return semantics |
| `wal_checkpoint.rs` | Periodic and on-demand SQLite WAL checkpoint execution and timing stats |
