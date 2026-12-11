# Upstream Mapping & Sync Tooling (`tools/upstream/`)

Bidirectional file mapping and CLI tooling between upstream Delta Chat Core (`chatmail/core`) and `madcore`.

For the complete AI agent and contributor sync playbook, read [`docs/guides/upstream-sync.md`](../../docs/guides/upstream-sync.md).

## Contents

| File | Role |
| :--- | :--- |
| `file-map.json` | Canonical machine-readable mapping between upstream `chatmail/core` and `madcore` (prefix rules, exact moves, extracted inline `.spec.rs` pairs, 1-to-N splits, wiki/removed files, high-divergence warnings, and sync baseline history) |
| `upstream-map.py` | Zero-dependency Python 3 CLI for path mapping, reverse mapping, symbol location across split modules, commit triage, hunk-by-hunk commit inspection, patch path rewriting, new-file placement suggestions, baseline updates, and 100% coverage verification |
| `test_upstream_map.py` | Automated `unittest` suite covering all CLI commands and live repository verification |

## Quick CLI Reference

```sh
# Check sync baseline, remote status, and coverage stats
python3 tools/upstream/upstream-map.py status

# Map upstream chatmail/core path(s) -> madcore path(s)
python3 tools/upstream/upstream-map.py map src/chat.rs src/sql/migrations.rs deltachat-jsonrpc/src/api.rs

# Reverse-map madcore path(s) -> original upstream path(s)
python3 tools/upstream/upstream-map.py reverse src/messaging/chat/group.rs src/account/accounts.spec.rs

# Locate a Rust symbol inside a split module (or the whole codebase)
python3 tools/upstream/upstream-map.py locate add_parts --file src/receive_imf.rs

# Triage upstream commits since last_synced_commit (oldest first, JSON supported)
python3 tools/upstream/upstream-map.py commits --no-merges --json

# Inspect a single upstream commit hunk-by-hunk (routes split targets & inline mod tests)
python3 tools/upstream/upstream-map.py inspect-commit <upstream-sha>

# Rewrite clean 1-to-1 / prefix unified diffs from upstream -> madcore paths
python3 tools/upstream/upstream-map.py rewrite-patch <upstream-sha>

# Suggest madcore placement for a brand-new upstream file
python3 tools/upstream/upstream-map.py suggest src/imap/new_helper.rs

# Register a newly ported upstream file in file-map.json (keeps keys sorted)
python3 tools/upstream/upstream-map.py add src/imap/new_helper.rs src/transport/email/imap/new_helper.rs --spec src/transport/email/imap/new_helper.spec.rs --inline-tests

# Verify 100% upstream baseline and madcore reverse coverage
python3 tools/upstream/upstream-map.py verify

# Advance last_synced_commit after completing a sync batch
python3 tools/upstream/upstream-map.py update-baseline <upstream-sha> --note "Synced up to ..."

# Run unit & integration tests for this tooling
python3 -m unittest discover -s tools/upstream -v
```
