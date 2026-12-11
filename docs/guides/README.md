# Madcore Development Guides

Authoritative architecture, naming, and coding standards for human contributors and AI agents working on `madcore`.

| Guide | Purpose | When to Read |
| :--- | :--- | :--- |
| [Project Structure & Architecture](project-structure.md) | Repository map, 9-domain `src/` tree, `net/` vs `format/` vs `transport/` separation, multi-transport blueprint, structural laws, and agent playbooks | Before creating, moving, splitting, or organizing files/modules, or designing a new transport/format |
| [Naming Conventions](naming-conventions.md) | Standard naming rules for files, modules, types, newtype IDs, verbs, `_ext`/`_inner`/`_conn` suffixes, constants, events, SQL tables, tests, and legacy-vs-target policy | Before naming any new file, struct, enum, function, constant, event, table, or test |
| [Rust Coding Guide](coding-guide.md) | Rust 2024 lints, safety rules, error handling, async/locking (`parking_lot` vs `tokio::sync`), SQLite & migrations, determinism, logging, comments & docs, testing, and pre-commit checks | Before writing or reviewing Rust code |
| [Contributing Guide](contributing.md) | Branching, atomic signed commits ("not too much, not too little"), Conventional Commits, pre-push verification, and PR/merge workflow | Before committing, pushing, or opening a Pull Request |

## Automated Enforcement

```sh
# Enforce top-level src/ purity, 1-to-1 .spec.rs colocation, single-folder rule, and 3,000-line cap
python3 tools/scripts/check-structure.py

# Keep docs/rfc/rfcs.yml synced after adding, moving, or splitting files
python3 tools/scripts/rfc/generate-rfc-map.py

# Full workspace Clippy with -D warnings
tools/scripts/clippy.sh
```
