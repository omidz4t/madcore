# Naming Conventions

> **Scope:** Authoritative naming standard for `madcore` (`src/`, `tests/`, and workspace crates).
> **Legacy policy:** Existing public APIs inherited from `chatmail/core` (C-FFI / JSON-RPC) keep their names for backwards compatibility. **All new code and internal refactors MUST follow the target standards below.**

---

## 1. Quick Summary Table

| Entity | Case Style | Good Examples | Avoid in New Code |
| :--- | :--- | :--- | :--- |
| Folders & files | `snake_case` | `post_msg_metadata.rs`, `wal_checkpoint.rs` | `chatlist.rs` (smashed), `receive_imf/` inside `imf/` (stutter) |
| Unit spec files | `<stem>.spec.rs` | `chatlist.spec.rs`, `mod.spec.rs` | `*_test.rs`, `*_tests.rs`, orphan specs in `src/` |
| Structs, enums, traits | `UpperCamelCase` | `ChatId`, `HttpResponse`, `TlsSessionStore` | `ChatID`, `HTTPResponse`, `Chattype`, `Viewtype` |
| Functions & methods | `snake_case` | `load_from_db`, `lookup_by_contact`, `mark_noticed` | `marknoticed`, `get_foo` on cheap in-memory getters |
| Variables & parameters | `snake_case` | `context`, `chat_id`, `msg_id`, `contact_id` | `c`, `cid`, mixing `ctx` & `context` in one file |
| Constants & statics | `SCREAMING_SNAKE_CASE` | `MAX_RELAYS`, `CACHE_TTL`, `SQL_INSERT_*` | `DC_*` prefix on new constants, integer bitmasks |
| Events (`EventType`) | `UpperCamelCase` (past tense / `Incoming*`) | `ChatModified`, `MsgDelivered`, `IncomingMsg` | `ModifyChat`, `NewMessageEvent` |
| SQL tables & columns | `snake_case` (plural tables) | `transports`, `connection_history`, `chat_id` | `leftgrps`, `acpeerstates`, `devmsglabels` |
| Tests | `test_<behavior>[_<case>]` | `test_send_edit_request`, `test_no_from` | `it_works`, `check_1`, `foo_test` |

---

## 2. Files, Folders, and Modules

### Folder & File Names
- Use clear, lowercase `snake_case` with underscores between words.
- **No parent-name stuttering:** A child file or folder must not repeat its parent folder's name.
  - Good: `src/format/imf/receive/`, `src/transport/email/imap/`, `src/storage/sql/pool/`
  - Bad: `src/format/imf/receive_imf/`, `src/network/net/`, `src/transport/transport.rs`
- **Single-file module:** `<name>.rs` + `<name>.spec.rs` (e.g. `src/storage/blob.rs` + `src/storage/blob.spec.rs`).
- **Multi-file module:** `<name>/mod.rs` + `<name>/mod.spec.rs` + `<submod>.rs` + `<submod>.spec.rs`.
  - Never pair `<name>.rs` beside `<name>/`.
- **Module names mirror file names** unless re-exported with an alias in `src/lib.rs` for backwards compatibility (e.g. `pub use format::imf::receive as receive_imf;`).

### Submodule Naming Inside a Split Module
When splitting a large module into a folder (like `src/messaging/chat/` or `src/format/imf/receive/`), name each file after its **cohesive responsibility** (1–2 words):
- `mod.rs` — core types, entrypoints, lifecycle, and explicit re-exports
- Action/stage submodules — `send.rs`, `draft.rs`, `forward.rs`, `query.rs`, `group.rs`, `sync.rs`, `assign.rs`, `contacts.rs`, `parts.rs`
- Avoid catch-all buckets like `helpers.rs`, `misc.rs`, or `utils2.rs`.

---

## 3. Types, Structs, Enums, and Traits

### Casing & Acronyms (Rust Naming Guidelines)
- Treat acronyms as ordinary words in `UpperCamelCase`:
  - Good: `ChatId`, `MsgId`, `ContactId`, `SyncId`, `HttpResponse`, `ImapSession`, `Smtp`, `QrInvite`, `TlsSessionStore`, `SpkiHashStore`, `E2eeNotice`
  - Bad: `ChatID`, `HTTPResponse`, `IMAPSession`, `QRInvite`, `TLSSessionStore`
- Always capitalize word boundaries in compound names:
  - Target standard: `ChatType`, `ViewType`, `ChatList`, `AutocryptHeader`, `SecureJoinSource`
  - Legacy names kept only for backwards compatibility: `Chattype`, `Viewtype`, `Chatlist`, `Aheader`, `SecurejoinSource`

### Strong Newtype IDs
- Wrap every database primary key in a dedicated single-field newtype struct ending in `Id`:
  - Existing: `ChatId(u32)`, `ContactId(u32)`, `MsgId(u32)`, `SyncId`
- Never pass raw `u32` or `i64` for entity identifiers across function boundaries.
- New ID types should derive `Copy, Clone, Debug, PartialEq, Eq, Hash` and implement `Display`, `rusqlite::ToSql`, and `rusqlite::FromSql`.

### Domain vs. Transport Types
- Core domain types (`src/messaging/`, `src/account/`, `src/security/`) MUST use transport-agnostic names (`Message`, `Chat`, `Contact`, `Reaction`, `DownloadState`).
- Transport-specific types live inside `src/transport/<backend>/` (e.g. `ImapSession`, `SmtpConfig`, `ServerMetadata`, `EnteredImapLoginParam`).

### Error Types
- Default to `anyhow::Result<T>` for application/core logic.
- When callers must match on structured failure cases, define a `thiserror::Error` enum named `Error` inside the module (imported qualified as `select_folder::Error`, `smtp::send::Error`, or `<Module>Error` if re-exported).

### Options & Builder Structs
- Prefer typed option structs over boolean flag lists or integer bitmasks:
  - Good: `MessageListOptions`, `ContextBuilder`, `EnteredLoginParam`
  - Suffixes: `<Action>Options`, `<Entity>Builder`, `<Entity>Config`, `<Entity>Params`, `<Entity>Info`, `<Entity>Stats`.

---

## 4. Functions & Methods

### Standard Verb Vocabulary

Use one consistent verb for each operation across the entire codebase:

| Verb / Prefix | Meaning & Return Pattern | Examples in `src/` |
| :--- | :--- | :--- |
| `new(...)` | Lightweight in-memory constructor | `Message::new`, `Events::new`, `Params::new` |
| `load_from_db` / `load_*` | Hydrate an entity from SQLite (`Result<Self>` / `Result<T>`) | `Chat::load_from_db`, `Message::load_from_db`, `load_broadcast_secret` |
| `lookup_by_*` / `lookup_*` | Query without side effects (`Result<Option<T>>`) | `ChatId::lookup_by_contact`, `lookup_key_contact_by_address` |
| `create_*` | Insert a new persistent record (`Result<Id>`) | `create_group`, `create_broadcast`, `create_for_contact` |
| `add_or_lookup_*` | Upsert / find-or-create (`Result<Id>`) | `add_or_lookup_contacts_by_address_list` |
| `save_*` / `store_*` | Persist an in-memory value to DB/disk (`Result<()>`) | `save_broadcast_secret`, `store_self_keypair`, `save_text_edit_to_db` |
| `update_*` | Modify existing persisted fields (`Result<()>`) | `update_param`, `update_chat_contacts_table`, `update_connection_history` |
| `set_*` | Set a single property, config, or state (`Result<()>`) | `set_config`, `set_muted`, `set_visibility`, `set_draft` |
| `delete_*` | Permanently destroy an entity, row, or file | `delete_msgs`, `delete_broadcast_secret`, `delete_file` |
| `remove_*` | Detach a relationship without necessarily destroying the target | `remove_contact_from_chat`, `remove_from_chat_contacts_table` |
| `is_*` / `has_*` / `can_*` / `should_*` | Boolean predicates (`bool` or `Result<bool>`) | `is_encrypted`, `has_receivers`, `can_send`, `should_prevent_rename` |
| `maybe_*` | Conditional/idempotent action that safely no-ops if not needed | `maybe_delete_draft`, `maybe_send_stats`, `maybe_close_folder` |
| `parse_*` / `decode_*` | Pure parsing / deserialization from wire/text format | `parse_message_ids`, `decode_login` |
| `render_*` / `encode_*` / `format_*` | Pure serialization to wire/display representation | `render_mime_message_and_pre_message`, `format_backup` |
| `send_*` | Enqueue or transmit an outgoing message/request | `send_msg`, `send_text_msg`, `send_edit_request`, `send_reaction` |
| `handle_*` / `apply_*` | Pipeline stage processing an incoming event/change | `handle_edit_delete`, `apply_group_changes`, `apply_mailinglist_changes` |
| `emit_*` | Broadcast an `EventType` on `Context` | `emit_event`, `emit_msg_event`, `emit_chatlist_item_changed` |
| `interrupt_*` | Wake a background scheduler loop | `interrupt_smtp`, `interrupt_ephemeral_task` |
| `prune_*` | Evict expired cache/history entries | `prune_connection_history`, `prune_dns_cache` |

### Standard Function Suffixes

| Suffix | Meaning | Examples |
| :--- | :--- | :--- |
| `*_ext` | Internal extended variant accepting extra control args (e.g. `sync::Sync` or options) behind a simpler public wrapper | `delete_ext`, `set_muted_ext`, `create_group_ext`, `get_chat_msgs_ext` |
| `*_inner` | Core implementation wrapped by a thin entrypoint or lock/retry guard | `receive_imf_inner`, `maybe_add_additional_relays_inner` |
| `*_conn` / `*_raw` | Synchronous helper operating on an already-borrowed `&rusqlite::Connection` / `&rusqlite::Transaction` | `load_from_conn_raw`, `special_chat_names_need_update_conn` |
| `*_opt` | Variant returning `Option<T>` instead of erroring when absent | `self_fingerprint_opt` |

### Getters (`get_*` vs. Bare Names)
- **Existing `pub fn get_*`** methods (e.g. `chat.get_name()`, `chat.get_id()`, `msg.get_text()`) are retained for C-FFI and JSON-RPC backwards compatibility.
- **New Rust methods:**
  - Cheap in-memory accessors (`&self -> &T` / `T`) should **omit** the `get_` prefix (e.g. `chat.name()`, `msg.error()`, `chat_id.to_u32()`), following the Rust API Guidelines (`C-GETTER`).
  - Async DB/IO queries (`&Context -> Result<T>`) should use a clear verb (`load_*`, `lookup_*`, `fetch_*`, or `get_*` when matching sibling functions in the same module).

### Conversions (`from_*` / `to_*` / `as_*`)
- Follow Rust naming costs:
  - `as_*` — free borrowed view (`&self -> &T`)
  - `to_*` — expensive/allocating or `Copy` value conversion (`&self -> T` or `self -> T`, e.g. `to_u32`, `to_abs_path`)
  - `into_*` — ownership-consuming conversion (`self -> T`)
  - `from_*` — explicit constructor (`from_bytes`, `from_asc`, `from_str`)

---

## 5. Constants, Statics, and Parameters

- **No `DC_` prefix on new constants:** `DC_GCL_*`, `DC_ELLIPSIS`, and `DC_FROM_HANDSHAKE` are legacy C-port names. Name new constants directly for their domain:
  - Good: `TIMEOUT`, `CACHE_TTL`, `MAX_RELAYS`, `PRE_MSG_ATTACHMENT_SIZE_THRESHOLD`, `STATISTICS_BOT_EMAIL`
- **SQL query constants:** `SQL_<VERB>_<TARGET>` (e.g. `SQL_INSERT_BROADCAST_SECRET`).
- **Param slot aliases:** `PARAM_<MEANING>` (e.g. `PARAM_BROADCAST_SECRET`).
- **Lazy statics:** Use `std::sync::LazyLock` in `SCREAMING_SNAKE_CASE` (e.g. `LIST_ID_REGEX`, `DATE`).
- **Context parameter naming:** Prefer `context: &Context` in function signatures (matching the majority of `src/`). Avoid mixing `ctx` and `context` inside the same file.

---

## 6. Approved vs. Discouraged Abbreviations

Keep names readable without unnecessary verbosity:

- **Approved everywhere** (ubiquitous domain/protocol terms):
  - `id`, `msg` / `msgs`, `addr` / `addrs`, `db`, `sql`, `tls`, `dns`, `http`, `imap`, `smtp`, `imf`, `mime`, `pgp`, `qr`, `mdn`, `ndn`, `dsn`, `spki`, `wal`, `mid` (RFC 724 Message-ID), `param` / `params`, `sync`, `vec` (locals), `ts` (local timestamps), `fpr` (local fingerprints)
- **Avoid in new public APIs / module names** (prefer full words):
  - `cnt` -> `count`
  - `grp` / `grpid` -> `group` / `group_id`
  - `hdr` -> `header`
  - `cfg` -> `config`
  - `shall_*` -> `should_*`
  - Smashed verbs (`marknoticed`, `markseen`, `markfresh`) -> underscored (`mark_noticed`, `mark_seen`, `mark_fresh`)

---

## 7. Events (`EventType`)

- Use **past tense** for completed state transitions: `ChatModified`, `ChatDeleted`, `MsgsChanged`, `MsgsNoticed`, `MsgDelivered`, `MsgFailed`, `MsgRead`, `ContactsChanged`, `ConnectivityChanged`, `ConfigSynced`, `SelfavatarChanged`.
- Use **`Incoming<Thing>`** for newly arrived network items: `IncomingMsg`, `IncomingReaction`, `IncomingWebxdcNotify`.
- Use **`<Subsystem>Progress`** for multi-step progress updates: `ConfigureProgress`, `ImexProgress`, `SecurejoinInviterProgress`.
- Prefer **struct variants with named fields** whenever an event carries 2 or more fields.

---

## 8. SQL Tables & Columns

- Table names: plural `snake_case` (`chats`, `contacts`, `transports`, `tokens`, `locations`, `connection_history`).
  - Junction tables: `<entity_a>_<entity_b>` (e.g. `chats_contacts`).
  - Avoid smashed legacy names (`leftgrps`, `acpeerstates`, `devmsglabels`) for any new table.
- Column names: `snake_case`:
  - Primary key: `id INTEGER PRIMARY KEY AUTOINCREMENT`
  - Foreign keys: `<singular_entity>_id` (`chat_id`, `contact_id`, `msg_id`)
  - Timestamps (Unix seconds): `timestamp` or `timestamp_<event>` (`timestamp_sent`, `timestamp_rcvd`)
  - Booleans: `is_<flag>` or `has_<flag>` (`INTEGER NOT NULL DEFAULT 0`)

---

## 9. Unit & Integration Tests (`*.spec.rs`)

- Name test functions `test_<feature_or_function>[_<scenario>]` in `snake_case`:
  - Good: `test_send_edit_request`, `test_cannot_send_edit_request`, `test_unarchive_on_member_removal`
- Name non-test helper functions inside `.spec.rs` files **without** a `test_` prefix (e.g. `encrypt_and_load_imf`, `check_alias_reply`, `chatlist_len`) so `cargo test <filter>` doesn't confuse helpers with tests.
- Every unit test module declared via `#[path = "<stem>.spec.rs"]` should be named `mod tests;` (or `pub(super) mod tests;` only if a sibling `.spec.rs` reuses a test helper).

---

## 10. Legacy Names vs. Target Standard

Existing code contains historical names from the C port and upstream `chatmail/core`. **Do not break public APIs by renaming them unilaterally**, and **do not copy their style in new code**:

| Legacy Pattern in `src/` | Target Standard for New Code |
| :--- | :--- |
| `Chattype`, `Viewtype`, `Chatlist`, `Aheader` | `ChatType`, `ViewType`, `ChatList`, `AutocryptHeader` |
| `marknoticed_chat`, `markseen_msgs`, `markfresh_chat` | `mark_noticed_chat`, `mark_seen_msgs`, `mark_fresh_chat` |
| `DC_GCL_*` integer bitmasks | Typed options structs (`MessageListOptions`) or enums |
| `DC_*` prefixed constants | Domain-scoped constants without `DC_` prefix |
| `chat.get_name()`, `chat.get_id()` (sync getters) | Bare getters (`chat.name()`, `chat.id()`) on new types |
| `shall_attach_selfavatar` | `should_*` predicates |
| `leftgrps`, `acpeerstates`, `devmsglabels` | Underscored `snake_case` SQL table names |
| `receive_imf` / `mimeparser` / `mimefactory` (smashed) | Clear `snake_case` (`receive`, `mime_parser`, `mime_factory`) |
