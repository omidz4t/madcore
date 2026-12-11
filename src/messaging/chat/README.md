# Chat (`src/messaging/chat/`)

## Philosophy

`messaging/chat/` implements all chat lifecycle and messaging operations — from 1:1 chats and verified groups to broadcast channels, drafts, forwarding, and multi-device chat sync.

It is split into 8 focused submodules (each with a matching sibling `.spec.rs` file) while re-exporting its full public and crate-internal API from `mod.rs`, keeping every file well below the 3,000-line limit.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Core types (`Chat`, `ChatId`, `ChatVisibility`, `ChatInfo`, `ChatItem`, `MuteDuration`), loading, lifecycle, muting, icons, and re-exports |
| `draft.rs` | Draft creation, retrieval, updates, and deletion on `ChatId` |
| `send.rs` | Outgoing message preparation, blob handling, MIME rendering, send queuing, and text edits |
| `forward.rs` | Forwarding (`forward_msgs*`), saving to Saved Messages (`save_msgs`), and resending (`resend_msgs*`) |
| `query.rs` | Message list & media queries (`get_chat_msgs*`, `get_chat_media`), noticed/fresh state, and counts |
| `group.rs` | Group & broadcast creation, secrets, membership management, and name/description/avatar updates |
| `info_msg.rs` | Device messages (`add_device_msg*`) and in-chat info/E2EE notices (`add_info_msg*`) |
| `sync.rs` | Multi-device chat state synchronization (`SyncId`, `SyncAction`, `sync_alter_chat`) |
