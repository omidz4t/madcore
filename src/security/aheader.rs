//! # Autocrypt header module.
//!
//! Parse and create [Autocrypt-headers](https://autocrypt.org/en/latest/level1.html#the-autocrypt-header)
//! per `DCP-0003 §4.1` (Autocrypt 1.1.0) and `DCP-0004 §4.1` (Autocrypt Key Gossip).

use std::fmt;
use std::sync::Arc;
use std::sync::atomic::Ordering;

use anyhow::{Context as _, Result, bail};

use crate::context::Context;
use crate::key::{DcKey, SignedPublicKey, decode_base64_key};

/// Possible values for encryption preference
#[derive(PartialEq, Eq, Debug, Default, Clone, Copy, FromPrimitive, ToPrimitive)]
#[repr(u8)]
pub enum EncryptPreference {
    #[default]
    NoPreference = 0,
    Mutual = 1,
}

impl fmt::Display for EncryptPreference {
    fn fmt(&self, fmt: &mut fmt::Formatter) -> fmt::Result {
        match *self {
            EncryptPreference::Mutual => write!(fmt, "mutual"),
            EncryptPreference::NoPreference => write!(fmt, "nopreference"),
        }
    }
}

impl EncryptPreference {
    fn new(s: &str) -> Result<Self> {
        match s {
            "mutual" => Ok(EncryptPreference::Mutual),
            "nopreference" => Ok(EncryptPreference::NoPreference),
            _ => bail!("Cannot parse encryption preference {s}"),
        }
    }
}

/// Autocrypt header
#[derive(Debug)]
pub struct Aheader {
    pub addr: String,
    pub public_key: SignedPublicKey,
    pub prefer_encrypt: EncryptPreference,
}

/// Parsed Autocrypt header with cache metadata to skip redundant verification and DB import.
#[derive(Debug)]
pub(crate) struct ParsedAheader {
    pub addr: String,
    pub public_key: Arc<SignedPublicKey>,
    pub raw_key_hash: [u8; 32],
    /// True if this exact key bytes are already verified and stored as the current DB key.
    pub already_imported: bool,
}

impl fmt::Display for Aheader {
    fn fmt(&self, fmt: &mut fmt::Formatter) -> fmt::Result {
        write!(fmt, "addr={};", self.addr.to_lowercase())?;
        if self.prefer_encrypt == EncryptPreference::Mutual {
            write!(fmt, " prefer-encrypt=mutual;")?;
        }
        // adds a whitespace every 78 characters, this allows
        // email crate to wrap the lines according to RFC 5322
        // (which may insert a linebreak before every whitespace)
        let b64 = self.public_key.to_base64();
        let mut keydata =
            String::with_capacity(b64.len().saturating_add(b64.len() / 78).saturating_add(1));
        for (i, b) in b64.bytes().enumerate() {
            #[expect(clippy::arithmetic_side_effects)]
            if i % 78 == 78 - "keydata=".len() {
                keydata.push(' ');
            }
            keydata.push(char::from(b));
        }
        write!(fmt, " keydata={keydata}")
    }
}

fn parse_aheader_attrs(s: &str) -> Result<(&str, &str, EncryptPreference)> {
    let mut addr: Option<&str> = None;
    let mut keydata: Option<&str> = None;
    let mut prefer_encrypt = EncryptPreference::default();

    for part in s.split(';') {
        let Some((key, value)) = part.trim().split_once('=') else {
            continue;
        };
        let key = key.trim();
        let value = value.trim();
        match key {
            "addr" => addr = Some(value),
            "keydata" => keydata = Some(value),
            "prefer-encrypt" => {
                prefer_encrypt = EncryptPreference::new(value).unwrap_or_default();
            }
            // Autocrypt-Level0: unknown attributes starting with an underscore can be safely ignored.
            k if k.starts_with('_') => {}
            // Autocrypt-Level0: unknown critical attribute, treat the header as invalid.
            _ => bail!("Unknown Autocrypt attribute found"),
        }
    }

    let addr = addr.context("Autocrypt header has no addr")?;
    let keydata = keydata.context("keydata attribute is not found")?;
    Ok((addr, keydata, prefer_encrypt))
}

impl Aheader {
    #[cfg(test)]
    pub(crate) fn from_str(s: &str) -> Result<Self> {
        let (addr, keydata, prefer_encrypt) = parse_aheader_attrs(s)?;
        let raw_bytes = decode_base64_key(keydata).context("Autocrypt key cannot be decoded")?;
        let public_key =
            SignedPublicKey::from_slice(&raw_bytes).context("Autocrypt key cannot be decoded")?;
        public_key
            .verify_bindings()
            .context("Autocrypt key cannot be verified")?;

        Ok(Aheader {
            addr: addr.to_string(),
            public_key,
            prefer_encrypt,
        })
    }

    /// Parses an Autocrypt or Autocrypt-Gossip header using the context's verified public key cache.
    ///
    /// If `expected_addr` is `Some`, rejects mismatched addresses before decoding or verifying keydata.
    pub(crate) fn from_str_cached(
        context: &Context,
        s: &str,
        expected_addr: Option<&str>,
    ) -> Result<ParsedAheader> {
        let (addr, keydata, _prefer_encrypt) = parse_aheader_attrs(s)?;
        if let Some(expected) = expected_addr
            && !deltachat_contact_tools::addr_cmp(addr, expected)
        {
            bail!("Autocrypt header address {addr:?} is not {expected:?}");
        }

        let raw_bytes = decode_base64_key(keydata).context("Autocrypt key cannot be decoded")?;
        let raw_key_hash = *blake3::hash(&raw_bytes).as_bytes();
        let version = context.sql.public_keys_version.load(Ordering::Acquire);
        if let Some((_fp, cached_key)) = context
            .public_key_cache
            .write()
            .get_verified_raw(version, &raw_key_hash)
        {
            return Ok(ParsedAheader {
                addr: addr.to_string(),
                public_key: cached_key,
                raw_key_hash,
                already_imported: true,
            });
        }

        let public_key =
            SignedPublicKey::from_slice(&raw_bytes).context("Autocrypt key cannot be decoded")?;
        public_key
            .verify_bindings()
            .context("Autocrypt key cannot be verified")?;

        Ok(ParsedAheader {
            addr: addr.to_string(),
            public_key: Arc::new(public_key),
            raw_key_hash,
            already_imported: false,
        })
    }
}

#[cfg(test)]
#[path = "aheader.spec.rs"]
mod tests;
