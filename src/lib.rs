//! # Delta Chat Core Library

#![recursion_limit = "256"]
#![forbid(unsafe_code)]
#![warn(
    unused,
    clippy::correctness,
    missing_debug_implementations,
    missing_docs,
    closure_returning_async_block,
    clippy::all,
    clippy::wildcard_imports,
    clippy::needless_borrow,
    clippy::cast_lossless,
    clippy::unused_async,
    clippy::explicit_iter_loop,
    clippy::explicit_into_iter_loop,
    clippy::cloned_instead_of_copied,
    clippy::manual_is_variant_and,
    clippy::unnecessary_wraps
)]
#![cfg_attr(not(test), warn(clippy::arithmetic_side_effects))]
#![cfg_attr(not(test), forbid(clippy::indexing_slicing))]
#![cfg_attr(not(test), forbid(clippy::string_slice))]
#![allow(
    clippy::match_bool,
    clippy::mixed_read_write_in_expression,
    clippy::bool_assert_comparison,
    clippy::manual_split_once,
    clippy::format_push_string,
    clippy::bool_to_int_with_if
)]

#[macro_use]
extern crate num_derive;
#[macro_use]
extern crate smallvec;
#[macro_use]
extern crate rusqlite;
#[macro_use]
extern crate strum_macros;

// `common` and `storage` are declared first with `#[macro_use]` so logging macros
// (`info!`, `error!`) and `params_slice!` are in scope across every domain module.
#[macro_use]
pub mod common;
#[macro_use]
pub mod storage;

pub mod account;
pub mod features;
pub mod format;
pub mod messaging;
pub mod net;
pub mod security;
pub mod transport;

#[cfg(feature = "internals")]
#[path = "../tools/profiling/internals.rs"]
pub mod internals_for_benches;

#[cfg(test)]
#[path = "../tests/core/mod.rs"]
mod testing;

// Flat public re-exports for backwards compatibility with workspace crates and SDKs.
pub use account::events::{Event, EventEmitter, EventType, Events};
pub use account::stats::{SecurejoinSource, SecurejoinUiPath};
pub use account::{accounts, appversions, config, context, imex, push};
pub use common::{color, constants, log, release, stock_str, tools};
pub use features::{calls, location, peer_channels, webxdc};
pub use format::imf::receive as receive_imf;
pub use format::imf::{headerdef, mimeparser};
pub use format::text::{html, plaintext};
pub use messaging::{
    chat, chatlist, contact, download, ephemeral, message, pinned_messages, reaction, summary,
};
#[cfg(feature = "internals")]
pub use security::pgp;
pub use security::{key, qr, qr_code_generator, securejoin};
#[cfg(feature = "internals")]
pub use storage::sql;
pub use storage::{blob, storage_usage};
pub use transport::email::{login_param, provider, quota};

// Internal flat aliases so modules across domains can import peers concisely via `crate::*`.
pub(crate) use account::events::chatlist_events;
pub(crate) use account::{events, stats, sync};
pub(crate) use format::imf::mimefactory;
pub(crate) use format::text::{dehtml, simplify};
#[cfg(not(feature = "internals"))]
pub(crate) use security::pgp;
pub(crate) use security::{aheader, decrypt, keyupdate, token};
pub(crate) use storage::param;
#[cfg(not(feature = "internals"))]
pub(crate) use storage::sql;
#[cfg(test)]
pub(crate) use testing::test_utils;
pub(crate) use transport::email::{autorelay, configure, imap, smtp};
pub(crate) use transport::scheduler;

/// If set IMAP/incoming and SMTP/outgoing MIME messages will be printed.
pub const DCC_MIME_DEBUG: &str = "DCC_MIME_DEBUG";
