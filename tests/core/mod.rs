//! Shared test utilities and cross-module integration specs.

pub(crate) mod test_utils;

#[path = "account_events.spec.rs"]
mod account_events;
#[path = "aeap.spec.rs"]
mod aeap;
mod pre_messages;
#[path = "verified_chats.spec.rs"]
mod verified_chats;
