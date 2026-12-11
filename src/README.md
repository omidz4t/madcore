# Core Library (`src/`)

## Philosophy

`src/` contains the pure production Rust source of the `deltachat` (`madcore`) library. It is organized into **9 non-overlapping domain folders** layered from low-level primitives (`common/`, `storage/`, `net/`, `security/`) through wire formats (`format/`) and pluggable delivery backends (`transport/`) up to the core messaging domain (`messaging/`), account runtime (`account/`), and rich extensions (`features/`).

No loose module files, no test-harness folders (those live in `tests/core/`), and no benchmark helpers (those live in `tools/profiling/`) belong directly in `src/`. Every unit test file sits right next to its matching source file as `<stem>.spec.rs`.

## Contents

| Entry | Role |
| :--- | :--- |
| `lib.rs` | Crate root: compiler/Clippy lints, domain module declarations, and backwards-compatible flat re-exports |
| `common/` | Shared foundation: constants, logging macros, utilities, colors, stock strings, release info |
| `storage/` | Local persistence: SQLite/SQLCipher wrapper, migrations, connection pool, blobs, `Params`, disk usage |
| `net/` | Protocol-agnostic networking primitives: TCP/TLS, DNS, HTTP, proxies, stream abstraction |
| `security/` | Transport-independent E2EE & trust: OpenPGP, keys, decryption, Autocrypt, SecureJoin, QR codes |
| `format/` | Wire message formats & body content codecs (zero network I/O): IMF/MIME and text/HTML processing |
| `transport/` | Delivery backends & IO scheduling: relay registry, scheduler, and email backend (`imap/`, `smtp/`, `configure/`) |
| `messaging/` | Core messaging domain: chats, chatlists, contacts, messages, reactions, pins, ephemeral timers, downloads |
| `account/` | Account & runtime lifecycle: `Accounts`, `Context`, `Config`, events, backups (`imex/`), sync, push, stats |
| `features/` | Rich interactive extensions: WebXDC mini-apps, Iroh peer channels, WebRTC calls, location streaming |

## Conventions

See [docs/guides/project-structure.md](../docs/guides/project-structure.md) for the full architectural specification and [docs/guides/README.md](../docs/guides/README.md) for naming, coding, and contributing standards.
