#!/usr/bin/env python3
"""Live end-to-end interoperability test between the experimental C core
(dcp_rpc_server) and real Rust madcore (deltachat-rpc-server) over nine.testrun.org.

Tests:
  1. C joins Rust via SecureJoin v3 QR -> C sends text, edit, and reaction -> Rust receives all.
  2. Rust sends text, edit, and reaction back to C -> C background IMAP poller decrypts and emits events.
  3. Rust joins C via C's SecureJoin v3 QR (inviter side in C!) -> Rust sends text -> C receives it.
"""
from __future__ import annotations

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
C_BIN = Path(os.environ.get("DCP_RPC_BIN", str(HERE.parent / "build" / "dcp_rpc_server")))
RUST_BIN = Path(os.environ.get("RUST_RPC_BIN", str(HERE.parents[2] / "target" / "release" / "deltachat-rpc-server")))


class RpcProc:
    def __init__(self, binary: Path, accounts_dir: Path, label: str) -> None:
        self.label = label
        env = os.environ.copy()
        env.pop("LD_LIBRARY_PATH", None)
        env["DC_ACCOUNTS_PATH"] = str(accounts_dir)
        env["RUST_LOG"] = "warn"
        self.proc = subprocess.Popen(
            [str(binary)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
        )
        self._lock = threading.Lock()
        self._seq = 0
        self._pending: dict[int, queue.Queue[dict[str, Any]]] = {}
        threading.Thread(target=self._pump_out, daemon=True).start()
        threading.Thread(target=self._pump_err, daemon=True).start()

    def _pump_out(self) -> None:
        assert self.proc.stdout
        for line in self.proc.stdout:
            line = line.strip()
            if not line:
                continue
            msg = json.loads(line)
            rid = msg.get("id")
            if rid is not None:
                with self._lock:
                    q = self._pending.pop(rid, None)
                if q:
                    q.put(msg)

    def _pump_err(self) -> None:
        assert self.proc.stderr
        for line in self.proc.stderr:
            if "[rpc]" in line or "WARN" in line or "ERROR" in line:
                print(f"[{self.label}] {line.rstrip()}", flush=True)

    def call(self, method: str, params: list[Any] | None = None, timeout: float = 45.0) -> Any:
        assert self.proc.stdin
        q: queue.Queue[dict[str, Any]] = queue.Queue()
        with self._lock:
            self._seq += 1
            rid = self._seq
            self._pending[rid] = q
            self.proc.stdin.write(json.dumps({
                "jsonrpc": "2.0",
                "id": rid,
                "method": method,
                "params": params or [],
            }) + "\n")
            self.proc.stdin.flush()
        reply = q.get(timeout=timeout)
        if "error" in reply:
            raise RuntimeError(f"[{self.label}] {method} error: {reply['error']}")
        return reply.get("result")

    def close(self) -> None:
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)


def wait_until(fn, timeout: float = 35.0, interval: float = 1.0, desc: str = "condition"):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        res = fn()
        if res:
            return res
        last = res
        time.sleep(interval)
    raise AssertionError(f"Timed out after {timeout}s waiting for {desc} (last={last})")


def main() -> int:
    assert C_BIN.is_file(), f"Missing C RPC binary: {C_BIN}"
    assert RUST_BIN.is_file(), f"Missing Rust RPC binary: {RUST_BIN}"

    with tempfile.TemporaryDirectory(prefix="dcp-live-interop-") as tmp:
        rust = RpcProc(RUST_BIN, Path(tmp) / "rust-acc", "RUST")
        ccore = RpcProc(C_BIN, Path(tmp) / "c-acc", "C-CORE")
        try:
            # 1. Onboard Rust Alice & C Bob on nine.testrun.org
            racc = rust.call("add_account")
            rust.call("add_transport_from_qr", [racc, "dcaccount:nine.testrun.org"])
            rust.call("set_config", [racc, "displayname", "Real Rust Alice"])
            rust.call("start_io", [racc])
            rust_qr = rust.call("get_chat_securejoin_qr_code", [racc, None])
            print(f"[TEST] Rust Alice QR ready", flush=True)

            cacc = ccore.call("add_account")
            ccore.call("init_transports", [cacc, "DCACCOUNT:nine.testrun.org"])
            ccore.call("set_config", [cacc, "displayname", "C11 Core Bob"])
            ccore.call("start_io", [cacc])
            c_addr = ccore.call("get_config", [cacc, "addr"])
            print(f"[TEST] C11 Bob onboarded: {c_addr}", flush=True)

            # 2. C joins Rust via SecureJoin v3
            c_chat = ccore.call("secure_join", [cacc, rust_qr])
            print(f"[TEST] C started secure_join -> chat_id={c_chat}", flush=True)

            # Wait for C to get peer's pubkey & confirmation
            def c_peer_verified() -> bool:
                ch = ccore.call("get_full_chat_by_id", [cacc, c_chat])
                if not ch["contactIds"]:
                    return False
                ct = ccore.call("get_contact", [cacc, ch["contactIds"][0]])
                return bool(ct["e2eeAvail"])

            wait_until(c_peer_verified, timeout=30.0, desc="C SecureJoin peer key")
            print("[TEST] PASS: C received peer key and completed SecureJoin v3", flush=True)

            # 3. C sends text, edit, reaction -> Rust receives all!
            c_msg_id = ccore.call("send_msg", [cacc, c_chat, {"text": "Hello Rust Alice from C11 Core!"}])

            def rust_got_text():
                for ch in rust.call("get_chatlist_entries", [racc, None, None, None]):
                    for mid in rust.call("get_message_ids", [racc, ch, False, False]):
                        m = rust.call("get_message", [racc, mid])
                        if m["text"] == "Hello Rust Alice from C11 Core!":
                            return (ch, mid)
                return None

            r_chat, r_msg_id = wait_until(rust_got_text, timeout=35.0, desc="Rust receiving C text")
            print(f"[TEST] PASS: Rust received encrypted text (chat={r_chat}, msg={r_msg_id})", flush=True)

            ccore.call("send_edit_request", [cacc, c_msg_id, "Hello Rust Alice (edited by C11)!"])
            wait_until(
                lambda: rust.call("get_message", [racc, r_msg_id])["text"] == "Hello Rust Alice (edited by C11)!",
                timeout=30.0,
                desc="Rust receiving C edit",
            )
            print("[TEST] PASS: Rust received encrypted edit from C", flush=True)

            ccore.call("send_reaction", [cacc, c_msg_id, ["🚀"]])
            wait_until(
                lambda: (rust.call("get_message_reactions", [racc, r_msg_id]) or {}).get("reactions"),
                timeout=30.0,
                desc="Rust receiving C reaction",
            )
            print("[TEST] PASS: Rust received encrypted reaction from C", flush=True)

            # 4. Rust sends text, edit, reaction BACK to C -> C receives via background IMAP poller!
            r_reply_id = rust.call("send_msg", [racc, r_chat, {"text": "Reply from Real Rust Alice!"}])

            def c_got_reply():
                for mid in ccore.call("get_message_ids", [cacc, c_chat, False, False]):
                    m = ccore.call("get_message", [cacc, mid])
                    if m["text"] == "Reply from Real Rust Alice!":
                        return mid
                return None

            c_recv_id = wait_until(c_got_reply, timeout=35.0, desc="C receiving Rust reply")
            print(f"[TEST] PASS: C received & decrypted Rust reply (msg={c_recv_id})", flush=True)

            rust.call("send_edit_request", [racc, r_reply_id, "Reply from Real Rust Alice (edited)!"])
            wait_until(
                lambda: ccore.call("get_message", [cacc, c_recv_id])["text"] == "Reply from Real Rust Alice (edited)!",
                timeout=30.0,
                desc="C receiving Rust edit",
            )
            print("[TEST] PASS: C received & applied Rust edit", flush=True)

            rust.call("send_reaction", [racc, r_reply_id, ["❤️"]])
            wait_until(
                lambda: (ccore.call("get_message_reactions", [cacc, c_recv_id]) or {}).get("reactions"),
                timeout=30.0,
                desc="C receiving Rust reaction",
            )
            print("[TEST] PASS: C received & applied Rust reaction", flush=True)

            # 5. Inviter-side SecureJoin v3 in C: create a second Rust account and scan C's QR!
            racc2 = rust.call("add_account")
            rust.call("add_transport_from_qr", [racc2, "dcaccount:nine.testrun.org"])
            rust.call("set_config", [racc2, "displayname", "Real Rust Carol"])
            rust.call("start_io", [racc2])

            c_qr = ccore.call("get_chat_securejoin_qr_code", [cacc, None])
            r2_chat = rust.call("secure_join", [racc2, c_qr])
            print(f"[TEST] Rust Carol scanned C's QR -> chat={r2_chat}", flush=True)

            def carol_has_c_key() -> bool:
                ch = rust.call("get_full_chat_by_id", [racc2, r2_chat])
                if not ch["contactIds"]:
                    return False
                ct = rust.call("get_contact", [racc2, ch["contactIds"][0]])
                return bool(ct["e2eeAvail"])

            wait_until(
                carol_has_c_key,
                timeout=35.0,
                desc="Rust Carol completing SecureJoin v3 against C inviter",
            )
            rust.call("send_msg", [racc2, r2_chat, {"text": "Hi C11 Inviter from Rust Carol!"}])

            def c_got_carol():
                for ch in ccore.call("get_chatlist_entries", [cacc, 2, None, None]):
                    for mid in ccore.call("get_message_ids", [cacc, ch, False, False]):
                        m = ccore.call("get_message", [cacc, mid])
                        if m["text"] == "Hi C11 Inviter from Rust Carol!":
                            return mid
                return None

            wait_until(c_got_carol, timeout=35.0, desc="C inviter receiving Carol message")
            print("[TEST] PASS: Inviter-side SecureJoin v3 + encrypted message from Rust Carol -> C!", flush=True)
            print("\n=== ALL LIVE RUST <-> C11 INTEROP TESTS PASSED ===", flush=True)
            return 0
        finally:
            rust.close()
            ccore.close()


if __name__ == "__main__":
    sys.exit(main())
