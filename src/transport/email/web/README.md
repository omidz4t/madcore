# Web mail transport

## Philosophy

WebIMAP and WebSMTP carry the same Chatmail envelopes over HTTPS. Accounts
explicitly select each protocol. Existing inbox processing and the outgoing
queue own message state, cryptography and retries.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Authenticated WebIMAP and WebSMTP REST client |
| `imap.rs` | Private stream adapter for the inbox state machine |
