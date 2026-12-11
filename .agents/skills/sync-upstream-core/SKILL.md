---
name: sync-upstream-core
description: >-
  Sync and update madcore files from upstream Delta Chat Core (chatmail/core)
  using tools/upstream/upstream-map.py and tools/upstream/file-map.json, and
  keep the upstream file map, folder READMEs, and RFC map synchronized. Use
  this skill whenever the user asks to update madcore with upstream
  chatmail/core commits, port upstream patches, or update file-map.json and
  sync metadata after moving, splitting, adding, or deleting files.
---

# Sync & Update Madcore Files with Upstream `chatmail/core`

Executable runbook for updating `madcore` from upstream [`chatmail/core`](https://github.com/chatmail/core) and maintaining [`tools/upstream/file-map.json`](../../../tools/upstream/file-map.json).

For detailed directory maps, split-file routing tables, and background context, read [`docs/guides/upstream-sync.md`](../../../docs/guides/upstream-sync.md).

## Hard Guardrails

- **Never blindly `git merge upstream/main` or `git rebase upstream/main`.** Always translate paths and hunks via `tools/upstream/upstream-map.py`.
- **Never commit directly to `main`.** Branch off `main` and sign every commit (`git commit -S`) using Conventional Commits.
- **Never regress Madcore optimizations or custom SQLite migrations (v171–v172).**

---

## Workflow A: Sync & Update Files from Latest Upstream `chatmail/core`

### 1. Prepare Branch & Fetch Upstream

```sh
git checkout main && git pull --ff-only origin main
git checkout -b chore/sync-upstream-$(date +%Y-%m-%d)
git remote get-url upstream || git remote add upstream https://github.com/chatmail/core.git
git fetch upstream main
python3 tools/upstream/upstream-map.py status
```

### 2. Triage Pending Commits (Oldest First)

```sh
python3 tools/upstream/upstream-map.py commits --no-merges --json
```

Group pending commits chronologically into logical, compiling batches. Decide for each commit whether to **port**, **adapt**, or **skip** (for example, upstream-only `CHANGELOG.md` entries or irrelevant CI workflows) and note every skipped commit for the PR description.

### 3. Port Each Commit by Risk Flag

Run `python3 tools/upstream/upstream-map.py inspect-commit <sha>` before editing non-trivial commits, then route by flag:

1. **`CLEAN_1TO1`:**
   ```sh
   python3 tools/upstream/upstream-map.py rewrite-patch <sha> -o /tmp/upstream.patch
   git apply --check /tmp/upstream.patch || git apply --3way /tmp/upstream.patch
   rm -f /tmp/upstream.patch
   ```
   If 3-way apply fails, apply the hunk semantically from `git show <sha>`.
2. **`INLINE_TESTS`:** Use `inspect-commit <sha>` per-hunk routing — apply `[code]` hunks to `<stem>.rs` and `[spec (inline mod tests)]` hunks to `<stem>.spec.rs`. Never reintroduce inline `mod tests { ... }` in `src/`.
3. **`SPLIT`:** Use `inspect-commit <sha>` symbol hits or run:
   ```sh
   python3 tools/upstream/upstream-map.py locate <symbol> --file <upstream-path>
   ```
   Route `src/chat.rs` hunks to `src/messaging/chat/*.{rs,spec.rs}`, `src/receive_imf.rs` hunks to `src/format/imf/receive/*.{rs,spec.rs}`, and `deltachat-jsonrpc-bindings/` manifest/build changes to `sdk/typescript/` and `sdk/qt/`.
4. **`HIGH_DIVERGENCE`:** Inspect Madcore's changes first:
   ```sh
   git log --oneline b1db343944b36692fb0cb3b54a4d9d4731f5bab6..HEAD -- <madcore-path>
   ```
   Layer the upstream fix/feature onto Madcore's code without reverting battery/chatlist optimizations, `BTreeMap`/`BTreeSet` determinism, or `.unwrap()` removals.
5. **SQLite Migrations (`src/sql/migrations.rs` -> `src/storage/sql/migrations.rs`):**
   - Madcore owns custom **v171** (covering/partial indexes) and **v172** (`chat_last_msg` trigger table).
   - Never overwrite v171/v172 or reuse a version number. Append upstream migrations starting at **v173+** with idempotent SQL and a `// NOTE: Ported from upstream chatmail/core migration v<N>.` comment.
   - Sync `src/storage/sql/tables.sql`, verify `chat_last_msg` triggers still match `msgs`/`chats`, and update `src/storage/sql/migrations.spec.rs`.
6. **`NEW_UPSTREAM`:**
   ```sh
   python3 tools/upstream/upstream-map.py suggest <new-upstream-path>
   ```
   Place per `docs/guides/project-structure.md`, extract any inline `mod tests` to `<stem>.spec.rs`, wire `mod.rs` + `src/lib.rs`, update the folder's `README.md`, and register the mapping:
   ```sh
   python3 tools/upstream/upstream-map.py add <upstream-path> <madcore-path> [--spec <spec-path>] [--inline-tests]
   ```
7. **Relative Paths & Workspace Manifests:** Translate upstream `test-data/` references to `assets/test-data/` (adjusting `../` depth for deeper `src/<domain>/` nesting), keep `Cargo.toml` members under `crates/`/`sdk/` and benches under `tools/profiling/`, and map `deny.toml` to `.cargo/deny.toml`.

### 4. Enforce Madcore Standards on Ported Diff

Verify ported Rust code obeys [`docs/guides/coding-guide.md`](../../../docs/guides/coding-guide.md):
- Zero `.unwrap()`/`.expect()`/`panic!()` in non-test library code; `{err:#}` error logs ending with a period.
- `BTreeMap`/`BTreeSet` where iteration order matters; explicit column lists in SQL `INSERT`s.
- `//!` module header on new files; plain `// TODO:`/`// FIXME:`/`// NOTE:` comments (never author tags); every `src/` file under 3,000 lines.

### 5. Advance Baseline & Validate Everything

```sh
python3 tools/upstream/upstream-map.py update-baseline <synced-upstream-sha> \
  --note "Synced chatmail/core commits <old-short>..<new-short>."

python3 tools/upstream/upstream-map.py verify
python3 -m unittest discover -s tools/upstream -v
python3 tools/scripts/check-structure.py
python3 tools/scripts/rfc/generate-rfc-map.py
cargo fmt --check
cargo check --all-targets
cargo clippy --locked --workspace \
  --exclude deltachat-ts-jsonrpc-bindings \
  --exclude deltachat-qt-jsonrpc-bindings \
  --all-targets --all-features -- -D warnings
RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features
cargo test --lib -- <affected::modules>
```

### 6. Commit Signed Batches & Open PR

Commit each logical batch with `git commit -S` (Conventional Commits + `Upstream: chatmail/core@<sha>` in the commit body), commit the baseline update (`chore(upstream): advance sync baseline to <short-sha>`), push, and open a PR targeting `main` listing ported commits, skipped commits (with reasons), and verification results.

---

## Workflow B: Update `file-map.json` & Sync Metadata After Local Refactorings

Use this lightweight flow whenever files in `madcore` were added, moved, renamed, split, or deleted outside of an upstream sync:

1. Detect stale or unmapped paths:
   ```sh
   python3 tools/upstream/upstream-map.py verify --json
   ```
2. Update `tools/upstream/file-map.json`:
   - Newly mapped upstream file: `python3 tools/upstream/upstream-map.py add <upstream> <madcore> [--spec <spec>] [--inline-tests]`.
   - Moved/renamed file: update its `madcore` (and `spec`) path in `exact_files`.
   - Newly split file: move from `exact_files` to `split_files` with per-target `path` and `role`.
   - New Madcore-only file/folder: add to `madcore_only_files` or `madcore_only_prefixes`.
3. Keep companion metadata in sync:
   - Update `## Contents` tables in affected `src/**/README.md` files.
   - Regenerate RFC mappings: `python3 tools/scripts/rfc/generate-rfc-map.py`.
4. Confirm all checks pass:
   ```sh
   python3 tools/upstream/upstream-map.py verify
   python3 -m unittest discover -s tools/upstream -v
   python3 tools/scripts/check-structure.py
   ```
