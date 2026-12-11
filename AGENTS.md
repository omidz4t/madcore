# AGENTS.md — Madcore Engineering & Workflow Guide

> **Canonical agent instructions for `madcore`** (OpenAI Codex / ChatGPT, Claude Code, Gemini CLI, Antigravity, Amp, OpenCode, Zed, and other coding agents).
> **Full specifications live in [`docs/guides/`](docs/guides/README.md):**
> - [`docs/guides/project-structure.md`](docs/guides/project-structure.md) — 9-domain architecture, `net/` vs `format/` vs `transport/`, and structural laws
> - [`docs/guides/naming-conventions.md`](docs/guides/naming-conventions.md) — files, types, verbs, suffixes, events, SQL, and legacy-vs-target rules
> - [`docs/guides/coding-guide.md`](docs/guides/coding-guide.md) — Rust 2024 lints, errors, locks, SQLite, comments, and testing
> - [`docs/guides/contributing.md`](docs/guides/contributing.md) — branching, atomic signed commits, and PR workflow
> - [`docs/guides/upstream-sync.md`](docs/guides/upstream-sync.md) — syncing upstream `chatmail/core` commits using `tools/upstream/upstream-map.py`
> - [`docs/specs/README.md`](docs/specs/README.md) — formal XEP-style Delta Chat Protocol specifications (`DCP-0001`..`DCP-NNNN`) verified via `tools/scripts/specs/spec-tool.py`

---

## 1. Architecture & Folder Boundaries (`src/`)

`src/` contains **only** `lib.rs`, `README.md`, and **9 production domain folders** (layered bottom-up):

```text
common  ->  storage / net / security  ->  format  ->  transport  ->  messaging  ->  account / features
```

- `src/common/` — Shared foundation (`constants`, `log/`, `tools`, `color`, `stock_str`, `release`). Declared 1st with `#[macro_use]`.
- `src/storage/` — Local persistence (`sql/`, `blob`, `param`, `storage_usage`, `update_helper`). Declared 2nd with `#[macro_use]`.
- `src/net/` — Protocol-agnostic networking primitives **only** (`dns`, `http`, `proxy`, `session`, `tls/`). Must never import `transport`, `format`, or `messaging`.
- `src/security/` — Transport-independent E2EE & trust (`pgp`, `key`, `decrypt`, `aheader`, `keyupdate`, `securejoin/`, `token`, `qr/`, `qr_code_generator`).
- `src/format/` — Wire message formats & body codecs with **zero network I/O** (`imf/` including `receive/`, and `text/`).
- `src/transport/` — Delivery backends & IO scheduling (`mod.rs`, `scheduler/`, `email/`). Future transports plug in beside `email/`.
- `src/messaging/` — Core domain (`chat/`, `chatlist`, `summary`, `contact`, `message`, `reaction/`, `pinned_messages`, `ephemeral`, `download/`).
- `src/account/` — Account lifecycle (`accounts`, `context`, `config`, `events/`, `imex/`, `sync`, `push`, `stats`, `appversions`).
- `src/features/` — Rich extensions (`webxdc/`, `peer_channels`, `calls`, `location`).
- **Outside `src/`:** `tests/core/` holds `test_utils.rs` and cross-module white-box specs; `tests/*.rs` is for black-box public-API integration tests; `tools/profiling/` holds benchmarks and `internals.rs`.

Read the local `README.md` inside any `src/**/` folder before editing it — every folder documents its philosophy and contents.

---

## 2. Hard Structural Laws (CI-Enforced)

1. **Top-level `src/` purity:** Only `lib.rs`, `README.md`, and the 9 domain folders directly inside `src/`.
2. **1-to-1 `.spec.rs` law:** Every unit test file in `src/` MUST be `<stem>.spec.rs` right next to `<stem>.rs` (`mod.rs` <-> `mod.spec.rs`), wired via `#[cfg(test)] #[path = "<stem>.spec.rs"] mod tests;`.
   - Zero orphan `.spec.rs` files in `src/` (cross-module specs go in `tests/core/`).
   - Zero `*_test*.rs` files and zero inline `mod tests { ... }` blocks in `src/`.
3. **Single-folder rule:** Never pair `<name>.rs` beside `<name>/`. Convert to `<name>/mod.rs` (+ `<name>/mod.spec.rs`).
4. **3,000-line cap:** No `.rs` or `.spec.rs` file in `src/` may exceed 3,000 lines.
5. **Folder `README.md` law:** Every directory under `src/` MUST have a `README.md` with `## Philosophy` and `## Contents` tables kept in sync with disk.
6. **Backwards-compatible `src/lib.rs`:** Keep flat public re-exports in `src/lib.rs` so `crates/`, `sdk/`, and `tools/profiling/` never break.
7. **Asset, RFC & DCP spec paths:** Keep `include_bytes!`/`include_str!` relative depths exact, re-run `python3 tools/scripts/rfc/generate-rfc-map.py` after moving/splitting files, and keep `docs/specs/` synced via `python3 tools/scripts/specs/spec-tool.py generate` + `verify` whenever changing wire protocols or `HeaderDef`.

---

## 3. Coding & Naming Rules

- **Rust 2024 / MSRV 1.89:** `#![forbid(unsafe_code)]`, `#![forbid(clippy::indexing_slicing)]`, `#![forbid(clippy::string_slice)]`, `#![warn(missing_docs, clippy::wildcard_imports, clippy::arithmetic_side_effects)]`.
- **Errors:** Use `anyhow::Result`. Never `.unwrap()`/`.expect()`/`panic!()` in non-test library code. Format errors in logs with `{err:#}` and capitalized sentences ending in a period.
- **Locks & async:** Use `parking_lot` for sync locks never held across `.await`; use `tokio::sync` only across `.await`; always use `.try_next().await?` on `TryStream`s.
- **Determinism:** Prefer `BTreeMap` / `BTreeSet` over `HashMap` / `HashSet` whenever iteration order can affect output, DB writes, events, or tests.
- **SQLite:** Plain multi-line SQL strings (no `\` continuations or `concat!`), `STRICT` tables, `INTEGER PRIMARY KEY AUTOINCREMENT`, `NOT NULL DEFAULT ...`, explicit column lists in `INSERT`, never `ANALYZE`.
- **Comments:** Every module starts with `//!`. Explain *why*, not *what*. Use plain `// TODO:`, `// FIXME:`, `// NOTE:` — **never** author-tagged prefixes like `// note:(user):` or `// TODO(name):`. Delete dead code instead of commenting it out.
- **Naming:** Follow [`docs/guides/naming-conventions.md`](docs/guides/naming-conventions.md) — no parent-name stuttering, no `DC_` prefix on new constants, `UpperCamelCase` acronyms (`ChatId`, `HttpResponse`), explicit `Type::from(...)` over `.into()`.

---

## 4. Git, Commit & PR Workflow

1. **Branch off `main`:** `git checkout -b <type>/<short-kebab-description>` (`feat/`, `fix/`, `refactor/`, `perf/`, `docs/`, `chore/`). Never commit directly to `main`.
2. **Atomic signed commits ("not too much, not too little"):** Group related changes into clean, self-contained, compiling commits signed with `git commit -S` using **Conventional Commits** (`<type>(<scope>): <imperative lowercase summary, <=72 chars, no trailing period>`, with `!` or `BREAKING CHANGE:` footer for breaking changes):
   - **Types:** `feat`, `fix`, `refactor`, `perf`, `docs`, `test`, `build`, `ci`, `style`, `chore`, `revert`.
   - **Scopes:** Top-level domains (`common`, `storage`, `net`, `security`, `format`, `transport`, `messaging`, `account`, `features`), subsystems (`log`, `sql`, `blob`, `dns`, `http`, `proxy`, `tls`, `pgp`, `key`, `decrypt`, `securejoin`, `qr`, `imf`, `receive`, `text`, `scheduler`, `email`, `imap`, `smtp`, `configure`, `chat`, `chatlist`, `contact`, `message`, `reaction`, `ephemeral`, `download`, `accounts`, `context`, `config`, `events`, `imex`, `sync`, `push`, `webxdc`, `calls`, `location`, `peer-channels`), or repo-wide (`core`, `src`, `ffi`, `jsonrpc`, `sdk`, `tests`, `bench`, `deps`, `structure`, `guides`, `agents`, `upstream`, `rfc`, `specs`, `ci`, `release`). See [`docs/guides/contributing.md`](docs/guides/contributing.md) for full rules and examples.
3. **Verify before pushing:**
   ```sh
   python3 tools/scripts/check-structure.py
   python3 tools/upstream/upstream-map.py verify
   python3 tools/scripts/specs/spec-tool.py verify
   python3 tools/scripts/rfc/generate-rfc-map.py
   cargo fmt --check
   cargo check --all-targets
   cargo clippy --locked --workspace \
     --exclude deltachat-ts-jsonrpc-bindings \
     --exclude deltachat-qt-jsonrpc-bindings \
     --all-targets --all-features -- -D warnings
   RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features
   cargo test --lib -- <affected::module>
   ```
   *(Note: if a time-sensitive test flakes under parallel `SystemTime::shift`, re-run it individually or with `-- --test-threads=1` to confirm.)*
4. **Push & open a PR** targeting `main` with a clear commit breakdown and verification summary.

---

## 5. Syncing with Upstream `chatmail/core`

- **Never blindly `git merge` or `git rebase` `upstream/main`** — `madcore` reorganized `src/`, extracted inline `mod tests` to `.spec.rs`, split `chat.rs`/`receive_imf.rs`/`deltachat-jsonrpc-bindings/`, and added custom SQLite migrations (`v171` indexes, `v172` `chat_last_msg`) plus battery/chatlist optimizations.
- Follow [`docs/guides/upstream-sync.md`](docs/guides/upstream-sync.md) and use [`tools/upstream/upstream-map.py`](tools/upstream/upstream-map.py) (`status`, `commits --json`, `inspect-commit`, `map`, `reverse`, `locate`, `rewrite-patch`, `suggest`, `add`, `update-baseline`, `verify`) backed by [`tools/upstream/file-map.json`](tools/upstream/file-map.json).
- Whenever you move, split, rename, add, or delete files in `src/` or `tests/core/`, update `tools/upstream/file-map.json` and run `python3 tools/upstream/upstream-map.py verify`.
