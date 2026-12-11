# Events (`src/account/events/`)

## Philosophy

`account/events/` defines the asynchronous broadcast event bus that decouples core state transitions from UI frontends (desktop, Android, iOS, CLI, JSON-RPC).

Events are emitted **after** database transactions commit and use bounded overflow-dropping broadcast channels so slow UI listeners can never stall core I/O.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Events` broadcast channel, `EventEmitter`, and `Event` wrapper |
| `payload.rs` | `EventType` enum covering all core notifications and progress updates |
| `chatlist_events.rs` | Targeted helpers for emitting `ChatlistChanged` and `ChatlistItemChanged` events |
