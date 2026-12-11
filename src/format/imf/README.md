# IMF (`src/format/imf/`)

## Philosophy

`format/imf/` implements the RFC 5322 Internet Message Format and MIME wire representation used by Delta Chat and Chatmail: building outgoing MIME messages, parsing incoming MIME structures, defining header constants, and ingesting parsed messages into the database.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Subdomain index exposing `headerdef`, `mimefactory`, `mimeparser`, and `receive` |
| `headerdef.rs` | `HeaderDef` enum of recognized email/chat headers and `HeaderDefMap` lookup trait |
| `mimefactory.rs` | Outgoing MIME message construction, encryption wrapping, and pre-message/post-message rendering |
| `mimeparser.rs` | Incoming MIME parsing, decryption dispatch, attachment extraction, and `SystemMessage` detection |
| `receive/` | Incoming IMF reception pipeline (`receive_imf*`), split into 6 focused stages |
