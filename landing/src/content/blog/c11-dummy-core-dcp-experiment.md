---
title: "Testing 30 Protocol Specs by Writing a Zero-Dependency C11 Dummy Core"
date: 2026-12-19
author: madcore Contributors
language: en
description: "How building a strict ISO C11 standard-library-only dummy core against DCP-0001 through DCP-0030 uncovered real specification gaps and verified wire compatibility."
---

Formal protocol specs often read cleanly until someone tries to implement them from scratch in a different language with zero libraries to hide behind. To stress-test `madcore`'s 30 Delta Chat Protocol specifications (`DCP-0001` through `DCP-0030`), we ran an experiment: build a clean, standalone **ISO C11 standard-library-only** dummy core inside `experiments/c-dummy-core/`, fix every gap or ambiguity we hit in `docs/specs/`, and verify everything end-to-end.

## The Prompt (and Why Each Constraint Matters)

Here is the exact prompt that drove the experiment:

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
- **`do not using anything rather than the standard libs`** — enforces strict ISO C11 (`-std=c11`, linking only `-lm`, zero POSIX sockets, zero SQLite, zero external crypto or JSON libraries). This forces every codec (SHA-1, SHA-256, Base64, Base32, RFC 2047 B-encoding, JSON, POSIX USTAR tar, stored ZIP, KML 2.2, OKLCh color math) to be written explicitly, making every hidden spec assumption impossible to ignore.
- **`you can learn from the rust based one too`** — lets us cross-check exact wire behavior against `madcore`'s Rust implementation in `src/` and its Cargo dependencies instead of guessing.
- **`if the specs lack something please add it`** — turns implementation friction directly into better specifications rather than silently patching around ambiguities in C.
- **`clean code`** — enforces modular headers, consistent `dcp_status_t` error handling, explicit memory ownership, strict compiler warnings treated as errors, and zero-leak AddressSanitizer/UBSan verification.

## What the Experiment Built (`experiments/c-dummy-core/`)

The resulting C11 dummy core compiles with:

```text
-std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow
-Wconversion -Wsign-conversion -Wstrict-prototypes
```

It includes **only** 10 ISO C11 standard headers (`<ctype.h>`, `<inttypes.h>`, `<math.h>`, `<stdarg.h>`, `<stdbool.h>`, `<stddef.h>`, `<stdint.h>`, `<stdio.h>`, `<stdlib.h>`, `<string.h>`) and links only `-lm`.

### Layered 14-Module Architecture

| Module | Coverage |
| :--- | :--- |
| `dcp_util` | Status codes, constants, deterministic PRNG, growable buffers, token-bucket rate limiter, `sanitize_bidi` / `sanitize_single_line`, percent-codec, UTC dates, IDs |
| `dcp_crypto` | SHA-1, SHA-256, Base64 (standard & URL-safe), Base32, RFC 2047 B-codec, Autocrypt key merge, dummy OpenPGP/MIME envelopes |
| `dcp_json` | Minimal recursive-descent JSON DOM parser and escaping serializer |
| `dcp_color` | `DCP-0029` OKLCh consistent colors matching `colorutils-rs 0.8.0` bit-for-bit |
| `dcp_headers` | `DCP-0002` complete 66-entry `HeaderDef` registry, `is_hidden`, `is_protected`, `HP-Outer`, `Chat-Content` tokens |
| `dcp_imf` | `DCP-0003`–`0005`, `DCP-0009` Autocrypt, Gossip, Protected Headers (`hcp_chat`), IMF/MIME, footer/forward/`dehtml` |
| `dcp_qr` | `DCP-0008` ordered 14-scheme QR/URI parser, `DCP-0006` v3 invite builder, `DCP-0023` `DCBACKUP5:` formatter |
| `dcp_securejoin` | `DCP-0006` SecureJoin v2 & v3 handshake messages, shortcut check, anti-surreptitious-forwarding gossip check |
| `dcp_keyupdate` | `DCP-0007` `relays@chatmail.at` baseline, eligibility filtering, 200-recipient chunking, unsigned `Keyupdate` envelope |
| `dcp_transport` | `DCP-0010` IMAP/SMTP codecs & rules, `DCP-0011` Autoconfig XML/`DCACCOUNT:`, `DCP-0012` SOCKS5/HTTP `CONNECT`/TLS/SPKI policy |
| `dcp_messaging` | `DCP-0013`–`0021`, `DCP-0030` Group CRDT, Broadcasts, Edit/Delete, Reactions, MDNs, Ephemeral, Pre/Post, vCard 4.0, Pinned, Freshness |
| `dcp_account` | `DCP-0022` Multi-device Sync JSON, `DCP-0023` POSIX USTAR tar backup & transfer framing, `DCP-0024` Push/AppVersions/Stats |
| `dcp_extensions` | `DCP-0025` WebXDC stored ZIP + manifest + updates, `DCP-0026` Peer Channels, `DCP-0027` WebRTC Calls, `DCP-0028` KML 2.2 |
| `dcp_core` | High-level `dcp_core_t` context and in-memory relay bus (`dcp_bus_t`) |

Plus a standalone demo CLI (`src/main_cli.c`) and a zero-dependency test runner with 6 suites (`20` unit and end-to-end tests in `tests/`).

> **Important scope note:** Because real OpenPGP cryptography, TLS 1.3, and OS sockets are outside the ISO C11 standard library, `dcp_crypto` uses deterministic dummy OpenPGP envelopes and `dcp_core` routes mail over an in-memory relay bus (`dcp_bus_t`). This preserves exact wire-level framing, `HP-Outer` header protection, `SEIPDv2` / `Salted`-S2K / single-SKESK checks, `IntendedRecipientFingerprint` enforcement, and end-to-end Alice ↔ Bob state machines—without claiming production cryptographic security.

## Real Specification Gaps Uncovered & Fixed (18 Specs Updated)

Auditing all 30 specs against `src/` while writing the C implementation surfaced concrete ambiguities and inaccuracies across **18 DCP specifications**, all fixed in `docs/specs/` and re-verified with `tools/scripts/specs/spec-tool.py`:

- **`DCP-0029` (Consistent Colors):** `colorutils-rs 0.8.0`'s `Oklch::to_oklab` passes the `[0, 360)` hue angle **directly** to `cosf()`/`sinf()` as radians without degree-to-radian conversion. The spec also lacked the exact Oklab/LMS/sRGB matrix constants, gamma curve constants, and end-to-end RGB hex test vectors (`"Romeo"` → `#c50000`, `"juliet@capulet.lit"` → `#5b6f00`, `"😺"` → `#0057e1`, `"council"` → `#786400`, `"Board"` → `#806000`).
- **`DCP-0023` (Backup Transfer):** The 8-byte big-endian `total_size` field sent before the Iroh backup stream is the sum of raw `dbfile.len() + sum(blob.len())` (excluding 512-byte tar headers and padding), used purely as a progress denominator—not the total tar byte length. Also documented POSIX USTAR 512-byte framing.
- **`DCP-0026` (Peer Channels):** Added the literal `GOSSIP_ALPN = b"/iroh-gossip/0"`, clarified initial `seq_num = 1` (wrapping `i32` starting at `0`, incremented before send), and specified dropping frames shorter than `36` bytes.
- **`DCP-0022` (Multi-Device Sync):** Added the missing JSON schemas for `TransportData`, `RemovedTransportData`, `ConfiguredLoginParamJson`, `ConfiguredServerLoginParam`, and `EnteredLoginParam`, plus serde externally-tagged enum formatting and `[self_fp, ""]` self-contact encoding.
- **`DCP-0024` (Push & Telemetry):** Documented `NOTIFIERS_PUBLIC_KEY`'s RFC 9580 v6 fingerprint (`889264B670A612D5DAAAC48819126DBA9327C72733FF24F4C592BD7B3F989262`, verified via SHA-256), SEIPDv2 binary literal packet metadata, and nested `Statistics` JSON schemas.
- **`DCP-0025` (WebXDC):** Clarified uppercase hex `<self_fingerprint>` and bracketless `<instance.rfc724_mid>` in `self_addr = sha256("<self_fingerprint>-<instance.rfc724_mid>")`, exact ZIP entry matching rules, and the `get_webxdc_status_updates` JSON array schema.
- **`DCP-0006`, `DCP-0013`–`0021`, `DCP-0027`, `DCP-0028`, `DCP-0030`:** Clarified `vc-request-pubkey`/`vc-pubkey` `non_chat_headers` and `"Secure-Join"` body, shortcut fallback and progress milestones (`400`, `1000`), unbroken single-word RFC 2047 B-encoding (`Chat-Group-Description`, `Chat-Broadcast-States`), 33-byte → 43-char `Chat-Broadcast-Secret` truncation, `<mid1 mid2>` prose in `Chat-Delete`, arrival-order overwrites for edits/reactions/pins, bare-address `Chat-Disposition-Notification-To`, raw UTF-8 JSON `Chat-Post-Message-Metadata`, unfolded vCard 4.0 and JPEG-only `PHOTO`, opaque SDP payloads and IPv6 TURN bracketing, strict 2-component KML `lon,lat` parsing and `< 19`-char `<when>` drops, and the explicit definition of `is_key_contact()`.

## How to Build & Run

```sh
# Build, run all 20 unit/E2E tests, and re-run under ASan + UBSan
make -C experiments/c-dummy-core clean all test test-asan

# Run the standalone Alice <-> Bob protocol demo
./experiments/c-dummy-core/build/dcp_dummy_cli
```

Sample output from `./experiments/c-dummy-core/build/dcp_dummy_cli`:

```text
=== madcore C11 Dummy Core (1.0.0-c-dummy) ===
HeaderDef registry entries: 66 (DCP-0002)
DCP-0029 OKLCh color("Romeo") = #c50000
DCP-0006 v3 QR: https://i.delta.chat/#3AAA449554467C3C63B9479169A759A9A10F81BFF76983138E...
SecureJoin verified: alice->bob=1 bob->alice=1 (DCP-0030 freshness=RecentlySeen)
Bob msg: "Hello world!" edited=1 pinned=1
Alice msg: reaction="👍" mdn_count=1
All demo protocol flows completed cleanly.
```

## Verification

- `make -C experiments/c-dummy-core clean all test test-asan` — `0` warnings, `20/20` tests passed, `0` ASan/UBSan errors or leaks.
- `python3 tools/scripts/specs/spec-tool.py verify` — `30` sequential specs, `1055` citations, `66` `HeaderDef` entries verified.
- `python3 tools/scripts/check-structure.py` and `python3 tools/upstream/upstream-map.py verify` — passed with `0` errors.
