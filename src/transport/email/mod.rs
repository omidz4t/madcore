//! Email/Chatmail transport backend (IMAP, SMTP, autoconfiguration, and relay parameters).

pub(crate) mod autorelay;
pub(crate) mod configure;
pub(crate) mod imap;
pub mod login_param;
pub mod provider;
pub mod quota;
pub(crate) mod smtp;
