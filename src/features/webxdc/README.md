# WebXDC (`src/features/webxdc/`)

## Philosophy

`features/webxdc/` implements the [WebXDC](https://webxdc.org/) specification inside `madcore`: validating `.xdc` archives, reading manifests/icons/blobs safely without path traversal, storing ordered status updates (`msgs_status_updates`), and wiring specialized app integrations like Maps.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `.xdc` archive inspection, `WebxdcInfo`, `StatusUpdateItem`, status update persistence and sending |
| `integration.rs` | Helper for setting and attaching a custom/test WebXDC integration app |
| `maps_integration.rs` | Maps WebXDC integration for displaying chat locations inside a WebXDC app |
