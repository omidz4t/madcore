# Features (`src/features/`)

## Philosophy

`features/` contains rich interactive capabilities built *on top of* `messaging/`, `net/`, and `account/`: WebXDC mini-apps, Iroh realtime peer channels, WebRTC call signaling, and GPS location streaming.

Keeping these features in their own domain prevents optional application-level capabilities from bloating core chat/message modules.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index exposing `calls`, `location`, `peer_channels`, and `webxdc` |
| `webxdc/` | WebXDC `.xdc` zip app inspection, status updates, and maps/test integrations |
| `peer_channels.rs` | Ephemeral Iroh gossip realtime channels for WebXDC apps |
| `calls.rs` | WebRTC call signaling, call state tracking, and ICE server discovery |
| `location.rs` | Live GPS location streaming, KML encoding/parsing, and location queries |
