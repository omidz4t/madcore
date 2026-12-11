# Logging (`src/common/log/`)

## Philosophy

`common/log/` routes core diagnostic messages (`info!`, `warn!`, `error!`) into the account's `EventType` stream rather than printing directly to stdout/stderr, so frontends (mobile, desktop, CLI, RPC) can display, filter, or record logs consistently.

Log macros short-circuit argument formatting when no `EventEmitter` is listening, keeping logging cheap in production.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `info!`, `warn!`, `error!` macros, `Context` log helpers, and `LogExt` trait |
| `stream.rs` | `LoggingStream` wrapper that logs underlying stream errors as events |
