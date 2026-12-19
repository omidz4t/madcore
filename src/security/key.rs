//! Cryptographic key module (`DCP-0003 §4.2`, `DCP-0007 §4.1`).

use std::collections::HashMap;
use std::fmt::{self, Write as _};
use std::io::Cursor;
use std::sync::Arc;
use std::sync::atomic::Ordering;

use anyhow::{Context as _, Result, bail, ensure};
use base64::Engine as _;
use deltachat_contact_tools::EmailAddress;
use pgp::composed::{Deserializable, SignedKeyDetails};
pub use pgp::composed::{SignedPublicKey, SignedSecretKey};
use pgp::crypto::aead::AeadAlgorithm;
use pgp::crypto::hash::HashAlgorithm;
use pgp::crypto::sym::SymmetricKeyAlgorithm;
use pgp::packet::{
    Features, KeyFlags, Notation, PacketTrait as _, SignatureConfig, SignatureType, Subpacket,
    SubpacketData,
};
use pgp::ser::Serialize;
use pgp::types::{CompressionAlgorithm, KeyDetails, KeyVersion};
use rand_old::thread_rng;
use tokio::runtime::Handle;

use crate::context::Context;
use crate::events::EventType;
use crate::log::LogExt;
use crate::tools::{self, time_elapsed};

fn key_armor_options() -> pgp::composed::ArmorOptions<'static> {
    pgp::composed::ArmorOptions {
        headers: None,

        // Explicitly disable optional CRC24 footer.
        // It is enabled by default as of version 0.21.1 of rPGP.
        include_checksum: false,
    }
}

/// Decodes a base64-encoded OpenPGP key, stripping ASCII/Unicode whitespace.
pub(crate) fn decode_base64_key(data: &str) -> Result<Vec<u8>> {
    if !data.bytes().any(|b| b.is_ascii_whitespace()) && data.is_ascii() {
        Ok(base64::engine::general_purpose::STANDARD.decode(data.as_bytes())?)
    } else {
        let mut cleaned = Vec::with_capacity(data.len());
        for c in data.chars() {
            if !c.is_whitespace() {
                let mut buf = [0u8; 4];
                cleaned.extend_from_slice(c.encode_utf8(&mut buf).as_bytes());
            }
        }
        Ok(base64::engine::general_purpose::STANDARD.decode(&cleaned)?)
    }
}

/// Cached verified OpenPGP public key entry for a peer fingerprint.
#[derive(Debug, Clone)]
pub(crate) struct CachedPublicKey {
    /// BLAKE3 hash of the normalized OpenPGP bytes currently stored in `public_keys`.
    pub(crate) stored_bytes_hash: [u8; 32],
    /// Parsed and cryptographically verified public key.
    pub(crate) key: Arc<SignedPublicKey>,
    /// Pre-extracted relay addresses from the verified direct key signature.
    pub(crate) relays: Option<Vec<String>>,
}

/// Bounded in-memory cache of verified peer public keys, version-tagged against `Sql::public_keys_version`.
#[derive(Debug, Default)]
pub(crate) struct PublicKeyCache {
    version: u64,
    by_fingerprint: HashMap<String, CachedPublicKey>,
    /// Maps BLAKE3(raw_incoming_key_bytes) -> (fingerprint, expected_stored_bytes_hash).
    /// A hit is valid iff `by_fingerprint[fp].stored_bytes_hash == expected_stored_bytes_hash`,
    /// guaranteeing tie-breaking and key updates remain 100% faithful.
    verified_raw_to_fp: HashMap<[u8; 32], (String, [u8; 32])>,
}

impl PublicKeyCache {
    const MAX_FINGERPRINTS: usize = 512;
    const MAX_RAW_HASHES: usize = 1024;

    fn sync_version(&mut self, version: u64) {
        if self.version != version {
            self.by_fingerprint.clear();
            self.verified_raw_to_fp.clear();
            self.version = version;
        }
    }

    pub(crate) fn get_by_fingerprint(
        &mut self,
        version: u64,
        fingerprint: &str,
    ) -> Option<CachedPublicKey> {
        self.sync_version(version);
        self.by_fingerprint.get(fingerprint).cloned()
    }

    /// Returns `(fingerprint, Arc<SignedPublicKey>)` if `raw_hash` was already verified and
    /// its merged result equals the key currently stored in `public_keys`.
    pub(crate) fn get_verified_raw(
        &mut self,
        version: u64,
        raw_hash: &[u8; 32],
    ) -> Option<(String, Arc<SignedPublicKey>)> {
        self.sync_version(version);
        let (fp, expected_stored_hash) = self.verified_raw_to_fp.get(raw_hash)?;
        let cached = self.by_fingerprint.get(fp)?;
        if cached.stored_bytes_hash == *expected_stored_hash {
            Some((fp.clone(), Arc::clone(&cached.key)))
        } else {
            None
        }
    }

    pub(crate) fn insert_stored(
        &mut self,
        version: u64,
        fingerprint: String,
        stored_bytes_hash: [u8; 32],
        raw_incoming_hash: Option<[u8; 32]>,
        key: Arc<SignedPublicKey>,
        relays: Option<Vec<String>>,
    ) {
        self.sync_version(version);
        if self.by_fingerprint.len() >= Self::MAX_FINGERPRINTS
            && !self.by_fingerprint.contains_key(&fingerprint)
        {
            self.by_fingerprint.clear();
            self.verified_raw_to_fp.clear();
        }
        if self.verified_raw_to_fp.len() >= Self::MAX_RAW_HASHES {
            self.verified_raw_to_fp.clear();
        }
        self.verified_raw_to_fp
            .insert(stored_bytes_hash, (fingerprint.clone(), stored_bytes_hash));
        if let Some(raw_hash) = raw_incoming_hash {
            self.verified_raw_to_fp
                .insert(raw_hash, (fingerprint.clone(), stored_bytes_hash));
        }
        self.by_fingerprint.insert(
            fingerprint,
            CachedPublicKey {
                stored_bytes_hash,
                key,
                relays,
            },
        );
    }

    pub(crate) fn record_raw_alias(
        &mut self,
        version: u64,
        raw_hash: [u8; 32],
        fingerprint: String,
        stored_bytes_hash: [u8; 32],
    ) {
        self.sync_version(version);
        if self.verified_raw_to_fp.len() >= Self::MAX_RAW_HASHES {
            self.verified_raw_to_fp.clear();
        }
        self.verified_raw_to_fp
            .insert(raw_hash, (fingerprint, stored_bytes_hash));
    }
}

/// Cached secret keyring (default key first), version-tagged against `Sql::keypairs_version`.
#[derive(Debug, Default)]
pub(crate) struct SelfSecretKeyringCache {
    version: u64,
    keys: Option<Arc<Vec<SignedSecretKey>>>,
}

impl SelfSecretKeyringCache {
    pub(crate) fn get(&self, version: u64) -> Option<Arc<Vec<SignedSecretKey>>> {
        if self.version == version {
            self.keys.clone()
        } else {
            None
        }
    }

    pub(crate) fn set(&mut self, version: u64, keys: Arc<Vec<SignedSecretKey>>) {
        self.version = version;
        self.keys = Some(keys);
    }
}

/// Loads a peer's public key and pre-extracted relay addresses from cache or `public_keys` table.
pub(crate) async fn load_public_key_cached(
    context: &Context,
    fingerprint: &str,
) -> Result<Option<CachedPublicKey>> {
    let version = context.sql.public_keys_version.load(Ordering::Acquire);
    if let Some(cached) = context
        .public_key_cache
        .write()
        .get_by_fingerprint(version, fingerprint)
    {
        return Ok(Some(cached));
    }

    let Some(public_key_bytes) = context
        .sql
        .query_row_optional(
            "SELECT public_key
             FROM public_keys
             WHERE fingerprint=?",
            (fingerprint,),
            |row| {
                let bytes: Vec<u8> = row.get(0)?;
                Ok(bytes)
            },
        )
        .await?
    else {
        return Ok(None);
    };

    let stored_bytes_hash = *blake3::hash(&public_key_bytes).as_bytes();
    let public_key = Arc::new(SignedPublicKey::from_slice(&public_key_bytes)?);
    let relays = crate::pgp::addresses_from_verified_public_key(&public_key);
    if context.sql.public_keys_version.load(Ordering::Acquire) == version {
        context.public_key_cache.write().insert_stored(
            version,
            fingerprint.to_string(),
            stored_bytes_hash,
            None,
            Arc::clone(&public_key),
            relays.clone(),
        );
    }
    Ok(Some(CachedPublicKey {
        stored_bytes_hash,
        key: public_key,
        relays,
    }))
}

/// Convenience trait for working with keys.
///
/// This trait is implemented for rPGP's [SignedPublicKey] and
/// [SignedSecretKey] types and makes working with them a little
/// easier in the deltachat world.
pub trait DcKey: Serialize + Deserializable + Clone {
    /// Create a key from some bytes.
    fn from_slice(bytes: &[u8]) -> Result<Self> {
        let res = <Self as Deserializable>::from_bytes(Cursor::new(bytes));
        if let Ok(res) = res {
            return Ok(res);
        }

        // Workaround for keys imported using
        // Delta Chat core < 1.0.0.
        // Old Delta Chat core had a bug
        // that resulted in treating CRC24 checksum
        // as part of the key when reading ASCII Armor.
        // Some users that started using Delta Chat in 2019
        // have such corrupted keys with garbage bytes at the end.
        //
        // Garbage is at least 3 bytes long
        // and may be longer due to padding
        // at the end of the real key data
        // and importing the key multiple times.
        //
        // If removing 10 bytes is not enough,
        // the key is likely actually corrupted.
        for garbage_bytes in 3..std::cmp::min(bytes.len(), 10) {
            let res = <Self as Deserializable>::from_bytes(Cursor::new(
                bytes
                    .get(..bytes.len().saturating_sub(garbage_bytes))
                    .unwrap_or_default(),
            ));
            if let Ok(res) = res {
                return Ok(res);
            }
        }

        // Removing garbage bytes did not help, return the error.
        Ok(res?)
    }

    /// Create a key from a base64 string.
    fn from_base64(data: &str) -> Result<Self> {
        let bytes = decode_base64_key(data)?;
        Self::from_slice(&bytes)
    }

    /// Create a key from an ASCII-armored string.
    fn from_asc(data: &str) -> Result<Self> {
        let bytes = data.as_bytes();
        let res = Self::from_armor_single(Cursor::new(bytes));
        let (key, _headers) = match res {
            Err(pgp::errors::Error::NoMatchingPacket { .. }) => match Self::is_private() {
                true => bail!("No private key packet found"),
                false => bail!("No public key packet found"),
            },
            _ => res.context("rPGP error")?,
        };
        Ok(key)
    }

    /// Serialise the key as bytes.
    fn to_bytes(&self) -> Vec<u8> {
        // Not using Serialize::to_bytes() to make clear *why* it is
        // safe to ignore this error.
        // Because we write to a Vec<u8> the io::Write impls never
        // fail and we can hide this error.
        let mut buf = Vec::new();
        self.to_writer(&mut buf)
            .expect("Writing to Vec<u8> cannot fail");
        buf
    }

    /// Serialise the key to a base64 string.
    fn to_base64(&self) -> String {
        base64::engine::general_purpose::STANDARD.encode(DcKey::to_bytes(self))
    }

    /// Serialise the key to ASCII-armored representation.
    // Since .to_armored_string() are actual methods on SignedPublicKey and
    // SignedSecretKey we can not generically implement this.
    fn to_asc(&self) -> String;

    /// The fingerprint for the key.
    fn dc_fingerprint(&self) -> Fingerprint;

    /// Whether the key is private (or public).
    fn is_private() -> bool;
}

/// Converts secret key to public key.
///
/// `addr` is the address used in the User ID which is generated for compatibility.
/// `relay_addrs` is the comma-separated list of relay addresses.
pub(crate) fn secret_key_to_public_key(
    mut signed_secret_key: SignedSecretKey,
    timestamp: u32,
    addr: &str,
    relay_addrs: &str,
) -> Result<SignedPublicKey> {
    // Make sure timestamp of created signatures
    // is not in the past compared to the primary key timestamp.
    let timestamp = std::cmp::max(
        signed_secret_key.primary_key.created_at(),
        pgp::types::Timestamp::from_secs(timestamp),
    );

    // Subpackets that we want to share between DKS and User ID signature.
    let common_subpackets = || -> Result<Vec<Subpacket>> {
        let keyflags = {
            let mut keyflags = KeyFlags::default();
            keyflags.set_certify(true);
            keyflags.set_sign(true);
            keyflags
        };
        let features = {
            let mut features = Features::default();
            features.set_seipd_v1(true);
            features.set_seipd_v2(true);
            features
        };

        Ok(vec![
            Subpacket::critical(SubpacketData::SignatureCreationTime(timestamp))?,
            Subpacket::regular(SubpacketData::IssuerFingerprint(
                signed_secret_key.fingerprint(),
            ))?,
            Subpacket::regular(SubpacketData::KeyFlags(keyflags))?,
            Subpacket::regular(SubpacketData::Features(features))?,
            Subpacket::regular(SubpacketData::PreferredSymmetricAlgorithms(smallvec![
                SymmetricKeyAlgorithm::AES256,
                SymmetricKeyAlgorithm::AES192,
                SymmetricKeyAlgorithm::AES128
            ]))?,
            Subpacket::regular(SubpacketData::PreferredHashAlgorithms(smallvec![
                HashAlgorithm::Sha256,
                HashAlgorithm::Sha384,
                HashAlgorithm::Sha512,
                HashAlgorithm::Sha224,
            ]))?,
            Subpacket::regular(SubpacketData::PreferredCompressionAlgorithms(smallvec![
                CompressionAlgorithm::ZLIB,
                CompressionAlgorithm::ZIP,
            ]))?,
            Subpacket::regular(SubpacketData::PreferredAeadAlgorithms(smallvec![(
                SymmetricKeyAlgorithm::AES256,
                AeadAlgorithm::Ocb
            )]))?,
            Subpacket::regular(SubpacketData::IsPrimary(true))?,
        ])
    };

    // RFC 4880 required that Transferable Public Key (aka OpenPGP Certificate)
    // contains at least one User ID:
    // <https://www.rfc-editor.org/rfc/rfc4880#section-11.1>
    // RFC 9580 does not require User ID even for V4 certificates anymore:
    // <https://www.rfc-editor.org/rfc/rfc9580.html#name-openpgp-version-4-certifica>
    //
    // We do not use and do not expect User ID in any keys,
    // but nevertheless include User ID in V4 keys for compatibility with clients that follow RFC 4880.
    // RFC 9580 also recommends including User ID into V4 keys:
    // <https://www.rfc-editor.org/rfc/rfc9580.html#section-5.2.3.10-8>
    //
    // We do not support keys older than V4 and are not going
    // to include User ID in newer V6 keys as all clients that support V6
    // should support keys without User ID.
    let users = if signed_secret_key.version() == KeyVersion::V4 {
        let user_id = format!("<{addr}>");

        let mut rng = thread_rng();
        // Self-signature is a "positive certification",
        // see <https://www.ietf.org/archive/id/draft-gallagher-openpgp-signatures-02.html#name-certification-signature-typ>.
        let mut user_id_signature_config = SignatureConfig::from_key(
            &mut rng,
            &signed_secret_key.primary_key,
            SignatureType::CertPositive,
        )?;
        user_id_signature_config.hashed_subpackets = common_subpackets()?;
        user_id_signature_config.unhashed_subpackets = vec![Subpacket::regular(
            SubpacketData::IssuerKeyId(signed_secret_key.legacy_key_id()),
        )?];
        let user_id_packet =
            pgp::packet::UserId::from_str(pgp::types::PacketHeaderVersion::New, &user_id)?;
        let signature = user_id_signature_config.sign_certification(
            &signed_secret_key.primary_key,
            &signed_secret_key.primary_key.public_key(),
            &pgp::types::Password::empty(),
            user_id_packet.tag(),
            &user_id_packet,
        )?;
        vec![user_id_packet.into_signed(signature)]
    } else {
        vec![]
    };

    let direct_signatures = {
        let mut rng = thread_rng();
        let mut direct_key_signature_config = SignatureConfig::from_key(
            &mut rng,
            &signed_secret_key.primary_key,
            SignatureType::Key,
        )?;
        direct_key_signature_config.hashed_subpackets = common_subpackets()?;
        let notation = Notation {
            readable: true,
            name: "relays@chatmail.at".into(),
            value: relay_addrs.to_string().into(),
        };
        direct_key_signature_config
            .hashed_subpackets
            .push(Subpacket::regular(SubpacketData::Notation(notation))?);
        let direct_key_signature = direct_key_signature_config.sign_key(
            &signed_secret_key.primary_key,
            &pgp::types::Password::empty(),
            signed_secret_key.primary_key.public_key(),
        )?;
        vec![direct_key_signature]
    };

    signed_secret_key.details = SignedKeyDetails {
        revocation_signatures: vec![],
        direct_signatures,
        users,
        user_attributes: vec![],
    };

    Ok(signed_secret_key.to_public_key())
}

/// Attempts to load own public key.
///
/// Returns `None` if no secret key is generated yet.
pub(crate) async fn load_self_public_key_opt(context: &Context) -> Result<Option<SignedPublicKey>> {
    let mut lock = context.self_public_key.lock().await;

    if let Some(ref public_key) = *lock {
        return Ok(Some(public_key.clone()));
    }

    let Some(secret_key_bytes) = context
        .sql
        .query_row_optional(
            "SELECT private_key
             FROM keypairs
             WHERE id=(SELECT value FROM config WHERE keyname='key_id')",
            (),
            |row| {
                let bytes: Vec<u8> = row.get(0)?;
                Ok(bytes)
            },
        )
        .await?
    else {
        return Ok(None);
    };
    let signed_secret_key = SignedSecretKey::from_slice(&secret_key_bytes)?;
    let timestamp = context
        .sql
        .query_get_value::<u32>(
            "SELECT MAX(timestamp)
             FROM (SELECT add_timestamp AS timestamp
                   FROM transports
                   UNION ALL
                   SELECT remove_timestamp AS timestamp
                   FROM removed_transports)",
            (),
        )
        .await?
        .context("No transports configured")?;
    let addr = context.get_primary_self_addr().await?;
    let all_addrs = context.get_self_addrs().await?.join(",");
    let signed_public_key =
        secret_key_to_public_key(signed_secret_key, timestamp, &addr, &all_addrs)?;
    *lock = Some(signed_public_key.clone());

    Ok(Some(signed_public_key))
}

/// Loads own public key.
///
/// If no key is generated yet, generates a new one.
pub(crate) async fn load_self_public_key(context: &Context) -> Result<SignedPublicKey> {
    match load_self_public_key_opt(context).await? {
        Some(public_key) => Ok(public_key),
        None => {
            generate_keypair(context).await?;
            let public_key = load_self_public_key_opt(context)
                .await?
                .context("Secret key generated, but public key cannot be created")?;
            Ok(public_key)
        }
    }
}

/// Ensures a private key exists for the configured user.
///
/// Normally the private key is generated when the first message is
/// sent but in a few locations there are no such guarantees,
/// e.g. when exporting keys, and calling this function ensures a
/// private key will be present.
pub async fn ensure_secret_key_exists(context: &Context) -> Result<()> {
    load_self_public_key(context).await?;
    Ok(())
}

/// Returns our own public keyring.
///
/// No keys are generated and at most one key is returned.
pub(crate) async fn load_self_public_keyring(context: &Context) -> Result<Vec<SignedPublicKey>> {
    if let Some(public_key) = load_self_public_key_opt(context).await? {
        Ok(vec![public_key])
    } else {
        Ok(vec![])
    }
}

/// Returns own public key fingerprint in (not human-readable) hex representation.
/// This is the fingerprint format that is used in the database.
///
/// If no key is generated yet, generates a new one.
///
/// For performance reasons, the fingerprint is cached after the first invocation.
pub(crate) async fn self_fingerprint(context: &Context) -> Result<&str> {
    if let Some(fp) = context.self_fingerprint.get() {
        Ok(fp)
    } else {
        let fp = load_self_public_key(context).await?.dc_fingerprint().hex();
        Ok(context.self_fingerprint.get_or_init(|| fp))
    }
}

/// Returns own public key fingerprint in (not human-readable) hex representation.
/// This is the fingerprint format that is used in the database.
///
/// Returns `None` if no key is generated yet.
///
/// For performance reasons, the fingerprint is cached after the first invocation.
pub(crate) async fn self_fingerprint_opt(context: &Context) -> Result<Option<&str>> {
    if let Some(fp) = context.self_fingerprint.get() {
        Ok(Some(fp))
    } else if let Some(key) = load_self_public_key_opt(context).await? {
        let fp = key.dc_fingerprint().hex();
        Ok(Some(context.self_fingerprint.get_or_init(|| fp)))
    } else {
        Ok(None)
    }
}

pub(crate) async fn load_self_secret_key(context: &Context) -> Result<SignedSecretKey> {
    let keyring = load_self_secret_keyring_arc(context).await?;
    if let Some(first) = keyring.first() {
        return Ok(first.clone());
    }
    let secret = generate_keypair(context).await?;
    Ok(secret)
}

pub(crate) async fn load_self_secret_keyring_arc(
    context: &Context,
) -> Result<Arc<Vec<SignedSecretKey>>> {
    let version = context.sql.keypairs_version.load(Ordering::Acquire);
    if let Some(keys) = context.self_secret_keyring.read().get(version) {
        return Ok(keys);
    }

    let keys: Vec<SignedSecretKey> = context
        .sql
        .query_map_vec(
            r#"SELECT private_key
               FROM keypairs
               ORDER BY id=(SELECT value FROM config WHERE keyname='key_id') DESC"#,
            (),
            |row| {
                let bytes: Vec<u8> = row.get(0)?;
                Ok(bytes)
            },
        )
        .await?
        .into_iter()
        .filter_map(|bytes| SignedSecretKey::from_slice(&bytes).log_err(context).ok())
        .collect();
    let arc = Arc::new(keys);
    if !arc.is_empty() && context.sql.keypairs_version.load(Ordering::Acquire) == version {
        context
            .self_secret_keyring
            .write()
            .set(version, Arc::clone(&arc));
    }
    Ok(arc)
}

#[cfg(test)]
pub(crate) async fn load_self_secret_keyring(context: &Context) -> Result<Vec<SignedSecretKey>> {
    let arc = load_self_secret_keyring_arc(context).await?;
    Ok((*arc).clone())
}

impl DcKey for SignedPublicKey {
    fn to_asc(&self) -> String {
        // Not using .to_armored_string() to make clear *why* it is
        // safe to ignore this error.
        // Because we write to a Vec<u8> the io::Write impls never
        // fail and we can hide this error.
        let mut buf = Vec::new();
        self.to_armored_writer(&mut buf, key_armor_options())
            .unwrap_or_default();
        std::string::String::from_utf8(buf).unwrap_or_default()
    }

    fn is_private() -> bool {
        false
    }

    fn dc_fingerprint(&self) -> Fingerprint {
        self.fingerprint().into()
    }
}

impl DcKey for SignedSecretKey {
    fn to_asc(&self) -> String {
        // Not using .to_armored_string() to make clear *why* it is
        // safe to do these unwraps.
        // Because we write to a Vec<u8> the io::Write impls never
        // fail and we can hide this error.  The string is always ASCII.
        let mut buf = Vec::new();
        self.to_armored_writer(&mut buf, key_armor_options())
            .unwrap_or_default();
        std::string::String::from_utf8(buf).unwrap_or_default()
    }

    fn is_private() -> bool {
        true
    }

    fn dc_fingerprint(&self) -> Fingerprint {
        self.fingerprint().into()
    }
}

async fn generate_keypair(context: &Context) -> Result<SignedSecretKey> {
    let addr = context.get_primary_self_addr().await?;
    let addr = EmailAddress::new(&addr)?;
    let _public_key_guard = context.self_public_key.lock().await;

    // Check if the key appeared while we were waiting on the lock.
    match load_keypair(context).await? {
        Some(key_pair) => Ok(key_pair),
        None => {
            let start = tools::Time::now();
            info!(context, "Generating keypair.");
            let keypair = Handle::current()
                .spawn_blocking(move || crate::pgp::create_keypair(addr))
                .await??;

            store_self_keypair(context, &keypair).await?;
            info!(
                context,
                "Keypair generated in {:.3}s.",
                time_elapsed(&start).as_secs(),
            );
            Ok(keypair)
        }
    }
}

pub(crate) async fn load_keypair(context: &Context) -> Result<Option<SignedSecretKey>> {
    let res = context
        .sql
        .query_row_optional(
            "SELECT private_key
                 FROM keypairs
                 WHERE id=(SELECT value FROM config WHERE keyname='key_id')",
            (),
            |row| {
                let sec_bytes: Vec<u8> = row.get(0)?;
                Ok(sec_bytes)
            },
        )
        .await?;

    let signed_secret_key = if let Some(sec_bytes) = res {
        Some(SignedSecretKey::from_slice(&sec_bytes)?)
    } else {
        None
    };

    Ok(signed_secret_key)
}

/// Stores own keypair in the database and sets it as a default.
///
/// Fails if we already have a key, so it is not possible to
/// have more than one key for new setups. Existing setups
/// may still have more than one key for compatibility.
pub(crate) async fn store_self_keypair(
    context: &Context,
    signed_secret_key: &SignedSecretKey,
) -> Result<()> {
    // This public key is stored in the database
    // only for backwards compatibility.
    //
    // It should not be used e.g. in Autocrypt headers or vCards.
    // Use `secret_key_to_public_key()` function instead,
    // which adds relay list to the signature.
    let signed_public_key = signed_secret_key.to_public_key();
    let mut config_cache_lock = context.sql.config_cache.write().await;
    let new_key_id = context
        .sql
        .transaction(|transaction| {
            let public_key = DcKey::to_bytes(&signed_public_key);
            let secret_key = DcKey::to_bytes(signed_secret_key);

            // private_key and public_key columns
            // are UNIQUE since migration 107,
            // so this fails if we already have this key.
            transaction
                .execute(
                    "INSERT INTO keypairs (public_key, private_key)
                     VALUES (?,?)",
                    (&public_key, &secret_key),
                )
                .context("Failed to insert keypair")?;

            let new_key_id = transaction.last_insert_rowid();

            // This will fail if we already have `key_id`.
            //
            // Setting default key is only possible if we don't
            // have a key already.
            transaction.execute(
                "INSERT INTO config (keyname, value) VALUES ('key_id', ?)",
                (new_key_id,),
            )?;
            Ok(new_key_id)
        })
        .await?;
    context.sql.invalidate_keypairs();
    context.emit_event(EventType::AccountsItemChanged);
    config_cache_lock.insert("key_id".to_string(), Some(new_key_id.to_string()));
    Ok(())
}

/// Saves a keypair as the default keys.
///
/// This API is used for testing purposes
/// to avoid generating the key in tests.
/// Use import/export APIs instead.
pub async fn preconfigure_keypair(context: &Context, secret_data: &str) -> Result<()> {
    let secret = SignedSecretKey::from_asc(secret_data)?;
    store_self_keypair(context, &secret).await?;
    Ok(())
}

/// A key fingerprint
#[derive(
    Clone, Eq, PartialEq, PartialOrd, Ord, Hash, serde::Serialize, serde::Deserialize,
)]
pub struct Fingerprint(Vec<u8>);

impl Fingerprint {
    /// Creates new fingerprint.
    ///
    /// It is 160-bit (20 bytes) for v4 keys and 32 bytes for v6 keys.
    pub fn new(v: Vec<u8>) -> Fingerprint {
        debug_assert!(v.len() == 20 || v.len() == 32);
        Fingerprint(v)
    }

    /// Make a hex string from the fingerprint.
    ///
    /// Use [std::fmt::Display] or [ToString::to_string] to get a
    /// human-readable formatted string.
    pub fn hex(&self) -> String {
        hex::encode_upper(&self.0)
    }

    /// Make a human-readable fingerprint.
    pub fn human_readable(&self) -> String {
        let mut f = String::new();
        // Split key into chunks of 4 with space and newline at 20 chars
        for (i, c) in self.hex().chars().enumerate() {
            if i > 0 && i % 20 == 0 {
                writeln!(&mut f).ok();
            } else if i > 0 && i % 4 == 0 {
                write!(&mut f, " ").ok();
            }
            write!(&mut f, "{c}").ok();
        }
        f
    }
}

impl From<pgp::types::Fingerprint> for Fingerprint {
    fn from(fingerprint: pgp::types::Fingerprint) -> Fingerprint {
        Self::new(fingerprint.as_bytes().into())
    }
}

impl fmt::Debug for Fingerprint {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Fingerprint")
            .field("hex", &self.hex())
            .finish()
    }
}

/// Parse a human-readable or otherwise formatted fingerprint.
impl std::str::FromStr for Fingerprint {
    type Err = anyhow::Error;

    fn from_str(input: &str) -> Result<Self> {
        let hex_repr: String = input
            .to_uppercase()
            .chars()
            .filter(|&c| c.is_ascii_hexdigit())
            .collect();
        let v: Vec<u8> = hex::decode(&hex_repr)?;
        ensure!(
            v.len() == 20 || v.len() == 32,
            "wrong fingerprint length: {hex_repr}"
        );
        let fp = Fingerprint::new(v);
        Ok(fp)
    }
}

#[cfg(test)]
#[path = "key.spec.rs"]
mod tests;
