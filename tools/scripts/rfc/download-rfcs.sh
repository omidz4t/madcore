#!/usr/bin/env bash
# Scan the madcore codebase for referenced IETF RFCs and download their plain-text
# copies from ietf.org (fallback: rfc-editor.org) into this directory.
#
# Usage:
#   ./download-rfcs.sh             # auto-discover all RFCs referenced in the repo
#   ./download-rfcs.sh 5322 9788   # download specific RFC number(s)
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$DIR/../../.." && pwd)"
OUT_DIR="$ROOT/docs/rfc/drafts"
mkdir -p "$OUT_DIR"
cd "$OUT_DIR"

fetch_one() {
  local n="$1"
  local out="rfc${n}.txt"
  if [[ -f "$out" && -s "$out" ]]; then
    return 0
  fi
  if curl --max-time 30 -fsSL "https://www.ietf.org/rfc/rfc${n}.txt" -o "$out"; then
    return 0
  fi
  if curl --max-time 30 -fsSL "https://www.rfc-editor.org/rfc/rfc${n}.txt" -o "$out"; then
    return 0
  fi
  rm -f "$out"
  echo "FAILED rfc${n}" >&2
  return 1
}

discover_rfcs() {
  python3 - "$ROOT" << 'PY'
import os, re, sys

root = sys.argv[1]
rfc_re = re.compile(r'\bRFC[\s-]?(\d{3,4})\b', re.IGNORECASE)
nums = set()

for sub in ('src', 'crates', 'docs', 'sdk'):
    base = os.path.join(root, sub)
    if not os.path.isdir(base):
        continue
    for dirpath, dirnames, filenames in os.walk(base):
        dirnames[:] = [d for d in dirnames if d not in ('target', 'node_modules', 'generated', 'archive', 'rfc', 'references')]
        for fn in filenames:
            if not fn.endswith(('.rs', '.md', '.txt', '.py', '.ts', '.h', '.hpp', '.rst')):
                continue
            path = os.path.join(dirpath, fn)
            try:
                with open(path, 'r', errors='ignore') as f:
                    text = f.read()
            except OSError:
                continue
            for m in rfc_re.finditer(text):
                n = int(m.group(1))
                if 700 <= n <= 9999:
                    nums.add(n)

for n in sorted(nums):
    print(n)
PY
}

if (($#)); then
  nums=("$@")
else
  mapfile -t nums < <(discover_rfcs)
fi

echo "Downloading ${#nums[@]} RFCs into $OUT_DIR..."

failed=()
for n in "${nums[@]}"; do
  if fetch_one "$n"; then
    echo "ok rfc${n}"
  else
    failed+=("$n")
  fi
done

if ((${#failed[@]})); then
  echo "Failed: ${failed[*]}" >&2
  exit 1
fi

echo "Done (${#nums[@]} RFCs)."

if [[ -x "$DIR/generate-rfc-map.py" ]]; then
  python3 "$DIR/generate-rfc-map.py"
fi
