# Format (`src/format/`)

## Philosophy

`format/` owns **wire message serialization, parsing, and body content processing** — completely separate from low-level sockets (`net/`) and wire delivery protocols (`transport/`).

Nothing in `format/` opens network connections. Separating `imf/` (RFC 5322 / MIME framing) from `text/` (HTML/plaintext content codecs) makes it straightforward to add new wire formats (e.g. CBOR or Protobuf) alongside `imf/` in the future.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index exposing `imf` and `text` |
| `imf/` | Internet Message Format (RFC 5322) and MIME production, parsing, headers, and reception pipeline |
| `text/` | Message body text/HTML codecs: HTML rendering, tag stripping (`dehtml`), plaintext escaping, quote simplification |
