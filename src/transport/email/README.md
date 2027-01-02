# Email Transport (`src/transport/email/`)

## Philosophy

`transport/email/` encapsulates everything specific to the Email / Chatmail delivery backend: IMAP receiving, SMTP sending, server autoconfiguration, automatic multi-relay onboarding, login parameter validation, provider metadata, and IMAP quota reporting.

Keeping all email-specific protocols inside `transport/email/` ensures they never leak into `net/` and stay cleanly isolated from any future non-email transport backend.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Backend index exposing `imap`, `smtp`, `configure`, `autorelay`, `login_param`, `provider`, and `quota` |
| `imap/` | IMAP client, IDLE loop, folder selection, capabilities, and session management |
| `smtp/` | SMTP connection setup, send queue, and message transmission |
| `configure/` | Automatic server discovery (Mozilla Autoconfig, Outlook Autodiscover, candidate expansion) |
| `autorelay.rs` | Automatic multi-relay onboarding across candidate transports |
| `login_param.rs` | User-entered login parameters (`EnteredLoginParam`) and certificate check modes |
| `provider.rs` | Provider metadata types (`Socket`, `Protocol`, legacy domain overrides) |
| `quota.rs` | IMAP QUOTA extension fetching and storage-warning thresholds |
| `web/` | WebIMAP inbox access and WebSMTP submission over HTTPS |
