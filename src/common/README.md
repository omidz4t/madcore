# Common (`src/common/`)

## Philosophy

`common/` is the foundational layer shared across all other domains. It holds crate-wide constants, logging macros, general-purpose utilities, deterministic color generation, translatable stock strings, and build release metadata.

`common/` is declared **first** in `src/lib.rs` with `#[macro_use]` so `info!` and `error!` are automatically in scope everywhere in the crate. New code added here should remain lightweight and avoid pulling in higher-level domain logic wherever possible.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Domain index; declares `#[macro_use] pub mod log;` first |
| `log/` | Event-backed logging macros (`info!`, `warn!`, `error!`) and error-logging stream adapter |
| `constants.rs` | Core constants and shared enums (`Blocked`, `Chattype`, limits, flags) |
| `tools.rs` | Time helpers, compression, ID/secret generation, text utilities, and `ensure_and_debug_assert*!` macros |
| `color.rs` | Consistent OKLCh color generation for contacts and chats |
| `stock_str.rs` | Translatable UI stock strings and system message text builders |
| `release.rs` | Build release date parsed from `release-date.in` |
