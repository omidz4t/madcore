# CLAUDE.md

@AGENTS.md

## Claude Code Notes

- Before editing a domain or submodule under `src/`, read its local `README.md` and consult the relevant full guide in `docs/guides/` (`project-structure.md`, `naming-conventions.md`, `coding-guide.md`, `contributing.md`, `upstream-sync.md`).
- When syncing updates from upstream `chatmail/core`, follow `docs/guides/upstream-sync.md` (or `.agents/skills/sync-upstream-core/SKILL.md`) and use `python3 tools/upstream/upstream-map.py` (never blindly `git merge upstream/main`).
- Always run `python3 tools/scripts/check-structure.py`, `python3 tools/upstream/upstream-map.py verify`, `python3 tools/scripts/specs/spec-tool.py verify`, and workspace Clippy (`-D warnings`) before committing or opening a PR.
- Keep commits atomic, GPG-signed (`git commit -S`), and pushed on a feature/chore branch — never commit directly to `main`.
