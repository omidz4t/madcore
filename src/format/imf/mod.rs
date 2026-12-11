//! Internet Message Format (RFC 5322) and MIME encoding, parsing, and reception (`DCP-0005`, `DCP-0009`).

pub mod headerdef;
pub(crate) mod mimefactory;
pub mod mimeparser;
pub mod receive;
