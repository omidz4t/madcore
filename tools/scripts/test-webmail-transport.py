#!/usr/bin/env python3
"""Exercise the compiled Madcore RPC server against a disposable local Madmail relay."""

import argparse
import asyncio
import json
import os
from pathlib import Path
import secrets
import socket
import ssl
import subprocess
import tempfile
import urllib.request


class RpcError(RuntimeError):
    pass


class Core:
    async def start(self, binary, root):
        self.process = await asyncio.create_subprocess_exec(
            binary,
            env={**os.environ, "DC_ACCOUNTS_PATH": str(root / "accounts")},
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
        )
        self.sequence = 0
        self.pending = {}
        self.reader = asyncio.create_task(self.read())

    async def read(self):
        async for line in self.process.stdout:
            response = json.loads(line)
            waiting = self.pending.pop(response.get("id"), None)
            if waiting is not None and not waiting.done():
                if "error" in response:
                    waiting.set_exception(RpcError(response["error"]["message"]))
                else:
                    waiting.set_result(response["result"])

    async def call(self, method, *params):
        self.sequence += 1
        identifier = self.sequence
        future = asyncio.get_running_loop().create_future()
        self.pending[identifier] = future
        self.process.stdin.write(
            (json.dumps(dict(jsonrpc="2.0", id=identifier, method=method, params=params)) + "\n").encode()
        )
        await self.process.stdin.drain()
        return await asyncio.wait_for(future, 50)

    async def event(self, account, kind, predicate=lambda _: True):
        while True:
            result = await self.call("get_next_event")
            event = result["event"]
            if result["contextId"] == account and event["kind"] == kind and predicate(event):
                return event

    async def receive(self, account, text):
        # A first message after SecureJoin can arrive as already noticed.
        # Assert persisted message content, independently of notification policy.
        for _ in range(120):
            chats = await self.call("get_chatlist_entries", account, None, None, None)
            for chat in chats:
                messages = await self.call("get_message_ids", account, chat, False, False)
                for message in reversed(messages):
                    msg = await self.call("get_message", account, message)
                    if msg["text"] == text:
                        assert msg["showPadlock"], "Expected an encrypted message"
                        return msg
            await asyncio.sleep(0.25)
        raise AssertionError(f"Did not receive {text!r}")

    async def rejected(self, account, params, reason):
        try:
            await self.call("add_or_update_transport", account, params)
        except RpcError as error:
            assert reason in str(error), f"Expected {reason!r}: {error}"
        else:
            raise AssertionError(f"Expected transport configuration to reject {reason}")

    async def close(self):
        self.process.stdin.close()
        await asyncio.wait_for(self.process.wait(), 10)
        await self.reader


def port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


async def simulate_network(mode, cert, key, relay_port, observed):
    """Interrupt only long polls and optionally withhold the stream on loopback."""
    server_tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    server_tls.load_cert_chain(cert, key)
    client_tls = ssl.create_default_context(cafile=str(cert))

    async def proxy(reader, writer):
        upstream = None
        try:
            headers = await reader.readuntil(b"\r\n\r\n")
            request = headers.split(b"\r\n", 1)[0]
            if b"/webimap/messages?" in request and b"wait=25 " in request:
                observed.add("long-poll")
                writer.write(b"HTTP/1.1 504 Gateway Timeout\r\nContent-Length: 0\r\n\r\n")
                await writer.drain()
                return
            streaming = request.startswith(b"GET /webimap/stream?")
            if streaming:
                observed.add("stream")
                if mode == "interrupted":
                    writer.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                                 b"Content-Length: 3\r\n\r\n\n1")
                    await writer.drain()
                    return
                if mode == "buffered":
                    await asyncio.wait_for(reader.read(1), 20)
                    return
            if b"/webimap/messages?" in request and b"wait=0 " in request and "stream" in observed:
                observed.add("resync")
            incoming, upstream = await asyncio.open_connection("127.0.0.1", relay_port, ssl=client_tls)
            upstream.write(headers[:-2] + b"Connection: close\r\n\r\n")
            for line in headers.split(b"\r\n"):
                if line.lower().startswith(b"content-length:"):
                    upstream.write(await reader.readexactly(int(line.split(b":", 1)[1])))
            await upstream.drain()
            previous = b""
            while data := await incoming.read(65536):
                if streaming and b"1\n" in previous + data:
                    observed.add("hint")
                previous = data[-1:]
                writer.write(data)
                await writer.drain()
                if writer.is_closing():
                    break
        except (ConnectionError, asyncio.IncompleteReadError, TimeoutError):
            pass
        finally:
            writer.close()
            if upstream:
                upstream.close()

    return await asyncio.start_server(proxy, "127.0.0.1", 0, ssl=server_tls)


async def test(core_binary, madmail_binary, work, network=None):
    https_port, smtp_port, imap_port = port(), port(), port()
    cert, key = work / "relay.crt", work / "relay.key"
    subprocess.run(
        [
            "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
            "-nodes", "-keyout", key, "-out", cert, "-days", "1",
            "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
        ],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    config = work / "madmail.conf"
    config.write_text(
        f"hostname mail.localdomain\nprimary_domain mail.localdomain\ntls file {cert} {key}\n"
        f"smtp tcp://127.0.0.1:{smtp_port} {{ }}\nimap tls://127.0.0.1:{imap_port} {{ }}\n"
        f"chatmail tls://127.0.0.1:{https_port} {{ }}\n"
    )
    command = [madmail_binary, "--state-dir", work / "state", "--config", config]
    credentials = {name: secrets.token_urlsafe(24) for name in ("alice", "bob")}

    def control(*args):
        subprocess.run([*command, *args], check=True, stdout=subprocess.DEVNULL)

    log = (work / "madmail.log").open("wb")
    relay = subprocess.Popen([*command, "run"], stdout=log, stderr=log)
    core = Core()
    proxy = None
    observed = set()
    try:
        for _ in range(200):
            try:
                with socket.create_connection(("127.0.0.1", https_port), timeout=0.1):
                    break
            except OSError:
                if relay.poll() is not None:
                    raise RuntimeError((work / "madmail.log").read_text())
                await asyncio.sleep(0.1)
        else:
            raise RuntimeError("Madmail did not listen on HTTPS")

        for service in ("webimap", "websmtp"):
            control(service, "enable")
        for name, password in credentials.items():
            control("accounts", "create", "-p", password, f"{name}@mail.localdomain")
        relay.terminate()
        relay.wait(timeout=10)
        relay = subprocess.Popen([*command, "run"], stdout=log, stderr=log)

        opener = urllib.request.build_opener(
            urllib.request.ProxyHandler({}),
            urllib.request.HTTPSHandler(context=ssl.create_default_context(cafile=str(cert))),
        )

        def relay_mail(name):
            request = urllib.request.Request(
                f"https://127.0.0.1:{https_port}/webimap/messages",
                headers={"X-Email": f"{name}@mail.localdomain", "X-Password": credentials[name]},
            )
            with opener.open(request, timeout=5) as response:
                return json.load(response)

        for _ in range(200):
            try:
                relay_mail("alice")
                break
            except OSError:
                await asyncio.sleep(0.1)
        else:
            raise RuntimeError("Madmail did not authenticate the test account")

        imap_port = https_port
        if network:
            proxy = await simulate_network(network, cert, key, https_port, observed)
            imap_port = proxy.sockets[0].getsockname()[1]
        await core.start(core_binary, work)

        def params(name):
            return dict(
                addr=f"{name}@mail.localdomain", password=credentials[name],
                imapServer="127.0.0.1", imapPort=imap_port, imapSecurity="web",
                smtpServer="127.0.0.1", smtpPort=https_port, smtpSecurity="web",
                certificateChecks="acceptInvalidCertificates",
            )

        invalid = await core.call("add_account")
        await core.rejected(invalid, dict(params("alice"), password="incorrect"), "401")
        # This certificate is deliberately private to the lab and not publicly trusted.
        await core.rejected(invalid, dict(params("alice"), certificateChecks="strict"), "certificate")
        control("websmtp", "disable")
        await core.rejected(invalid, params("alice"), "404")
        control("websmtp", "enable")
        control("webimap", "disable")
        await core.rejected(invalid, params("alice"), "404")
        control("webimap", "enable")
        print("Rejected invalid credentials, untrusted TLS in strict mode, and either disabled API", flush=True)

        alice, bob = [await core.call("add_account") for _ in credentials]
        for account, name in zip((alice, bob), credentials):
            await core.call("set_config", account, "autorelay", "0")
            await core.call("add_or_update_transport", account, params(name))
            configured, = await core.call("list_transports", account)
            assert configured["imapSecurity"] == configured["smtpSecurity"] == "web"
            await core.call("start_io", account)

        invite = await core.call("get_chat_securejoin_qr_code", alice, None)
        confirmed = asyncio.create_task(
            core.event(bob, "SecurejoinJoinerProgress", lambda event: event["progress"] == 1000)
        )
        bob_chat = await core.call("secure_join", bob, invite)
        await confirmed
        print("SecureJoin completed over the Web transports", flush=True)

        await core.call("send_msg", bob, bob_chat, {"text": "Encrypted over HTTPS → Alice"})
        incoming = await core.receive(alice, "Encrypted over HTTPS → Alice")
        alice_chat = incoming["chatId"]
        print("Received and decrypted Bob’s message through WebIMAP", flush=True)

        await core.call("stop_io", bob)
        previous_uids = {item["uid"] for item in relay_mail("bob")}
        attachment = work / "sample.bin"
        attachment.write_bytes(bytes(range(256)))
        await core.call("send_msg", alice, alice_chat, {"text": "Encrypted offline attachment", "file": str(attachment)})
        for _ in range(100):
            delivered_uids = {item["uid"] for item in relay_mail("bob")} - previous_uids
            if delivered_uids:
                break
            await asyncio.sleep(0.2)
        else:
            raise AssertionError("WebSMTP did not submit the attachment while Bob was offline")

        await core.call("start_io", bob)
        received = await core.receive(bob, "Encrypted offline attachment")
        assert Path(received["file"]).read_bytes() == attachment.read_bytes()
        print("Received and decrypted Alice’s offline binary attachment after restarting I/O", flush=True)

        await core.call("delete_messages", bob, [received["id"]])
        for _ in range(100):
            if delivered_uids.isdisjoint(item["uid"] for item in relay_mail("bob")):
                break
            await asyncio.sleep(0.2)
        else:
            raise AssertionError("Madcore did not delete the message from the relay")
        print("Verified deletion through WebIMAP", flush=True)
        if network:
            assert {"long-poll", "stream", "resync"} <= observed, observed
            if network == "stream":
                assert "hint" in observed, observed
            print(f"Verified {network} fallback", flush=True)
    finally:
        try:
            if hasattr(core, "process"):
                await core.close()
        finally:
            if proxy:
                proxy.close()
                await proxy.wait_closed()
            relay.terminate()
            relay.wait(timeout=10)
            log.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("madmail", type=Path)
    parser.add_argument("madcore_rpc", type=Path)
    parser.add_argument("--network", choices=["stream", "buffered", "interrupted", "legacy"],
                        help="simulate failed long polls and select the stream response")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="madcore-webmail-") as directory:
        asyncio.run(asyncio.wait_for(
            test(args.madcore_rpc.resolve(), args.madmail.resolve(), Path(directory), args.network), 220,
        ))


if __name__ == "__main__":
    main()
