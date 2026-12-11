# SQL Migrations (`src/storage/sql/migrations/`)

## Philosophy

`storage/sql/migrations/` evolves local SQLite/SQLCipher databases sequentially from legacy versions through the current schema (`v173`), isolating complex multi-step data migrations (key-contacts and legacy unencrypted chats) from the main version dispatch loop so every file stays well below the 3,000-line cap.

Madcore maintains custom migrations `v171` (covering/partial indexes) and `v172` (`chat_last_msg` materialized trigger table); upstream `chatmail/core` migrations starting at `v171` are appended starting at `v173`.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Sequential migration runner (`run`), version tracking (`dbversion`), `SHOW_UNENCRYPTED_DEVICE_MSG`, and base `tables.sql` loading |
| `key_contacts.rs` | Key-contact migration (`migrate_key_contacts`, `msgs_to_key_contacts`) and legacy unencrypted chat migration (`unencrypted_chats_migration`, Madcore v173) |
