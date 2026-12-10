//! Cryptography, OpenPGP, Autocrypt, SecureJoin verification, and QR codes.

pub(crate) mod aheader;
pub(crate) mod decrypt;
pub mod key;
pub(crate) mod keyupdate;
#[cfg(feature = "internals")]
pub mod pgp;
#[cfg(not(feature = "internals"))]
pub(crate) mod pgp;
pub mod qr;
pub mod qr_code_generator;
pub mod securejoin;
pub(crate) mod token;
