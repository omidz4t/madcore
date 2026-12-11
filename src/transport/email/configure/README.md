# Email Autoconfigure (`src/transport/email/configure/`)

## Philosophy

`transport/email/configure/` automates server discovery and connection probing so users can configure an email or Chatmail transport with minimal manual input, trying standard autoconfig protocols before falling back to well-known host/port candidates.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Top-level configuration flow (`configure`), progress reporting, and candidate probing |
| `auto_mozilla.rs` | Mozilla Thunderbird Autoconfiguration XML lookup and parser |
| `auto_outlook.rs` | Microsoft Outlook Autodiscover XML lookup and parser |
| `server_params.rs` | `ServerParams` representation and candidate expansion across ports/security modes |
