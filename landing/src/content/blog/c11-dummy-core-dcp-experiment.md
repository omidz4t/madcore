---
title: "Testing 30 Protocol Specs by Building an Experimental C11 Core (and Running It in DeltaGram)"
date: 2026-12-19
author: madcore Contributors
language: en
description: "How building a zero-dependency ISO C11 DCP core—and extending it into a real OpenPGP RFC 9580 + TLS IMAPS/SMTPS JSON-RPC server—uncovered 18 spec gaps and achieved live end-to-end messaging interoperable with Rust madcore and DeltaGram."
---

Formal protocol specs often read cleanly until someone tries to implement them from scratch in a different language with zero libraries to hide behind. To stress-test `madcore`'s 30 Delta Chat Protocol specifications (`DCP-0001` through `DCP-0030`), we ran an experiment inside `experiments/c-dummy-core/`: first build a strict **ISO C11 standard-library-only** core covering every spec, fix every gap we hit in `docs/specs/`, and then extend it with real OpenPGP RFC 9580, TLS IMAPS/SMTPS, and a persistent multi-threaded JSON-RPC 2.0 server you can plug straight into [DeltaGram](https://github.com/omidz4t/deltagram).

## The Prompt (and Why Each Constraint Matters)

Here is the original prompt that launched the experiment:

```text
/goal create a dummy core on the experiments folder
with c lang.
it must be fully compatible with all docs/specs
you can learn from the rust based one too.
do not using anything rather than the standard libs.
and if the specs lack something please add it
clean code
```

Every line of that prompt served a specific engineering purpose:

- **`/goal`** — signals an autonomous, thorough run that audits all 30 specs, implements every domain, runs full verification, and stops only when tests and checks pass.
- **`create a dummy core on the experiments folder with c lang`** — keeps the experiment isolated from the production Rust workspace (`src/`) while switching to a completely different language ecosystem so no Rust idioms, crates, or assumptions carry over silently.
- **`it must be fully compatible with all docs/specs`** — treats the full `DCP-0001`..`DCP-0030` suite (headers, media types, URI schemes, ABNF grammars, JSON/XML/KML/USTAR/ZIP schemas, state machines, and math formulas) as the contract.
- **`do not using anything rather than the standard libs`** — enforces strict ISO C11 (`-std=c11`, linking only `-lm`, zero POSIX sockets, zero SQLite, zero external crypto or JSON libraries) for the core library and CLI. This forces every codec (SHA-1, SHA-256, Base64, Base32, RFC 2047 B-encoding, JSON, ISO/IEC 18004 QR Code SVG, POSIX USTAR tar, stored ZIP, KML 2.2, OKLCh color math) to be written explicitly, making every hidden spec assumption impossible to ignore.
- **`you can learn from the rust based one too`** — lets us cross-check exact wire behavior against `madcore`'s Rust implementation in `src/` and its Cargo dependencies instead of guessing.
- **`if the specs lack something please add it`** — turns implementation friction directly into better specifications rather than silently patching around ambiguities in C.
- **`clean code`** — enforces modular headers, consistent `dcp_status_t` error handling, explicit memory ownership, strict compiler warnings treated as errors, and zero-leak AddressSanitizer/UBSan verification.

## Part 1: The Pure ISO C11 Core (`dcp_dummy_cli` & `dcp_tests`)

The pure C11 library compiles with:

```text
-std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow
-Wconversion -Wsign-conversion -Wstrict-prototypes
```

It includes **only** ISO C11 standard headers and links only `-lm`.

### Layered 15-Module Pure C11 Architecture

| Module | Coverage |
| :--- | :--- |
| `dcp_util` | Status codes, constants, deterministic PRNG, growable buffers, token-bucket rate limiter, `sanitize_bidi` / `sanitize_single_line`, percent-codec, UTC dates, IDs |
| `dcp_crypto` | SHA-1, SHA-256, Base64 (standard & URL-safe), Base32, RFC 2047 B-codec, Autocrypt key merge, dummy OpenPGP/MIME envelopes |
| `dcp_json` | Minimal recursive-descent JSON DOM parser and escaping serializer |
| `dcp_color` | `DCP-0029` OKLCh consistent colors matching `colorutils-rs 0.8.0` bit-for-bit |
| `dcp_headers` | `DCP-0002` complete 66-entry `HeaderDef` registry, `is_hidden`, `is_protected`, `HP-Outer`, `Chat-Content` tokens |
| `dcp_imf` | `DCP-0003`, `DCP-0004`, `DCP-0005`, `DCP-0009` Autocrypt, Gossip, Protected Headers (`hcp_chat`), IMF/MIME (RFC 5322 / RFC 9788), footer/forward/`dehtml` |
| `dcp_qr` | `DCP-0008` ordered 14-scheme QR/URI parser, `DCP-0006` v3 invite builder, `DCP-0023` `DCBACKUP5:` formatter |
| `dcp_qr_svg` | Pure ISO C11 ISO/IEC 18004 QR Code (ECC Level L, Versions 1–15) scannable SVG generator |
| `dcp_securejoin` | `DCP-0006` SecureJoin v2 & v3 handshake messages, shortcut check, anti-surreptitious-forwarding gossip check |
| `dcp_keyupdate` | `DCP-0007` `relays@chatmail.at` baseline, eligibility filtering, 200-recipient chunking, unsigned `Keyupdate` envelope |
| `dcp_transport` | `DCP-0010` IMAP/SMTP codecs & rules, `DCP-0011` Autoconfig XML/`DCACCOUNT:`, `DCP-0012` SOCKS5/HTTP `CONNECT`/TLS/SPKI policy |
| `dcp_messaging` | `DCP-0013`–`DCP-0021`, `DCP-0030` Group CRDT (`DCP-0013`), Broadcasts (`DCP-0014`), Edit/Delete (`DCP-0015`), Reactions (`DCP-0016` / RFC 9078), MDNs (`DCP-0017` / RFC 8098), Ephemeral (`DCP-0018`), Pre/Post (`DCP-0019`), vCard 4.0 (`DCP-0020` / RFC 6350), Pinned (`DCP-0021`), Freshness (`DCP-0030`) |
| `dcp_account` | `DCP-0022` Multi-device Sync JSON, `DCP-0023` POSIX USTAR tar backup & transfer framing, `DCP-0024` Push/AppVersions/Stats |
| `dcp_extensions` | `DCP-0025` WebXDC stored ZIP + manifest + updates, `DCP-0026` Peer Channels, `DCP-0027` WebRTC Calls, `DCP-0028` KML 2.2 |
| `dcp_core` | High-level `dcp_core_t` context and in-memory relay bus (`dcp_bus_t`) |

## Part 2: Extending Into a Real Experimental C JSON-RPC Core (`dcp_rpc_server`)

Once the pure C11 library passed all 20 unit and end-to-end tests under ASan/UBSan, we layered a **real experimental networking, cryptography, and JSON-RPC 2.0 server** on top of it (`dcp_openpgp.c`, `dcp_net.c`, `dcp_rpc_store.c`, `dcp_rpc_io.c`, `dcp_jsonrpc.c`, `main_rpc.c`), linking OpenSSL `libssl`/`libcrypto`, `zlib`, and `pthread`:

- **Real RFC 4880 / RFC 6637 / RFC 9580 OpenPGP (`dcp_openpgp.c`):** v4 Ed25519Legacy + ECDH Curve25519Legacy key generation with self-cert, subkey binding, `Features: 0x09` (`MDC | SEIPDv2`), and `relays@chatmail.at` notation; v6 SKESK (Salted SHA-256) + v2 SEIPD (AES-128-OCB, 8 KiB chunks); anonymous **v6 PKESK + v2 SEIPD** (fixing strict RFC 9580 §10.3.2.1 pairing for `rPGP` interoperability) plus v3 PKESK + v1 SEIPD fallback; Ed25519 signature verification; ZLIB/ZIP compression.
- **Real TLS 1.2/1.3 IMAPS, SMTPS, STARTTLS & HTTPS (`dcp_net.c`):** live chatmail JIT onboarding (`DCACCOUNT:nine.testrun.org` and HTTPS `/new` endpoints), encrypted mail delivery, and background IMAP inbox polling.
- **Full Persistent Multi-Threaded JSON-RPC 2.0 Server:** atomic disk persistence in `DC_ACCOUNTS_PATH`, concurrent non-blocking `get_next_event` / `get_next_event_batch` alongside live RPC calls, **bidirectional SecureJoin v3** (both as joiner and inviter), P2P chats, groups, broadcast channels, RFC 9078 `Content-Disposition: reaction` reactions, `Chat-Edit` edits (including topquote and `✏️` prefix stripping), `Chat-Delete`, MDN read receipts, drafts, search, vCard 4.0 import/export, WebXDC deflate ZIP extraction + status updates, and scannable QR SVG generation.

> **Experimental notice:** The C experimental core is **not security audited** and is intended for protocol validation, learning, and interoperability experiments—not production messaging.

## Test It Live Using DeltaGram

You can test the experimental C JSON-RPC core directly inside **[DeltaGram](https://github.com/omidz4t/deltagram)** (`github.com/omidz4t/deltagram`), our native Qt desktop client with a built-in Core Engine switcher:

1. **One-click download inside DeltaGram (via CI Releases):**
   Whenever `experiments/c-dummy-core/` changes on `main`, our dedicated GitHub Actions workflow builds static Linux (`x86_64`, `aarch64`) and macOS (`aarch64`, `x86_64`) binaries, runs the full test suite, and publishes a pre-release (`c-core-v0.1.*`) on `omidz4t/madcore` with DeltaGram-compatible asset names (`deltachat-rpc-server-*` + `SHA256SUMS`). Open **Settings → Core Engine** in DeltaGram, choose the `c-core-*` release under Madcore, and DeltaGram automatically verifies its SHA-256 checksum and `get_system_info` handshake before switching to it.
2. **Run a local build directly with DeltaGram:**
   ```sh
   make -C experiments/c-dummy-core clean all test-all
   DELTA_TEL_RPC="$PWD/experiments/c-dummy-core/build/dcp_rpc_server" deltagram
   ```

## Real Specification Gaps Uncovered & Fixed (18 Specs Updated)

Auditing all 30 specs against `src/` while writing the C implementation surfaced concrete ambiguities and inaccuracies across **18 DCP specifications**, all fixed in `docs/specs/` and re-verified with `tools/scripts/specs/spec-tool.py`:

- **`DCP-0029` (Consistent Colors):** `colorutils-rs 0.8.0`'s `Oklch::to_oklab` passes the `[0, 360)` hue angle **directly** to `cosf()`/`sinf()` as radians without degree-to-radian conversion. The spec also lacked the exact Oklab/LMS/sRGB matrix constants, gamma curve constants, and end-to-end RGB hex test vectors (`"Romeo"` → `#c50000`, `"juliet@capulet.lit"` → `#5b6f00`, `"😺"` → `#0057e1`, `"council"` → `#786400`, `"Board"` → `#806000`).
- **`DCP-0023` (Backup Transfer):** The 8-byte big-endian `total_size` field sent before the Iroh backup stream is the sum of raw `dbfile.len() + sum(blob.len())` (excluding 512-byte tar headers and padding), used purely as a progress denominator—not the total tar byte length. Also documented POSIX USTAR 512-byte framing.
- **`DCP-0026` (Peer Channels):** Added the literal `GOSSIP_ALPN = b"/iroh-gossip/0"`, clarified initial `seq_num = 1` (wrapping `i32` starting at `0`, incremented before send), and specified dropping frames shorter than `36` bytes.
- **`DCP-0022` (Multi-Device Sync):** Added the missing JSON schemas for `TransportData`, `RemovedTransportData`, `ConfiguredLoginParamJson`, `ConfiguredServerLoginParam`, and `EnteredLoginParam`, plus serde externally-tagged enum formatting and `[self_fp, ""]` self-contact encoding.
- **`DCP-0024` (Push & Telemetry):** Documented `NOTIFIERS_PUBLIC_KEY`'s RFC 9580 v6 fingerprint (`889264B670A612D5DAAAC48819126DBA9327C72733FF24F4C592BD7B3F989262`, verified via SHA-256), SEIPDv2 binary literal packet metadata, and nested `Statistics` JSON schemas.
- **`DCP-0025` (WebXDC):** Clarified uppercase hex `<self_fingerprint>` and bracketless `<instance.rfc724_mid>` in `self_addr = sha256("<self_fingerprint>-<instance.rfc724_mid>")`, exact ZIP entry matching rules, and the `get_webxdc_status_updates` JSON array schema.
- **`DCP-0006`, `DCP-0013`–`DCP-0021`, `DCP-0027`, `DCP-0028`, `DCP-0030`:** Clarified `vc-request-pubkey`/`vc-pubkey` `non_chat_headers` and `"Secure-Join"` body (`DCP-0006`), shortcut fallback and progress milestones (`400`, `1000`), unbroken single-word RFC 2047 B-encoding (`Chat-Group-Description` in `DCP-0013`, `Chat-Broadcast-States` in `DCP-0014`), 33-byte → 43-char `Chat-Broadcast-Secret` truncation (`DCP-0014`), `<mid1 mid2>` prose in `Chat-Delete` (`DCP-0015`), arrival-order overwrites for edits/reactions/pins (`DCP-0015`, `DCP-0016`, `DCP-0021`), bare-address `Chat-Disposition-Notification-To` (`DCP-0017`), ephemeral timer clamping (`DCP-0018`), raw UTF-8 JSON `Chat-Post-Message-Metadata` (`DCP-0019`), unfolded vCard 4.0 and JPEG-only `PHOTO` (`DCP-0020`), opaque SDP payloads and IPv6 TURN bracketing (`DCP-0027`), strict 2-component KML `lon,lat` parsing and `< 19`-char `<when>` drops (`DCP-0028`), and the explicit definition of `is_key_contact()` (`DCP-0030`).

## Full Test & Live Interoperability Verification

```sh
# Run all local suites (20 pure C11 + ASan/UBSan + 5 OpenPGP/QR + 7 full JSON-RPC suites)
make -C experiments/c-dummy-core clean all test-all

# Live bidirectional interoperability test against real Rust madcore over nine.testrun.org
python3 experiments/c-dummy-core/tests/test_live_rust_interop.py
```

Verified results:

- **`make test` & `make test-asan`:** `0` warnings under `-Werror`, `20/20` pure C11 tests passed, `0` ASan/UBSan errors or leaks.
- **`make test-openpgp`:** `5/5` real OpenPGP + QR SVG tests passed (v4 keygen/reload, v6 SKESK + v2 SEIPD, v6 PKESK + v2 SEIPD + Ed25519 signature verification, v3 PKESK + v1 SEIPD fallback, scannable QR SVG).
- **`make test-rpc` (normal + ASan/UBSan):** `7/7` full JSON-RPC test suites passed (DeltaGram `get_system_info` smoke test, `--version`, multi-account restart persistence, concurrent `get_next_event`, P2P/vCards/edits/reactions/drafts/search, Groups/Broadcasts/chatlist/QR SVG, WebXDC deflate ZIP + updates, transports/blobs).
- **`test_live_rust_interop.py`:** Live end-to-end encrypted interoperability verified in **both directions** against real Rust `madcore` on `nine.testrun.org`—C joining Rust via SecureJoin v3 + sending text/edit/reaction, Rust replying with text/edit/reaction received by C's background IMAP poller, and Rust scanning C's QR code with C completing the SecureJoin v3 **inviter** handshake.
- **`tools/scripts/specs/spec-tool.py verify`**, **`check-structure.py`**, and **`upstream-map.py verify`:** all passed with `0` errors.

## Download the Latest Release

The latest experimental C core build is **[`c-core-v0.1.2`](https://github.com/omidz4t/madcore/releases/tag/c-core-v0.1.2)** (pre-release, built from `experiments/c-dummy-core/`). Download the binary for your platform, mark it executable, and run it.

| Platform | JSON-RPC server (for DeltaGram) | Demo CLI |
| --- | --- | --- |
| Linux x86_64 | [`deltachat-rpc-server-x86_64-linux`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/deltachat-rpc-server-x86_64-linux) | [`dcp-dummy-cli-x86_64-linux`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/dcp-dummy-cli-x86_64-linux) |
| Linux aarch64 | [`deltachat-rpc-server-aarch64-linux`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/deltachat-rpc-server-aarch64-linux) | [`dcp-dummy-cli-aarch64-linux`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/dcp-dummy-cli-aarch64-linux) |
| macOS x86_64 | [`deltachat-rpc-server-x86_64-macos`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/deltachat-rpc-server-x86_64-macos) | [`dcp-dummy-cli-x86_64-macos`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/dcp-dummy-cli-x86_64-macos) |
| macOS aarch64 (Apple Silicon) | [`deltachat-rpc-server-aarch64-macos`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/deltachat-rpc-server-aarch64-macos) | [`dcp-dummy-cli-aarch64-macos`](https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2/dcp-dummy-cli-aarch64-macos) |

Verify and run (Linux x86_64 shown; swap the suffix for your platform):

```sh
base=https://github.com/omidz4t/madcore/releases/download/c-core-v0.1.2
curl -LO $base/deltachat-rpc-server-x86_64-linux
curl -LO $base/SHA256SUMS
sha256sum --ignore-missing -c SHA256SUMS
chmod +x deltachat-rpc-server-x86_64-linux
./deltachat-rpc-server-x86_64-linux --version
```

### Use it in DeltaGram

In [DeltaGram](https://github.com/omidz4t/deltagram), pick this release under **Settings → Core Engine (Madcore)**, or point it at the binary yourself:

```sh
export DELTA_TEL_RPC=/path/to/deltachat-rpc-server-x86_64-linux   # then launch DeltaGram
```

> **Warning:** this is an experimental build and has **not been security audited**. Don't rely on it for sensitive conversations. Browse all builds on the [releases page](https://github.com/omidz4t/madcore/releases), and look for tags starting with `c-core-v`.
