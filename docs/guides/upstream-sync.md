# Upstream Sync Guide (`chatmail/core` -> `madcore`)

> **Audience:** AI coding agents (Claude, Codex/ChatGPT, Gemini/Antigravity, Copilot, Cursor) and human maintainers updating `madcore` with commits from upstream Delta Chat Core (`chatmail/core`).
> **Tooling:** [`tools/upstream/file-map.json`](../../tools/upstream/file-map.json) and [`tools/upstream/upstream-map.py`](../../tools/upstream/upstream-map.py).
> **Companion guides:** [project-structure.md](project-structure.md), [naming-conventions.md](naming-conventions.md), [coding-guide.md](coding-guide.md), and [contributing.md](contributing.md).

---

## 1. Why You Must Never Blindly `git merge` Upstream

`madcore` forked from [`chatmail/core`](https://github.com/chatmail/core) at baseline commit `b1db343944b36692fb0cb3b54a4d9d4731f5bab6` (`2026-12-09`) and intentionally diverged in both **layout** and **engineering optimizations**:

1. **Workspace & `src/` reorganization:** Upstream's flat `src/` and root crates were reorganized into 9 domain folders (`common`, `storage`, `net`, `security`, `format`, `transport`, `messaging`, `account`, `features`), `crates/`, `sdk/`, `tools/`, `assets/test-data/`, and `tests/core/`.
2. **Extracted unit tests (`.spec.rs` law):** 44 upstream source files had inline `#[cfg(test)] mod tests { ... }` extracted into sibling `<stem>.spec.rs` files, and all `*_tests.rs` files were renamed to `<stem>.spec.rs`.
3. **Split mega-files:** `src/chat.rs` (+ `chat_tests.rs`) was split into 8 submodule pairs under `src/messaging/chat/`; `src/receive_imf.rs` (+ `receive_imf_tests.rs`) was split into 6 pipeline-stage pairs under `src/format/imf/receive/`; `deltachat-jsonrpc-bindings/` was split into standalone `sdk/typescript/` and `sdk/qt/` crates.
4. **Madcore-only optimizations & custom migrations:** `madcore` carries battery/radio optimizations, chatlist/summary optimizations (including **custom SQLite migrations v171 and v172**), `BTreeMap`/`BTreeSet` determinism fixes, and strict lint/comment hygiene.

A blind `git merge upstream/main` or `git cherry-pick` will recreate legacy root directories, reintroduce inline `mod tests` blocks, silently overwrite Madcore performance optimizations, and collide on SQLite migration version `171`. **Always sync using the structured mapping CLI workflow below.**

---

## 2. The Mapping CLI (`tools/upstream/upstream-map.py`)

`tools/upstream/file-map.json` is the single machine-readable source of truth mapping **100% of upstream files** bidirectionally to `madcore` and tracking `last_synced_commit` plus `sync_history`. Every command below is zero-dependency Python 3 and supports `--json` for reliable agent parsing:

| Command | Purpose |
| :--- | :--- |
| `python3 tools/upstream/upstream-map.py status [--json]` | Show configured `upstream` remote, `last_synced_commit`, commits behind `upstream/main`, and map counts |
| `python3 tools/upstream/upstream-map.py commits [--from REF] [--to REF] [--no-merges] [--json]` | List upstream commits since `last_synced_commit` (oldest first) with mapped paths and risk flags |
| `python3 tools/upstream/upstream-map.py inspect-commit <sha> [--json]` | Deep-inspect a single upstream commit hunk-by-hunk; auto-locates symbols in split files and routes inline `mod tests` hunks to `.spec.rs` |
| `python3 tools/upstream/upstream-map.py map <upstream-path>... [--json]` | Map upstream path(s) or directories -> `madcore` path(s), `.spec.rs` siblings, split tables, and divergence warnings |
| `python3 tools/upstream/upstream-map.py reverse <madcore-path>... [--json]` | Reverse-map `madcore` path(s) -> original upstream path(s) (or `madcore_only`) |
| `python3 tools/upstream/upstream-map.py locate <symbol> [--file <path>] [--json]` | Find exact `file:line` of a Rust function/struct/enum/const/test across split modules or the full codebase |
| `python3 tools/upstream/upstream-map.py rewrite-patch <sha-or-range> [-o file]` | Rewrite unified diff paths from upstream -> `madcore` for clean 1-to-1/prefix files, flagging files that need manual routing |
| `python3 tools/upstream/upstream-map.py suggest <new-upstream-path>... [--json]` | Recommend the right `madcore` domain/path + checklist for a brand-new upstream file |
| `python3 tools/upstream/upstream-map.py add <upstream> <madcore> [--spec S] [--inline-tests]` | Register a new exact mapping cleanly (sorted) in `file-map.json` |
| `python3 tools/upstream/upstream-map.py update-baseline <sha> [--date YYYY-MM-DD] [--note "..."]` | Advance `last_synced_commit` and append a `sync_history` entry after completing a sync |
| `python3 tools/upstream/upstream-map.py verify [--json]` | Verify 100% upstream baseline coverage, 100% `madcore` reverse coverage, and zero stale target paths |
| `python3 tools/upstream/upstream-map.py list [--kind ...] [--markdown] [--json]` | Dump prefix, exact, split, wiki, removed, or warning tables |

---

## 3. End-to-End AI Agent Sync Playbook

Execute these 6 phases in order whenever asked to update `madcore` with upstream `chatmail/core`.

### Phase 1 — Fetch Upstream & Create a Sync Branch

1. Ensure `main` is clean and up to date, then create a dedicated sync branch (never commit directly to `main`):
   ```sh
   git checkout main
   git pull --ff-only origin main
   git checkout -b chore/sync-upstream-$(date +%Y-%m-%d)
   ```
2. Ensure the `upstream` remote points to `chatmail/core` and fetch `main`:
   ```sh
   git remote get-url upstream || git remote add upstream https://github.com/chatmail/core.git
   git fetch upstream main
   ```
3. Check the current sync state:
   ```sh
   python3 tools/upstream/upstream-map.py status
   ```

### Phase 2 — Triage Upstream Commits (Oldest First)

List all pending commits between `last_synced_commit` and `upstream/main`:

```sh
python3 tools/upstream/upstream-map.py commits --no-merges --json
```

Every commit is tagged with one or more risk flags:

| Flag | Meaning & Agent Action |
| :--- | :--- |
| `CLEAN_1TO1` | All touched files map 1-to-1 (exact/prefix/unchanged) with no high-divergence warnings. Candidate for `rewrite-patch` + `git apply --3way`. |
| `INLINE_TESTS` | Touches a file whose upstream inline `mod tests` live in `<stem>.spec.rs`. Run `inspect-commit` to separate code hunks from test hunks. |
| `SPLIT` | Touches `src/chat.rs`, `src/chat/chat_tests.rs`, `src/receive_imf.rs`, `src/receive_imf/receive_imf_tests.rs`, or `deltachat-jsonrpc-bindings/{Cargo.toml,build.rs,src/lib.rs}`. Run `inspect-commit` + `locate`. |
| `HIGH_DIVERGENCE` | Touches a file carrying major Madcore optimizations or custom SQLite migrations. Read `git log b1db343944..HEAD -- <madcore-path>` before applying any change! |
| `NEW_UPSTREAM` | Upstream added a file not yet in `file-map.json`. Run `suggest`, place per `project-structure.md`, and register via `upstream-map.py add`. |
| `WIKI_OR_REMOVED` | Touches a file moved to `docs/wiki/` or removed in Madcore. Usually **skip** (or update `docs/guides/` if normative). |
| `DELETED_ABSENT` | Upstream deleted a file that is already absent in `madcore`. Safe to ignore that hunk. |

**Batching rule:** Group related upstream commits (e.g. a feature + its follow-up fix, or dependency updates) into logical, compiling batches matching `docs/guides/contributing.md` ("not too much, not too little"). Decide explicitly which upstream commits to **port**, **adapt**, or **skip** (e.g., upstream-only CI workflows, `CHANGELOG.md` entries, or obsolete root docs), and record skipped commits in the final PR description.

### Phase 3 — Translate & Apply Each Commit Safely

Always process commits **chronologically (oldest first)** so later commits see the expected context.

#### A. Clean 1-to-1 / Prefix / Unchanged Commits
```sh
# 1. Inspect the commit and generate a path-rewritten patch
python3 tools/upstream/upstream-map.py inspect-commit <sha>
python3 tools/upstream/upstream-map.py rewrite-patch <sha> -o /tmp/upstream.patch

# 2. Dry-run and apply with 3-way merge fallback
git apply --check /tmp/upstream.patch || git apply --3way /tmp/upstream.patch
```
If `git apply` fails or reports conflicts, apply the upstream hunk semantically by reading `git show <sha>` alongside the target `madcore` file. Delete any temporary patch file once applied.

#### B. Files with Extracted Inline Tests (`INLINE_TESTS`)
1. Run `python3 tools/upstream/upstream-map.py inspect-commit <sha>`.
2. Notice the per-hunk routing output:
   - `-> route to: src/.../<stem>.rs [code]` — apply to the production source file.
   - `-> route to: src/.../<stem>.spec.rs [spec (inline mod tests)]` — apply to the sibling `.spec.rs` file (keep imports inside `.spec.rs` pointing to `super::*` / `crate::test_utils::*`).
3. **Never** paste `#[cfg(test)] mod tests { ... }` back into `<stem>.rs` (`check-structure.py` forbids inline test modules).

#### C. Split Modules (`SPLIT`)
1. Run `python3 tools/upstream/upstream-map.py inspect-commit <sha>` — it automatically extracts function/item symbols from each hunk header and body and reports exact `file:line` hits in the split targets.
2. If a hunk edits imports or module-level code without a symbol hit, locate the relevant identifier manually:
   ```sh
   python3 tools/upstream/upstream-map.py locate <symbol_name> --file src/chat.rs
   python3 tools/upstream/upstream-map.py locate <symbol_name> --file src/receive_imf.rs
   ```
3. Use the **Split-File Routing Tables** in §4 below to place brand-new functions/tests into the most cohesive submodule.
4. Keep every split file under the 3,000-line cap and keep `mod.rs` re-exports compatible.

#### D. High-Divergence Files (`HIGH_DIVERGENCE`)
Before modifying any file flagged with `HIGH_DIVERGENCE`, inspect what Madcore changed since the fork baseline:
```sh
git log --oneline b1db343944b36692fb0cb3b54a4d9d4731f5bab6..HEAD -- <madcore-path>
```
Apply the upstream bug fix or feature **on top of** Madcore's implementation — **never** revert Madcore's battery optimizations, `chat_last_msg` fast paths, `PublicKeyCache` / `SelfSecretKeyringCache`, `tokio::sync::Notify` wakeups, `BTreeMap`/`BTreeSet` determinism fixes, or `.unwrap()` removals.

#### E. SQLite Migrations (`src/storage/sql/migrations.rs`) — CRITICAL PROTOCOL
At baseline `b1db343944`, upstream `chatmail/core` was at **migration v170**, while Madcore added two custom migrations:
- **v171:** Covering index `msgs_chat_hidden_ts`, partial index `msgs_ephemeral_timer`, `tokens_namespc_id`, and removal of 8 redundant indexes.
- **v172:** Trigger-maintained `chat_last_msg` materialized table for fast chatlist loading.

When upstream introduces a new migration (starting at upstream `v171`, `v172`, ...):
1. **NEVER overwrite Madcore's v171 or v172**, and **NEVER duplicate a migration version number** (`inc_and_check` enforces strictly sequential integers!).
2. **Append** the upstream migration as the **next available Madcore version** (`v173`, `v174`, ...) using idempotent SQL (`CREATE TABLE IF NOT EXISTS`, `CREATE INDEX IF NOT EXISTS`, `ADD COLUMN` guards where appropriate) and make sure `src/storage/sql/tables.sql` stays in sync for fresh databases.
3. Verify whether the upstream migration alters `msgs` or `chats` columns/states used by the `chat_last_msg` triggers (v172) or `msgs_chat_hidden_ts` index (v171); update triggers/indexes if needed.
4. Update `src/storage/sql/migrations.spec.rs` (including any hardcoded expected `dbversion` assertions) and run `cargo test --lib -- storage::sql`.
5. Document the upstream-version-to-Madcore-version mapping in a brief `// NOTE:` comment right above the appended migration (e.g. `// NOTE: Ported from upstream chatmail/core migration v171.`).

#### F. Brand-New Upstream Files (`NEW_UPSTREAM`)
1. Run `python3 tools/upstream/upstream-map.py suggest <new-upstream-path>` to get the recommended domain/path and checklist.
2. Confirm domain boundaries against [`docs/guides/project-structure.md`](project-structure.md) (`src/net/` must never import `format`/`transport`/`messaging`; `src/format/` must contain zero network I/O).
3. If the new file has inline `mod tests { ... }`, extract them immediately to `<stem>.spec.rs` and wire `#[cfg(test)] #[path = "<stem>.spec.rs"] mod tests;`.
4. Add a `//!` module doc header, declare the module in its parent `mod.rs`, add flat re-exports to `src/lib.rs` if upstream exposed it at crate root, and update the folder's `README.md` `## Contents` table.
5. Register the mapping immediately:
   ```sh
   python3 tools/upstream/upstream-map.py add <upstream-path> <madcore-path> \
     [--spec <spec-path>] [--inline-tests]
   ```

#### G. Paths, Assets, `Cargo.toml`, and `docs/wiki`
- **`test-data/` -> `assets/test-data/`:** Any upstream `include_bytes!("../test-data/...")` or `include_str!` path must point to `assets/test-data/...` AND adjust `../` depth for `madcore`'s deeper `src/<domain>/<submod>/` nesting!
- **`Cargo.toml` / `Cargo.lock`:** Keep workspace members under `crates/` and `sdk/`, `[[bench]]` paths under `tools/profiling/`, and Madcore's `[profile.release.package.*]` `opt-level = 3` block intact.
- **`deny.toml`:** Lives at `.cargo/deny.toml` (not repo root).
- **`docs/wiki/` files (`CHANGELOG.md`, `spec.md`, `standards.md`, `webxdc.md`):** These live in the separate `docs/wiki` git submodule; skip routine upstream `CHANGELOG.md` bumps unless updating the wiki submodule intentionally.

### Phase 4 — Enforce Madcore Standards on All Ported Code

Before committing any ported code, audit the diff against [`docs/guides/coding-guide.md`](coding-guide.md) and [`docs/guides/naming-conventions.md`](naming-conventions.md):

- [ ] No new top-level `src/*.rs`, no paired `<name>.rs` + `<name>/`, no inline `mod tests { ... }`, no `*_test*.rs`, no file > 3,000 lines.
- [ ] Every touched folder's `src/**/README.md` matches files on disk.
- [ ] Zero `.unwrap()`, `.expect()`, or `panic!()` in non-test library code (use `?` / `anyhow::Result`).
- [ ] Error logs use `{err:#}` and capitalized sentences ending with a period.
- [ ] `BTreeMap` / `BTreeSet` used wherever iteration order affects output, DB writes, events, or tests.
- [ ] Explicit column lists on new SQL `INSERT` statements; plain multi-line SQL strings (no `\` continuations); no `ANALYZE`.
- [ ] Module starts with `//!`; comments use plain `// TODO:`, `// FIXME:`, `// NOTE:` (never author tags like `// note:(user):`).
- [ ] Check `super::` imports carefully when moving code into or out of `mod.rs` submodules.

### Phase 5 — Advance Baseline & Run Full Verification

Once all commits in the sync batch are ported cleanly:

1. Advance the synced baseline commit in `tools/upstream/file-map.json`:
   ```sh
   python3 tools/upstream/upstream-map.py update-baseline <synced-upstream-sha> \
     --note "Synced chatmail/core commits <old-short>..<new-short> (<brief summary>)."
   ```
2. Run the **complete** verification suite:
   ```sh
   python3 tools/upstream/upstream-map.py verify
   python3 -m unittest discover -s tools/upstream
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
   *(If a time-sensitive test flakes under parallel `SystemTime::shift`, re-run it individually or with `-- --test-threads=1` to confirm.)*

### Phase 6 — Atomic Signed Commits & Pull Request

1. Commit each logical ported batch using GPG-signed (`-S`) Conventional Commits per [`docs/guides/contributing.md`](contributing.md), referencing the upstream commit SHA(s) in the commit body:
   ```text
   fix(imf): preserve forwarded flag on pre-message attachments

   - Port upstream fix for forwarded flag ordering in mimeparser.
   - Add regression test in tests/core/pre_messages/forward_and_save.spec.rs.

   Upstream: chatmail/core@043d282ea4
   ```
2. Commit the baseline update cleanly (e.g. `chore(upstream): advance sync baseline to <short-sha>`).
3. Push the branch and open a Pull Request targeting `main`:
   ```sh
   git push -u origin <branch-name>
   gh pr create --base main --title "chore(upstream): sync chatmail/core up to <short-sha>" --body "..."
   ```
   Include in the PR body:
   - Synced upstream commit range (`<old-sha>..<new-sha>`).
   - Table of **ported** commits (upstream SHA -> Madcore commit).
   - Table of **skipped** commits and why (e.g. upstream-only CI/changelog).
   - Special callouts (migrations renumbered, high-divergence merges, new `file-map.json` entries).
   - Full verification command results.

---

## 4. Quick Reference Maps

### Top-Level Directory Mapping

| Upstream (`chatmail/core`) | Madcore | Notes |
| :--- | :--- | :--- |
| `src/*.rs` (flat) | `src/<domain>/...` | 9 layered domains (`common`, `storage`, `net`, `security`, `format`, `transport`, `messaging`, `account`, `features`) |
| `src/tests/` + `src/test_utils.rs` + `src/e2ee.rs` | `tests/core/` | White-box test harness and cross-module `*.spec.rs` specs |
| `src/internals_for_benches.rs` | `tools/profiling/internals.rs` | Benchmark internals moved out of `src/` |
| `benches/` | `tools/profiling/` | Criterion benchmarks |
| `test-data/` | `assets/test-data/` | Test fixtures (`.eml`, images, keys, golden files) |
| `deltachat-jsonrpc/` | `crates/deltachat-jsonrpc/` | JSON-RPC library crate |
| `deltachat-rpc-server/` | `crates/deltachat-rpc-server/` | JSON-RPC server binary crate |
| `deltachat-repl/` | `crates/deltachat-repl/` | REPL CLI crate |
| `deltachat-contact-tools/` | `crates/deltachat-contact-tools/` | Contact/vCard helper crate |
| `deltachat-ratelimit/` | `crates/deltachat-ratelimit/` | Rate-limiter crate |
| `deltachat-time/` | `crates/deltachat-time/` | Mockable clock crate |
| `deltachat_derive/` | `crates/deltachat-derive/` | Proc-macro derive crate |
| `format-flowed/` | `crates/format-flowed/` | Format-flowed text crate |
| `deltachat-ffi/` + `CMakeLists.txt` | `sdk/c-ffi/` | C FFI bindings + CMake build |
| `deltachat-jsonrpc-bindings/typescript/` + `.npmrc` | `sdk/typescript/` | Standalone TypeScript bindings crate |
| `deltachat-jsonrpc-bindings/qt/` | `sdk/qt/` | Standalone Qt bindings crate |
| `deltachat-rpc-client/` | `sdk/python-rpc/` | Python JSON-RPC SDK |
| `python/` | `sdk/python-cffi/` | Legacy Python CFFI SDK |
| `scripts/` | `tools/scripts/` | CI & developer scripts |
| `fuzz/` | `tools/fuzz/` | Fuzz targets |
| `nix/` | `tools/nix/` | Nix packaging |
| `cliff.toml` | `tools/cliff.toml` | Changelog generator config |
| `deny.toml` | `.cargo/deny.toml` | `cargo-deny` policy |
| `draft/` | `docs/archive/draft/` | Historical design drafts |
| `CHANGELOG.md`, `spec.md`, `standards.md`, `webxdc.md`, ... | `docs/wiki/` | Git submodule (with `docs/guides/` authoritative for dev standards) |

### Split-File Routing Reference

#### `src/chat.rs` (+ `src/chat/chat_tests.rs`) -> `src/messaging/chat/`
| Madcore File (+ sibling `.spec.rs`) | Owns |
| :--- | :--- |
| `src/messaging/chat/mod.rs` | `Chat`, `ChatId`, `ChatVisibility`, `ChatInfo`, `ChatItem`, `MuteDuration`, loading, lifecycle, muting, icons, re-exports |
| `src/messaging/chat/draft.rs` | Draft creation, retrieval, updates, and deletion on `ChatId` |
| `src/messaging/chat/send.rs` | Outgoing message preparation, blob handling, MIME rendering, send queuing, text edits |
| `src/messaging/chat/forward.rs` | `forward_msgs*`, `save_msgs`, `resend_msgs*` |
| `src/messaging/chat/query.rs` | `get_chat_msgs*`, `get_chat_media`, noticed/fresh state, message counts |
| `src/messaging/chat/group.rs` | Group & broadcast creation, secrets, membership, name/description/avatar updates |
| `src/messaging/chat/info_msg.rs` | Device messages (`add_device_msg*`) and in-chat info/E2EE notices (`add_info_msg*`) |
| `src/messaging/chat/sync.rs` | Multi-device chat sync (`SyncId`, `SyncAction`, `sync_alter_chat`) |

#### `src/receive_imf.rs` (+ `src/receive_imf/receive_imf_tests.rs`) -> `src/format/imf/receive/`
| Madcore File (+ sibling `.spec.rs`) | Owns |
| :--- | :--- |
| `src/format/imf/receive/mod.rs` | `receive_imf`, `receive_imf_from_inbox`, `receive_imf_inner`, `ReceivedMsg` |
| `src/format/imf/receive/contacts.rs` | `from_field_to_contact_id`, recipient resolution, OpenPGP key-contact resolution |
| `src/format/imf/receive/assign.rs` | `ChatAssignment`, chat routing, reply-parent lookup, ad-hoc group routing |
| `src/format/imf/receive/group.rs` | Group creation, `GroupChangesInfo`, incoming member/name/avatar/description updates |
| `src/format/imf/receive/mailinglist.rs` | Mailing list and broadcast channel lookup and state updates |
| `src/format/imf/receive/parts.rs` | `add_parts`, edit/delete handling, post-messages, sort timestamps, locations |

#### `deltachat-jsonrpc-bindings/` -> `sdk/typescript/` & `sdk/qt/`
| Upstream File | Madcore Split Targets |
| :--- | :--- |
| `deltachat-jsonrpc-bindings/Cargo.toml` | `sdk/typescript/Cargo.toml`, `sdk/qt/Cargo.toml` |
| `deltachat-jsonrpc-bindings/build.rs` | `sdk/typescript/build.rs`, `sdk/qt/build.rs` |
| `deltachat-jsonrpc-bindings/src/lib.rs` | `sdk/typescript/bindings_stub.rs`, `sdk/qt/bindings_stub.rs` |

---

## 5. Keeping `file-map.json` Up to Date During Normal Work

Every contributor and AI agent — even when **not** doing an upstream sync — MUST keep `tools/upstream/file-map.json` accurate:

- **Moved or renamed a mapped file?** Update its `madcore` (and `spec`) path in `tools/upstream/file-map.json`.
- **Split a file into a folder?** Move its entry from `exact_files` to `split_files` with clear per-target `role` descriptions.
- **Added a Madcore-only file in `src/` or `tests/core/`?** Add it to `madcore_only_files` (or `madcore_only_prefixes`).
- **Always verify before pushing:** Run `python3 tools/upstream/upstream-map.py verify`.
