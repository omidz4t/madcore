# QR (`src/security/qr/`)

## Philosophy

`security/qr/` parses scanned QR codes and deep-link URIs into strongly typed `Qr` actions (verify contact, join group, add account, login, backup transfer, proxy config, WebRTC/mailto links) so UIs never parse raw URI schemes themselves.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Qr` enum, `check_qr`, `set_config_from_qr`, and URI scheme dispatch |
| `dclogin_scheme.rs` | `dclogin:` scheme parser and `LoginOptions` extraction |
