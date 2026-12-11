# Text & HTML Codecs (`src/format/text/`)

## Philosophy

`format/text/` contains pure, deterministic text and HTML content transformers used when rendering outgoing bodies or cleaning incoming email payloads for chat display.

Functions here should stay stateless and synchronous whenever possible, taking strings or message payloads rather than opening DB or network connections.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Subdomain index exposing `dehtml`, `html`, `plaintext`, and `simplify` |
| `html.rs` | Rendering messages as full HTML documents and managing compressed `mime_headers` |
| `dehtml.rs` | Stripping HTML tags and converting HTML emails to readable plain text |
| `plaintext.rs` | Plaintext escaping, linkification, and `PlainText` formatting attributes |
| `simplify.rs` | Stripping email quotes, signatures, and footers from incoming plaintext |
