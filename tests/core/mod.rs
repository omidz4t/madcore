//! Shared test utilities and cross-module integration specs.

pub(crate) mod test_utils;

#[path = "account_events.spec.rs"]
mod account_events;
#[path = "aeap.spec.rs"]
mod aeap;
#[path = "e2ee.spec.rs"]
mod e2ee;
mod pre_messages;
#[path = "shared_secret_decryption.spec.rs"]
mod shared_secret_decryption;
#[path = "verified_chats.spec.rs"]
mod verified_chats;
