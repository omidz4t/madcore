# Rust Coding Guide

> **Scope:** Authoritative Rust coding standard for `madcore` (`src/`, `tests/`, and workspace crates).
> **Companion guides:** See [project-structure.md](project-structure.md) for architecture/layout laws and [naming-conventions.md](naming-conventions.md) for naming standards.

---

## 1. Toolchain, Edition & Enforced Compiler Lints

- **Edition:** Rust `2024`
- **MSRV:** Rust `1.89` (defined in `Cargo.toml`)
- **Formatting:** Always format with `cargo fmt` / `rustfmt --edition 2024` before committing.

### Crate-Level Safety Lints (`src/lib.rs`)

These are enforced at compile time and denied in CI (`-D warnings`):

| Lint | Level | Rule |
| :--- | :--- | :--- |
| `unsafe_code` | `forbid` | Never write `unsafe` in `deltachat`. |
| `clippy::indexing_slicing` | `forbid` (non-test) | Never index slices/vecs with `xs[i]` or `xs[a..b]`; use `.get()`, `.first()`, iterators, or slice patterns. |
| `clippy::string_slice` | `forbid` (non-test) | Never slice `&str` with `&s[a..b]`; use `.get()`, `.split_once()`, `.strip_prefix()`, or `.chars()`. |
| `clippy::arithmetic_side_effects` | `warn` (non-test) | Use `checked_*`, `saturating_*`, or `usize_to_u64` / bounded types instead of unchecked arithmetic that could overflow/divide-by-zero. Only add `#[expect(clippy::arithmetic_side_effects)]` when mathematically safe and non-trivial to rewrite. |
| `clippy::wildcard_imports` | `warn` | Always use explicit named imports and re-exports in production code (`use super::*;` is acceptable only inside `.spec.rs` test modules). |
| `missing_docs` | `warn` | Every `pub` module, struct, enum, variant, field, trait, constant, and function MUST have a doc comment. |
| `missing_debug_implementations` | `warn` | Every `pub` type MUST implement `Debug`. |
| `unused` / `clippy::all` | `warn` | Zero unused imports, dead code, `unused_async`, `unnecessary_wraps`, `needless_borrow`, `cast_lossless`, `cloned_instead_of_copied`, or `closure_returning_async_block`. |

---

## 2. Error Handling

- **Default return type:** Use `anyhow::Result<T>` across core functions.
- **Structured errors (`thiserror`):** Define a module-local `#[derive(Debug, thiserror::Error)] enum Error` only when callers need to branch on specific error variants (e.g. `transport/email/imap/select_folder.rs`, `transport/email/smtp/send.rs`).
- **No panics in library code:** Do **not** use `.unwrap()`, `.expect()`, `panic!()`, `todo!()`, or `unimplemented!()` in non-test code. Panics abort on mobile/production builds (`panic = 'abort'`).
  - Use `anyhow::ensure!`, `anyhow::bail!`, or `crate::ensure_and_debug_assert!` for invariant checks.
  - Inside `*.spec.rs` tests, returning `Result<()>` with `?` is preferred (so `RUST_BACKTRACE=1` shows line numbers); `.expect("...")` is acceptable when clearer.
- **Context formatting:** Capitalize `.context("...")` / `.with_context(|| ...)` messages and **omit** a trailing period (anyhow joins contexts with `: `):
  ```rust
  sql.execute("UPDATE chats SET archived=? WHERE id=?", (visibility, chat_id))
      .await
      .with_context(|| format!("Failed to update visibility for {chat_id}"))?;
  ```
- **Never swallow errors silently:** Handle every `Result` in one of three ways:
  1. Propagate with `?`
  2. Log and discard intentionally with `.log_err(context).ok()`
  3. Match explicitly (`if let Err(err) = ... { warn!(context, "Failed to ...: {err:#}."); }`)

---

## 3. Async, Concurrency & Locking

### Choosing the Right Lock
`madcore` uses both `parking_lot` and `tokio::sync` locks — choose strictly based on whether the guard crosses an `.await`:

| Lock Type | When to Use |
| :--- | :--- |
| `parking_lot::Mutex` / `parking_lot::RwLock` | Short, synchronous critical sections that **never** hold the guard across an `.await` point (e.g. in-memory caches, state snapshots, connectivity maps). Faster and non-poisoning. |
| `tokio::sync::Mutex` / `tokio::sync::RwLock` | Only when the lock guard **must** be held across `.await` points (e.g. I/O sessions, scheduler state transitions). |
| `std::sync::Mutex` / `std::sync::RwLock` | Avoid in new code; prefer `parking_lot` for sync locks. |

### Async Streams & Tasks
- **Always prefer `try_next().await?` over `next().await`** on `TryStream`s (`futures_lite` / `futures`):
  ```rust
  while let Some(item) = stream.try_next().await? {
      process(item).await?;
  }
  ```
  Using `next()` risks infinite loops on broken network streams if an error branch is skipped by `continue`/`break`.
- **Keep futures small:** Avoid capturing huge structs or byte buffers across `.await` points; box large recursive/dispatch futures when needed (`tools/scripts/future-sizes.sh` tracks large futures).
- **Avoid `async` when unnecessary:** If a function performs no `.await`, keep it synchronous (`clippy::unused_async` enforces this). Pure parsing/encoding functions in `src/format/` should be synchronous and take data slices/structs rather than `&Context` whenever possible.
- **Cancellation safety:** Background tasks in `src/transport/scheduler/` must respect `CancellationToken` / `TaskTracker` so `stop_io()` shuts down cleanly without orphaned tasks.

---

## 4. SQLite & Migrations (`src/storage/sql/`)

- **Multi-line SQL string literals:** Write SQL as plain multi-line strings. Do **not** use `concat!`, `indoc!`, or backslash (`\`) line continuations:
  ```rust
  context
      .sql
      .execute(
          "INSERT OR IGNORE INTO download (rfc724_mid, msg_id)
           VALUES (?, 0)",
          (rfc724_mid,),
      )
      .await
      .context("Failed to insert download row")?;
  ```
- **Schema rules for new tables & columns:**
  - Always declare new tables with `STRICT`.
  - Use `INTEGER PRIMARY KEY AUTOINCREMENT` so deleted row IDs are never reused.
  - Declare new columns `NOT NULL` with an explicit `DEFAULT` value so older/newer queries and `INSERT` statements stay compatible.
  - Always list column names explicitly in `INSERT` statements.
  - When selecting nullable legacy columns, wrap with `IFNULL(col, default)`.
  - Guard aggregate queries (`MIN`/`MAX`) with `HAVING COUNT(*) > 0` when `NULL` is undesirable.
- **Forward & backward compatibility:**
  - Do not drop unused columns early (wait several releases so downgrades and backup imports don't break).
  - Never change an existing column's type or semantics; add a new column instead.
- **Query performance:**
  - Use `prepare_cached` inside hot connection closures.
  - Verify complex queries with `EXPLAIN QUERY PLAN` to ensure indexes are used and full table scans are avoided.
  - **Never** run `ANALYZE` on SQLite databases (causes unpredictable query plans).
- **Transactions:** Group multi-statement writes in `context.sql.transaction(|tx| { ... }).await` and pass `&rusqlite::Connection` / `&rusqlite::Transaction` to `*_conn` / `*_raw` helpers to avoid nested pool acquisitions.
- **>16 query parameters:** Use the crate-root `params_slice![...]` macro (exported via `#[macro_use] pub mod storage;`).

---

## 5. Determinism, Collections & Type Conversions

- **Deterministic iteration:** Prefer `BTreeMap` over `HashMap` and `BTreeSet` over `HashSet` whenever iteration order can affect MIME output, DB writes, sync payloads, events, or test assertions.
- **Explicit conversions over `.into()` / `.try_into()` / `.parse()`:**
  - For internal types, prefer explicit `new(...)` or `from_*` constructors instead of implementing `From` / `TryFrom` / `FromStr`.
  - For external types, prefer `Type::from(x)`, `Type::try_from(x)`, `Type::from_str(s)` over `.into()` / `.try_into()` / `.parse()` so the target type is explicit to readers without an IDE.
- **Macros:** Only write `macro_rules!` when a function or generic cannot express the behavior (e.g. capturing `file!()`/`line!()` or variadic `params_slice!`). Prefer regular functions.

---

## 6. Logging & Events

- **Macros:** Use `info!`, `warn!`, and `error!` (`info!` and `error!` are globally in scope via `#[macro_use] pub mod common;`; import `crate::log::warn` explicitly due to Rust's built-in `#[warn]` attribute).
- **Message style:** Start with a capital letter and end with a full stop. Format `anyhow::Error` with `{err:#}` to include the full context chain:
  ```rust
  warn!(context, "Failed to refresh quota for {addr}: {err:#}.");
  ```
- **Avoid expensive formatting when unused:** `log_info_args` / `log_warn_args` short-circuit when no `EventEmitter` is listening, so pass format arguments directly to the macro rather than pre-allocating with `format!()`.
- **Events:** Emit UI/chatlist events (`context.emit_event(...)`, `chatlist_events::emit_chatlist_item_changed(...)`) **after** DB transactions commit, never while holding a SQLite transaction lock.

---

## 7. Module Boundaries, Visibility & Re-exports

- **Minimal visibility by default:**
  - Private (`fn`) inside the file first.
  - `pub(super)` for helpers shared strictly between sibling submodules inside a split module folder (e.g. `chat/` or `receive/`).
  - `pub(crate)` for cross-domain internal APIs.
  - `pub` only for intentional external library APIs (and remember `pub` requires doc comments and `Debug`).
- **Explicit re-exports only:** In `mod.rs` and `src/lib.rs`, list re-exported items explicitly (`pub use send::{send_msg, send_text_msg};`) to satisfy `clippy::wildcard_imports` and keep module surfaces auditable.
- **Keep domain layers clean:**
  - `src/net/` must never import from `src/transport/`, `src/format/`, or `src/messaging/`.
  - `src/format/` should not open network sockets or depend directly on IMAP/SMTP I/O (note: unwinding existing `receive_imf` -> `imap`/`smtp` bookkeeping hooks is tracked in [project-structure.md](project-structure.md)).
  - Prefer passing narrow data/slices rather than `&Context` to pure helper functions.

---

## 8. Comments & Documentation

### Doc Comments (`//!` and `///`)
- **Module headers (`//!`):** Start every module file with a concise `//!` summary sentence describing its responsibility.
- **Public API docs (`///`):** Document all `pub` modules, structs, enums, variants, fields, traits, constants, and functions (`missing_docs` is enforced). Start with a capitalized summary sentence ending in a period (following the [Rust API documentation summary-sentence convention](https://rust-lang.github.io/rfcs/1574-more-api-documentation-conventions.html#summary-sentence)).
- **Private item docs:** Document non-obvious private functions and types too (`cargo doc --document-private-items` is used in CI).
- **Intra-doc links:** Prefer Rustdoc links (`[`ChatId`]`, `[`Context::start_io`]`) and verify with:
  ```sh
  RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features
  ```
- **No blank lines after doc comments:** Never leave an empty line between `///` and the item it documents (`clippy::empty_line_after_doc_comments`).

### Inline Code Comments (`//`)
- **Explain *why*, not *what*:** Do not narrate obvious code. Use inline comments for invariants, protocol quirks, performance trade-offs, and non-obvious edge cases.
- **Standardized tags only (no author tags):**
  - Use plain `// TODO: <what & why>`, `// FIXME: <broken behavior>`, or `// NOTE: <important invariant>` when needed.
  - **Never** use personal/author-tagged prefixes like `// note:(user):`, `// TODO(name):`, or `// FIXME(name):` — Git history already tracks authorship, and author tags clutter the codebase.
  - Prefer linking an issue or stating the concrete condition for any `TODO`/`FIXME` so it stays actionable.
- **IETF RFC citations:** Cite IETF standards as `RFC <number>` (e.g. `RFC 5322`, `RFC 3501`) so `tools/scripts/rfc/generate-rfc-map.py` automatically indexes them in `docs/rfc/rfcs.yml`. Do not write `RFC <number>` for non-IETF documents (such as Rust RFCs).
- **No commented-out dead code:** Delete obsolete code instead of commenting it out; Git history preserves it.
- **Keep comments accurate:** When modifying logic, update or delete stale comments in the same change.

---

## 9. Testing Guidelines

- **Placement (strict law):**
  - Unit tests for `src/<path>/<name>.rs` go in sibling `src/<path>/<name>.spec.rs` wired with `#[cfg(test)] #[path = "<name>.spec.rs"] mod tests;`.
  - Cross-module white-box integration specs go in `tests/core/<topic>.spec.rs` and are declared in `tests/core/mod.rs`.
  - Black-box public-API integration tests go in `tests/<name>.rs`.
- **Test harness (`tests/core/test_utils.rs`):**
  - Use `TestContextManager` for multi-user scenarios (`let alice = &tcm.alice().await; let bob = &tcm.bob().await;`).
  - Use `TestContext::new().await` or `TestContext::new_alice().await` for single-account tests.
  - Prefer returning `Result<()>` from tests and using `?`.
  - Use `#[tokio::test(flavor = "multi_thread", worker_threads = 2)]` for async tests that use `Context` / SQLite pool / background tasks, and plain `#[test]` for pure synchronous unit tests.
  - Use `pretty_assertions::assert_eq` for readable diffs on large strings/structs.
- **Time mocking caveat (`SystemTime::shift`):**
  - `deltachat_time::SystemTime::shift(...)` modifies a process-global time offset.
  - Tests that compare real OS filesystem `mtime` against `SystemTime` or assert strict timestamp ordering can occasionally flake when run concurrently with other tests calling `SystemTime::shift`.
  - If a time-sensitive test fails in a full parallel run, re-run it individually or with `-- --test-threads=1` to confirm before investigating a logic bug.
- **Embedded test fixtures:**
  - Place test `.eml`, image, key, and `.xdc` fixtures under `assets/test-data/`.
  - Reference them via `include_bytes!(".../assets/test-data/...")` with the exact `../` depth matching the `.spec.rs` file's directory depth from the repository root.

---

## 10. Pre-Commit Verification Checklist

Before committing any change, run:

```sh
# 1. Structure & .spec.rs conventions
python3 tools/scripts/check-structure.py

# 2. Keep RFC map updated if files were added, moved, or split
python3 tools/scripts/rfc/generate-rfc-map.py

# 3. Format check
cargo fmt --check

# 4. Default features + full workspace Clippy (-D warnings)
cargo check --all-targets
cargo clippy --locked --workspace \
  --exclude deltachat-ts-jsonrpc-bindings \
  --exclude deltachat-qt-jsonrpc-bindings \
  --all-targets --all-features -- -D warnings

# 5. Rustdoc links & missing_docs
RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features

# 6. Run relevant unit/integration tests
cargo test --lib -- <module::path>
```
