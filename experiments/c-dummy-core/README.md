# `c-dummy-core` — Pure ISO C11 DCP Dummy Core

A clean, modular, strictly **ISO C11 standard-library-only** dummy Delta Chat
core (`-std=c11 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion
-Wsign-conversion -Wstrict-prototypes`, linking only `-lm`) implementing the wire
formats, headers, schemas, state machines, and algorithms of all 30 Delta Chat
Protocol specifications (`DCP-0001` through `DCP-0030`).

## Constraints

- **Zero external dependencies:** only ISO C11 standard headers (`<ctype.h>`,
  `<inttypes.h>`, `<math.h>`, `<stdarg.h>`, `<stdbool.h>`, `<stddef.h>`,
  `<stdint.h>`, `<stdio.h>`, `<stdlib.h>`, `<string.h>`) and `-lm`.
- **No OS sockets, threads, SQLite, or TLS libraries:** IO runs over an
  in-memory relay bus (`dcp_bus_t`) and OpenPGP uses a deterministic dummy
  envelope preserving exact protocol-level framing, `SEIPDv2` / `Salted`-S2K /
  single-SKESK checks, `IntendedRecipientFingerprint`, and signature checks.
  *Not for production security use.*

## Build & Run

```sh
make -C experiments/c-dummy-core clean all test test-asan
./experiments/c-dummy-core/build/dcp_dummy_cli
```

## Module Layout

| File | Responsibility |
| :--- | :--- |
| `dcp_types.h` / `dcp_util.c` | Status codes, constants, PRNG, growable buffer, rate limiter, bidi/single-line sanitizers, percent-codec, UTC dates, IDs |
| `dcp_crypto.h` / `dcp_crypto.c` | SHA-1, SHA-256, Base64 (std & URL-safe), Base32, RFC 2047 B-codec, dummy OpenPGP/Autocrypt keys & envelopes |
| `dcp_json.h` / `dcp_json.c` | Minimal recursive-descent JSON DOM parser and escaping serializer |
| `dcp_color.h` / `dcp_color.c` | `DCP-0029` OKLCh consistent colors matching `colorutils-rs 0.8.0` bit-for-bit |
| `dcp_headers.h` / `dcp_headers.c` | `DCP-0002` 66-entry `HeaderDef` registry, `is_hidden`, `is_protected`, `HP-Outer`, `Chat-Content` tokens |
| `dcp_imf.h` / `dcp_imf.c` | `DCP-0003`–`0005`, `DCP-0009` Autocrypt, Gossip, Protected Headers (`hcp_chat`), IMF/MIME, footer/forward/`dehtml` |
| `dcp_qr.h` / `dcp_qr.c` | `DCP-0008` ordered 14-scheme URI/QR parser + `DCP-0006` v3 & `DCP-0023` `DCBACKUP5:` formatters |
| `dcp_securejoin.h` / `dcp_securejoin.c` | `DCP-0006` SecureJoin v2 & v3 handshake messages, shortcut & anti-forwarding checks |
| `dcp_keyupdate.h` / `dcp_keyupdate.c` | `DCP-0007` `relays@chatmail.at` baseline, eligibility filtering, 200-recipient chunking, envelope |
| `dcp_transport.h` / `dcp_transport.c` | `DCP-0010` IMAP/SMTP, `DCP-0011` Autoconfig XML/`DCACCOUNT:`, `DCP-0012` SOCKS5/HTTP `CONNECT`/TLS/SPKI policy |
| `dcp_messaging.h` / `dcp_messaging.c` | `DCP-0013`–`0021`, `DCP-0030` Group CRDT, Broadcasts, Edit/Delete, Reactions, MDNs, Ephemeral, Pre/Post, vCard 4.0, Pinned, Freshness |
| `dcp_account.h` / `dcp_account.c` | `DCP-0022` Sync JSON, `DCP-0023` POSIX USTAR tar backup & transfer framing, `DCP-0024` Push/AppVersions/Stats |
| `dcp_extensions.h` / `dcp_extensions.c` | `DCP-0025` WebXDC stored ZIP + updates, `DCP-0026` Peer Channels, `DCP-0027` WebRTC Calls, `DCP-0028` KML 2.2 |
| `dcp_core.h` / `dcp_core.c` | High-level `dcp_core_t` & `dcp_bus_t` end-to-end dummy core engine |
| `src/main_cli.c` | Standalone demo CLI exercising Alice ↔ Bob protocol flows |

## Specification Coverage (`DCP-0001`..`DCP-0030`)

All 30 specifications are covered and exercised by `tests/` (`test_foundation.c`,
`test_imf_sec.c`, `test_transport.c`, `test_messaging.c`, `test_acct_ext.c`,
`test_e2e.c`), including exact `DCP-0029` OKLCh RGB parity vectors verified
against `madcore`'s `colorutils-rs 0.8.0` math.
