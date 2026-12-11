# Import / Export (`src/account/imex/`)

## Philosophy

`account/imex/` handles portable account backups (`.tar` archives containing the database and blobs), OpenPGP key export/import, and direct peer-to-peer second-device onboarding over Iroh so users can migrate profiles without trusting third-party cloud storage.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `ImexMode`, `imex`, backup tar creation/extraction, and key export/import |
| `transfer.rs` | `BackupProvider` and `get_backup` for direct second-device transfer over Iroh |
