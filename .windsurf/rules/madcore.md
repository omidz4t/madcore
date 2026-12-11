---
trigger: always_on
---

# Madcore Project Rules

Follow the canonical standards in `AGENTS.md` and `docs/guides/` (`project-structure.md`, `naming-conventions.md`, `coding-guide.md`, `contributing.md`).

## Architecture & Structural Laws
- `src/` contains only `lib.rs`, `README.md`, and 9 domain folders: `common/`, `storage/`, `net/`, `security/`, `format/` (`imf/`, `text/`), `transport/` (`scheduler/`, `email/`), `messaging/`, `account/`, `features/`.
- Respect layer boundaries: `src/net/` never imports `transport`/`format`/`messaging`; `src/format/` has zero network I/O.
- **1-to-1 `.spec.rs` law:** Unit tests live beside their source file (`<stem>.rs` <-> `<stem>.spec.rs`, `mod.rs` <-> `mod.spec.rs`) wired via `#[cfg(test)] #[path = "<stem>.spec.rs"] mod tests;`. No orphan `.spec.rs`, no `*_test*.rs`, no inline `mod tests { ... }` in `src/`. Cross-module specs go in `tests/core/`.
- **Single-folder rule:** Never pair `<name>.rs` beside `<name>/`; use `<name>/mod.rs` + `mod.spec.rs`.
- **Folder `README.md` law:** Every directory under `src/` must have a `README.md` with `## Philosophy` and `## Contents` kept in sync.
- **3,000-line cap:** Keep every `.rs` and `.spec.rs` in `src/` under 3,000 lines.
- Keep backwards-compatible flat re-exports in `src/lib.rs`.

## Rust Coding Standards
- Edition 2024 / MSRV 1.89; `unsafe_code`, `clippy::indexing_slicing`, and `clippy::string_slice` are forbidden in production code.
- Use `anyhow::Result`; no `.unwrap()`/`.expect()`/`panic!()` in library code; log errors with `{err:#}` and capitalized sentences ending in a period.
- Use `parking_lot` for sync locks, `tokio::sync` across `.await`, `.try_next().await?` on `TryStream`s, and `BTreeMap`/`BTreeSet` when order matters.
- SQLite: plain multi-line strings (no `\`), `STRICT`, `AUTOINCREMENT`, `NOT NULL DEFAULT`, explicit `INSERT` columns, never `ANALYZE`.
- Comments: `//!` module header on every file; plain `// TODO:`/`// FIXME:`/`// NOTE:` (never `note:(user):` author tags); no commented-out dead code.

## Workflow & Verification
- Never commit directly to `main`. Branch (`feat/`, `fix/`, `refactor/`, `perf/`, `docs/`, `chore/`), make atomic GPG-signed (`-S`) Conventional Commits, push, and open a PR.
- Verify with `python3 tools/scripts/check-structure.py`, `python3 tools/scripts/rfc/generate-rfc-map.py` (when paths change), `cargo fmt --check`, workspace `clippy --all-targets --all-features -- -D warnings`, `RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features`, and targeted `cargo test --lib`.
