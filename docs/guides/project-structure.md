# Project Structure & Architecture Guide

> **Audience:** Human contributors and AI coding agents.
> **Companion guides:** See [naming-conventions.md](naming-conventions.md) for naming standards and [coding-guide.md](coding-guide.md) for Rust style, lints, SQL, async, and testing rules.

---

## 1. Repository Map

```text
madcore/
├── Cargo.toml            # Workspace root (`deltachat` crate, Rust edition 2024, MSRV 1.89)
├── src/                  # Core Rust library (`lib.rs` + 9 pure production domain folders)
├── tests/                # Root test suite
│   └── core/             #   Shared white-box test harness (`test_utils.rs`) & cross-module integration specs
│   # Standalone black-box public-API integration tests can be added directly at `tests/<name>.rs`
├── crates/               # Internal workspace crates
│   ├── deltachat-contact-tools/   # Address parsing, vCard, normalization
│   ├── deltachat-derive/          # Proc-macro derives
│   ├── deltachat-jsonrpc/         # JSON-RPC API & type definitions
│   ├── deltachat-ratelimit/       # Rate limiting primitives
│   ├── deltachat-repl/            # Interactive CLI client
│   ├── deltachat-rpc-server/      # Standalone JSON-RPC server binary
│   ├── deltachat-time/            # Mockable time utilities for tests
│   └── format-flowed/             # RFC 3676 format=flowed encoder/decoder
├── sdk/                  # Bindings & client SDKs (`c-ffi`, `python-cffi`, `python-rpc`, `qt`, `typescript`)
├── tools/                # Developer & release tooling
│   ├── fuzz/             #   Bolero/libFuzzer fuzz targets
│   ├── nix/              #   Nix packaging helpers
│   ├── profiling/        #   Criterion benchmarks + `internals.rs` (`feature = "internals"`)
│   ├── scripts/          #   CI & maintenance scripts (`clippy.sh`, `check-structure.py`, `rfc/`, ...)
│   ├── upstream/         #   Bidirectional `chatmail/core` <-> `madcore` file map (`file-map.json`) & CLI (`upstream-map.py`)
│   └── cliff.toml        #   Changelog generator config
├── assets/               # Embedded icons, QR SVG parts, `welcome-image.jpg`, `statistics-bot.vcf`, `test-data/`
├── docs/                 # Documentation
│   ├── guides/           #   Development & agent guides (`README.md`, this file, naming & coding guides)
│   ├── rfc/              #   Offline IETF RFC library (`drafts/`, `rfcs.yml`)
│   ├── wiki/             #   Git submodule mirroring the GitHub Wiki
│   ├── archive/          #   Historical design docs
│   └── schema.sql        #   Reference SQL schema
├── landing/              # Madcore landing website
├── .cargo/               # Cargo & `cargo-deny` (`deny.toml`) config
└── .github/workflows/    # GitHub Actions CI & release pipelines
```

---

## 2. Core Library Architecture (`src/`)

`src/` contains **only** `lib.rs` and **9 top-level production domain folders**. No loose `.rs` files, no test harness folders, and no benchmark helpers live in `src/`.

### Dependency Layering

```text
common  ->  storage / net / security  ->  format  ->  transport  ->  messaging  ->  account / features
```

| Domain Folder | Layer | Responsibility |
| :--- | :--- | :--- |
| `src/common/` | Foundation | Shared primitives (`constants`, `log/`, `tools`, `color`, `stock_str`, `release`) |
| `src/storage/` | Persistence | Local database & file state (`sql/`, `blob`, `param`, `storage_usage`, `update_helper`) |
| `src/net/` | Networking Libs | Protocol-agnostic sockets & network primitives (`dns`, `http`, `proxy`, `session`, `tls/`) |
| `src/security/` | Crypto & Trust | Transport-independent E2EE, keys & verification (`pgp`, `key`, `decrypt`, `aheader`, `keyupdate`, `securejoin/`, `token`, `qr/`, `qr_code_generator`) |
| `src/format/` | Message Formats | Wire message encoding/decoding & text processing (`imf/`, `text/`) — **zero network I/O** |
| `src/transport/` | Delivery & IO | Pluggable delivery backends & IO orchestration (`mod.rs`, `scheduler/`, `email/`) |
| `src/messaging/` | Core Domain | Chats (`chat/`), `chatlist`, `summary`, `contact`, `message`, `reaction/`, `pinned_messages`, `ephemeral`, `download/` |
| `src/account/` | Account Lifecycle | `accounts`, `context`, `config`, `events/`, `imex/`, `sync`, `push`, `stats`, `appversions` |
| `src/features/` | Extensions | Rich interactive features (`webxdc/`, `peer_channels`, `calls`, `location`) |

### Complete `src/` Directory Tree

```text
src/
├── lib.rs                          # Crate root: lints, domain declarations, flat backwards-compatible re-exports
│
├── common/                         # Declared 1st with `#[macro_use]` (exports `info!`, `error!`)
│   ├── mod.rs
│   ├── color.rs (+ .spec.rs)
│   ├── constants.rs (+ .spec.rs)
│   ├── log/                        # mod.rs (+ .spec.rs), stream.rs
│   ├── release.rs
│   ├── stock_str.rs (+ .spec.rs)
│   └── tools.rs (+ .spec.rs)
│
├── storage/                        # Declared 2nd with `#[macro_use]` (exports `params_slice!`)
│   ├── mod.rs
│   ├── blob.rs (+ .spec.rs)
│   ├── param.rs (+ .spec.rs)
│   ├── sql/                        # mod.rs (+ .spec.rs), migrations.rs (+ .spec.rs), tables.sql, pool/{mod.rs, wal_checkpoint.rs}
│   ├── storage_usage.rs
│   └── update_helper.rs (+ .spec.rs)
│
├── net/                            # Low-level networking libs ONLY (protocol-agnostic)
│   ├── mod.rs                      # TCP/TLS connect helpers, timeouts, connection history cache
│   ├── dns.rs (+ .spec.rs)
│   ├── http.rs (+ .spec.rs)
│   ├── proxy.rs (+ .spec.rs)       # SOCKS5, HTTP CONNECT, Shadowsocks
│   ├── session.rs
│   └── tls/                        # mod.rs, danger.rs, spki.rs
│
├── security/                       # Cryptography, identity & trust (transport-independent)
│   ├── mod.rs
│   ├── aheader.rs (+ .spec.rs)
│   ├── decrypt.rs (+ .spec.rs)
│   ├── key.rs (+ .spec.rs)
│   ├── keyupdate.rs (+ .spec.rs)
│   ├── pgp.rs (+ .spec.rs)
│   ├── qr/                         # mod.rs (+ .spec.rs), dclogin_scheme.rs (+ .spec.rs)
│   ├── qr_code_generator.rs (+ .spec.rs)
│   ├── securejoin/                 # mod.rs (+ .spec.rs), bob.rs, qrinvite.rs
│   └── token.rs
│
├── format/                         # Wire message formats & body content codecs (no network I/O)
│   ├── mod.rs
│   ├── imf/                        # RFC 5322 / MIME wire format
│   │   ├── mod.rs
│   │   ├── headerdef.rs (+ .spec.rs)
│   │   ├── mimefactory.rs (+ .spec.rs)
│   │   ├── mimeparser.rs (+ .spec.rs)
│   │   └── receive/                # mod, assign, contacts, group, mailinglist, parts (each with sibling .spec.rs)
│   └── text/                       # mod.rs, dehtml, html, plaintext, simplify (each with sibling .spec.rs)
│
├── transport/                      # Delivery backends & IO scheduling
│   ├── mod.rs (+ .spec.rs)         # Relay/transport registry & DB persistence
│   ├── scheduler/                  # mod.rs, connectivity.rs (+ .spec.rs)
│   └── email/                      # Email / Chatmail transport backend
│       ├── mod.rs
│       ├── autorelay.rs (+ .spec.rs)
│       ├── configure/              # mod, auto_mozilla, auto_outlook, server_params (each with sibling .spec.rs)
│       ├── imap/                   # mod (+ .spec.rs), capabilities, client, idle, select_folder, session
│       ├── login_param.rs (+ .spec.rs)
│       ├── provider.rs (+ .spec.rs)
│       ├── quota.rs (+ .spec.rs)
│       └── smtp/                   # mod (+ .spec.rs), connect (+ .spec.rs), queue, send
│
├── messaging/                      # Core messaging domain
│   ├── mod.rs
│   ├── chat/                       # mod, draft, forward, group, info_msg, query, send, sync (each with sibling .spec.rs)
│   ├── chatlist.rs (+ .spec.rs)
│   ├── contact.rs (+ .spec.rs)
│   ├── download/                   # mod (+ .spec.rs), post_msg_metadata (+ .spec.rs)
│   ├── ephemeral.rs (+ .spec.rs)
│   ├── message.rs (+ .spec.rs)
│   ├── pinned_messages.rs (+ .spec.rs)
│   ├── reaction/                   # mod (+ .spec.rs), broadcast_reactions (+ .spec.rs)
│   └── summary.rs (+ .spec.rs)
│
├── account/                        # Account & runtime lifecycle
│   ├── mod.rs
│   ├── accounts.rs (+ .spec.rs)
│   ├── appversions.rs (+ .spec.rs)
│   ├── config.rs (+ .spec.rs)
│   ├── context.rs (+ .spec.rs)
│   ├── events/                     # mod.rs, payload.rs, chatlist_events (+ .spec.rs)
│   ├── imex/                       # mod (+ .spec.rs), transfer (+ .spec.rs)
│   ├── push.rs (+ .spec.rs)
│   ├── stats.rs (+ .spec.rs)
│   └── sync.rs (+ .spec.rs)
│
└── features/                       # Rich interactive extensions
    ├── mod.rs
    ├── calls.rs (+ .spec.rs)
    ├── location.rs (+ .spec.rs)
    ├── peer_channels.rs (+ .spec.rs)
    └── webxdc/                     # mod, integration, maps_integration (each with sibling .spec.rs)
```

---

## 3. Transport vs. Message Format vs. Net Libs

A core design goal of `madcore` is keeping **low-level networking**, **wire message formats**, and **delivery transports** cleanly separated so new transports can be added without entangling the codebase:

| Layer | Folder | Answers the Question | Must NOT Contain |
| :--- | :--- | :--- | :--- |
| **Net libs** | `src/net/` | *How do we open a TCP/TLS/HTTP/proxy connection or resolve DNS?* | IMAP/SMTP commands, MIME parsing, chats/messages |
| **Message format** | `src/format/` | *How is a message encoded to / decoded from wire bytes and sanitized?* | Sockets, IMAP/SMTP sessions, scheduler loops |
| **Transport** | `src/transport/` | *How are encoded envelopes queued, sent, fetched, and scheduled over a wire protocol?* | Chat/contact business rules, MIME body rendering |
| **Messaging domain** | `src/messaging/` | *What are chats, messages, contacts, reactions, pins, and drafts?* | Protocol-specific sockets or wire-format parsing |

### How Future Transports Plug In

1. **Same wire format (PGP-encrypted MIME/IMF), new delivery pipe** *(e.g. JMAP, HTTP/WebSocket relay, Iroh QUIC relay, local/BLE mesh)*:
   - Add a new backend under `src/transport/<backend>/` beside `src/transport/email/`.
   - Reuse `src/net/` for sockets/TLS/HTTP and `src/format/imf/` for MIME encoding/decoding so all transports remain 100% E2EE-interoperable.
2. **New delivery pipe AND new wire format** *(e.g. CBOR/Protobuf frames over Iroh, Nostr, Matrix)*:
   - Add the delivery driver under `src/transport/<backend>/` and its wire codec under `src/format/<codec>/`.
   - Translate between the codec's wire structs and transport-agnostic domain DTOs in `src/messaging/`.

### Known Legacy Couplings to Unwind When Adding a Second Transport

The folder scaffolding is ready for multiple transports, while the following inherited code couplings remain to be refactored when introducing a second transport backend:

1. `src/messaging/chat/send.rs` directly calls `mimefactory::MimeFactory`, `smtp::queue::enqueue_mail`, and `smtp::send_msg_to_smtp` -> abstract behind an outbox / `Transport` interface in `src/transport/mod.rs`.
2. `src/messaging/message.rs` directly calls `imap::insert_imap_markseen` -> abstract behind `Transport::mark_seen`.
3. `src/messaging/download/mod.rs` takes `imap::session::Session` -> abstract behind `Transport::fetch_full_message`.
4. `src/format/imf/mimeparser.rs` owns domain enums (`SystemMessage`, `AvatarAction`) and `src/format/imf/receive/` mixes IMF decoding with domain state transitions and IMAP/SMTP bookkeeping -> lift domain enums and state ingestion into `src/messaging/`.
5. `src/transport/mod.rs` and `src/transport/scheduler/` currently assume every configured transport is an IMAP+SMTP pair -> generalize `TransportBackend` / `TransportKind` in the `transports` table and scheduler runner.

---

## 4. Mandatory Structural Laws (Enforced by `check-structure.py`)

1. **Top-Level `src/` Purity:** Only `src/lib.rs`, `src/README.md`, and the 9 domain directories are allowed directly in `src/`.
2. **1-to-1 `.spec.rs` Law:** Every unit test file in `src/` MUST be named `<stem>.spec.rs` right next to `<stem>.rs` and wired via:
   ```rust
   #[cfg(test)]
   #[path = "<stem>.spec.rs"]
   mod tests;
   ```
   - **Zero orphan `.spec.rs` files in `src/`** — cross-module white-box specs go in `tests/core/` (declared in `tests/core/mod.rs`).
   - **Zero legacy `*_test*.rs` files** and **zero inline `mod tests { ... }` blocks** in `src/`.
3. **Single-Folder Rule:** Never leave `<name>.rs` next to a `<name>/` directory. Convert to `<name>/mod.rs` (+ `<name>/mod.spec.rs`).
4. **3,000-Line Cap:** No `.rs` or `.spec.rs` file in `src/` may exceed 3,000 lines.
5. **Backwards-Compatible `src/lib.rs` Facade:** Keep flat public re-exports in `src/lib.rs` so `crates/`, `sdk/`, and `tools/profiling/` never break. Keep `#[macro_use] pub mod common;` and `#[macro_use] pub mod storage;` declared first so `info!`, `error!`, and `params_slice!` remain in scope everywhere.
6. **Compile-Time Paths & RFC Map:** Keep relative `include_bytes!`/`include_str!` depths exact (counting folders back to repo root), and re-run `python3 tools/scripts/rfc/generate-rfc-map.py` after any move or split.
7. **Folder `README.md` Law:** Every folder under `src/` (including `src/` itself and every nested submodule directory) MUST contain a `README.md` with:
   - `## Philosophy` — why the folder exists, its architectural role, and its boundaries (what does *not* belong there).
   - `## Contents` — a concise table listing every direct file (excluding `.spec.rs`) and subfolder and its responsibility.
   Keep the folder's `README.md` updated whenever adding, moving, renaming, or splitting modules.

---

## 5. Agent Playbooks

### Decision Table: Where Does New Code Go?

| What you are adding | Destination |
| :--- | :--- |
| Socket, TLS, DNS, HTTP, or proxy helper | `src/net/` |
| Wire format parser, builder, or text/HTML sanitizer | `src/format/<format>/` |
| Email / IMAP / SMTP / autoconfig / provider / quota | `src/transport/email/` |
| New delivery transport backend (Iroh, JMAP, WS, ...) | `src/transport/<backend>/` + wire in `src/transport/mod.rs` & `scheduler/` |
| Chat, message, contact, reaction, pin, ephemeral, download | `src/messaging/` |
| OpenPGP, keys, Autocrypt, SecureJoin, QR | `src/security/` |
| SQLite table, migration, connection pool, blob, `Param` | `src/storage/` |
| Account manager, `Context`, `Config`, events, sync, backup | `src/account/` |
| WebXDC, Iroh peer channels, calls, location | `src/features/` |
| Shared constant, logging, stock string, general utility | `src/common/` |
| Unit tests for `src/<path>/<stem>.rs` | `src/<path>/<stem>.spec.rs` |
| Shared test harness helper (`TestContext`, fixtures) | `tests/core/test_utils.rs` |
| Cross-module white-box integration spec (`crate::*`) | `tests/core/<topic>.spec.rs` + register in `tests/core/mod.rs` |
| Public-API black-box integration test (`deltachat::*`) | `tests/<name>.rs` |
| Criterion benchmark or `internals_for_benches` helper | `tools/profiling/` |

### Playbook: Splitting a Large File (`src/<domain>/<name>.rs`)

1. Create `src/<domain>/<name>/` and move `<name>.rs` -> `<name>/mod.rs` and `<name>.spec.rs` -> `<name>/mod.spec.rs` using `git mv`.
2. Split cohesive responsibilities into `<name>/<submod>.rs` and keep all existing `pub` / `pub(crate)` items explicitly re-exported from `<name>/mod.rs` (no wildcard re-exports).
3. Split tests from `<name>/mod.spec.rs` into matching `<name>/<submod>.spec.rs` files and wire `#[cfg(test)] #[path = "<submod>.spec.rs"] mod tests;` in each `<submod>.rs`.
4. Update `include_bytes!`/`include_str!` relative `../` prefixes for every file whose directory depth changed.
5. Add a `README.md` (`## Philosophy` + `## Contents`) inside the new `<name>/` folder and update the parent folder's `README.md`.
6. Update `tools/upstream/file-map.json` (move the split file from `exact_files` to `split_files`, or register new files) and run `python3 tools/upstream/upstream-map.py verify`.
7. Run `python3 tools/scripts/check-structure.py`, `python3 tools/scripts/rfc/generate-rfc-map.py`, and the full verification checklist in [coding-guide.md](coding-guide.md#10-pre-commit-verification-checklist).
