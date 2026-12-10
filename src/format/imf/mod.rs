//! Internet Message Format (RFC 5322) and MIME encoding, parsing, and reception.

pub mod headerdef;
pub(crate) mod mimefactory;
pub mod mimeparser;
pub mod receive_imf;
