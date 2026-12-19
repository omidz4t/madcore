#!/usr/bin/env python3
"""Comprehensive JSON-RPC 2.0 test suite for the experimental C core (dcp_rpc_server).

Covers DeltaGram's SmokeTestCoreBinary, multi-account lifecycle, disk persistence
across restarts, concurrent get_next_event + RPC requests, Saved Messages, P2P,
Groups, Broadcast Channels, Edits, Reactions, Deletes, Drafts, Search, vCards,
QR SVG generation & parsing, WebXDC (deflate ZIP + status updates), and blobs.
"""
from __future__ import annotations

import base64
import json
import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
import zlib
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
RPC_BIN = Path(os.environ.get("DCP_RPC_BIN", str(HERE.parent / "build" / "dcp_rpc_server")))


def make_minimal_png() -> bytes:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress((b"\x00" + b"\x40\x90\xe0" * 16) * 16))
        + chunk(b"IEND", b"")
    )


def make_test_xdc(dest: Path, name: str = "Counter XDC") -> Path:
    with zipfile.ZipFile(dest, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("manifest.toml", f'name = "{name}"\nsource_code_url = "https://example.org/app"\n')
        zf.writestr("icon.png", make_minimal_png())
        zf.writestr("index.html", '<!DOCTYPE html><html><script src="webxdc.js"></script></html>')
    return dest


class RpcError(RuntimeError):
    pass


class RpcClient:
    def __init__(self, binary: Path, accounts_dir: Path) -> None:
        self.binary = binary
        self.accounts_dir = accounts_dir
        self.accounts_dir.mkdir(parents=True, exist_ok=True)
        self._proc: subprocess.Popen[str] | None = None
        self._lock = threading.Lock()
        self._next_id = 1
        self._pending: dict[int, queue.Queue[dict[str, Any]]] = {}
        self._stderr: list[str] = []

    def start(self) -> None:
        env = os.environ.copy()
        env.pop("LD_LIBRARY_PATH", None)
        env["DC_ACCOUNTS_PATH"] = str(self.accounts_dir)
        self._proc = subprocess.Popen(
            [str(self.binary)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
        )
        threading.Thread(target=self._read_stdout, daemon=True).start()
        threading.Thread(target=self._read_stderr, daemon=True).start()

    def _read_stdout(self) -> None:
        assert self._proc and self._proc.stdout
        for line in self._proc.stdout:
            line = line.strip()
            if not line:
                continue
            msg = json.loads(line)
            rid = msg.get("id")
            if rid is not None:
                with self._lock:
                    q = self._pending.pop(rid, None)
                if q is not None:
                    q.put(msg)

    def _read_stderr(self) -> None:
        assert self._proc and self._proc.stderr
        for line in self._proc.stderr:
            self._stderr.append(line.rstrip())

    def send_async(self, method: str, params: list[Any] | None = None) -> queue.Queue[dict[str, Any]]:
        assert self._proc and self._proc.stdin
        q: queue.Queue[dict[str, Any]] = queue.Queue()
        with self._lock:
            rid = self._next_id
            self._next_id += 1
            self._pending[rid] = q
            self._proc.stdin.write(json.dumps({
                "jsonrpc": "2.0",
                "id": rid,
                "method": method,
                "params": params or [],
            }) + "\n")
            self._proc.stdin.flush()
        return q

    def call(self, method: str, params: list[Any] | None = None, timeout: float = 10.0) -> Any:
        q = self.send_async(method, params)
        try:
            reply = q.get(timeout=timeout)
        except queue.Empty as exc:
            raise TimeoutError(f"RPC {method!r} timed out; stderr={self._stderr[-5:]}") from exc
        if "error" in reply:
            raise RpcError(f"{method}: {reply['error']}")
        return reply.get("result")

    def close(self) -> None:
        if not self._proc:
            return
        for s in (self._proc.stdin,):
            if s:
                try:
                    s.close()
                except OSError:
                    pass
        try:
            self._proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self._proc.terminate()
            self._proc.wait(timeout=5)
        for s in (self._proc.stdout, self._proc.stderr):
            if s:
                try:
                    s.close()
                except OSError:
                    pass
        self._proc = None


class TestDcpRpcFull(unittest.TestCase):
    def setUp(self) -> None:
        self.assertTrue(RPC_BIN.is_file(), f"RPC server binary missing: {RPC_BIN}")
        self._tmp = tempfile.TemporaryDirectory(prefix="dcp-rpc-test-")
        self.accounts_dir = Path(self._tmp.name) / "accounts"
        self.rpc = RpcClient(RPC_BIN, self.accounts_dir)
        self.rpc.start()

    def tearDown(self) -> None:
        self.rpc.close()
        self._tmp.cleanup()

    def _setup_offline_account(self, name: str = "Alice", email: str = "alice@example.org") -> int:
        acc = int(self.rpc.call("add_account"))
        self.rpc.call("set_config", [acc, "configured_addr", email])
        self.rpc.call("set_config", [acc, "displayname", name])
        return acc

    def test_01_version_and_deltagram_smoke_test(self) -> None:
        out = subprocess.check_output([str(RPC_BIN), "--version"], text=True).strip()
        self.assertIn("c-experimental", out)

        info = self.rpc.call("get_system_info")
        self.assertIsInstance(info, dict)
        self.assertTrue(info["deltachat_core_version"].startswith("v"))
        self.assertEqual(info["level"], "awesome")

    def test_02_multi_account_config_and_persistence_across_restart(self) -> None:
        a1 = self._setup_offline_account("Alice", "alice@example.org")
        a2 = self._setup_offline_account("Bob", "bob@example.org")
        self.assertEqual(self.rpc.call("get_all_account_ids"), [a1, a2])
        self.assertEqual(self.rpc.call("get_selected_account_id"), a1)

        self.rpc.call("select_account", [a2])
        self.assertEqual(self.rpc.call("get_selected_account_id"), a2)

        self.rpc.call("set_accounts_order", [[a2, a1]])
        self.assertEqual(self.rpc.call("get_all_account_ids"), [a2, a1])

        accs = self.rpc.call("get_all_accounts")
        self.assertEqual(len(accs), 2)
        self.assertEqual(accs[0]["kind"], "Configured")
        self.assertEqual(accs[0]["displayName"], "Bob")

        # UI config keys & batch get/set
        self.rpc.call("batch_set_config", [a1, {"ui.theme": "dark", "selfstatus": "Testing C11 core"}])
        got = self.rpc.call("batch_get_config", [a1, ["ui.theme", "selfstatus", "nonexistent"]])
        self.assertEqual(got["ui.theme"], "dark")
        self.assertEqual(got["selfstatus"], "Testing C11 core")
        self.assertIsNone(got["nonexistent"])
        self.assertIn("ui.theme", self.rpc.call("get_all_ui_config_keys", [a1]))

        # Saved messages + send message + get QR fingerprint before restart
        self_chat = self.rpc.call("create_chat_by_contact_id", [a1, 1])
        mid = self.rpc.call("send_msg", [a1, self_chat, {"text": "Persisted note"}])
        qr_before = self.rpc.call("get_chat_securejoin_qr_code", [a1, None])
        fpr_before = qr_before.split("#")[1].split("&")[0]

        # Restart the RPC server process completely!
        self.rpc.close()
        self.rpc = RpcClient(RPC_BIN, self.accounts_dir)
        self.rpc.start()

        self.assertEqual(self.rpc.call("get_all_account_ids"), [a2, a1])
        self.assertEqual(self.rpc.call("get_selected_account_id"), a2)
        self.assertTrue(self.rpc.call("is_configured", [a1]))
        self.assertEqual(self.rpc.call("get_config", [a1, "displayname"]), "Alice")
        self.assertEqual(self.rpc.call("get_message", [a1, mid])["text"], "Persisted note")
        qr_after = self.rpc.call("get_chat_securejoin_qr_code", [a1, None])
        fpr_after = qr_after.split("#")[1].split("&")[0]
        self.assertEqual(fpr_before, fpr_after, "OpenPGP key fingerprint must persist across restarts")

        self.rpc.call("remove_account", [a2])
        self.assertEqual(self.rpc.call("get_all_account_ids"), [a1])

    def test_03_concurrent_event_pump_does_not_deadlock(self) -> None:
        acc = self._setup_offline_account("Alice", "alice@example.org")
        # Drain initial events first
        batch = self.rpc.call("get_next_event_batch")
        self.assertGreaterEqual(len(batch), 1)

        # Start blocking get_next_event WHILE simultaneously calling send_msg!
        ev_q = self.rpc.send_async("get_next_event", [])
        time.sleep(0.05)
        self_chat = self.rpc.call("create_chat_by_contact_id", [acc, 1])
        mid = self.rpc.call("send_msg", [acc, self_chat, {"text": "Event trigger!"}])
        self.assertGreater(mid, 9)

        ev_reply = ev_q.get(timeout=5.0)
        self.assertIn("result", ev_reply)
        self.assertEqual(ev_reply["result"]["contextId"], acc)
        self.assertIn("kind", ev_reply["result"]["event"])

    def test_04_p2p_contacts_vcards_edits_reactions_drafts_search(self) -> None:
        acc = self._setup_offline_account("Alice", "alice@example.org")
        bob = self.rpc.call("create_contact", [acc, "bob@example.org", "Bob"])
        self.assertGreater(bob, 9)
        self.assertEqual(self.rpc.call("get_contact", [acc, bob])["displayName"], "Bob")
        self.rpc.call("change_contact_name", [acc, bob, "Bobby"])
        self.assertEqual(self.rpc.call("get_contact", [acc, bob])["displayName"], "Bobby")

        # get_contacts with DC_GCL_ADDRESS=4
        found = self.rpc.call("get_contacts", [acc, 4, "Bobby"])
        self.assertTrue(any(c["id"] == bob for c in found))

        # Block / unblock
        self.rpc.call("block_contact", [acc, bob])
        self.assertTrue(any(c["id"] == bob for c in self.rpc.call("get_blocked_contacts", [acc])))
        self.rpc.call("unblock_contact", [acc, bob])
        self.assertEqual(self.rpc.call("get_blocked_contacts", [acc]), [])

        # DM chat, messages, batch get_messages, edit, reaction, draft, search, delete
        dm = self.rpc.call("create_chat_by_contact_id", [acc, bob])
        self.assertEqual(self.rpc.call("get_chat_id_by_contact_id", [acc, bob]), dm)
        info = self.rpc.call("get_full_chat_by_id", [acc, dm])
        self.assertEqual(info["chatType"], "Single")
        self.assertEqual(info["name"], "Bobby")

        m1 = self.rpc.call("send_msg", [acc, dm, {"text": "Hey Bob!"}])
        batch = self.rpc.call("get_messages", [acc, [m1]])
        self.assertEqual(batch[str(m1)]["kind"], "message")
        self.assertEqual(batch[str(m1)]["text"], "Hey Bob!")

        self.rpc.call("send_edit_request", [acc, m1, "Hey Bob (edited)!"])
        m1_obj = self.rpc.call("get_message", [acc, m1])
        self.assertEqual(m1_obj["text"], "Hey Bob (edited)!")
        self.assertTrue(m1_obj["isEdited"])

        self.rpc.call("send_reaction", [acc, m1, ["👍"]])
        reacts = self.rpc.call("get_message_reactions", [acc, m1])
        self.assertEqual(reacts["reactions"][0]["emoji"], "👍")
        self.assertTrue(reacts["reactions"][0]["isFromSelf"])

        # Clear reaction
        self.rpc.call("send_reaction", [acc, m1, []])
        self.assertIsNone(self.rpc.call("get_message_reactions", [acc, m1]))

        # Drafts
        self.rpc.call("misc_set_draft", [acc, dm, "WIP draft", None, None, None, None])
        draft = self.rpc.call("get_draft", [acc, dm])
        self.assertEqual(draft["text"], "WIP draft")
        m2 = self.rpc.call("misc_send_draft", [acc, dm])
        self.assertEqual(self.rpc.call("get_message", [acc, m2])["text"], "WIP draft")
        self.assertIsNone(self.rpc.call("get_draft", [acc, dm]))

        # Search
        hits = self.rpc.call("search_messages", [acc, "edited", dm])
        self.assertIn(m1, hits)

        # Message info
        minfo = self.rpc.call("get_message_info", [acc, m1])
        self.assertTrue(minfo.startswith("Sent: "))

        # Delete
        self.rpc.call("delete_messages", [acc, [m2]])
        self.assertNotIn(m2, self.rpc.call("get_message_ids", [acc, dm, False, False]))

        # vCard roundtrip with embedded PHOTO
        card = self.rpc.call("make_vcard", [acc, [bob]])
        photo_b64 = base64.b64encode(make_minimal_png()).decode()
        card = card.replace("END:VCARD", f"PHOTO:data:image/jpeg;base64\\,{photo_b64}\r\nEND:VCARD")
        vcf_path = Path(self._tmp.name) / "bob.vcf"
        vcf_path.write_text(card)
        parsed = self.rpc.call("parse_vcard", [str(vcf_path)])
        self.assertEqual(parsed[0]["addr"], "bob@example.org")
        self.assertEqual(parsed[0]["profileImage"], photo_b64)

        dev_mid = self.rpc.call("add_device_message", [acc, "vcard-test", {"file": str(vcf_path), "viewtype": "Vcard"}])
        dev_msg = self.rpc.call("get_message", [acc, dev_mid])
        self.assertEqual(dev_msg["viewType"], "Vcard")
        self.assertEqual(dev_msg["vcardContact"]["addr"], "bob@example.org")
        imported = self.rpc.call("import_vcard", [acc, dev_msg["file"]])
        self.assertTrue(len(imported) >= 1)
        prof = self.rpc.call("get_contact", [acc, imported[0]])
        self.assertTrue(prof["profileImage"] and Path(prof["profileImage"]).is_file())

    def test_05_groups_broadcasts_qr_svg_and_chatlist(self) -> None:
        owner = self._setup_offline_account("Owner", "owner@example.org")
        reader = self._setup_offline_account("Reader", "reader@example.org")

        # Empty group creation + rename + description + avatar + members + leave
        grp = self.rpc.call("create_group_chat", [owner, "Empty Group", False])
        info = self.rpc.call("get_full_chat_by_id", [owner, grp])
        self.assertEqual(info["chatType"], "Group")
        self.assertIn(1, info["contactIds"])
        self.assertTrue(info["selfInGroup"])

        self.rpc.call("set_chat_name", [owner, grp, "Renamed Group"])
        self.rpc.call("set_chat_description", [owner, grp, "Group description"])
        self.assertEqual(self.rpc.call("get_chat_description", [owner, grp]), "Group description")

        img = Path(self._tmp.name) / "avatar.png"
        img.write_bytes(make_minimal_png())
        self.rpc.call("set_chat_profile_image", [owner, grp, str(img)])
        self.assertTrue(Path(self.rpc.call("get_full_chat_by_id", [owner, grp])["profileImage"]).is_file())

        bob = self.rpc.call("create_contact", [owner, "bob@example.org", "Bob"])
        self.rpc.call("add_contact_to_chat", [owner, grp, bob])
        self.assertIn(bob, self.rpc.call("get_chat_contacts", [owner, grp]))

        # Pinning & archiving chatlist behavior
        self.rpc.call("set_chat_visibility", [owner, grp, "Archived"])
        entries = self.rpc.call("get_chatlist_entries", [owner, 0, None, None])
        self.assertIn(6, entries)  # ArchiveLink
        items = self.rpc.call("get_chatlist_items_by_entries", [owner, entries])
        self.assertEqual(items["6"]["kind"], "ArchiveLink")
        archived_entries = self.rpc.call("get_chatlist_entries", [owner, 1, None, None])
        self.assertIn(grp, archived_entries)
        self.rpc.call("set_chat_visibility", [owner, grp, "Pinned"])
        normal_entries = self.rpc.call("get_chatlist_entries", [owner, 2, None, None])
        self.assertEqual(normal_entries[0], grp)
        self.assertEqual(self.rpc.call("get_chatlist_items_by_entries", [owner, [grp]])[str(grp)]["kind"], "ChatListItem")

        # Leave group
        self.rpc.call("remove_contact_from_chat", [owner, grp, 1])
        self.assertFalse(self.rpc.call("get_full_chat_by_id", [owner, grp])["selfInGroup"])

        # Broadcast channel
        ch = self.rpc.call("create_broadcast", [owner, "News Channel"])
        ch_info = self.rpc.call("get_full_chat_by_id", [owner, ch])
        self.assertEqual(ch_info["chatType"], "OutBroadcast")
        self.assertTrue(ch_info["canSend"])
        with self.assertRaises(RpcError):
            self.rpc.call("add_contact_to_chat", [owner, ch, bob])

        post = self.rpc.call("send_msg", [owner, ch, {"text": "Broadcast post #1"}])
        self.assertEqual(self.rpc.call("get_message_read_receipt_count", [owner, post]), 0)

        # Broadcast QR invite + real QR SVG (1-arg DeltaGram style AND 2-arg style)
        invite = self.rpc.call("get_chat_securejoin_qr_code", [owner, ch])
        self.assertTrue(invite.startswith("https://i.delta.chat/#"))
        self.assertIn("&b=News+Channel", invite)
        svg1 = self.rpc.call("create_qr_svg", [invite])
        svg2 = self.rpc.call("create_qr_svg", [owner, invite])
        self.assertIn("<svg", svg1)
        self.assertEqual(svg1, svg2)

        preview = self.rpc.call("check_qr", [reader, invite])
        self.assertEqual(preview["kind"], "askJoinBroadcast")
        self.assertEqual(preview["name"], "News Channel")

        sub = self.rpc.call("secure_join", [reader, invite])
        sub_info = self.rpc.call("get_full_chat_by_id", [reader, sub])
        self.assertEqual(sub_info["chatType"], "InBroadcast")
        self.assertFalse(sub_info["canSend"])

        # Mute / unmute
        self.rpc.call("set_chat_mute_duration", [reader, sub, {"kind": "Forever"}])
        self.assertTrue(self.rpc.call("is_chat_muted", [reader, sub]))
        self.rpc.call("set_chat_mute_duration", [reader, sub, {"kind": "NotMuted"}])
        self.assertFalse(self.rpc.call("is_chat_muted", [reader, sub]))

    def test_06_webxdc_deflate_zip_and_status_updates(self) -> None:
        acc = self._setup_offline_account("Alice", "alice@example.org")
        self_chat = self.rpc.call("create_chat_by_contact_id", [acc, 1])

        xdc = make_test_xdc(Path(self._tmp.name) / "counter.xdc", name="Counter XDC")
        mid = self.rpc.call("send_msg", [acc, self_chat, {"file": str(xdc), "viewtype": "Webxdc"}])
        msg = self.rpc.call("get_message", [acc, mid])
        self.assertEqual(msg["viewType"], "Webxdc")

        info = self.rpc.call("get_webxdc_info", [acc, mid])
        self.assertEqual(info["name"], "Counter XDC")
        self.assertEqual(info["icon"], "icon.png")
        self.assertEqual(info["sourceCodeUrl"], "https://example.org/app")

        idx_b64 = self.rpc.call("get_webxdc_blob", [acc, mid, "index.html"])
        self.assertIn("webxdc.js", base64.b64decode(idx_b64).decode("utf-8"))
        icon_b64 = self.rpc.call("get_webxdc_blob", [acc, mid, info["icon"]])
        self.assertTrue(base64.b64decode(icon_b64).startswith(b"\x89PNG"))

        self.rpc.call(
            "send_webxdc_status_update",
            [acc, mid, json.dumps({"payload": {"count": 1}, "summary": "Count: 1"}), "inc"],
        )
        updates = json.loads(self.rpc.call("get_webxdc_status_updates", [acc, mid, 0]))
        self.assertEqual(len(updates), 1)
        self.assertEqual(updates[0]["payload"]["count"], 1)
        self.assertEqual(self.rpc.call("get_webxdc_info", [acc, mid])["summary"], "Count: 1")
        self.rpc.call("leave_webxdc_realtime", [acc, mid])

    def test_07_transports_and_blobs(self) -> None:
        acc = int(self.rpc.call("add_account"))
        self.rpc.call("add_or_update_transport", [acc, {"addr": "t1@example.org", "password": "secret"}])
        self.assertTrue(self.rpc.call("is_configured", [acc]))
        trs = self.rpc.call("list_transports", [acc])
        self.assertEqual(len(trs), 1)
        self.assertEqual(trs[0]["addr"], "t1@example.org")
        with self.assertRaises(RpcError):
            self.rpc.call("delete_transport", [acc, "t1@example.org"])

        self.rpc.call("add_or_update_transport", [acc, {"addr": "t2@example.org", "password": "pw2"}])
        self.assertEqual(len(self.rpc.call("list_transports", [acc])), 2)
        self.rpc.call("delete_transport", [acc, "t2@example.org"])
        self.assertEqual(len(self.rpc.call("list_transports", [acc])), 1)

        src = Path(self._tmp.name) / "sample.txt"
        src.write_text("blob payload")
        copied = self.rpc.call("copy_to_blob_dir", [acc, str(src)])
        self.assertTrue(Path(copied).is_file())
        self.assertEqual(Path(copied).read_text(), "blob payload")
        self.assertTrue(Path(copied).parent.samefile(Path(self.rpc.call("get_blob_dir", [acc]))))

        self.rpc.call("start_io", [acc])
        self.assertEqual(self.rpc.call("get_connectivity", [acc]), 4000)
        self.assertIn("madcore C11", self.rpc.call("get_connectivity_html", [acc]))
        self.rpc.call("stop_io", [acc])


if __name__ == "__main__":
    unittest.main(verbosity=2)
