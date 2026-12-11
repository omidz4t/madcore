#!/usr/bin/env python3
"""Bidirectional file mapping & upstream sync CLI between chatmail/core and madcore.

Reads tools/upstream/file-map.json and provides commands for humans and AI coding
agents to map paths, reverse-map paths, locate symbols across split modules, triage
upstream commits, inspect commit hunks, rewrite patches, suggest locations for new
upstream files, update the synced baseline, and verify 100% mapping coverage.

Zero external dependencies (Python 3 standard library only).
See docs/guides/upstream-sync.md for the full AI agent sync playbook.
"""

from __future__ import annotations

import argparse
import datetime as dt
import fnmatch
import json
import os
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
DEFAULT_MAP_PATH = SCRIPT_DIR / "file-map.json"

HEX_SHA_RE = re.compile(r"^[0-9a-f]{40}$")
INLINE_MOD_TESTS_RE = re.compile(r"^\s*mod\s+(tests|test|test_\w+)\s*\{")
HUNK_HEADER_RE = re.compile(
    r"^@@\s+-(\d+)(?:,(\d+))?\s+\+(\d+)(?:,(\d+))?\s+@@(?:\s*(.*))?$"
)
DIFF_GIT_RE = re.compile(r"^diff --git a/(.+) b/(.+)$")
RUST_FN_OR_ITEM_RE = re.compile(
    r"\b(?:pub(?:\([^)]*\))?\s+)?(?:async\s+)?(?:unsafe\s+)?(?:const\s+)?"
    r"(?:fn|struct|enum|trait|type|const|static|macro_rules!|mod)\s+([A-Za-z_][A-Za-z0-9_]*)"
)
RUST_IMPL_RE = re.compile(r"\bimpl(?:<[^>]*>)?\s+(?:[A-Za-z0-9_:<>]+\s+for\s+)?([A-Za-z_][A-Za-z0-9_]*)")

DOMAIN_HINTS: list[tuple[tuple[str, ...], str, str]] = [
    (
        ("imap", "smtp", "mail", "relay", "autorelay", "provider", "quota", "login_param", "configure", "oauth"),
        "src/transport/email/",
        "Email transport backend (IMAP/SMTP/configure/provider/quota/relay)",
    ),
    (
        ("scheduler", "connectivity", "transport", "iroh"),
        "src/transport/",
        "Transport scheduling, drivers, or multi-transport abstraction",
    ),
    (
        ("mime", "imf", "header", "receive", "eml", "rfc"),
        "src/format/imf/",
        "Internet Message Format / MIME wire codec (zero network I/O)",
    ),
    (
        ("html", "dehtml", "plaintext", "simplify", "markdown", "text", "vcard"),
        "src/format/text/",
        "Text/HTML body codecs (zero network I/O)",
    ),
    (
        ("pgp", "key", "decrypt", "encrypt", "aheader", "securejoin", "qr", "token", "e2ee", "autocrypt", "cert"),
        "src/security/",
        "Transport-independent E2EE, keys, QR, and trust",
    ),
    (
        ("dns", "http", "proxy", "tls", "socket", "net", "session", "spki"),
        "src/net/",
        "Protocol-agnostic networking primitives (never imports transport/format/messaging)",
    ),
    (
        ("sql", "migration", "blob", "param", "storage", "db", "pool", "cache"),
        "src/storage/",
        "Local SQLite/blob/param persistence",
    ),
    (
        ("chat", "chatlist", "contact", "message", "msg", "summary", "reaction", "pinned", "ephemeral", "download", "draft"),
        "src/messaging/",
        "Core messaging domain (chats, contacts, messages, reactions, ephemeral)",
    ),
    (
        ("account", "context", "config", "event", "imex", "backup", "sync", "push", "stat", "version"),
        "src/account/",
        "Account lifecycle, config, events, backup/imex, sync, push",
    ),
    (
        ("webxdc", "call", "location", "peer_channel", "realtime", "map"),
        "src/features/",
        "Rich extension features (WebXDC, calls, location, peer channels)",
    ),
    (
        ("log", "color", "constant", "stock_str", "tool", "release", "util"),
        "src/common/",
        "Shared low-level foundation",
    ),
]


def normalize_path(raw: str) -> str:
    """Normalize a repo-relative path (strip ./, a/, b/, backslashes)."""
    p = raw.strip().replace("\\", "/")
    if p.startswith("./"):
        p = p[2:]
    if p.startswith("a/") or p.startswith("b/"):
        p = p[2:]
    return p


def path_exists(path: Path) -> bool:
    """Return True if path exists on disk (including symlinks)."""
    return os.path.lexists(path)


def load_map(map_path: Path = DEFAULT_MAP_PATH) -> dict[str, Any]:
    with map_path.open("r", encoding="utf-8") as f:
        return json.load(f)


def save_map(data: dict[str, Any], map_path: Path = DEFAULT_MAP_PATH) -> None:
    with map_path.open("w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


def run_git(args: list[str], cwd: Path = REPO_ROOT, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        errors="replace",
        check=check,
    )


def git_object_exists(ref: str, cwd: Path = REPO_ROOT) -> bool:
    res = run_git(["cat-file", "-e", f"{ref}^{{commit}}"], cwd=cwd, check=False)
    return res.returncode == 0


def git_ls_tree(ref: str, cwd: Path = REPO_ROOT) -> list[str]:
    res = run_git(["ls-tree", "-r", "--name-only", ref], cwd=cwd)
    return [line for line in res.stdout.splitlines() if line]


def git_show_file(ref: str, path: str, cwd: Path = REPO_ROOT) -> str | None:
    res = run_git(["show", f"{ref}:{path}"], cwd=cwd, check=False)
    if res.returncode != 0:
        return None
    return res.stdout


class FileMapper:
    """Bidirectional upstream <-> madcore path resolver."""

    def __init__(self, data: dict[str, Any], repo_root: Path = REPO_ROOT) -> None:
        self.data = data
        self.repo_root = repo_root
        self.prefix_rules: list[dict[str, Any]] = sorted(
            data.get("prefix_rules", []),
            key=lambda r: len(r["upstream"]),
            reverse=True,
        )
        self.reverse_prefix_rules: list[dict[str, Any]] = sorted(
            data.get("prefix_rules", []),
            key=lambda r: len(r["madcore"]),
            reverse=True,
        )
        self.exact_files: dict[str, dict[str, Any]] = data.get("exact_files", {})
        self.split_files: dict[str, dict[str, Any]] = data.get("split_files", {})
        self.wiki_moved: dict[str, dict[str, Any]] = data.get("wiki_or_docs_moved", {})
        self.removed_files: dict[str, dict[str, Any]] = data.get("removed_files", {})
        self.warnings: dict[str, str] = data.get("high_divergence_warnings", {})
        self.madcore_only_files: set[str] = set(data.get("madcore_only_files", []))
        self.madcore_only_prefixes: list[str] = sorted(
            data.get("madcore_only_prefixes", []),
            key=len,
            reverse=True,
        )
        self.madcore_only_patterns: list[str] = data.get("madcore_only_patterns", [])

        # Precompute reverse lookup indices for fast O(1) reverse resolution.
        self._rev_exact: dict[str, list[dict[str, Any]]] = {}
        self._rev_inline_spec: dict[str, str] = {}
        for up, entry in self.exact_files.items():
            mc = entry["madcore"]
            self._rev_exact.setdefault(mc, []).append(
                {
                    "upstream": up,
                    "kind": "exact",
                    "note": entry.get("note"),
                }
            )
            if entry.get("inline_tests_extracted") and entry.get("spec"):
                self._rev_inline_spec[entry["spec"]] = up

        self._rev_split: dict[str, dict[str, Any]] = {}
        for up, entry in self.split_files.items():
            for tgt in entry["targets"]:
                self._rev_split[tgt["path"]] = {
                    "upstream": up,
                    "role": tgt.get("role", ""),
                    "note": entry.get("note", ""),
                }

        self._rev_wiki: dict[str, dict[str, Any]] = {}
        for up, entry in self.wiki_moved.items():
            self._rev_wiki[entry["madcore"]] = {
                "upstream": up,
                "superseded_by": entry.get("superseded_by"),
                "note": entry.get("note", ""),
            }

        # Map upstream src subdirectories (e.g. "src/imap/") -> madcore subdir ("src/transport/email/imap/")
        self._src_subdir_map: dict[str, str] = {}
        self._baseline_files_cache: set[str] | None = None
        self._baseline_files_loaded: bool = False
        for up, entry in self.exact_files.items():
            if not up.startswith("src/"):
                continue
            up_parts = up.split("/")
            mc_parts = entry["madcore"].split("/")
            if len(up_parts) >= 3 and len(mc_parts) >= 3:
                up_dir = "/".join(up_parts[:-1]) + "/"
                mc_dir = "/".join(mc_parts[:-1]) + "/"
                if not up.endswith("_tests.rs"):
                    self._src_subdir_map.setdefault(up_dir, mc_dir)

    def _get_baseline_files(self) -> set[str] | None:
        if not self._baseline_files_loaded:
            self._baseline_files_loaded = True
            ref = self.data["upstream"].get("last_synced_commit") or self.data["upstream"].get(
                "baseline_commit", ""
            )
            if ref and git_object_exists(ref, self.repo_root):
                self._baseline_files_cache = set(git_ls_tree(ref, self.repo_root))
        return self._baseline_files_cache

    def _collect_warnings(self, madcore_paths: list[str]) -> list[dict[str, str]]:
        found = []
        for p in madcore_paths:
            if p in self.warnings:
                found.append({"path": p, "warning": self.warnings[p]})
        return found

    def map_upstream(self, raw_path: str) -> dict[str, Any]:
        """Map an upstream chatmail/core file or directory path to madcore."""
        path = normalize_path(raw_path)

        # Directory query (explicit trailing slash or matches prefix rule without trailing slash)
        if path.endswith("/"):
            return self._map_upstream_dir(path)

        # 1. Split file
        if path in self.split_files:
            entry = self.split_files[path]
            targets = entry["targets"]
            target_paths = [t["path"] for t in targets]
            return {
                "upstream": path,
                "kind": "split",
                "targets": targets,
                "madcore_paths": target_paths,
                "note": entry.get("note", ""),
                "warnings": self._collect_warnings(target_paths),
            }

        # 2. Exact file
        if path in self.exact_files:
            entry = self.exact_files[path]
            mc = entry["madcore"]
            spec = entry.get("spec")
            mc_paths = [mc] + ([spec] if spec and entry.get("inline_tests_extracted") else [])
            return {
                "upstream": path,
                "kind": "exact",
                "madcore": mc,
                "spec": spec,
                "inline_tests_extracted": bool(entry.get("inline_tests_extracted", False)),
                "madcore_paths": mc_paths,
                "exists": path_exists(self.repo_root / mc),
                "note": entry.get("note", ""),
                "warnings": self._collect_warnings([mc] + ([spec] if spec else [])),
            }

        # 3. Wiki / docs moved
        if path in self.wiki_moved:
            entry = self.wiki_moved[path]
            return {
                "upstream": path,
                "kind": "wiki",
                "madcore": entry["madcore"],
                "superseded_by": entry.get("superseded_by"),
                "madcore_paths": [entry["madcore"]],
                "note": entry.get("note", ""),
                "warnings": [],
            }

        # 4. Removed file
        if path in self.removed_files:
            entry = self.removed_files[path]
            return {
                "upstream": path,
                "kind": "removed",
                "madcore": None,
                "madcore_paths": [],
                "reason": entry.get("reason", ""),
                "warnings": [],
            }

        # 5. Prefix rule
        for rule in self.prefix_rules:
            up_prefix = rule["upstream"]
            if path.startswith(up_prefix):
                mc = rule["madcore"] + path[len(up_prefix) :]
                return {
                    "upstream": path,
                    "kind": "prefix",
                    "madcore": mc,
                    "madcore_paths": [mc],
                    "rule": up_prefix + " -> " + rule["madcore"],
                    "exists": path_exists(self.repo_root / mc),
                    "note": rule.get("note", ""),
                    "warnings": self._collect_warnings([mc]),
                }

        # Directory query without trailing slash (e.g. "test-data" or "benches")
        for rule in self.prefix_rules:
            if path + "/" == rule["upstream"]:
                return self._map_upstream_dir(path + "/")

        # 6. Unchanged path existing on disk in madcore
        if path_exists(self.repo_root / path):
            return {
                "upstream": path,
                "kind": "unchanged",
                "madcore": path,
                "madcore_paths": [path],
                "exists": True,
                "warnings": self._collect_warnings([path]),
            }

        # 7. Unmapped (new upstream file) -> attach placement suggestion
        return {
            "upstream": path,
            "kind": "unmapped",
            "madcore": None,
            "madcore_paths": [],
            "suggestion": self.suggest_new_upstream(path),
            "warnings": [],
        }

    def _map_upstream_dir(self, dir_path: str) -> dict[str, Any]:
        for rule in self.prefix_rules:
            if dir_path == rule["upstream"]:
                return {
                    "upstream": dir_path,
                    "kind": "prefix_dir",
                    "madcore": rule["madcore"],
                    "madcore_paths": [rule["madcore"]],
                    "note": rule.get("note", ""),
                    "warnings": [],
                }
            if dir_path.startswith(rule["upstream"]):
                mc = rule["madcore"] + dir_path[len(rule["upstream"]) :]
                return {
                    "upstream": dir_path,
                    "kind": "prefix_dir",
                    "madcore": mc,
                    "madcore_paths": [mc],
                    "note": rule.get("note", ""),
                    "warnings": [],
                }

        # Check all exact/split entries starting with dir_path
        matches: list[dict[str, Any]] = []
        for up, entry in sorted(self.exact_files.items()):
            if up.startswith(dir_path):
                matches.append({"upstream": up, "madcore": entry["madcore"]})
        for up, entry in sorted(self.split_files.items()):
            if up.startswith(dir_path):
                matches.append(
                    {
                        "upstream": up,
                        "madcore_targets": [t["path"] for t in entry["targets"]],
                    }
                )
        if matches:
            return {
                "upstream": dir_path,
                "kind": "directory_matches",
                "matches": matches,
                "madcore_paths": sorted(
                    {
                        p
                        for m in matches
                        for p in ([m["madcore"]] if "madcore" in m else m["madcore_targets"])
                    }
                ),
                "warnings": [],
            }

        if (self.repo_root / dir_path).is_dir():
            return {
                "upstream": dir_path,
                "kind": "unchanged_dir",
                "madcore": dir_path,
                "madcore_paths": [dir_path],
                "warnings": [],
            }

        return {
            "upstream": dir_path,
            "kind": "unmapped_dir",
            "madcore": None,
            "madcore_paths": [],
            "warnings": [],
        }

    def is_madcore_only(self, path: str) -> str | None:
        if path in self.madcore_only_files:
            return "listed in madcore_only_files"
        for pref in self.madcore_only_prefixes:
            if path == pref.rstrip("/") or path.startswith(pref):
                return f"matches madcore_only_prefix '{pref}'"
        for pat in self.madcore_only_patterns:
            if pat == "src/**/README.md":
                if path == "src/README.md" or (path.startswith("src/") and path.endswith("/README.md")):
                    return f"matches madcore_only_pattern '{pat}'"
            elif fnmatch.fnmatch(path, pat):
                return f"matches madcore_only_pattern '{pat}'"
        return None

    def reverse_map(self, raw_path: str) -> dict[str, Any]:
        """Reverse-map a madcore path back to its original upstream chatmail/core path."""
        path = normalize_path(raw_path)

        # 1. Split target
        if path in self._rev_split:
            info = self._rev_split[path]
            return {
                "madcore": path,
                "kind": "split_target",
                "upstream": info["upstream"],
                "role": info["role"],
                "note": info["note"],
                "warnings": self._collect_warnings([path]),
            }

        # 2. Exact target
        if path in self._rev_exact:
            entries = self._rev_exact[path]
            primary = entries[0]
            return {
                "madcore": path,
                "kind": "exact",
                "upstream": primary["upstream"],
                "all_upstream": [e["upstream"] for e in entries],
                "note": primary.get("note") or "",
                "warnings": self._collect_warnings([path]),
            }

        # 3. Extracted inline test spec
        if path in self._rev_inline_spec:
            up = self._rev_inline_spec[path]
            return {
                "madcore": path,
                "kind": "inline_tests_extracted",
                "upstream": up,
                "note": f"Extracted from inline #[cfg(test)] mod tests in upstream {up}.",
                "warnings": self._collect_warnings([path]),
            }

        # 4. Wiki moved
        if path in self._rev_wiki:
            info = self._rev_wiki[path]
            return {
                "madcore": path,
                "kind": "wiki",
                "upstream": info["upstream"],
                "superseded_by": info.get("superseded_by"),
                "note": info.get("note", ""),
                "warnings": [],
            }

        # 5. Madcore-only
        mc_reason = self.is_madcore_only(path)
        if mc_reason:
            return {
                "madcore": path,
                "kind": "madcore_only",
                "upstream": None,
                "reason": mc_reason,
                "warnings": [],
            }

        # 6. Prefix rule (longest madcore prefix first)
        for rule in self.reverse_prefix_rules:
            mc_prefix = rule["madcore"]
            if path.startswith(mc_prefix):
                up = rule["upstream"] + path[len(mc_prefix) :]
                return {
                    "madcore": path,
                    "kind": "prefix",
                    "upstream": up,
                    "rule": mc_prefix + " <- " + rule["upstream"],
                    "note": rule.get("note", ""),
                    "warnings": self._collect_warnings([path]),
                }

        # 7. Unchanged path present in baseline commit or root
        baseline_files = self._get_baseline_files()
        if baseline_files is not None:
            if path in baseline_files:
                return {
                    "madcore": path,
                    "kind": "unchanged",
                    "upstream": path,
                    "warnings": self._collect_warnings([path]),
                }
        elif path_exists(self.repo_root / path) and not path.startswith("src/"):
            return {
                "madcore": path,
                "kind": "unchanged",
                "upstream": path,
                "warnings": self._collect_warnings([path]),
            }

        return {
            "madcore": path,
            "kind": "unmapped",
            "upstream": None,
            "warnings": [],
        }

    def suggest_new_upstream(self, raw_path: str) -> dict[str, Any]:
        """Suggest a madcore target path for a brand-new upstream file."""
        path = normalize_path(raw_path)

        # Prefix rules handle crates/, sdk/, tools/, assets/test-data/, docs/archive/draft/
        for rule in self.prefix_rules:
            if path.startswith(rule["upstream"]):
                target = rule["madcore"] + path[len(rule["upstream"]) :]
                return {
                    "upstream": path,
                    "suggested_madcore": target,
                    "confidence": "high",
                    "reason": f"Matches prefix rule {rule['upstream']} -> {rule['madcore']}.",
                    "checklist": [
                        "Verify relative paths (Cargo.toml / include_bytes! / test-data) if applicable.",
                    ],
                }

        # Upstream src/tests/... -> tests/core/
        if path.startswith("src/tests/") and path.endswith(".rs"):
            rel = path[len("src/tests/") :]
            stem = rel[: -len(".rs")]
            target = f"tests/core/{stem}.spec.rs"
            return {
                "upstream": path,
                "suggested_madcore": target,
                "confidence": "high",
                "reason": "Cross-module white-box specs from upstream src/tests/ live in tests/core/ as *.spec.rs.",
                "checklist": [
                    "Wire the new module in tests/core/mod.rs.",
                    "Add an exact_files entry to tools/upstream/file-map.json.",
                ],
            }

        # Upstream src/<known_subdir>/<file>.rs
        if path.startswith("src/"):
            parts = path.split("/")
            if len(parts) >= 3:
                up_dir = "/".join(parts[:-1]) + "/"
                fname = parts[-1]
                # Check direct subdir match or parent subdir match
                matched_mc_dir = self._src_subdir_map.get(up_dir)
                if not matched_mc_dir and len(parts) >= 4:
                    parent_dir = "/".join(parts[:-2]) + "/"
                    if parent_dir in self._src_subdir_map:
                        matched_mc_dir = self._src_subdir_map[parent_dir] + parts[-2] + "/"
                if matched_mc_dir:
                    if fname.endswith("_tests.rs") or fname.endswith("_test.rs"):
                        base_name = re.sub(r"_tests?\.rs$", "", fname)
                        # Check if it's the folder's mod.spec.rs
                        folder_name = parts[-2]
                        spec_name = "mod.spec.rs" if base_name == folder_name else f"{base_name}.spec.rs"
                        target = matched_mc_dir + spec_name
                    else:
                        target = matched_mc_dir + fname
                    return {
                        "upstream": path,
                        "suggested_madcore": target,
                        "confidence": "high",
                        "reason": f"Upstream directory {up_dir} maps to {matched_mc_dir}.",
                        "checklist": [
                            "Extract any inline `mod tests { ... }` to a sibling `<stem>.spec.rs`.",
                            f"Update {matched_mc_dir}README.md Contents table.",
                            "Add the new mapping to tools/upstream/file-map.json.",
                        ],
                    }

            # Top-level src/<file>.rs -> domain heuristic
            fname = parts[-1]
            lower = fname.lower()
            is_test = lower.endswith("_tests.rs") or lower.endswith("_test.rs")
            clean_name = re.sub(r"_tests?\.rs$", ".spec.rs", fname) if is_test else fname
            for keywords, domain_dir, desc in DOMAIN_HINTS:
                if any(kw in lower for kw in keywords):
                    target = domain_dir + clean_name
                    return {
                        "upstream": path,
                        "suggested_madcore": target,
                        "confidence": "medium",
                        "reason": f"Filename matches domain '{domain_dir}' ({desc}). Confirm against docs/guides/project-structure.md.",
                        "checklist": [
                            "Verify domain boundary (src/net/ has no format/transport/messaging; src/format/ has zero network I/O).",
                            "Extract any inline `mod tests { ... }` to sibling `<stem>.spec.rs`.",
                            f"Declare module in {domain_dir}mod.rs and re-export in src/lib.rs.",
                            f"Update {domain_dir}README.md Contents table.",
                            "Add the new mapping to tools/upstream/file-map.json.",
                        ],
                    }

            return {
                "upstream": path,
                "suggested_madcore": f"src/<domain>/{clean_name}",
                "confidence": "low",
                "reason": "Choose one of the 9 domains (common, storage, net, security, format/{imf,text}, transport/{scheduler,email}, messaging, account, features) per docs/guides/project-structure.md.",
                "checklist": [
                    "Read docs/guides/project-structure.md §2–§3 to pick the right domain.",
                    "Extract any inline `mod tests { ... }` to sibling `<stem>.spec.rs`.",
                    "Update domain mod.rs, src/lib.rs re-exports, folder README.md, and tools/upstream/file-map.json.",
                ],
            }

        return {
            "upstream": path,
            "suggested_madcore": path,
            "confidence": "medium",
            "reason": "No prefix/src rule matched; root or unchanged-location files typically keep the same path.",
            "checklist": [
                "Confirm whether this file belongs under docs/, tools/, sdk/, crates/, or root.",
            ],
        }


def locate_symbol_in_files(
    symbol: str,
    rel_paths: list[str],
    repo_root: Path = REPO_ROOT,
) -> list[dict[str, Any]]:
    """Find Rust symbol definitions matching `symbol` across the given repo-relative files."""
    escaped = re.escape(symbol)
    def_re = re.compile(
        rf"^\s*(?:pub(?:\([^)]*\))?\s+)?(?:async\s+)?(?:unsafe\s+)?(?:const\s+)?"
        rf"(?:fn|struct|enum|trait|type|const|static|macro_rules!|mod)\s+{escaped}\b"
    )
    impl_re = re.compile(
        rf"^\s*impl(?:<[^>]*>)?\s+(?:[A-Za-z0-9_:<>]+\s+for\s+)?{escaped}\b"
    )
    matches: list[dict[str, Any]] = []
    for rel in rel_paths:
        full = repo_root / rel
        if not full.is_file():
            continue
        try:
            lines = full.read_text(encoding="utf-8", errors="ignore").splitlines()
        except OSError:
            continue
        for idx, line in enumerate(lines, 1):
            if def_re.search(line) or impl_re.search(line):
                matches.append(
                    {
                        "path": rel,
                        "line": idx,
                        "is_spec": rel.endswith(".spec.rs"),
                        "signature": line.strip(),
                    }
                )
    return matches


def find_inline_mod_tests_line(content: str | None) -> int | None:
    """Return the 1-based line number of the first inline `mod tests {` block, if any."""
    if not content:
        return None
    for idx, line in enumerate(content.splitlines(), 1):
        if INLINE_MOD_TESTS_RE.match(line):
            return idx
    return None


def extract_symbols_from_hunk(context: str, hunk_lines: list[str]) -> list[str]:
    """Extract likely Rust function/item names from a unified diff hunk header and body."""
    symbols: list[str] = []
    seen: set[str] = set()

    def add(name: str) -> None:
        if name and name not in seen and name not in {"new", "default", "from", "into", "fmt", "drop"}:
            seen.add(name)
            symbols.append(name)

    for pat in (RUST_FN_OR_ITEM_RE, RUST_IMPL_RE):
        for m in pat.finditer(context):
            add(m.group(1))
    for line in hunk_lines:
        if line.startswith(("+", "-", " ")):
            body = line[1:]
            for m in RUST_FN_OR_ITEM_RE.finditer(body):
                add(m.group(1))
    return symbols


def parse_unified_diff_hunks(diff_text: str) -> list[dict[str, Any]]:
    """Parse a git unified diff into per-file sections with hunk metadata."""
    files: list[dict[str, Any]] = []
    current_file: dict[str, Any] | None = None
    current_hunk: dict[str, Any] | None = None

    for raw_line in diff_text.splitlines(keepends=True):
        line = raw_line.rstrip("\r\n")
        m_diff = DIFF_GIT_RE.match(line)
        if m_diff:
            current_file = {
                "old_path": m_diff.group(1),
                "new_path": m_diff.group(2),
                "header_lines": [raw_line],
                "hunks": [],
            }
            files.append(current_file)
            current_hunk = None
            continue

        if current_file is None:
            continue

        m_hunk = HUNK_HEADER_RE.match(line)
        if m_hunk:
            current_hunk = {
                "old_start": int(m_hunk.group(1)),
                "old_count": int(m_hunk.group(2) or "1"),
                "new_start": int(m_hunk.group(3)),
                "new_count": int(m_hunk.group(4) or "1"),
                "context": (m_hunk.group(5) or "").strip(),
                "lines": [raw_line],
            }
            current_file["hunks"].append(current_hunk)
            continue

        if current_hunk is not None:
            current_hunk["lines"].append(raw_line)
        else:
            current_file["header_lines"].append(raw_line)

    return files


# ---------------------------------------------------------------------------
# Subcommand implementations
# ---------------------------------------------------------------------------


def cmd_status(args: argparse.Namespace, mapper: FileMapper) -> int:
    up = mapper.data["upstream"]
    remote = up.get("remote_name", "upstream")
    branch = up.get("default_branch", "main")
    last_synced = up.get("last_synced_commit", "")
    remote_ref = f"{remote}/{branch}"

    remote_url_res = run_git(["remote", "get-url", remote], cwd=mapper.repo_root, check=False)
    remote_configured = remote_url_res.returncode == 0
    remote_url = remote_url_res.stdout.strip() if remote_configured else None

    ahead_count: int | None = None
    remote_head: str | None = None
    if git_object_exists(remote_ref, mapper.repo_root) and git_object_exists(last_synced, mapper.repo_root):
        cnt_res = run_git(["rev-list", "--count", f"{last_synced}..{remote_ref}"], cwd=mapper.repo_root, check=False)
        if cnt_res.returncode == 0:
            ahead_count = int(cnt_res.stdout.strip())
        head_res = run_git(["rev-parse", remote_ref], cwd=mapper.repo_root, check=False)
        if head_res.returncode == 0:
            remote_head = head_res.stdout.strip()

    payload = {
        "upstream_repo": up.get("repo"),
        "upstream_url": up.get("url"),
        "remote_name": remote,
        "remote_configured": remote_configured,
        "remote_url": remote_url,
        "remote_ref": remote_ref,
        "remote_head": remote_head,
        "baseline_commit": up.get("baseline_commit"),
        "last_synced_commit": last_synced,
        "last_synced_date": up.get("last_synced_date"),
        "commits_behind_local_remote": ahead_count,
        "sync_history_entries": len(up.get("sync_history", [])),
        "stats": {
            "prefix_rules": len(mapper.prefix_rules),
            "exact_files": len(mapper.exact_files),
            "inline_tests_extracted": sum(
                1 for e in mapper.exact_files.values() if e.get("inline_tests_extracted")
            ),
            "split_files": len(mapper.split_files),
            "wiki_or_docs_moved": len(mapper.wiki_moved),
            "removed_files": len(mapper.removed_files),
            "high_divergence_warnings": len(mapper.warnings),
        },
    }

    if args.json:
        print(json.dumps(payload, indent=2))
        return 0

    print(f"Upstream repository : {payload['upstream_repo']} ({payload['upstream_url']})")
    print(
        f"Git remote '{remote}' : "
        + (f"configured ({remote_url})" if remote_configured else "NOT configured (run: git remote add upstream https://github.com/chatmail/core.git)")
    )
    print(f"Fork baseline       : {payload['baseline_commit']}")
    print(f"Last synced commit  : {payload['last_synced_commit']} ({payload['last_synced_date']})")
    if ahead_count is not None:
        print(f"Local {remote_ref:14s}: {remote_head[:12]} ({ahead_count} commit(s) ahead of last_synced_commit)")
        if ahead_count == 0:
            print("  (Tip: run `git fetch upstream main` to check for newer upstream commits.)")
    else:
        print(f"Local {remote_ref:14s}: unavailable locally (run `git fetch {remote} {branch}`)")
    st = payload["stats"]
    print(
        f"Map coverage rules  : {st['exact_files']} exact ({st['inline_tests_extracted']} w/ extracted .spec.rs), "
        f"{st['prefix_rules']} prefix, {st['split_files']} split, "
        f"{st['wiki_or_docs_moved']} wiki, {st['removed_files']} removed, "
        f"{st['high_divergence_warnings']} high-divergence warnings"
    )
    return 0


def cmd_map(args: argparse.Namespace, mapper: FileMapper) -> int:
    results = [mapper.map_upstream(p) for p in args.paths]
    if args.json:
        print(json.dumps(results if len(results) != 1 else results[0], indent=2))
    else:
        for res in results:
            kind = res["kind"]
            up = res["upstream"]
            if kind == "exact":
                line = f"{up} -> {res['madcore']}"
                if res.get("inline_tests_extracted") and res.get("spec"):
                    line += f"  (+ extracted tests: {res['spec']})"
                elif res.get("spec"):
                    line += f"  (spec: {res['spec']})"
                print(line)
                if res.get("note"):
                    print(f"  note: {res['note']}")
            elif kind == "split":
                print(f"{up} -> SPLIT ({len(res['targets'])} targets):")
                if res.get("note"):
                    print(f"  note: {res['note']}")
                for tgt in res["targets"]:
                    print(f"  - {tgt['path']}  :: {tgt.get('role', '')}")
            elif kind == "prefix":
                print(f"{up} -> {res['madcore']}  [prefix: {res['rule']}]")
            elif kind == "unchanged":
                print(f"{up} -> {res['madcore']}  [unchanged]")
            elif kind == "wiki":
                extra = f" (superseded by {res['superseded_by']})" if res.get("superseded_by") else ""
                print(f"{up} -> {res['madcore']}  [wiki]{extra}")
                if res.get("note"):
                    print(f"  note: {res['note']}")
            elif kind == "removed":
                print(f"{up} -> REMOVED  ({res.get('reason', '')})")
            elif kind in ("prefix_dir", "unchanged_dir"):
                print(f"{up} -> {res['madcore']}  [{kind}]")
            elif kind == "directory_matches":
                print(f"{up} -> {len(res['matches'])} mapped entries:")
                for m in res["matches"]:
                    if "madcore" in m:
                        print(f"  - {m['upstream']} -> {m['madcore']}")
                    else:
                        print(f"  - {m['upstream']} -> SPLIT ({', '.join(m['madcore_targets'])})")
            else:
                print(f"{up} -> UNMAPPED")
                sug = res.get("suggestion")
                if sug:
                    print(f"  suggested ({sug['confidence']}): {sug['suggested_madcore']}")
                    print(f"  reason: {sug['reason']}")
            for w in res.get("warnings", []):
                print(f"  WARNING [{w['path']}]: {w['warning']}")

    if args.strict and any(r["kind"].startswith("unmapped") for r in results):
        return 1
    return 0


def cmd_reverse(args: argparse.Namespace, mapper: FileMapper) -> int:
    results = [mapper.reverse_map(p) for p in args.paths]
    if args.json:
        print(json.dumps(results if len(results) != 1 else results[0], indent=2))
    else:
        for res in results:
            mc = res["madcore"]
            kind = res["kind"]
            if kind == "exact":
                print(f"{mc} <- {res['upstream']}  [exact]")
                if res.get("note"):
                    print(f"  note: {res['note']}")
            elif kind == "inline_tests_extracted":
                print(f"{mc} <- {res['upstream']}  [inline mod tests extracted]")
            elif kind == "split_target":
                print(f"{mc} <- {res['upstream']}  [split target]")
                if res.get("role"):
                    print(f"  role: {res['role']}")
            elif kind == "prefix":
                print(f"{mc} <- {res['upstream']}  [prefix: {res['rule']}]")
            elif kind == "unchanged":
                print(f"{mc} <- {res['upstream']}  [unchanged]")
            elif kind == "wiki":
                print(f"{mc} <- {res['upstream']}  [wiki]")
            elif kind == "madcore_only":
                print(f"{mc} <- MADCORE-ONLY  ({res.get('reason', '')})")
            else:
                print(f"{mc} <- UNMAPPED")
            for w in res.get("warnings", []):
                print(f"  WARNING [{w['path']}]: {w['warning']}")

    if args.strict and any(r["kind"] == "unmapped" for r in results):
        return 1
    return 0


def cmd_locate(args: argparse.Namespace, mapper: FileMapper) -> int:
    search_files: list[str] = []
    scope_desc = "src/ and tests/core/"

    if args.file:
        mapped = mapper.map_upstream(args.file)
        if mapped["madcore_paths"]:
            search_files.extend(mapped["madcore_paths"])
            if mapped.get("spec") and mapped["spec"] not in search_files:
                search_files.append(mapped["spec"])
            scope_desc = f"mapped targets of {args.file}"
        else:
            norm = normalize_path(args.file)
            if (mapper.repo_root / norm).is_file():
                search_files.append(norm)
                scope_desc = norm
            elif (mapper.repo_root / norm).is_dir():
                search_files = sorted(
                    str(p.relative_to(mapper.repo_root))
                    for p in (mapper.repo_root / norm).rglob("*.rs")
                )
                scope_desc = norm
    else:
        for base_dir in ("src", "tests/core"):
            d = mapper.repo_root / base_dir
            if d.is_dir():
                search_files.extend(
                    sorted(str(p.relative_to(mapper.repo_root)) for p in d.rglob("*.rs"))
                )

    matches = locate_symbol_in_files(args.symbol, search_files, mapper.repo_root)
    payload = {
        "symbol": args.symbol,
        "scope": scope_desc,
        "files_searched": len(search_files),
        "matches": matches,
    }
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        if not matches:
            print(f"No Rust definition matching `{args.symbol}` found in {scope_desc} ({len(search_files)} files searched).")
            return 1
        print(f"Found {len(matches)} match(es) for `{args.symbol}` in {scope_desc}:")
        for m in matches:
            tag = "[spec]" if m["is_spec"] else "[code]"
            print(f"  {tag} {m['path']}:{m['line']}: {m['signature']}")
    return 0 if matches else 1


def cmd_suggest(args: argparse.Namespace, mapper: FileMapper) -> int:
    results = [mapper.suggest_new_upstream(p) for p in args.paths]
    if args.json:
        print(json.dumps(results if len(results) != 1 else results[0], indent=2))
        return 0
    for res in results:
        print(f"{res['upstream']} -> {res['suggested_madcore']}  (confidence: {res['confidence']})")
        print(f"  reason: {res['reason']}")
        for item in res["checklist"]:
            print(f"  - {item}")
    return 0


def _classify_commit_files(
    mapper: FileMapper,
    name_status_lines: list[str],
) -> tuple[list[dict[str, Any]], list[str]]:
    files: list[dict[str, Any]] = []
    flags: set[str] = set()

    for line in name_status_lines:
        if not line.strip():
            continue
        parts = line.split("\t")
        status = parts[0]
        if status.startswith(("R", "C")) and len(parts) >= 3:
            old_p, new_p = parts[1], parts[2]
            mapped_old = mapper.map_upstream(old_p)
            mapped_new = mapper.map_upstream(new_p)
            entry = {
                "status": status,
                "upstream_old": old_p,
                "upstream": new_p,
                "mapping": mapped_new,
                "old_mapping": mapped_old,
            }
            files.append(entry)
            m = mapped_new
        else:
            p = parts[1]
            m = mapper.map_upstream(p)
            files.append({"status": status, "upstream": p, "mapping": m})

        kind = m["kind"]
        if kind == "split":
            flags.add("SPLIT")
        elif kind == "exact" and m.get("inline_tests_extracted"):
            flags.add("INLINE_TESTS")
        elif kind in ("wiki", "removed"):
            flags.add("WIKI_OR_REMOVED")
        elif kind == "unmapped":
            if status == "D":
                flags.add("DELETED_ABSENT")
            else:
                flags.add("NEW_UPSTREAM")
        if m.get("warnings"):
            flags.add("HIGH_DIVERGENCE")

    if not flags:
        flags.add("CLEAN_1TO1")
    return files, sorted(flags)


def cmd_commits(args: argparse.Namespace, mapper: FileMapper) -> int:
    up = mapper.data["upstream"]
    from_ref = args.from_ref or up.get("last_synced_commit", "")
    to_ref = args.to_ref or f"{up.get('remote_name', 'upstream')}/{up.get('default_branch', 'main')}"

    for ref in (from_ref, to_ref):
        if not git_object_exists(ref, mapper.repo_root):
            print(
                f"Error: git ref '{ref}' not found locally. Run `git fetch {up.get('remote_name', 'upstream')} {up.get('default_branch', 'main')}` first.",
                file=sys.stderr,
            )
            return 1

    log_args = [
        "log",
        "--reverse",
        "--format=%H%x1f%cs%x1f%an%x1f%s",
        f"{from_ref}..{to_ref}",
    ]
    if args.no_merges:
        log_args.insert(1, "--no-merges")
    res = run_git(log_args, cwd=mapper.repo_root)
    lines = [l for l in res.stdout.splitlines() if l.strip()]
    if args.limit and args.limit > 0:
        lines = lines[: args.limit]

    commits: list[dict[str, Any]] = []
    for line in lines:
        sha, date, author, subject = line.split("\x1f", 3)
        ns = run_git(["diff-tree", "--no-commit-id", "--name-status", "-r", "-M", sha], cwd=mapper.repo_root)
        files, flags = _classify_commit_files(mapper, ns.stdout.splitlines())
        commits.append(
            {
                "commit": sha,
                "short": sha[:10],
                "date": date,
                "author": author,
                "subject": subject,
                "flags": flags,
                "files": files,
            }
        )

    if args.json:
        print(json.dumps({"from": from_ref, "to": to_ref, "count": len(commits), "commits": commits}, indent=2))
        return 0

    if not commits:
        print(f"No commits in {from_ref[:10]}..{to_ref}.")
        return 0

    from_label = from_ref[:10] if HEX_SHA_RE.match(from_ref) else from_ref
    to_label = to_ref[:10] if HEX_SHA_RE.match(to_ref) else to_ref
    print(f"Upstream commits ({len(commits)}) in {from_label}..{to_label} (oldest first):")
    for idx, c in enumerate(commits, 1):
        flag_str = ",".join(c["flags"])
        print(f"\n{idx:3d}. {c['short']} {c['date']} [{flag_str}] {c['subject']} ({c['author']})")
        for f in c["files"]:
            m = f["mapping"]
            if m["kind"] == "split":
                dst = f"SPLIT ({len(m['targets'])} files under {Path(m['targets'][0]['path']).parent}/)"
            elif m["kind"] == "unmapped":
                if f["status"] == "D":
                    dst = "DELETED (already absent in madcore)"
                else:
                    dst = f"NEW -> suggested: {m['suggestion']['suggested_madcore']}"
            elif m["kind"] == "removed":
                dst = "REMOVED"
            else:
                dst = m.get("madcore") or "?"
                if m.get("inline_tests_extracted"):
                    dst += f" (+ {m['spec']})"
            print(f"     {f['status']:4s} {f['upstream']} -> {dst}")
    return 0


def cmd_inspect_commit(args: argparse.Namespace, mapper: FileMapper) -> int:
    rev = args.rev
    if not git_object_exists(rev, mapper.repo_root):
        print(f"Error: git commit '{rev}' not found locally.", file=sys.stderr)
        return 1

    meta_res = run_git(["show", "-s", "--format=%H%x1f%cs%x1f%an%x1f%B", rev], cwd=mapper.repo_root)
    sha, date, author, body = meta_res.stdout.split("\x1f", 3)
    diff_res = run_git(["show", "--format=", "-M", rev], cwd=mapper.repo_root)
    parsed_files = parse_unified_diff_hunks(diff_res.stdout)

    file_reports: list[dict[str, Any]] = []
    for pf in parsed_files:
        up_path = pf["new_path"]
        mapping = mapper.map_upstream(up_path)
        hunk_reports: list[dict[str, Any]] = []

        # For inline_tests_extracted files, determine line number of `mod tests {` in parent blob
        mod_tests_line: int | None = None
        if mapping["kind"] == "exact" and mapping.get("inline_tests_extracted"):
            parent_blob = git_show_file(f"{sha}^", pf["old_path"], mapper.repo_root)
            mod_tests_line = find_inline_mod_tests_line(parent_blob)

        split_target_paths = (
            [t["path"] for t in mapping["targets"]] if mapping["kind"] == "split" else []
        )

        for idx, h in enumerate(pf["hunks"], 1):
            h_info: dict[str, Any] = {
                "hunk": idx,
                "old_range": f"-{h['old_start']},{h['old_count']}",
                "new_range": f"+{h['new_start']},{h['new_count']}",
                "context": h["context"],
            }
            if mapping["kind"] == "split":
                symbols = extract_symbols_from_hunk(h["context"], h["lines"])
                located: list[dict[str, Any]] = []
                for sym in symbols[:6]:
                    hits = locate_symbol_in_files(sym, split_target_paths, mapper.repo_root)
                    if hits:
                        located.append({"symbol": sym, "matches": hits})
                h_info["symbols_checked"] = symbols[:6]
                h_info["located_targets"] = located
            elif mapping["kind"] == "exact" and mapping.get("inline_tests_extracted"):
                if mod_tests_line is not None and h["old_start"] >= mod_tests_line:
                    h_info["route"] = mapping["spec"]
                    h_info["route_kind"] = "spec (inline mod tests)"
                elif mod_tests_line is not None and (h["old_start"] + h["old_count"]) < mod_tests_line:
                    h_info["route"] = mapping["madcore"]
                    h_info["route_kind"] = "code"
                else:
                    h_info["route"] = f"{mapping['madcore']} / {mapping['spec']}"
                    h_info["route_kind"] = "check_boundary"
            hunk_reports.append(h_info)

        file_reports.append(
            {
                "upstream_old": pf["old_path"],
                "upstream": up_path,
                "is_deleted": any(l.startswith("deleted file mode ") for l in pf["header_lines"]),
                "is_new": any(l.startswith("new file mode ") for l in pf["header_lines"]),
                "mapping": mapping,
                "mod_tests_start_line_in_parent": mod_tests_line,
                "hunk_count": len(hunk_reports),
                "hunks": hunk_reports,
            }
        )

    payload = {
        "commit": sha,
        "date": date,
        "author": author,
        "message": body.strip(),
        "files": file_reports,
    }

    if args.json:
        print(json.dumps(payload, indent=2))
        return 0

    print(f"Commit : {sha} ({date}, {author})")
    print(f"Title  : {body.strip().splitlines()[0] if body.strip() else ''}")
    print(f"Files  : {len(file_reports)}")
    for fr in file_reports:
        m = fr["mapping"]
        print(f"\n--- {fr['upstream']} [{m['kind']}] ({fr['hunk_count']} hunk(s)) ---")
        if m["kind"] == "split":
            print(f"  SPLIT note: {m.get('note', '')}")
        elif m["kind"] == "exact":
            extra = f" (+ extracted spec: {m['spec']})" if m.get("inline_tests_extracted") else ""
            print(f"  target: {m['madcore']}{extra}")
        elif m["kind"] in ("prefix", "unchanged", "wiki"):
            print(f"  target: {m['madcore']}")
        elif m["kind"] == "removed":
            print(f"  REMOVED: {m.get('reason', '')}")
        elif m["kind"] == "unmapped":
            if fr.get("is_deleted"):
                print("  DELETED IN UPSTREAM (already absent in madcore)")
            else:
                sug = m["suggestion"]
                print(f"  NEW UPSTREAM -> suggested ({sug['confidence']}): {sug['suggested_madcore']}")

        for w in m.get("warnings", []):
            print(f"  WARNING [{w['path']}]: {w['warning']}")

        for h in fr["hunks"]:
            ctx = f"  {h['context']}" if h["context"] else ""
            print(f"  Hunk #{h['hunk']} ({h['old_range']} {h['new_range']}){ctx}")
            if "route" in h:
                print(f"    -> route to: {h['route']} [{h['route_kind']}]")
            if "located_targets" in h:
                if h["located_targets"]:
                    for loc in h["located_targets"]:
                        hit_str = ", ".join(f"{x['path']}:{x['line']}" for x in loc["matches"])
                        print(f"    -> symbol `{loc['symbol']}` located at: {hit_str}")
                else:
                    print("    -> no exact symbol hit; inspect split targets with `locate` or check module roles")
    return 0


def cmd_rewrite_patch(args: argparse.Namespace, mapper: FileMapper) -> int:
    if args.stdin:
        diff_text = sys.stdin.read()
        parent_ref: str | None = None
    else:
        if not args.rev:
            print("Error: specify a git commit/range or pass --stdin.", file=sys.stderr)
            return 1
        if ".." in args.rev:
            res = run_git(["diff", "-M", args.rev], cwd=mapper.repo_root, check=False)
            parent_ref = args.rev.split("..", 1)[0] or None
        else:
            res = run_git(["show", "--format=", "-M", args.rev], cwd=mapper.repo_root, check=False)
            parent_ref = f"{args.rev}^"
        if res.returncode != 0:
            print(f"Error running git diff/show for '{args.rev}': {res.stderr.strip()}", file=sys.stderr)
            return 1
        diff_text = res.stdout

    parsed_files = parse_unified_diff_hunks(diff_text)
    rewritten_chunks: list[str] = []
    skipped: list[dict[str, Any]] = []

    for pf in parsed_files:
        old_p = pf["old_path"]
        new_p = pf["new_path"]
        m_old = mapper.map_upstream(old_p)
        m_new = mapper.map_upstream(new_p)

        # Cannot blindly rewrite split, wiki, removed, or unmapped (unless --allow-suggestions)
        if m_new["kind"] in ("split", "wiki", "removed") or m_old["kind"] in ("split", "wiki", "removed"):
            skipped.append(
                {
                    "upstream": new_p,
                    "kind": m_new["kind"],
                    "reason": "Requires manual routing (split, wiki, or removed file). Run `inspect-commit` to locate exact hunks.",
                }
            )
            continue

        is_deleted = any(l.startswith("deleted file mode ") for l in pf["header_lines"])
        if m_new["kind"] == "unmapped":
            if is_deleted:
                skipped.append(
                    {
                        "upstream": new_p,
                        "kind": "deleted_absent",
                        "reason": "Deleted in upstream and already absent in madcore; no action needed.",
                    }
                )
                continue
            if args.allow_suggestions and m_new["suggestion"]["confidence"] == "high":
                dst_new = m_new["suggestion"]["suggested_madcore"]
            else:
                skipped.append(
                    {
                        "upstream": new_p,
                        "kind": "unmapped",
                        "reason": f"New upstream file (suggested: {m_new['suggestion']['suggested_madcore']}). Place manually and update file-map.json.",
                    }
                )
                continue
        else:
            dst_new = m_new["madcore"]

        if m_old["kind"] == "unmapped":
            dst_old = dst_new
        else:
            dst_old = m_old["madcore"]

        # If inline_tests_extracted, check whether any hunks touch mod tests
        if m_new["kind"] == "exact" and m_new.get("inline_tests_extracted") and parent_ref:
            parent_blob = git_show_file(parent_ref, old_p, mapper.repo_root)
            mod_line = find_inline_mod_tests_line(parent_blob)
            if mod_line is not None and any(
                (h["old_start"] + h["old_count"]) >= mod_line for h in pf["hunks"]
            ):
                skipped.append(
                    {
                        "upstream": new_p,
                        "kind": "inline_tests_extracted",
                        "reason": f"Contains hunks at/after inline `mod tests` (line {mod_line}). Split production hunks -> {dst_new} and test hunks -> {m_new['spec']}.",
                    }
                )
                continue

        # Rewrite diff header lines
        new_headers: list[str] = []
        for hline in pf["header_lines"]:
            if hline.startswith("diff --git "):
                new_headers.append(f"diff --git a/{dst_old} b/{dst_new}\n")
            elif hline.startswith("--- a/"):
                new_headers.append(f"--- a/{dst_old}\n")
            elif hline.startswith("+++ b/"):
                new_headers.append(f"+++ b/{dst_new}\n")
            elif hline.startswith("rename from "):
                new_headers.append(f"rename from {dst_old}\n")
            elif hline.startswith("rename to "):
                new_headers.append(f"rename to {dst_new}\n")
            else:
                new_headers.append(hline)

        chunk = "".join(new_headers) + "".join(line for h in pf["hunks"] for line in h["lines"])
        rewritten_chunks.append(chunk)

    patch_output = "".join(rewritten_chunks)
    if args.output:
        Path(args.output).write_text(patch_output, encoding="utf-8")
        print(
            f"Wrote rewritten patch ({len(rewritten_chunks)} file(s)) to {args.output}.",
            file=sys.stderr,
        )
    else:
        sys.stdout.write(patch_output)

    if skipped:
        print(
            f"\nSkipped {len(skipped)} file(s) requiring manual routing:",
            file=sys.stderr,
        )
        for s in skipped:
            print(f"  - [{s['kind']}] {s['upstream']}: {s['reason']}", file=sys.stderr)
    return 0


def cmd_verify(args: argparse.Namespace, mapper: FileMapper) -> int:
    errors: list[str] = []
    warnings: list[str] = []
    stats: dict[str, int] = {}

    data = mapper.data
    up = data.get("upstream", {})
    baseline = up.get("baseline_commit", "")
    last_synced = up.get("last_synced_commit", "")

    if not HEX_SHA_RE.match(baseline):
        errors.append(f"upstream.baseline_commit is not a 40-char lowercase hex SHA: {baseline!r}")
    if not HEX_SHA_RE.match(last_synced):
        errors.append(f"upstream.last_synced_commit is not a 40-char lowercase hex SHA: {last_synced!r}")

    # 1. Check no overlapping keys across exact_files, split_files, wiki_or_docs_moved, removed_files
    buckets = [
        ("exact_files", set(mapper.exact_files.keys())),
        ("split_files", set(mapper.split_files.keys())),
        ("wiki_or_docs_moved", set(mapper.wiki_moved.keys())),
        ("removed_files", set(mapper.removed_files.keys())),
    ]
    for i in range(len(buckets)):
        for j in range(i + 1, len(buckets)):
            overlap = buckets[i][1] & buckets[j][1]
            for key in sorted(overlap):
                errors.append(f"Duplicate upstream key '{key}' in both {buckets[i][0]} and {buckets[j][0]}")

    # 2. Check all referenced madcore targets exist on disk
    for up_path, entry in sorted(mapper.exact_files.items()):
        mc = entry.get("madcore")
        if not mc or not (mapper.repo_root / mc).is_file():
            errors.append(f"exact_files['{up_path}'].madcore does not exist on disk: {mc}")
        spec = entry.get("spec")
        if spec and not (mapper.repo_root / spec).is_file():
            errors.append(f"exact_files['{up_path}'].spec does not exist on disk: {spec}")

    for up_path, entry in sorted(mapper.split_files.items()):
        targets = entry.get("targets", [])
        if len(targets) < 2:
            errors.append(f"split_files['{up_path}'] must list at least 2 targets")
        for tgt in targets:
            p = tgt.get("path", "")
            if not p or not (mapper.repo_root / p).is_file():
                errors.append(f"split_files['{up_path}'] target does not exist on disk: {p}")

    for p in sorted(mapper.madcore_only_files):
        if not (mapper.repo_root / p).is_file():
            errors.append(f"madcore_only_files entry does not exist on disk: {p}")

    for p in sorted(mapper.warnings.keys()):
        if not (mapper.repo_root / p).exists():
            errors.append(f"high_divergence_warnings key does not exist on disk: {p}")

    # 3. Verify 100% upstream coverage at last_synced_commit (falling back to baseline_commit)
    verify_ref = last_synced if (last_synced and git_object_exists(last_synced, mapper.repo_root)) else baseline
    if verify_ref and git_object_exists(verify_ref, mapper.repo_root):
        base_files = git_ls_tree(verify_ref, mapper.repo_root)
        stats["upstream_synced_files"] = len(base_files)
        unmapped_base = []
        missing_target_base = []
        for f in base_files:
            res = mapper.map_upstream(f)
            if res["kind"] == "unmapped":
                unmapped_base.append(f)
            elif res["kind"] in ("exact", "prefix", "unchanged") and not res.get("exists", True):
                missing_target_base.append((f, res.get("madcore")))
        if unmapped_base:
            for f in unmapped_base:
                errors.append(f"Upstream synced file is unmapped: {f}")
        if missing_target_base:
            for f, t in missing_target_base:
                errors.append(f"Upstream synced file '{f}' maps to missing target '{t}'")
    else:
        warnings.append(
            f"Synced commit {verify_ref} not present in local git objects; skipped upstream coverage check."
        )

    # 4. Verify 100% reverse coverage for src/ and tests/core/ (plus all git-tracked files)
    tracked = git_ls_tree("HEAD", mapper.repo_root)
    # Include any untracked files under src/ or tests/core/ on disk too
    disk_core = set(
        str(p.relative_to(mapper.repo_root))
        for d in ("src", "tests/core")
        if (mapper.repo_root / d).is_dir()
        for p in (mapper.repo_root / d).rglob("*")
        if p.is_file()
    )
    all_madcore = sorted(set(tracked) | disk_core)
    stats["madcore_checked_files"] = len(all_madcore)
    unmapped_madcore = []
    for f in all_madcore:
        rev = mapper.reverse_map(f)
        if rev["kind"] == "unmapped":
            unmapped_madcore.append(f)
    if unmapped_madcore:
        for f in unmapped_madcore:
            errors.append(f"Madcore file has no reverse mapping or madcore_only rule: {f}")

    payload = {
        "ok": len(errors) == 0,
        "stats": stats,
        "warnings": warnings,
        "errors": errors,
    }

    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        for w in warnings:
            print(f"WARNING: {w}", file=sys.stderr)
        if errors:
            print("Upstream file-map verification FAILED:", file=sys.stderr)
            for e in errors:
                print(f"  - {e}", file=sys.stderr)
        else:
            up_cnt = stats.get("upstream_synced_files")
            up_msg = f"{up_cnt} upstream synced files and " if up_cnt is not None else ""
            print(
                f"Upstream file-map verified: {up_msg}{stats['madcore_checked_files']} madcore files covered with 0 errors."
            )
    return 0 if not errors else 1


def cmd_add(args: argparse.Namespace, mapper: FileMapper, map_path: Path) -> int:
    up = normalize_path(args.upstream)
    mc = normalize_path(args.madcore)
    spec = normalize_path(args.spec) if args.spec else None

    if not args.force and not path_exists(mapper.repo_root / mc):
        print(f"Error: madcore path '{mc}' does not exist on disk (use --force to override).", file=sys.stderr)
        return 1
    if spec and not args.force and not path_exists(mapper.repo_root / spec):
        print(f"Error: spec path '{spec}' does not exist on disk (use --force to override).", file=sys.stderr)
        return 1

    data = mapper.data
    entry: dict[str, Any] = {"madcore": mc}
    if spec:
        entry["spec"] = spec
    if args.inline_tests:
        entry["inline_tests_extracted"] = True
    if args.note:
        entry["note"] = args.note

    exact = dict(data.get("exact_files", {}))
    exact[up] = entry
    data["exact_files"] = dict(sorted(exact.items()))
    save_map(data, map_path)
    try:
        display_path = str(map_path.relative_to(mapper.repo_root))
    except ValueError:
        display_path = str(map_path)
    print(f"Registered exact mapping {up} -> {mc} in {display_path}.")
    return 0


def cmd_update_baseline(args: argparse.Namespace, mapper: FileMapper, map_path: Path) -> int:
    ref = args.commit
    resolved = ref
    if not HEX_SHA_RE.match(ref):
        res = run_git(["rev-parse", f"{ref}^{{commit}}"], cwd=mapper.repo_root, check=False)
        if res.returncode != 0:
            print(f"Error: cannot resolve commit '{ref}' to a 40-char SHA.", file=sys.stderr)
            return 1
        resolved = res.stdout.strip()

    sync_date = args.date or dt.date.today().isoformat()
    note = args.note or f"Synced upstream chatmail/core up to {resolved[:10]}."

    data = mapper.data
    data["upstream"]["last_synced_commit"] = resolved
    data["upstream"]["last_synced_date"] = sync_date
    history = data["upstream"].setdefault("sync_history", [])
    history.append({"commit": resolved, "date": sync_date, "note": note})
    save_map(data, map_path)
    try:
        display_path = str(map_path.relative_to(mapper.repo_root))
    except ValueError:
        display_path = str(map_path)
    print(f"Updated last_synced_commit to {resolved} ({sync_date}) in {display_path}.")
    return 0


def cmd_list(args: argparse.Namespace, mapper: FileMapper) -> int:
    kind = args.kind
    data = mapper.data

    if args.json:
        if kind == "all":
            print(json.dumps(data, indent=2))
        else:
            key_map = {
                "prefix": "prefix_rules",
                "exact": "exact_files",
                "split": "split_files",
                "wiki": "wiki_or_docs_moved",
                "removed": "removed_files",
                "warnings": "high_divergence_warnings",
                "madcore-only": "madcore_only_files",
            }
            print(json.dumps(data.get(key_map[kind], {}), indent=2))
        return 0

    if kind in ("all", "prefix"):
        print("## Prefix Rules")
        if args.markdown:
            print("| Upstream (`chatmail/core`) | Madcore | Notes |")
            print("| :--- | :--- | :--- |")
            for r in sorted(data["prefix_rules"], key=lambda x: x["upstream"]):
                print(f"| `{r['upstream']}` | `{r['madcore']}` | {r.get('note', '')} |")
        else:
            for r in sorted(data["prefix_rules"], key=lambda x: x["upstream"]):
                print(f"  {r['upstream']:40s} -> {r['madcore']}")
        print()

    if kind in ("all", "split"):
        print("## Split Files (1 -> N)")
        for up, entry in sorted(data["split_files"].items()):
            print(f"  {up}  ({len(entry['targets'])} targets)")
            for t in entry["targets"]:
                print(f"    - {t['path']}  :: {t.get('role', '')}")
        print()

    if kind in ("all", "exact"):
        print("## Exact File Mappings")
        if args.markdown:
            print("| Upstream (`chatmail/core`) | Madcore | Extracted `.spec.rs` |")
            print("| :--- | :--- | :--- |")
            for up, e in sorted(data["exact_files"].items()):
                spec_col = f"`{e['spec']}`" if e.get("inline_tests_extracted") else (f"`{e['spec']}` (separate)" if e.get("spec") else "—")
                print(f"| `{up}` | `{e['madcore']}` | {spec_col} |")
        else:
            for up, e in sorted(data["exact_files"].items()):
                extra = f"  (+ {e['spec']})" if e.get("inline_tests_extracted") else ""
                print(f"  {up:52s} -> {e['madcore']}{extra}")
        print()

    if kind in ("all", "wiki"):
        print("## Wiki / Docs Moved")
        for up, e in sorted(data["wiki_or_docs_moved"].items()):
            sup = f" (superseded by {e['superseded_by']})" if e.get("superseded_by") else ""
            print(f"  {up:25s} -> {e['madcore']}{sup}")
        print()

    if kind in ("all", "removed"):
        print("## Removed Upstream Files")
        for up, e in sorted(data["removed_files"].items()):
            print(f"  {up:25s} :: {e.get('reason', '')}")
        print()

    if kind in ("all", "warnings"):
        print("## High-Divergence Warnings")
        for mc, warn in sorted(data["high_divergence_warnings"].items()):
            print(f"  {mc}\n    {warn}")
        print()

    if kind in ("all", "madcore-only"):
        print("## Madcore-Only Entries")
        print("  Prefixes:", ", ".join(data.get("madcore_only_prefixes", [])))
        print("  Files   :", ", ".join(data.get("madcore_only_files", [])))
        print("  Patterns:", ", ".join(data.get("madcore_only_patterns", [])))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="upstream-map.py",
        description="Bidirectional file mapping and upstream sync CLI between chatmail/core and madcore.",
    )
    parser.add_argument(
        "--map",
        type=Path,
        default=DEFAULT_MAP_PATH,
        help="Path to file-map.json (default: tools/upstream/file-map.json).",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_status = sub.add_parser("status", help="Show upstream sync status, baseline, and mapping counts.")
    p_status.add_argument("--json", action="store_true", help="Output JSON.")

    p_map = sub.add_parser(
        "map",
        aliases=["to-madcore", "forward"],
        help="Map upstream chatmail/core path(s) to madcore path(s).",
    )
    p_map.add_argument("paths", nargs="+", help="One or more upstream paths.")
    p_map.add_argument("--json", action="store_true", help="Output JSON.")
    p_map.add_argument("--strict", action="store_true", help="Exit 1 if any path is unmapped.")

    p_rev = sub.add_parser(
        "reverse",
        aliases=["to-upstream", "rev"],
        help="Reverse-map madcore path(s) to original upstream chatmail/core path(s).",
    )
    p_rev.add_argument("paths", nargs="+", help="One or more madcore paths.")
    p_rev.add_argument("--json", action="store_true", help="Output JSON.")
    p_rev.add_argument("--strict", action="store_true", help="Exit 1 if any path is unmapped.")

    p_loc = sub.add_parser(
        "locate",
        help="Locate a Rust symbol (fn/struct/enum/const/test) across madcore or a mapped upstream file.",
    )
    p_loc.add_argument("symbol", help="Rust identifier to locate.")
    p_loc.add_argument(
        "--file",
        help="Optional upstream or madcore file/dir to narrow the search (great for split files like src/chat.rs or src/receive_imf.rs).",
    )
    p_loc.add_argument("--json", action="store_true", help="Output JSON.")

    p_sug = sub.add_parser(
        "suggest",
        help="Suggest madcore placement for brand-new upstream file(s) not yet in file-map.json.",
    )
    p_sug.add_argument("paths", nargs="+", help="One or more new upstream paths.")
    p_sug.add_argument("--json", action="store_true", help="Output JSON.")

    p_commits = sub.add_parser(
        "commits",
        help="List upstream commits since last_synced_commit with mapped paths and risk flags.",
    )
    p_commits.add_argument("--from", dest="from_ref", help="Start commit (default: last_synced_commit).")
    p_commits.add_argument("--to", dest="to_ref", help="End ref (default: upstream/main).")
    p_commits.add_argument("--limit", type=int, default=0, help="Limit number of commits displayed.")
    p_commits.add_argument("--no-merges", action="store_true", help="Exclude merge commits.")
    p_commits.add_argument("--json", action="store_true", help="Output JSON.")

    p_insp = sub.add_parser(
        "inspect-commit",
        aliases=["inspect"],
        help="Inspect a single upstream commit hunk-by-hunk, routing split files and extracted inline tests.",
    )
    p_insp.add_argument("rev", help="Upstream commit hash or ref.")
    p_insp.add_argument("--json", action="store_true", help="Output JSON.")

    p_rw = sub.add_parser(
        "rewrite-patch",
        aliases=["patch"],
        help="Rewrite unified diff paths from upstream -> madcore for clean 1-to-1/prefix files.",
    )
    p_rw.add_argument("rev", nargs="?", help="Commit hash or git range (e.g. abc123 or base..head).")
    p_rw.add_argument("--stdin", action="store_true", help="Read unified diff from stdin instead of git.")
    p_rw.add_argument("-o", "--output", help="Write rewritten patch to file instead of stdout.")
    p_rw.add_argument(
        "--allow-suggestions",
        action="store_true",
        help="Also rewrite high-confidence new upstream files (e.g. prefix-rule matches).",
    )

    p_ver = sub.add_parser(
        "verify",
        help="Validate file-map.json against the live repo and 100%% of the upstream baseline.",
    )
    p_ver.add_argument("--json", action="store_true", help="Output JSON.")

    p_add = sub.add_parser(
        "add",
        help="Register a new exact upstream -> madcore file mapping (sorted) in file-map.json.",
    )
    p_add.add_argument("upstream", help="Upstream chatmail/core repo-relative path.")
    p_add.add_argument("madcore", help="Target madcore repo-relative path.")
    p_add.add_argument("--spec", help="Optional sibling .spec.rs test file path.")
    p_add.add_argument(
        "--inline-tests",
        action="store_true",
        help="Mark that upstream inline #[cfg(test)] mod tests were extracted into --spec.",
    )
    p_add.add_argument("--note", help="Optional human/agent note.")
    p_add.add_argument("--force", action="store_true", help="Allow registering paths not yet on disk.")

    p_upd = sub.add_parser(
        "update-baseline",
        help="Advance upstream.last_synced_commit and append a sync_history record in file-map.json.",
    )
    p_upd.add_argument("commit", help="Upstream commit SHA or ref that was synced up to.")
    p_upd.add_argument("--date", help="Sync date in YYYY-MM-DD (default: today).")
    p_upd.add_argument("--note", help="Short summary of what was synced.")

    p_list = sub.add_parser("list", help="List mappings in text, Markdown, or JSON.")
    p_list.add_argument(
        "--kind",
        choices=["all", "prefix", "exact", "split", "wiki", "removed", "warnings", "madcore-only"],
        default="all",
        help="Filter which mapping category to print.",
    )
    p_list.add_argument("--markdown", action="store_true", help="Render tables in Markdown.")
    p_list.add_argument("--json", action="store_true", help="Output JSON.")

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    map_path: Path = args.map.resolve()
    data = load_map(map_path)
    mapper = FileMapper(data, repo_root=REPO_ROOT)

    cmd = args.command
    if cmd == "status":
        return cmd_status(args, mapper)
    if cmd in ("map", "to-madcore", "forward"):
        return cmd_map(args, mapper)
    if cmd in ("reverse", "to-upstream", "rev"):
        return cmd_reverse(args, mapper)
    if cmd == "locate":
        return cmd_locate(args, mapper)
    if cmd == "suggest":
        return cmd_suggest(args, mapper)
    if cmd == "commits":
        return cmd_commits(args, mapper)
    if cmd in ("inspect-commit", "inspect"):
        return cmd_inspect_commit(args, mapper)
    if cmd in ("rewrite-patch", "patch"):
        return cmd_rewrite_patch(args, mapper)
    if cmd == "verify":
        return cmd_verify(args, mapper)
    if cmd == "add":
        return cmd_add(args, mapper, map_path)
    if cmd == "update-baseline":
        return cmd_update_baseline(args, mapper, map_path)
    if cmd == "list":
        return cmd_list(args, mapper)
    parser.error(f"Unknown command: {cmd}")
    return 2


if __name__ == "__main__":
    sys.exit(main())
