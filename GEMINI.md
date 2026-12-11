# GEMINI.md

> **Gemini CLI & Antigravity workspace instructions for `madcore`.**
> Full canonical rules are in [`AGENTS.md`](AGENTS.md) and [`docs/guides/`](docs/guides/README.md).

## Key Reminders for Gemini / Antigravity

- **Single source of truth:** Follow [`AGENTS.md`](AGENTS.md) together with:
  - [`docs/guides/project-structure.md`](docs/guides/project-structure.md)
  - [`docs/guides/naming-conventions.md`](docs/guides/naming-conventions.md)
  - [`docs/guides/coding-guide.md`](docs/guides/coding-guide.md)
  - [`docs/guides/contributing.md`](docs/guides/contributing.md)
  - [`docs/guides/upstream-sync.md`](docs/guides/upstream-sync.md)
  - [`docs/specs/README.md`](docs/specs/README.md) (formal XEP-style DCP protocol specifications)
- **Read local `README.md` first:** Every directory under `src/` has a `README.md` explaining its philosophy and contents — read it before modifying files in that folder and update it when adding, moving, or splitting modules.
- **Upstream sync:** Never blindly `git merge upstream/main`. Follow [`docs/guides/upstream-sync.md`](docs/guides/upstream-sync.md) using `python3 tools/upstream/upstream-map.py` and keep `tools/upstream/file-map.json` updated when paths change.
- **Verify every change:** Run `python3 tools/scripts/check-structure.py`, `python3 tools/upstream/upstream-map.py verify`, `python3 tools/scripts/specs/spec-tool.py verify`, `python3 tools/scripts/rfc/generate-rfc-map.py` (when paths change), workspace Clippy (`-D warnings`), `RUSTDOCFLAGS="-D warnings" cargo doc --no-deps --all-features`, and targeted `cargo test --lib` before committing.
- **PR workflow:** Always branch off `main`, create well-scoped GPG-signed (`-S`) Conventional Commits, push the branch, and open a PR (`gh pr create -R omidz4t/madcore --base main`).
