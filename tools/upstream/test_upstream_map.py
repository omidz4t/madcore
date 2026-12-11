#!/usr/bin/env python3
"""Unit and integration tests for tools/upstream/upstream-map.py and file-map.json."""

from __future__ import annotations

import importlib.util
import io
import json
import shutil
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

UPSTREAM_DIR = Path(__file__).resolve().parent
CLI_PATH = UPSTREAM_DIR / "upstream-map.py"
MAP_PATH = UPSTREAM_DIR / "file-map.json"


def _load_cli_module():
    spec = importlib.util.spec_from_file_location("upstream_map_cli", CLI_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


cli = _load_cli_module()


class UpstreamMapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.data = cli.load_map(MAP_PATH)
        cls.mapper = cli.FileMapper(cls.data, repo_root=cli.REPO_ROOT)

    def _run_cli(self, argv: list[str], stdin_text: str | None = None) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        old_stdin = cli.sys.stdin
        try:
            if stdin_text is not None:
                cli.sys.stdin = io.StringIO(stdin_text)
            with redirect_stdout(out), redirect_stderr(err):
                code = cli.main(argv)
        finally:
            cli.sys.stdin = old_stdin
        return code, out.getvalue(), err.getvalue()

    def test_verify_full_repo_coverage(self) -> None:
        code, out, err = self._run_cli(["verify", "--json"])
        self.assertEqual(code, 0, f"verify failed: out={out} err={err}")
        payload = json.loads(out)
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["errors"], [])
        self.assertGreaterEqual(payload["stats"].get("madcore_checked_files", 0), 900)
        if "upstream_synced_files" in payload["stats"]:
            self.assertGreaterEqual(payload["stats"]["upstream_synced_files"], 500)

    def test_forward_exact_and_inline_tests(self) -> None:
        res = self.mapper.map_upstream("a/src/accounts.rs")
        self.assertEqual(res["kind"], "exact")
        self.assertEqual(res["madcore"], "src/account/accounts.rs")
        self.assertEqual(res["spec"], "src/account/accounts.spec.rs")
        self.assertTrue(res["inline_tests_extracted"])

        res_dns = self.mapper.map_upstream("./src/net/dns.rs")
        self.assertEqual(res_dns["kind"], "exact")
        self.assertEqual(res_dns["madcore"], "src/net/dns.rs")
        self.assertEqual(res_dns["spec"], "src/net/dns.spec.rs")
        self.assertTrue(res_dns["inline_tests_extracted"])

        res_mig = self.mapper.map_upstream("src/sql/migrations.rs")
        self.assertEqual(res_mig["kind"], "split")
        self.assertIn("src/storage/sql/migrations/mod.rs", res_mig["madcore_paths"])
        self.assertIn("src/storage/sql/migrations/key_contacts.rs", res_mig["madcore_paths"])
        self.assertTrue(len(res_mig["warnings"]) == 1)
        self.assertIn("v171", res_mig["warnings"][0]["warning"])

    def test_forward_split_files(self) -> None:
        chat = self.mapper.map_upstream("src/chat.rs")
        self.assertEqual(chat["kind"], "split")
        self.assertEqual(len(chat["targets"]), 8)
        self.assertIn("src/messaging/chat/group.rs", chat["madcore_paths"])

        recv = self.mapper.map_upstream("src/receive_imf.rs")
        self.assertEqual(recv["kind"], "split")
        self.assertEqual(len(recv["targets"]), 6)
        self.assertIn("src/format/imf/receive/parts.rs", recv["madcore_paths"])

        bindings = self.mapper.map_upstream("deltachat-jsonrpc-bindings/Cargo.toml")
        self.assertEqual(bindings["kind"], "split")
        self.assertEqual(
            bindings["madcore_paths"],
            ["sdk/typescript/Cargo.toml", "sdk/qt/Cargo.toml"],
        )

    def test_forward_prefix_wiki_removed_unchanged(self) -> None:
        p1 = self.mapper.map_upstream("deltachat-jsonrpc/src/api.rs")
        self.assertEqual(p1["kind"], "prefix")
        self.assertEqual(p1["madcore"], "crates/deltachat-jsonrpc/src/api.rs")

        p2 = self.mapper.map_upstream("deltachat-jsonrpc-bindings/typescript/package.json")
        self.assertEqual(p2["kind"], "prefix")
        self.assertEqual(p2["madcore"], "sdk/typescript/package.json")

        p3 = self.mapper.map_upstream("test-data/message/foo.eml")
        self.assertEqual(p3["kind"], "prefix")
        self.assertEqual(p3["madcore"], "assets/test-data/message/foo.eml")

        w = self.mapper.map_upstream("CHANGELOG.md")
        self.assertEqual(w["kind"], "wiki")
        self.assertEqual(w["madcore"], "docs/wiki/Changelog.md")

        r = self.mapper.map_upstream(".npmignore")
        self.assertEqual(r["kind"], "removed")

        u = self.mapper.map_upstream("Cargo.toml")
        self.assertEqual(u["kind"], "unchanged")
        self.assertEqual(u["madcore"], "Cargo.toml")
        self.assertTrue(len(u["warnings"]) == 1)

    def test_reverse_mappings(self) -> None:
        self.assertEqual(
            self.mapper.reverse_map("src/messaging/chat/group.rs")["upstream"],
            "src/chat.rs",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/messaging/chat/group.rs")["kind"],
            "split_target",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/account/accounts.spec.rs")["kind"],
            "inline_tests_extracted",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/account/accounts.spec.rs")["upstream"],
            "src/accounts.rs",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/transport/email/imap/mod.spec.rs")["upstream"],
            "src/imap/imap_tests.rs",
        )
        self.assertEqual(
            self.mapper.reverse_map("tools/profiling/internals.rs")["upstream"],
            "src/internals_for_benches.rs",
        )
        self.assertEqual(
            self.mapper.reverse_map("sdk/qt/deltachat-jsonrpc/cffi_client.hpp")["upstream"],
            "deltachat-jsonrpc-bindings/qt/deltachat-jsonrpc/cffi_client.hpp",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/messaging/README.md")["kind"],
            "madcore_only",
        )
        self.assertEqual(
            self.mapper.reverse_map("src/messaging/mod.rs")["kind"],
            "madcore_only",
        )
        self.assertEqual(
            self.mapper.reverse_map("docs/guides/project-structure.md")["kind"],
            "madcore_only",
        )

    def test_locate_symbol_in_split_modules(self) -> None:
        code, out, _ = self._run_cli(["locate", "add_parts", "--file", "src/receive_imf.rs", "--json"])
        self.assertEqual(code, 0)
        payload = json.loads(out)
        paths = [m["path"] for m in payload["matches"]]
        self.assertIn("src/format/imf/receive/parts.rs", paths)

        code2, out2, _ = self._run_cli(["locate", "add_contact_to_chat", "--file", "src/chat.rs", "--json"])
        self.assertEqual(code2, 0)
        payload2 = json.loads(out2)
        paths2 = [m["path"] for m in payload2["matches"]]
        self.assertIn("src/messaging/chat/group.rs", paths2)

    def test_suggest_new_upstream_paths(self) -> None:
        s1 = self.mapper.suggest_new_upstream("src/imap/new_feature.rs")
        self.assertEqual(s1["suggested_madcore"], "src/transport/email/imap/new_feature.rs")
        self.assertEqual(s1["confidence"], "high")

        s2 = self.mapper.suggest_new_upstream("src/imap/new_feature_tests.rs")
        self.assertEqual(s2["suggested_madcore"], "src/transport/email/imap/new_feature.spec.rs")

        s3 = self.mapper.suggest_new_upstream("src/tests/new_e2e.rs")
        self.assertEqual(s3["suggested_madcore"], "tests/core/new_e2e.spec.rs")

        s4 = self.mapper.suggest_new_upstream("src/pgp_extra.rs")
        self.assertEqual(s4["suggested_madcore"], "src/security/pgp_extra.rs")

        s5 = self.mapper.suggest_new_upstream("deltachat-jsonrpc/src/api/extra.rs")
        self.assertEqual(s5["suggested_madcore"], "crates/deltachat-jsonrpc/src/api/extra.rs")
        self.assertEqual(s5["confidence"], "high")

    def test_rewrite_patch_stdin(self) -> None:
        sample_patch = (
            "diff --git a/src/mimeparser.rs b/src/mimeparser.rs\n"
            "index 1111111..2222222 100644\n"
            "--- a/src/mimeparser.rs\n"
            "+++ b/src/mimeparser.rs\n"
            "@@ -10,3 +10,4 @@ fn parse() {\n"
            " line1\n"
            "+line2\n"
            "diff --git a/src/chat.rs b/src/chat.rs\n"
            "index 3333333..4444444 100644\n"
            "--- a/src/chat.rs\n"
            "+++ b/src/chat.rs\n"
            "@@ -1,2 +1,3 @@ fn foo() {\n"
            " x\n"
            "+y\n"
            "diff --git a/test-data/message/new.eml b/test-data/message/new.eml\n"
            "new file mode 100644\n"
            "--- /dev/null\n"
            "+++ b/test-data/message/new.eml\n"
            "@@ -0,0 +1,1 @@\n"
            "+Subject: hi\n"
        )
        code, out, err = self._run_cli(["rewrite-patch", "--stdin"], stdin_text=sample_patch)
        self.assertEqual(code, 0)
        self.assertIn("diff --git a/src/format/imf/mimeparser.rs b/src/format/imf/mimeparser.rs", out)
        self.assertIn("diff --git a/assets/test-data/message/new.eml b/assets/test-data/message/new.eml", out)
        self.assertNotIn("src/chat.rs", out)
        self.assertIn("Skipped 1 file(s)", err)
        self.assertIn("[split] src/chat.rs", err)

    def test_status_and_list_json(self) -> None:
        code, out, _ = self._run_cli(["status", "--json"])
        self.assertEqual(code, 0)
        st = json.loads(out)
        self.assertEqual(st["upstream_repo"], "chatmail/core")
        self.assertEqual(st["stats"]["split_files"], 8)

        code2, out2, _ = self._run_cli(["list", "--kind", "prefix", "--markdown"])
        self.assertEqual(code2, 0)
        self.assertIn("| `test-data/` | `assets/test-data/` |", out2)

    def test_add_mapping_on_temp_copy(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_map = Path(tmp) / "file-map.json"
            shutil.copy2(MAP_PATH, tmp_map)
            code, _, err = self._run_cli(
                [
                    "--map",
                    str(tmp_map),
                    "add",
                    "src/brand_new.rs",
                    "src/security/brand_new.rs",
                    "--spec",
                    "src/security/brand_new.spec.rs",
                    "--inline-tests",
                    "--note",
                    "Added from upstream PR",
                    "--force",
                ]
            )
            self.assertEqual(code, 0, err)
            updated = cli.load_map(tmp_map)
            self.assertIn("src/brand_new.rs", updated["exact_files"])
            self.assertEqual(
                updated["exact_files"]["src/brand_new.rs"],
                {
                    "madcore": "src/security/brand_new.rs",
                    "spec": "src/security/brand_new.spec.rs",
                    "inline_tests_extracted": True,
                    "note": "Added from upstream PR",
                },
            )
            keys = list(updated["exact_files"].keys())
            self.assertEqual(keys, sorted(keys))

    def test_update_baseline_on_temp_copy(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_map = Path(tmp) / "file-map.json"
            shutil.copy2(MAP_PATH, tmp_map)
            fake_sha = "1" * 40
            code, _, err = self._run_cli(
                [
                    "--map",
                    str(tmp_map),
                    "update-baseline",
                    fake_sha,
                    "--date",
                    "2026-12-20",
                    "--note",
                    "Test sync",
                ]
            )
            self.assertEqual(code, 0, err)
            updated = cli.load_map(tmp_map)
            self.assertEqual(updated["upstream"]["last_synced_commit"], fake_sha)
            self.assertEqual(updated["upstream"]["last_synced_date"], "2026-12-20")
            self.assertEqual(updated["upstream"]["sync_history"][-1]["note"], "Test sync")

    def test_inspect_commit_and_commits_if_baseline_present(self) -> None:
        baseline = self.data["upstream"]["baseline_commit"]
        if not cli.git_object_exists(baseline, cli.REPO_ROOT):
            self.skipTest("Upstream baseline commit not present in shallow clone")

        code, out, err = self._run_cli(
            ["commits", "--from", f"{baseline}~3", "--to", baseline, "--json"]
        )
        self.assertEqual(code, 0, err)
        payload = json.loads(out)
        self.assertGreaterEqual(payload["count"], 1)

        # Inspect commit dbe7b6c2cb (touches src/qr_code_generator.rs code + inline mod tests)
        if cli.git_object_exists("dbe7b6c2cb", cli.REPO_ROOT):
            code2, out2, err2 = self._run_cli(["inspect-commit", "dbe7b6c2cb", "--json"])
            self.assertEqual(code2, 0, err2)
            insp = json.loads(out2)
            qr_files = [f for f in insp["files"] if f["upstream"] == "src/qr_code_generator.rs"]
            self.assertEqual(len(qr_files), 1)
            routes = {h.get("route") for h in qr_files[0]["hunks"]}
            self.assertIn("src/security/qr_code_generator.rs", routes)
            self.assertIn("src/security/qr_code_generator.spec.rs", routes)


if __name__ == "__main__":
    unittest.main()
