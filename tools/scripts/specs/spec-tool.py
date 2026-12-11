#!/usr/bin/env python3
"""Delta Chat Protocol (DCP) specification generator, scaffolder, and CI verifier.

Pure Python standard library implementation (no external YAML dependencies).

Subcommands:
    generate  Scan docs/specs/dcp-*.md and source citations; regenerate
              docs/specs/README.md, docs/specs/specs.yml, and docs/specs/registry.yml.
    verify    Validate frontmatter, sequential numbering, XEP section structure,
              core module paths, source DCP-XXXX [§N.M] citations, HeaderDef coverage,
              and ensure generated artifacts are up to date.
    new       Scaffold the next sequential DCP-NNNN specification from template.md.
    list      Print a concise summary table of all DCP specifications.
"""

from __future__ import annotations

import argparse
import datetime
import os
import re
import sys
from dataclasses import dataclass, field
from typing import Any

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", ".."))
SPECS_DIR = os.path.join(ROOT, "docs", "specs")
REFS_DIR = os.path.join(SPECS_DIR, "references")
TEMPLATE_PATH = os.path.join(SPECS_DIR, "template.md")
README_PATH = os.path.join(SPECS_DIR, "README.md")
SPECS_YML_PATH = os.path.join(SPECS_DIR, "specs.yml")
REGISTRY_YML_PATH = os.path.join(SPECS_DIR, "registry.yml")
HEADERDEF_PATH = os.path.join(ROOT, "src", "format", "imf", "headerdef.rs")
RFC_DRAFTS_DIR = os.path.join(ROOT, "docs", "rfc", "drafts")

SPEC_FILE_RE = re.compile(r"^dcp-(\d{4})\.md$")
DCP_ID_RE = re.compile(r"^DCP-(\d{4})$")
SHORTNAME_RE = re.compile(r"^[a-z0-9][a-z0-9-]*$")
SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+$")
DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
HEADING_NUM_RE = re.compile(r"^#{2,6}\s+(\d+(?:\.\d+)*)\b")
DCP_CITE_RE = re.compile(r"\bDCP-(\d{4})\b(?:\s*§(\d+(?:\.\d+)*))?")

SCAN_DIRS = ("src", "tests", "crates", "docs", "sdk", "tools")
SKIP_DIRS = {"target", "node_modules", "generated", "archive", "rfc", "references", "wiki", ".git"}
SCAN_EXTS = (".rs", ".md", ".txt", ".py", ".ts", ".js", ".h", ".hpp", ".rst", ".sh")

VALID_CATEGORIES = (
    "meta",
    "security",
    "wire-transport",
    "messaging",
    "account",
    "extensions",
)
CATEGORY_TITLES = {
    "meta": "Meta & Governance",
    "security": "Cryptography, Identity & Trust",
    "wire-transport": "Wire Format & Transport",
    "messaging": "Messaging & Group Protocols",
    "account": "Account Lifecycle & Synchronization",
    "extensions": "Interactive Extensions & Features",
}
VALID_TYPES = {
    "Standards Track",
    "Informational",
    "Procedural",
    "Historical",
}
VALID_STATUSES = {
    "Experimental",
    "Proposed",
    "Draft",
    "Stable",
    "Final",
    "Active",
    "Deferred",
    "Retracted",
    "Rejected",
    "Deprecated",
    "Obsolete",
}
REQUIRED_FRONTMATTER_KEYS = (
    "id",
    "shortname",
    "title",
    "category",
    "type",
    "status",
    "version",
    "created",
    "updated",
    "authors",
    "depends_on",
    "supersedes",
    "superseded_by",
    "external_specs",
    "headers",
    "media_types",
    "uri_schemes",
    "imap_metadata",
    "core_modules",
)
LIST_KEYS = {
    "authors",
    "depends_on",
    "supersedes",
    "superseded_by",
    "external_specs",
    "headers",
    "media_types",
    "uri_schemes",
    "imap_metadata",
    "core_modules",
}

# Standard external IETF/MUA headers in HeaderDef that are not Delta Chat extensions;
# mapped to their governing IETF RFC or MUA convention for registry completeness.
STANDARD_HEADER_OWNERS: dict[str, str] = {
    "message-id": "RFC 5322",
    "subject": "RFC 5322",
    "date": "RFC 5322",
    "from": "RFC 5322",
    "to": "RFC 5322",
    "cc": "RFC 5322",
    "sender": "RFC 5322",
    "references": "RFC 5322",
    "in-reply-to": "RFC 5322",
    "received": "RFC 5322",
    "content-type": "RFC 2045",
    "content-id": "RFC 2045",
    "auto-submitted": "RFC 3834",
    "precedence": "RFC 3834",
    "disposition": "RFC 8098",
    "original-message-id": "RFC 8098",
    "list-id": "RFC 2919",
    "list-post": "RFC 2369",
    "list-help": "RFC 2369",
    "authentication-results": "RFC 8601",
    "hp-outer": "RFC 9788",
    "x-microsoft-original-message-id": "DCP-0009 (Outlook interop)",
    "x-mozilla-draft-info": "DCP-0009 (Thunderbird interop)",
}


@dataclass
class SpecDoc:
    num: int
    filename: str
    rel_path: str
    meta: dict[str, Any]
    body: str
    sections: set[str] = field(default_factory=set)
    h2_titles: list[str] = field(default_factory=list)
    h3_titles: list[str] = field(default_factory=list)

    @property
    def spec_id(self) -> str:
        return str(self.meta.get("id", f"DCP-{self.num:04d}"))


def unquote_yaml(val: str) -> str:
    val = val.strip()
    if len(val) >= 2 and val[0] == '"' and val[-1] == '"':
        return val[1:-1].replace('\\"', '"').replace("\\\\", "\\")
    if len(val) >= 2 and val[0] == "'" and val[-1] == "'":
        return val[1:-1].replace("''", "'")
    return val


def parse_frontmatter(text: str, rel_path: str) -> tuple[dict[str, Any], str]:
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        raise ValueError(f"{rel_path}: missing YAML frontmatter opening '---'")
    end_idx = None
    for i in range(1, len(lines)):
        if lines[i].strip() == "---":
            end_idx = i
            break
    if end_idx is None:
        raise ValueError(f"{rel_path}: missing YAML frontmatter closing '---'")

    meta: dict[str, Any] = {}
    current_list_key: str | None = None

    for idx, raw in enumerate(lines[1:end_idx], start=2):
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        if raw.startswith("  - ") or raw.startswith("- "):
            if current_list_key is None:
                raise ValueError(f"{rel_path}:{idx}: list item without parent key")
            item = raw.split("- ", 1)[1].strip()
            meta[current_list_key].append(unquote_yaml(item))
            continue

        if ":" not in raw:
            raise ValueError(f"{rel_path}:{idx}: malformed frontmatter line: {raw!r}")

        key, rest = raw.split(":", 1)
        key = key.strip()
        val = rest.strip()
        if val == "[]":
            meta[key] = []
            current_list_key = None
        elif val == "":
            meta[key] = []
            current_list_key = key
        elif val.startswith("[") and val.endswith("]"):
            inner = val[1:-1].strip()
            meta[key] = [unquote_yaml(x.strip()) for x in inner.split(",") if x.strip()]
            current_list_key = None
        else:
            meta[key] = unquote_yaml(val)
            current_list_key = None

    body = "\n".join(lines[end_idx + 1 :])
    return meta, body


def load_specs() -> list[SpecDoc]:
    specs: list[SpecDoc] = []
    if not os.path.isdir(SPECS_DIR):
        return specs

    for fn in sorted(os.listdir(SPECS_DIR)):
        m = SPEC_FILE_RE.match(fn)
        if not m:
            continue
        num = int(m.group(1))
        full = os.path.join(SPECS_DIR, fn)
        rel = os.path.relpath(full, ROOT).replace(os.sep, "/")
        with open(full, "r", encoding="utf-8") as f:
            text = f.read()
        meta, body = parse_frontmatter(text, rel)
        sections: set[str] = set()
        h2_titles: list[str] = []
        h3_titles: list[str] = []
        in_fence = False
        for line in body.splitlines():
            if line.strip().startswith("```"):
                in_fence = not in_fence
                continue
            if in_fence:
                continue
            hm = HEADING_NUM_RE.match(line)
            if hm:
                sections.add(hm.group(1))
            if line.startswith("## "):
                h2_titles.append(line[3:].strip())
            elif line.startswith("### "):
                h3_titles.append(line[4:].strip())
        specs.append(
            SpecDoc(
                num=num,
                filename=fn,
                rel_path=rel,
                meta=meta,
                body=body,
                sections=sections,
                h2_titles=h2_titles,
                h3_titles=h3_titles,
            )
        )
    return sorted(specs, key=lambda s: s.num)


def scan_citations() -> tuple[dict[int, dict[str, set[int]]], list[tuple[str, int, int, str | None]]]:
    """Scan repository for DCP-NNNN [§N.M] citations.

    Returns:
      - cite_map: num -> { rel_path -> {line_numbers} } (excluding docs/specs/ itself
        for self-references, except cross-spec references are excluded from file maps
        to mirror rfcs.yml cleanly while still validating all references).
      - all_refs: list of (rel_path, lineno, num, section_or_none) across every scanned file.
    """
    cite_map: dict[int, dict[str, set[int]]] = {}
    all_refs: list[tuple[str, int, int, str | None]] = []

    for sub in SCAN_DIRS:
        base = os.path.join(ROOT, sub)
        if not os.path.isdir(base):
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS)
            for fn in sorted(filenames):
                if not fn.endswith(SCAN_EXTS):
                    continue
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, ROOT).replace(os.sep, "/")
                if rel in (
                    "docs/specs/README.md",
                    "docs/specs/specs.yml",
                    "docs/specs/registry.yml",
                    "docs/specs/template.md",
                ):
                    continue
                try:
                    with open(full, "r", encoding="utf-8", errors="ignore") as f:
                        for lineno, line in enumerate(f, 1):
                            for m in DCP_CITE_RE.finditer(line):
                                num = int(m.group(1))
                                sec = m.group(2)
                                all_refs.append((rel, lineno, num, sec))
                                # Keep specs.yml focused on implementation/tests/other docs
                                # rather than listing a spec file citing itself.
                                if rel != f"docs/specs/dcp-{num:04d}.md":
                                    cite_map.setdefault(num, {}).setdefault(rel, set()).add(lineno)
                except OSError:
                    continue

    return cite_map, all_refs


def parse_headerdef_headers() -> list[str]:
    """Extract all non-test wire header names (lower-kebab-case) from headerdef.rs."""
    if not os.path.isfile(HEADERDEF_PATH):
        return []
    with open(HEADERDEF_PATH, "r", encoding="utf-8") as f:
        lines = f.readlines()

    in_enum = False
    skip_next_variant = False
    headers: list[str] = []

    for raw in lines:
        line = raw.strip()
        if line.startswith("pub enum HeaderDef"):
            in_enum = True
            continue
        if not in_enum:
            continue
        if line == "}":
            break
        if line.startswith("#[cfg(test)]"):
            skip_next_variant = True
            continue
        if not line or line.startswith("//") or line.startswith("#["):
            continue
        m = re.match(r"^([A-Za-z][A-Za-z0-9_]*)\s*,", line)
        if m:
            variant = m.group(1)
            if skip_next_variant:
                skip_next_variant = False
                continue
            # strum(serialize_all = "kebab_case") converts From_ -> "from"
            cleaned = variant.rstrip("_")
            kebab = re.sub(r"(?<!^)([A-Z])", r"-\1", cleaned).lower()
            headers.append(kebab)
    return headers


def yaml_quote(s: str) -> str:
    escaped = s.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def render_readme(specs: list[SpecDoc]) -> str:
    lines: list[str] = [
        "<!-- Auto-generated by tools/scripts/specs/spec-tool.py generate. Do not edit manually. -->",
        "",
        "# Delta Chat Protocol Specifications (DCP)",
        "",
        "Formal XEP-style protocol specifications for Delta Chat / `madcore`.",
        "Specs are sequentially numbered (`DCP-0001` .. `DCP-NNNN`), written in Markdown",
        "with RFC 2119 / RFC 8174 normative language, and bidirectionally verified against",
        "the Rust core (`src/`) and `docs/rfc/`.",
        "",
        f"- **Total Specifications:** {len(specs)}",
        "- **Process & Authoring Rules:** [DCP-0001](dcp-0001.md)",
        "- **Wire Header / Media Type / URI Registrar:** [DCP-0002](dcp-0002.md) & [registry.yml](registry.yml)",
        "- **Core Code Mapping:** [specs.yml](specs.yml) (mirrors [docs/rfc/rfcs.yml](../rfc/rfcs.yml))",
        "- **Authoring Template:** [template.md](template.md)",
        "",
        "```sh",
        "# Regenerate README.md, specs.yml, and registry.yml",
        "python3 tools/scripts/specs/spec-tool.py generate",
        "",
        "# Verify schema, numbering continuity, citations, and HeaderDef coverage",
        "python3 tools/scripts/specs/spec-tool.py verify",
        "",
        "# Scaffold the next sequential DCP specification",
        'python3 tools/scripts/specs/spec-tool.py new my-shortname "My Protocol Title" --category messaging',
        "```",
        "",
        "---",
        "",
        "## Numerical Index",
        "",
        "| ID | Short Name | Title | Category | Type | Status | Version |",
        "| :--- | :--- | :--- | :--- | :--- | :--- | :--- |",
    ]

    for sp in specs:
        lines.append(
            f"| [{sp.spec_id}]({sp.filename}) | `{sp.meta['shortname']}` | {sp.meta['title']} "
            f"| `{sp.meta['category']}` | {sp.meta['type']} | {sp.meta['status']} | `{sp.meta['version']}` |"
        )

    lines.extend(["", "---", "", "## Index by Category", ""])

    for cat in VALID_CATEGORIES:
        cat_specs = [sp for sp in specs if sp.meta.get("category") == cat]
        if not cat_specs:
            continue
        lines.append(f"### {CATEGORY_TITLES[cat]} (`{cat}`)")
        lines.append("")
        lines.append("| ID | Title | Status | Core Modules |")
        lines.append("| :--- | :--- | :--- | :--- |")
        for sp in cat_specs:
            mods = sp.meta.get("core_modules", [])
            mods_str = ", ".join(f"`{m}`" for m in mods[:3])
            if len(mods) > 3:
                mods_str += f" (+{len(mods) - 3} more)"
            if not mods_str:
                mods_str = "—"
            lines.append(
                f"| [{sp.spec_id}]({sp.filename}) | {sp.meta['title']} | {sp.meta['status']} | {mods_str} |"
            )
        lines.append("")

    if os.path.isdir(REFS_DIR):
        ref_files = sorted(f for f in os.listdir(REFS_DIR) if not f.startswith("."))
        if ref_files:
            lines.extend([
                "---",
                "",
                "## Offline External References",
                "",
                "Verbatim non-IETF reference snapshots archived alongside [docs/rfc/drafts/](../rfc/drafts/):",
                "",
            ])
            for rf in ref_files:
                lines.append(f"- [`{rf}`](references/{rf})")
            lines.append("")

    return "\n".join(lines)


def render_specs_yml(specs: list[SpecDoc], cite_map: dict[int, dict[str, set[int]]]) -> str:
    out = [
        "# Auto-generated by tools/scripts/specs/spec-tool.py generate",
        "# Maps each DCP specification to its metadata, core modules, and source references.",
        "",
        "specs:",
    ]

    for sp in specs:
        out.append(f"  - id: {sp.spec_id}")
        out.append(f"    shortname: {sp.meta['shortname']}")
        out.append(f"    title: {yaml_quote(sp.meta['title'])}")
        out.append(f"    file: {sp.rel_path}")
        out.append(f"    category: {sp.meta['category']}")
        out.append(f"    type: {yaml_quote(sp.meta['type'])}")
        out.append(f"    status: {sp.meta['status']}")
        out.append(f"    version: {yaml_quote(sp.meta['version'])}")
        out.append(f"    updated: {yaml_quote(sp.meta['updated'])}")

        for key in ("depends_on", "headers", "media_types", "uri_schemes", "imap_metadata", "core_modules"):
            vals = sp.meta.get(key, [])
            if not vals:
                out.append(f"    {key}: []")
            else:
                out.append(f"    {key}:")
                for v in vals:
                    out.append(f"      - {yaml_quote(v)}")

        refs = cite_map.get(sp.num, {})
        if not refs:
            out.append("    references: []")
        else:
            out.append("    references:")
            for rel_path in sorted(refs.keys()):
                lines_str = ", ".join(str(ln) for ln in sorted(refs[rel_path]))
                out.append(f"      - path: {rel_path}")
                out.append(f"        lines: [{lines_str}]")

    return "\n".join(out) + "\n"


def render_registry_yml(specs: list[SpecDoc], headerdef_headers: list[str]) -> str:
    headers_map: dict[str, list[str]] = {}
    media_map: dict[str, list[str]] = {}
    uri_map: dict[str, list[str]] = {}
    imap_meta_map: dict[str, list[str]] = {}

    for sp in specs:
        for h in sp.meta.get("headers", []):
            headers_map.setdefault(h.lower(), []).append(sp.spec_id)
        for mt in sp.meta.get("media_types", []):
            media_map.setdefault(mt.lower(), []).append(sp.spec_id)
        for u in sp.meta.get("uri_schemes", []):
            uri_map.setdefault(u.lower(), []).append(sp.spec_id)
        for k in sp.meta.get("imap_metadata", []):
            imap_meta_map.setdefault(k, []).append(sp.spec_id)

    for h in headerdef_headers:
        if h not in headers_map and h in STANDARD_HEADER_OWNERS:
            headers_map[h] = [STANDARD_HEADER_OWNERS[h]]

    out = [
        "# Auto-generated by tools/scripts/specs/spec-tool.py generate",
        "# Central DCP Protocol Registrar (see DCP-0002).",
        "",
        "headers:",
    ]
    for h in sorted(headers_map.keys()):
        owners = ", ".join(sorted(set(headers_map[h])))
        in_core = "true" if h in headerdef_headers else "false"
        out.append(f"  - name: {yaml_quote(h)}")
        out.append(f"    owners: [{', '.join(yaml_quote(x) for x in sorted(set(headers_map[h])))}]")
        out.append(f"    in_headerdef: {in_core}")

    out.append("")
    out.append("media_types:")
    for mt in sorted(media_map.keys()):
        out.append(f"  - type: {yaml_quote(mt)}")
        out.append(f"    owners: [{', '.join(yaml_quote(x) for x in sorted(set(media_map[mt])))}]")

    out.append("")
    out.append("uri_schemes:")
    for u in sorted(uri_map.keys()):
        out.append(f"  - scheme: {yaml_quote(u)}")
        out.append(f"    owners: [{', '.join(yaml_quote(x) for x in sorted(set(uri_map[u])))}]")

    out.append("")
    out.append("imap_metadata:")
    for k in sorted(imap_meta_map.keys()):
        out.append(f"  - key: {yaml_quote(k)}")
        out.append(f"    owners: [{', '.join(yaml_quote(x) for x in sorted(set(imap_meta_map[k])))}]")

    return "\n".join(out) + "\n"


def cmd_generate(_args: argparse.Namespace) -> int:
    specs = load_specs()
    cite_map, _ = scan_citations()
    headerdef_headers = parse_headerdef_headers()

    readme_txt = render_readme(specs)
    specs_yml_txt = render_specs_yml(specs, cite_map)
    registry_yml_txt = render_registry_yml(specs, headerdef_headers)

    with open(README_PATH, "w", encoding="utf-8") as f:
        f.write(readme_txt)
    with open(SPECS_YML_PATH, "w", encoding="utf-8") as f:
        f.write(specs_yml_txt)
    with open(REGISTRY_YML_PATH, "w", encoding="utf-8") as f:
        f.write(registry_yml_txt)

    total_refs = sum(len(v) for v in cite_map.values())
    print(
        f"Generated docs/specs/README.md, specs.yml, and registry.yml "
        f"({len(specs)} specs, {total_refs} file citations, {len(headerdef_headers)} HeaderDef entries)."
    )
    return 0


def cmd_verify(_args: argparse.Namespace) -> int:
    errors: list[str] = []
    specs = load_specs()
    if not specs:
        print("Spec verification FAILED: no dcp-NNNN.md files found in docs/specs/", file=sys.stderr)
        return 1

    by_num: dict[int, SpecDoc] = {}
    shortnames: dict[str, str] = {}
    claimed_headers: set[str] = set()

    # 1. Sequential numbering check (1..N with zero gaps)
    expected_nums = list(range(1, len(specs) + 1))
    actual_nums = [s.num for s in specs]
    if actual_nums != expected_nums:
        errors.append(
            f"Non-sequential DCP numbering: expected 0001..{len(specs):04d}, got "
            f"{[f'{n:04d}' for n in actual_nums]}"
        )

    for sp in specs:
        by_num[sp.num] = sp
        m = sp.meta

        # 2. Frontmatter schema checks
        for req_key in REQUIRED_FRONTMATTER_KEYS:
            if req_key not in m:
                errors.append(f"{sp.rel_path}: missing required frontmatter key '{req_key}'")

        expected_id = f"DCP-{sp.num:04d}"
        if m.get("id") != expected_id:
            errors.append(f"{sp.rel_path}: frontmatter id {m.get('id')!r} != {expected_id!r}")

        sn = m.get("shortname", "")
        if not isinstance(sn, str) or not SHORTNAME_RE.match(sn):
            errors.append(f"{sp.rel_path}: invalid shortname {sn!r}")
        elif sn in shortnames:
            errors.append(f"{sp.rel_path}: duplicate shortname {sn!r} (already in {shortnames[sn]})")
        else:
            shortnames[sn] = sp.rel_path

        if m.get("category") not in VALID_CATEGORIES:
            errors.append(f"{sp.rel_path}: invalid category {m.get('category')!r}")

        sp_type = m.get("type")
        sp_status = m.get("status")
        if sp_type not in VALID_TYPES:
            errors.append(f"{sp.rel_path}: invalid type {sp_type!r}")
        if sp_status not in VALID_STATUSES:
            errors.append(f"{sp.rel_path}: invalid status {sp_status!r}")
        if sp_type == "Standards Track" and sp_status == "Active":
            errors.append(f"{sp.rel_path}: Standards Track specs must not use status 'Active' (use Draft/Stable/Final)")
        if sp_type in ("Procedural", "Informational") and sp_status in ("Proposed", "Stable", "Final"):
            errors.append(f"{sp.rel_path}: {sp_type} specs should use status 'Active' (not {sp_status!r})")

        if not SEMVER_RE.match(str(m.get("version", ""))):
            errors.append(f"{sp.rel_path}: invalid SemVer version {m.get('version')!r}")
        for dk in ("created", "updated"):
            if not DATE_RE.match(str(m.get(dk, ""))):
                errors.append(f"{sp.rel_path}: invalid ISO date for '{dk}': {m.get(dk)!r}")

        for lk in LIST_KEYS:
            if lk in m and not isinstance(m[lk], list):
                errors.append(f"{sp.rel_path}: frontmatter key '{lk}' must be a YAML list")

        if not m.get("authors"):
            errors.append(f"{sp.rel_path}: 'authors' must not be empty")

        # 3. Core modules and external_specs existence checks
        for cm in m.get("core_modules", []):
            full_cm = os.path.join(ROOT, cm)
            if not os.path.exists(full_cm):
                errors.append(f"{sp.rel_path}: core_modules path does not exist: {cm}")

        for es in m.get("external_specs", []):
            if not es.startswith(("http://", "https://")):
                full_es = os.path.join(ROOT, es)
                if not os.path.exists(full_es):
                    errors.append(f"{sp.rel_path}: local external_specs path does not exist: {es}")

        for h in m.get("headers", []):
            claimed_headers.add(h.lower())

        # 4. Required XEP structural headings
        expected_h1 = f"# {expected_id}: {m.get('title', '')}"
        if expected_h1 not in sp.body:
            errors.append(f"{sp.rel_path}: missing exact H1 heading '{expected_h1}'")
        if "> **Abstract:**" not in sp.body:
            errors.append(f"{sp.rel_path}: missing '> **Abstract:**' block")
        if "RFC 2119" not in sp.body or "RFC 8174" not in sp.body:
            errors.append(f"{sp.rel_path}: must cite both RFC 2119 and RFC 8174 for conformance language")

        h2_lower = [t.lower() for t in sp.h2_titles]
        h3_lower = [t.lower() for t in sp.h3_titles]
        if not any(t.startswith("1. introduction") for t in h2_lower):
            errors.append(f"{sp.rel_path}: missing '## 1. Introduction'")
        if not any(t.startswith("2. requirements") for t in h2_lower):
            errors.append(f"{sp.rel_path}: missing '## 2. Requirements'")
        if not any("terminology" in t and "conformance" in t for t in h2_lower):
            errors.append(f"{sp.rel_path}: missing '## 3. Terminology & Conformance'")
        if sp_type == "Standards Track":
            if not any("security" in t for t in h2_lower):
                errors.append(f"{sp.rel_path}: Standards Track spec missing Security Considerations section")
            if not any("registry" in t for t in h2_lower):
                errors.append(f"{sp.rel_path}: Standards Track spec missing Registry Considerations section")
            if not any("conformance" in t and not t.startswith("3.") for t in h2_lower):
                errors.append(f"{sp.rel_path}: Standards Track spec missing Conformance & Test Vectors section")
        if "appendices" not in h2_lower:
            errors.append(f"{sp.rel_path}: missing '## Appendices'")
        for app_prefix in (
            "appendix a: document information",
            "appendix b: author information",
            "appendix c: legal notices",
            "appendix d: references",
            "appendix e: revision history",
        ):
            if not any(t.startswith(app_prefix) for t in h3_lower):
                errors.append(f"{sp.rel_path}: missing '### {app_prefix.title()}'")

    # 5. Dependency checks (DCP-NNNN must exist)
    for sp in specs:
        for dep in sp.meta.get("depends_on", []):
            dm = DCP_ID_RE.match(dep)
            if dm and int(dm.group(1)) not in by_num:
                errors.append(f"{sp.rel_path}: depends_on unknown spec {dep}")

    # 6. Verify all DCP-NNNN [§N.M] citations across the repository
    cite_map, all_refs = scan_citations()
    for rel, lineno, num, sec in all_refs:
        if num not in by_num:
            errors.append(f"{rel}:{lineno}: cites unknown specification DCP-{num:04d}")
        elif sec is not None and sec not in by_num[num].sections:
            errors.append(
                f"{rel}:{lineno}: cites DCP-{num:04d} §{sec}, but section {sec} does not exist "
                f"in {by_num[num].rel_path}"
            )

    # 7. HeaderDef coverage guard
    headerdef_headers = parse_headerdef_headers()
    for h in headerdef_headers:
        if h not in claimed_headers and h not in STANDARD_HEADER_OWNERS:
            errors.append(
                f"src/format/imf/headerdef.rs: wire header '{h}' is not registered in any DCP spec "
                f"or STANDARD_HEADER_OWNERS"
            )

    # 8. Generated files freshness check
    expected_outputs = {
        README_PATH: render_readme(specs),
        SPECS_YML_PATH: render_specs_yml(specs, cite_map),
        REGISTRY_YML_PATH: render_registry_yml(specs, headerdef_headers),
    }
    for path, expected in expected_outputs.items():
        rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
        if not os.path.isfile(path):
            errors.append(f"{rel}: missing generated file (run 'spec-tool.py generate')")
        else:
            with open(path, "r", encoding="utf-8") as f:
                actual = f.read()
            if actual != expected:
                errors.append(f"{rel}: out of date (run 'python3 tools/scripts/specs/spec-tool.py generate')")

    if errors:
        print(f"DCP spec verification FAILED ({len(errors)} error(s)):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"DCP spec verification passed: {len(specs)} sequential specs, "
        f"{len(all_refs)} citations, and {len(headerdef_headers)} HeaderDef entries verified."
    )
    return 0


def cmd_new(args: argparse.Namespace) -> int:
    if not SHORTNAME_RE.match(args.shortname):
        print(f"Invalid shortname '{args.shortname}' (use lowercase kebab-case)", file=sys.stderr)
        return 1
    if args.category not in VALID_CATEGORIES:
        print(f"Invalid category '{args.category}' (choose from {', '.join(VALID_CATEGORIES)})", file=sys.stderr)
        return 1
    if args.type not in VALID_TYPES:
        print(f"Invalid type '{args.type}' (choose from {', '.join(sorted(VALID_TYPES))})", file=sys.stderr)
        return 1

    specs = load_specs()
    next_num = (max((s.num for s in specs), default=0)) + 1
    spec_id = f"DCP-{next_num:04d}"
    out_path = os.path.join(SPECS_DIR, f"dcp-{next_num:04d}.md")
    today = datetime.date.today().isoformat()

    with open(TEMPLATE_PATH, "r", encoding="utf-8") as f:
        content = f.read()

    status = "Active" if args.type in ("Procedural", "Informational") else "Experimental"
    content = (
        content.replace("DCP-XXXX", spec_id)
        .replace("example-protocol", args.shortname)
        .replace("Example Protocol Specification", args.title)
        .replace("category: messaging", f"category: {args.category}")
        .replace("| **Category** | `messaging` |", f"| **Category** | `{args.category}` |")
        .replace("type: Standards Track", f"type: {args.type}")
        .replace("| **Type** | Standards Track |", f"| **Type** | {args.type} |")
        .replace("status: Experimental", f"status: {status}")
        .replace("Standards Track / Experimental", f"{args.type} / {status}")
        .replace("Status: Experimental (Standards Track)", f"Status: {status} ({args.type})")
        .replace("| **Status** | Experimental |", f"| **Status** | {status} |")
        .replace("YYYY-MM-DD", today)
    )

    with open(out_path, "w", encoding="utf-8") as f:
        f.write(content)

    print(f"Created {os.path.relpath(out_path, ROOT)} ({spec_id}: {args.title})")
    return 0


def cmd_list(_args: argparse.Namespace) -> int:
    specs = load_specs()
    print(f"{'ID':<10} {'SHORTNAME':<24} {'CATEGORY':<16} {'STATUS':<12} {'VER':<8} TITLE")
    print("-" * 105)
    for sp in specs:
        print(
            f"{sp.spec_id:<10} {sp.meta['shortname']:<24} {sp.meta['category']:<16} "
            f"{sp.meta['status']:<12} {sp.meta['version']:<8} {sp.meta['title']}"
        )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Delta Chat Protocol (DCP) specification tool")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("generate", help="Regenerate docs/specs/README.md, specs.yml, and registry.yml")
    sub.add_parser("verify", help="Validate all DCP specs, citations, HeaderDef coverage, and generated files")
    sub.add_parser("list", help="List all DCP specifications")

    p_new = sub.add_parser("new", help="Scaffold the next sequential DCP-NNNN specification")
    p_new.add_argument("shortname", help="Lowercase kebab-case shortname (e.g. my-protocol)")
    p_new.add_argument("title", help="Human-readable specification title")
    p_new.add_argument("--category", default="messaging", choices=VALID_CATEGORIES)
    p_new.add_argument("--type", default="Standards Track", choices=sorted(VALID_TYPES))

    args = parser.parse_args()
    if args.command == "generate":
        return cmd_generate(args)
    if args.command == "verify":
        return cmd_verify(args)
    if args.command == "new":
        return cmd_new(args)
    if args.command == "list":
        return cmd_list(args)
    return 1


if __name__ == "__main__":
    sys.exit(main())
