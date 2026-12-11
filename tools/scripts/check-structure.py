#!/usr/bin/env python3
"""Verify madcore's src/ folder structure and .spec.rs conventions.

See docs/guides/project-structure.md for the full specification.
"""

import glob
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
os.chdir(ROOT)

MAX_LINES = 3000
ALLOWED_TOP_LEVEL_DIRS = {
    "account",
    "common",
    "features",
    "format",
    "messaging",
    "net",
    "security",
    "storage",
    "transport",
}

ALLOWED_TOP_LEVEL_FILES = {"lib.rs", "README.md"}

errors: list[str] = []

# 1. Top-level src/ entries: only lib.rs, README.md, and allowed domain folders
for entry in sorted(os.listdir("src")):
    full = os.path.join("src", entry)
    if os.path.isdir(full):
        if entry not in ALLOWED_TOP_LEVEL_DIRS:
            errors.append(f"Unexpected top-level folder in src/: {full}")
    elif entry not in ALLOWED_TOP_LEVEL_FILES:
        errors.append(f"Unexpected top-level file in src/: {full} (place inside a domain folder)")

# 1b. Every directory in src/ must have a README.md explaining its philosophy and contents
for root, _, _ in sorted(os.walk("src")):
    readme = os.path.join(root, "README.md")
    if not os.path.isfile(readme):
        errors.append(f"Missing folder README.md: {readme}")
    else:
        with open(readme) as f:
            txt = f.read()
        if "## Philosophy" not in txt or "## Contents" not in txt:
            errors.append(
                f"Folder README.md must include '## Philosophy' and '## Contents' sections: {readme}"
            )

# 2. Every src/**/*.spec.rs must have a matching <stem>.rs sibling
for spec in sorted(glob.glob("src/**/*.spec.rs", recursive=True)):
    pair = spec[: -len(".spec.rs")] + ".rs"
    if not os.path.isfile(pair):
        errors.append(f"Orphan spec without matching source file: {spec} (move cross-module specs to tests/core/)")

# 3. No paired <name>.rs + <name>/ directories
for root, dirs, _ in os.walk("src"):
    for d in sorted(dirs):
        rs = os.path.join(root, f"{d}.rs")
        if os.path.isfile(rs):
            errors.append(f"Paired file and folder: {rs} + {os.path.join(root, d)}/ (unify into {d}/mod.rs)")

# 4. No legacy *_test*.rs files in src/
for legacy in sorted(glob.glob("src/**/*_test*.rs", recursive=True)):
    errors.append(f"Legacy test filename in src/: {legacy} (use <name>.spec.rs)")

# 5. No inline `mod tests {` blocks and no files > MAX_LINES in src/
for path in sorted(glob.glob("src/**/*.rs", recursive=True)):
    with open(path) as f:
        lines = f.readlines()
    if len(lines) > MAX_LINES:
        errors.append(f"File exceeds {MAX_LINES} lines ({len(lines)} lines): {path}")
    if not path.endswith(".spec.rs"):
        for idx, line in enumerate(lines, 1):
            if re.match(r"^\s*mod (tests|test|test_\w+)\s*\{", line):
                errors.append(f"Inline test module at {path}:{idx} (extract to sibling .spec.rs)")

if errors:
    print("Structure check FAILED:", file=sys.stderr)
    for err in errors:
        print(f"  - {err}", file=sys.stderr)
    sys.exit(1)

print("Structure check passed: all src/ conventions verified.")
