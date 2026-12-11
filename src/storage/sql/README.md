# SQL (`src/storage/sql/`)

## Philosophy

`storage/sql/` provides the safe async SQLite/SQLCipher abstraction over `rusqlite`, isolating blocking database I/O onto Tokio's blocking pool, managing schema evolution via sequential migrations, and running periodic housekeeping (vacuuming, blob cleanup, cache pruning).

All new tables must use `STRICT`, `INTEGER PRIMARY KEY AUTOINCREMENT`, and `NOT NULL` columns with explicit `DEFAULT` values. Never run `ANALYZE` on SQLite databases.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Sql` handle, query/transaction helpers, `ToSql` trait, `params_slice!` macro, and housekeeping |
| `migrations/` | Sequential database schema migrations from legacy versions to current (`v173`) |
| `tables.sql` | Base SQLite schema for fresh databases |
| `pool/` | Connection pool and WAL checkpoint management |
