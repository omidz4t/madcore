# Messaging (`src/messaging/`)

## Philosophy

`messaging/` is the **core domain layer** of `madcore`: chats, chatlists, summaries, contacts, messages, reactions, pinned messages, disappearing (ephemeral) timers, and manual large-message downloads.

This domain defines the user-facing concepts that UIs, JSON-RPC, and C-FFI interact with. Over time, remaining direct calls from `messaging/` into `imap`/`smtp` should be lifted behind the `transport/` abstraction so domain rules remain completely transport-agnostic.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index exposing all messaging submodules |
| `chat/` | `Chat`, `ChatId`, groups, broadcasts, drafts, sending, forwarding, queries, info messages, and sync |
| `chatlist.rs` | `Chatlist` querying, filtering, sorting, and archived chat counts |
| `summary.rs` | `Summary` preview text/state calculation for chatlist items |
| `contact.rs` | `Contact`, `ContactId`, address book, verification status, blocking, and recently-seen tracking |
| `message.rs` | `Message`, `MsgId`, `Viewtype`, `MessageState`, deletion, read receipts, and search |
| `reaction/` | Emoji reactions and broadcast reaction aggregation |
| `pinned_messages.rs` | Pinning/unpinning messages in chats and handling wire pin updates |
| `ephemeral.rs` | Disappearing message timers (`Timer`) and scheduled deletion |
| `download/` | Pre-message / post-message state and manual download of large attachments |
