# GitHub Copilot Instructions for Madcore

Follow the repository's canonical standards in [`AGENTS.md`](../AGENTS.md) and [`docs/guides/`](../docs/guides/README.md).

## Architecture & Structural Laws

- `src/` contains only `lib.rs`, `README.md`, and 9 domain folders: `common/`, `storage/`, `net/`, `security/`, `format/` (`imf/`, `text/`), `transport/` (`scheduler/`, `email/`), `messaging/`, `account/`, and `features/`.
- `src/net/` must never import from `transport/`, `format/`, or `messaging/`. `src/format/` must contain zero network I/O.
- **1-to-1 `.spec.rs` law:** Every unit test in `src/` lives next to its source file as `<stem>.spec.rs` (`mod.rs` <-> `mod.spec.rs`) wired via `#[cfg(test)] #[path = "<stem>.spec.rs"] mod tests;`. No orphan `.spec.rs`, no `*_test*.rs`, and no inline `mod tests { ... }` in `src/`. Cross-module specs go in `tests/core/`.
- **Single-folder rule:** Never pair `<name>.rs` beside `<name>/`; unify into `<name>/mod.rs` + `<name>/mod.spec.rs`.
- **Folder `README.md` law:** Every folder under `src/` has a `README.md` with `## Philosophy` and `## Contents` kept in sync with disk.
- **3,000-line cap:** Keep every `.rs` and `.spec.rs` file in `src/` under 3,000 lines.
- Preserve flat public re-exports in `src/lib.rs` for workspace crates (`crates/`, `sdk/`, `tools/profiling/`).

## Rust Coding & Naming Standards

- Rust edition 2024 (MSRV 1.89). `#![forbid(unsafe_code)]`, `#![forbid(clippy::indexing_slicing)]`, `#![forbid(clippy::string_slice)]`, `#![warn(missing_docs, clippy::wildcard_imports)]`.
- Use `anyhow::Result`; never `.unwrap()` / `.expect()` / `panic!()` in non-test library code. Format errors in logs with `{err:#}` and capitalized sentences ending with a period.
- Use `parking_lot` for sync locks not held across `.await`, `tokio::sync` across `.await`, and `.try_next().await?` on `TryStream`s.
- Prefer `BTreeMap` / `BTreeSet` over `HashMap` / `HashSet` whenever iteration order can affect output, DB writes, events, or tests.
- SQLite: plain multi-line strings (no `\` continuations), `STRICT`, `INTEGER PRIMARY KEY AUTOINCREMENT`, `NOT NULL DEFAULT ...`, explicit columns in `INSERT`, never `ANALYZE`.
- Comments: `//!` header on every module, explain *why* not *what*, plain `// TODO:` / `// FIXME:` / `// NOTE:` only (never author tags like `// note:(user):`), no commented-out dead code.

## Git & Verification Workflow

- Branch off `main` (`feat/`, `fix/`, `refactor/`, `perf/`, `docs/`, `chore/`), make atomic GPG-signed (`git commit -S`) Conventional Commits (`<type>(<scope>): <imperative lowercase summary, no trailing period>`), push, and open a PR.
- **Commit types:** `feat`, `fix`, `refactor`, `perf`, `docs`, `test`, `build`, `ci`, `style`, `chore`, `revert` (append `!` for breaking changes).
- **Commit scopes:** Domain (`common`, `storage`, `net`, `security`, `format`, `transport`, `messaging`, `account`, `features`), subsystem (`sql`, `blob`, `dns`, `http`, `tls`, `pgp`, `securejoin`, `qr`, `imf`, `receive`, `text`, `scheduler`, `email`, `imap`, `smtp`, `configure`, `chat`, `contact`, `message`, `reaction`, `events`, `imex`, `webxdc`, `calls`, `location`, etc.), or repo-wide (`core`, `src`, `ffi`, `jsonrpc`, `sdk`, `tests`, `deps`, `structure`, `guides`, `agents`, `upstream`, `rfc`, `specs`, `ci`, `release`).
- **Upstream sync (`chatmail/core`):** Never blindly `git merge upstream/main`. Follow `docs/guides/upstream-sync.md` and use `python3 tools/upstream/upstream-map.py` (`commits`, `inspect-commit`, `map`, `locate`, `rewrite-patch`, `verify`) backed by `tools/upstream/file-map.json`.
- Verify with:
  1. `python3 tools/scripts/check-structure.py`
  2. `python3 tools/upstream/upstream-map.py verify`
  3. `python3 tools/scripts/specs/spec-tool.py verify`
  4. `python3 tools/scripts/rfc/generate-rfc-map.py` (if files moved/split)
  5. `cargo fmt --check`
  6. `cargo clippy --locked --workspace --exclude deltachat-ts-jsonrpc-bindings --exclude deltachat-qt-jsonrpc-bindings --all-targets --all-features -- -D warnings`
  7. `RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features`
  8. `cargo test --lib -- <affected::module>`
