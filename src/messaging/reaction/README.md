# Reaction (`src/messaging/reaction/`)

## Philosophy

`messaging/reaction/` manages emoji reactions attached to messages in regular chats and broadcast channels, keeping reaction storage, aggregation (`Reactions`), and wire-sending cleanly separated from core message rows.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `Reaction`, `Reactions`, `send_reaction`, `get_msg_reactions`, and `set_msg_reaction` |
| `broadcast_reactions.rs` | Aggregating, broadcasting, and receiving reactions in broadcast channels |
