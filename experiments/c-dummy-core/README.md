# `c-dummy-core` — ISO C11 DCP Core & Real Experimental C JSON-RPC Server

This experiment contains two clean layers built from the same modular C11 codebase:

1. **Strict ISO C11 standard-library-only DCP library & CLI (`build/dcp_dummy_cli`, `build/dcp_tests`)**
   - Compiles with `-std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wstrict-prototypes`, linking only `-lm`.
   - Implements the wire formats, headers, schemas, state machines, QR SVG encoder, and algorithms of all 30 Delta Chat Protocol specifications (`DCP-0001` through `DCP-0030`), including exact `DCP-0029` OKLCh RGB parity with `colorutils-rs 0.8.0`.
2. **Real Experimental C JSON-RPC 2.0 Core (`build/dcp_rpc_server` / released as `deltachat-rpc-server-*`)**
   - Layers real **RFC 4880 / RFC 6637 / RFC 9580 OpenPGP** (Ed25519Legacy + Curve25519Legacy keygen, v6 SKESK + v2 SEIPD AES-128-OCB, v6 PKESK + v2 SEIPD, v3 PKESK + v1 SEIPD fallback, Ed25519 signature verification, ZLIB/ZIP compression via OpenSSL `libcrypto` + `zlib`), real **TLS 1.2/1.3 IMAPS / SMTPS / HTTPS** networking, persistent multi-account storage (`DC_ACCOUNTS_PATH`), real ISO/IEC 18004 QR Code SVG generation, WebXDC ZIP/status updates, vCard 4.0 support, background IMAP polling, bidirectional SecureJoin v3 (both joiner & inviter), and a multi-threaded Delta Chat JSON-RPC 2.0 stdio server.
   - **Experimental — not security audited.** Designed for protocol verification and interoperability testing, including direct use inside [DeltaGram](https://github.com/omidz4t/deltagram).

## Build & Full Test Suite

```sh
# Build all binaries (dcp_dummy_cli, dcp_tests, dcp_rpc_server) and run all local suites:
#   - 20 pure ISO C11 DCP-0001..0030 tests (normal + ASan/UBSan)
#   - 5 real OpenPGP + QR SVG tests
#   - 7 comprehensive JSON-RPC 2.0 suites (DeltaGram smoke test, restart persistence,
#     concurrent get_next_event, P2P, Groups, Broadcasts, vCards, WebXDC, blobs)
make -C experiments/c-dummy-core clean all test-all

# Run the standalone in-memory Alice <-> Bob CLI demo
./experiments/c-dummy-core/build/dcp_dummy_cli

# Optional live bidirectional interop test against Rust madcore on nine.testrun.org
python3 experiments/c-dummy-core/tests/test_live_rust_interop.py
```

## Testing with DeltaGram

The released `deltachat-rpc-server-*` binaries are directly compatible with [DeltaGram](https://github.com/omidz4t/deltagram):

- **Via DeltaGram UI:** Open **Settings → Core Engine**, pick the `c-core-*` experimental release from `omidz4t/madcore`, and DeltaGram will download, verify `SHA256SUMS`, run `get_system_info`, and switch to it.
- **Locally from source:**
  ```sh
  DELTA_TEL_RPC="$PWD/experiments/c-dummy-core/build/dcp_rpc_server" deltagram
  ```

## Module Layout

| File | Layer | Responsibility |
| :--- | :--- | :--- |
| `dcp_types.h` / `dcp_util.c` | Pure C11 | Status codes, constants, PRNG, growable buffer, rate limiter, sanitizers, percent-codec, UTC dates, IDs |
| `dcp_crypto.h` / `dcp_crypto.c` | Pure C11 | SHA-1, SHA-256, Base64, Base32, RFC 2047 B-codec, dummy OpenPGP envelopes |
| `dcp_json.h` / `dcp_json.c` | Pure C11 | Minimal recursive-descent JSON DOM parser and escaping serializer |
| `dcp_color.h` / `dcp_color.c` | Pure C11 | `DCP-0029` OKLCh consistent colors matching `colorutils-rs 0.8.0` bit-for-bit |
| `dcp_headers.h` / `dcp_headers.c` | Pure C11 | `DCP-0002` 66-entry `HeaderDef` registry, `is_hidden`, `is_protected`, `HP-Outer`, `Chat-Content` tokens |
| `dcp_imf.h` / `dcp_imf.c` | Pure C11 | `DCP-0003`–`0005`, `DCP-0009` Autocrypt, Gossip, Protected Headers, IMF/MIME, `dehtml` |
| `dcp_qr.h` / `dcp_qr.c` | Pure C11 | `DCP-0008` ordered 14-scheme URI/QR parser + `DCP-0006` v3 & `DCP-0023` `DCBACKUP5:` formatters |
| `dcp_qr_svg.h` / `dcp_qr_svg.c` | Pure C11 | ISO/IEC 18004 QR Code (ECC Level L, Versions 1–15) SVG generator |
| `dcp_securejoin.h` / `dcp_securejoin.c` | Pure C11 | `DCP-0006` SecureJoin v2 & v3 handshake messages, shortcut & anti-forwarding checks |
| `dcp_keyupdate.h` / `dcp_keyupdate.c` | Pure C11 | `DCP-0007` `relays@chatmail.at` baseline, eligibility filtering, 200-recipient chunking |
| `dcp_transport.h` / `dcp_transport.c` | Pure C11 | `DCP-0010` IMAP/SMTP, `DCP-0011` Autoconfig XML/`DCACCOUNT:`, `DCP-0012` Proxy/TLS policy |
| `dcp_messaging.h` / `dcp_messaging.c` | Pure C11 | `DCP-0013`–`0021`, `DCP-0030` Group CRDT, Broadcasts, Edit/Delete, Reactions, MDNs, Ephemeral, vCard, Freshness |
| `dcp_account.h` / `dcp_account.c` | Pure C11 | `DCP-0022` Sync JSON, `DCP-0023` POSIX USTAR tar backup framing, `DCP-0024` Push/AppVersions/Stats |
| `dcp_extensions.h` / `dcp_extensions.c` | Pure C11 | `DCP-0025` WebXDC stored ZIP + updates, `DCP-0026` Peer Channels, `DCP-0027` Calls, `DCP-0028` KML 2.2 |
| `dcp_core.h` / `dcp_core.c` | Pure C11 | High-level `dcp_core_t` & `dcp_bus_t` in-memory core engine + `src/main_cli.c` |
| `dcp_openpgp.h` / `dcp_openpgp.c` | Real Core | Real RFC 4880/6637/9580 OpenPGP (Ed25519, X25519, v6 SKESK/PKESK, v2/v1 SEIPD, ZLIB/ZIP) |
| `dcp_net.h` / `dcp_net.c` | Real Core | Real POSIX TCP + OpenSSL TLS 1.2/1.3 IMAPS, SMTPS, STARTTLS, and HTTPS client |
| `dcp_jsonrpc.h` / `dcp_rpc_*.c` / `dcp_jsonrpc.c` / `main_rpc.c` | Real Core | Persistent, multi-account, multi-threaded Delta Chat JSON-RPC 2.0 stdio server |
