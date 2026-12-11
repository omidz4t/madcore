# Madcore Development Guides

Authoritative architecture, naming, and coding standards for human contributors and AI agents working on `madcore`.

| Guide | Purpose | When to Read |
| :--- | :--- | :--- |
| [Project Structure & Architecture](project-structure.md) | Repository map, 9-domain `src/` tree, `net/` vs `format/` vs `transport/` separation, multi-transport blueprint, structural laws, and agent playbooks | Before creating, moving, splitting, or organizing files/modules, or designing a new transport/format |
| [Naming Conventions](naming-conventions.md) | Standard naming rules for files, modules, types, newtype IDs, verbs, `_ext`/`_inner`/`_conn` suffixes, constants, events, SQL tables, tests, and legacy-vs-target policy | Before naming any new file, struct, enum, function, constant, event, table, or test |
| [Rust Coding Guide](coding-guide.md) | Rust 2024 lints, safety rules, error handling, async/locking (`parking_lot` vs `tokio::sync`), SQLite & migrations, determinism, logging, comments & docs, testing, and pre-commit checks | Before writing or reviewing Rust code |
| [Contributing Guide](contributing.md) | Branching, atomic signed commits ("not too much, not too little"), Conventional Commits, pre-push verification, and PR/merge workflow | Before committing, pushing, or opening a Pull Request |
| [Upstream Sync Guide](upstream-sync.md) | Bidirectional `chatmail/core` <-> `madcore` file mapping (`tools/upstream/file-map.json`), CLI workflow (`upstream-map.py`), split-module & migration conflict handling, and AI agent sync playbook | Before syncing upstream `chatmail/core` commits or moving/splitting files |
| [Protocol Specifications (DCP)](../specs/README.md) | Formal XEP-style Delta Chat Protocol specs (`DCP-0001`..`DCP-0029`), wire registrar (`registry.yml`), and core citation map (`specs.yml`) | Before changing wire headers, MIME formats, crypto profiles, or transport protocols |

## AI Agent Entry Points

All AI coding agents load their native workspace instruction file, anchored to [`AGENTS.md`](../../AGENTS.md) and this folder:

| Agent / IDE | Instruction File |
| :--- | :--- |
| OpenAI Codex / ChatGPT / Universal | [`AGENTS.md`](../../AGENTS.md) |
| Claude Code | [`CLAUDE.md`](../../CLAUDE.md) |
| Gemini CLI / Antigravity | [`GEMINI.md`](../../GEMINI.md) |
| GitHub Copilot | [`.github/copilot-instructions.md`](../../.github/copilot-instructions.md) |
| Cursor | [`.cursor/rules/madcore.mdc`](../../.cursor/rules/madcore.mdc) |
| Workspace Skill (Upstream Sync) | [`.agents/skills/sync-upstream-core/SKILL.md`](../../.agents/skills/sync-upstream-core/SKILL.md) |

## Automated Enforcement

```sh
# Enforce top-level src/ purity, folder README.md law, 1-to-1 .spec.rs colocation, single-folder rule, and 3,000-line cap
python3 tools/scripts/check-structure.py

# Verify 100% upstream chatmail/core <-> madcore file mapping coverage
python3 tools/upstream/upstream-map.py verify

# Keep docs/specs/ index, registry, and HeaderDef coverage verified
python3 tools/scripts/specs/spec-tool.py verify

# Keep docs/rfc/rfcs.yml synced after adding, moving, or splitting files
python3 tools/scripts/rfc/generate-rfc-map.py

# Full workspace Clippy with -D warnings
tools/scripts/clippy.sh
```
