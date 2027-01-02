# Web mail transport

## Philosophy

WebIMAP and WebSMTP carry the same Chatmail envelopes over HTTPS. Accounts
explicitly select each protocol. Existing inbox processing and the outgoing
queue own message state, cryptography and retries.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Authenticated WebIMAP and WebSMTP REST client |
| `imap.rs` | Inbox adapter with long polling, streaming hints and short polling |
