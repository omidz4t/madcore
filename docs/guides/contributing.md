# Contributing Guide

> **Audience:** Human contributors and AI coding agents submitting changes to `madcore`.
> **Companion guides:** [project-structure.md](project-structure.md), [naming-conventions.md](naming-conventions.md), and [coding-guide.md](coding-guide.md).

---

## 1. End-to-End Workflow

Every contribution — human or agent-authored — follows the same branch-and-PR flow:

```text
main -> create branch -> atomic signed commits -> verify locally -> push branch -> open PR -> review & CI -> merge
```

1. **Never commit directly to `main`** for feature, bug-fix, or refactor work. Always branch from an up-to-date `main`:
   ```sh
   git checkout main
   git pull --ff-only origin main
   git checkout -b <type>/<short-kebab-description>
   ```
2. **Group changes into well-scoped, atomic commits** (see §3 below).
3. **Sign every commit** (`git commit -S`, enabled by default when `commit.gpgsign=true`).
4. **Run the verification checklist** (see §4 below) before pushing.
5. **Push the branch and open a Pull Request** targeting `main`.
6. **Merge the PR** once checks pass, and delete the merged branch.

---

## 2. Branch Naming

Use `<type>/<short-kebab-description>`:

| Prefix | Use For | Example |
| :--- | :--- | :--- |
| `feat/` | New features or capabilities | `feat/iroh-transport-driver` |
| `fix/` | Bug fixes and determinism/safety fixes | `fix/pgp-signature-determinism` |
| `refactor/` | Structural or code refactors with no behavior change | `refactor/split-receive-pipeline` |
| `perf/` | Performance & battery optimizations | `perf/optimize-chatlist-loading` |
| `docs/` | Documentation and developer guides | `docs/add-contributing-guide` |
| `chore/` | Tooling, CI, dependency updates, hygiene sweeps | `chore/clean-error-log-formatting` |

---

## 3. Commit Discipline ("Not Too Much, Not Too Little")

Each commit must represent **one coherent, reviewable, self-contained batch of changes**:

- **Not too much:** Do not bundle unrelated concerns (e.g. a bug fix + a file rename + a doc rewrite + a formatting sweep) into a single giant commit. Reviewers and `git bisect` should be able to understand and revert each commit independently.
- **Not too little:** Do not create noisy micro-commits for every single file or typo (`fix typo`, `add header`, `oops`). Group related changes of the same logical batch together (e.g. all `//!` header additions + comment cleanups in one hygiene commit; all `HashMap` -> `BTreeMap` determinism fixes in one commit).
- **Every commit must compile cleanly** — never leave broken intermediate commits on a PR branch.

### Commit Message Format (Conventional Commits)

Every commit MUST follow [Conventional Commits 1.0.0](https://www.conventionalcommits.org/):

```text
<type>(<scope>): <imperative lowercase summary without trailing period>

- Optional concise bullets explaining *why* and key changes

BREAKING CHANGE: Optional footer when breaking public APIs or storage contracts
```

#### Rules
- **Header length:** Keep the first line ≤ 72 characters.
- **Imperative mood:** Write `add`, `fix`, `split`, `remove`, `enforce` — never `added`, `fixes`, `splitting`, or `removed`.
- **Casing & punctuation:** Start the summary with a lowercase letter (unless it begins with a proper noun or identifier) and omit any trailing period.
- **Scope:** Strongly recommended (lowercase kebab-case); omit only for truly repo-wide changes (e.g. `chore: bump version to 2.0.0`).
- **Breaking changes:** Append `!` after `<type>` or `<type>(<scope>)` (e.g. `feat(transport)!: replace legacy smtp trait`) and/or add a `BREAKING CHANGE:` footer.
- **Signing:** Always GPG-sign every commit (`git commit -S`).

#### Allowed Types

| Type | When to Use | Example |
| :--- | :--- | :--- |
| `feat` | A new user-facing or library feature/capability | `feat(transport): add transport trait abstraction` |
| `fix` | A bug fix, safety fix, or determinism fix | `fix(pgp): sort verified fingerprints deterministically` |
| `refactor` | Code or folder restructuring with no behavior change | `refactor(receive): split receive_imf into 6 modules` |
| `perf` | Performance, memory, or battery optimization | `perf(chatlist): avoid redundant contact queries` |
| `docs` | Documentation, READMEs, guides, rustdoc, or agent rules | `docs(guides): add naming conventions and coding guide` |
| `test` | Adding, fixing, or reorganizing tests only | `test(chat): split chat mod.spec.rs into sibling specs` |
| `build` | Build system, `Cargo.toml`, MSRV, or dependency updates | `build(deps): bump tokio to 1.44` |
| `ci` | CI workflows, scripts, or automated lint/check configs | `ci(structure): run check-structure.py on pull requests` |
| `style` | Pure formatting/whitespace changes (`cargo fmt`) with no logic change | `style(core): apply rustfmt across workspace` |
| `chore` | Maintenance, tooling scripts, hygiene sweeps, or non-production tasks | `chore(structure): enforce folder README.md law` |
| `revert` | Reverting a previous commit (`revert: <original header>`) | `revert: fix(imap): retry idle loop immediately` |

#### Valid Scopes

Choose the **most specific** scope that covers the commit's changes:

| Category | Scopes |
| :--- | :--- |
| **Top-level `src/` domains** | `common`, `storage`, `net`, `security`, `format`, `transport`, `messaging`, `account`, `features` |
| **`common` subsystems** | `log`, `tools`, `stock-str` |
| **`storage` subsystems** | `sql`, `blob`, `param` |
| **`net` subsystems** | `dns`, `http`, `proxy`, `tls` |
| **`security` subsystems** | `pgp`, `key`, `decrypt`, `securejoin`, `qr` |
| **`format` subsystems** | `imf`, `receive`, `text` |
| **`transport` subsystems** | `scheduler`, `email`, `imap`, `smtp`, `configure` |
| **`messaging` subsystems** | `chat`, `chatlist`, `contact`, `message`, `reaction`, `ephemeral`, `download` |
| **`account` subsystems** | `accounts`, `context`, `config`, `events`, `imex`, `sync`, `push` |
| **`features` subsystems** | `webxdc`, `calls`, `location`, `peer-channels` |
| **Workspace & repo-wide** | `core` (cross-domain `src/`), `src`, `ffi`, `jsonrpc`, `sdk`, `tests`, `bench`, `deps`, `structure`, `guides`, `agents`, `upstream`, `rfc`, `specs`, `ci`, `release` |

---

## 4. Pre-Push Verification Checklist

Before pushing a branch and opening a PR, verify:

```sh
# 1. Folder, .spec.rs, and 3,000-line laws
python3 tools/scripts/check-structure.py

# 1b. Upstream chatmail/core <-> madcore file-map coverage
python3 tools/upstream/upstream-map.py verify

# 1c. DCP protocol specifications, citations, and HeaderDef coverage
python3 tools/scripts/specs/spec-tool.py verify

# 2. Keep docs/rfc/rfcs.yml in sync if files were added, moved, or split
python3 tools/scripts/rfc/generate-rfc-map.py

# 3. Formatting
cargo fmt --check

# 4. Default features + full workspace Clippy (-D warnings)
cargo check --all-targets
cargo clippy --locked --workspace \
  --exclude deltachat-ts-jsonrpc-bindings \
  --exclude deltachat-qt-jsonrpc-bindings \
  --all-targets --all-features -- -D warnings

# 5. Rustdoc links & missing_docs
RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features

# 6. Targeted unit/integration tests
cargo test --lib -- <affected::module>
```

---

## 5. Opening & Merging Pull Requests

1. **Push your branch:**
   ```sh
   git push -u origin <branch-name>
   ```
2. **Create the PR** with a concise title, structured summary of each commit batch, and verification results:
   ```sh
   gh pr create --base main --title "<type>(<scope>): <summary>" --body "..."
   ```
3. **Merge cleanly** once verified:
   - Prefer a **merge commit** (`gh pr merge --merge --delete-branch`) when the PR contains well-scoped, logical commits worth preserving individually in history.
   - Use **squash merge** (`gh pr merge --squash --delete-branch`) only when a branch has noisy WIP commits that should collapse into one.
   - Always delete the remote and local feature branch after merging and fast-forward local `main`.
