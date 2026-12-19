use std::sync::{Arc, LazyLock};
use std::time::Duration;

use super::*;
use crate::test_utils::{TestContext, TestContextManager, alice_keypair};
use crate::tools::SystemTime;
use crate::transport::add_pseudo_transport;

static KEYPAIR: LazyLock<SignedSecretKey> = LazyLock::new(alice_keypair);

#[test]
fn test_from_armored_string() {
    let private_key = SignedSecretKey::from_asc(
        "-----BEGIN PGP PRIVATE KEY BLOCK-----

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
7yPJeQ==
=KZk/
-----END PGP PRIVATE KEY BLOCK-----",
    )
    .expect("failed to decode");
    let binary = DcKey::to_bytes(&private_key);
    SignedSecretKey::from_slice(&binary).expect("invalid private key");
}

#[test]
fn test_asc_roundtrip() {
    let key = KEYPAIR.clone().to_public_key();
    let asc = key.to_asc();
    let key2 = SignedPublicKey::from_asc(&asc).unwrap();
    assert_eq!(key, key2);

    let key = KEYPAIR.clone();
    let asc = key.to_asc();
    let key2 = SignedSecretKey::from_asc(&asc).unwrap();
    assert_eq!(key, key2);
}

#[test]
fn test_from_slice_roundtrip() {
    let private_key = KEYPAIR.clone();
    let public_key = KEYPAIR.clone().to_public_key();

    let binary = DcKey::to_bytes(&public_key);
    let public_key2 = SignedPublicKey::from_slice(&binary).expect("invalid public key");
    assert_eq!(public_key, public_key2);

    let binary = DcKey::to_bytes(&private_key);
    let private_key2 = SignedSecretKey::from_slice(&binary).expect("invalid private key");
    assert_eq!(private_key, private_key2);
}

#[test]
fn test_from_slice_bad_data() {
    let mut bad_data: [u8; 4096] = [0; 4096];
    for (i, v) in bad_data.iter_mut().enumerate() {
        *v = (i & 0xff) as u8;
    }
    for j in 0..(4096 / 40) {
        let slice = &bad_data.get(j..j + 4096 / 2 + j).unwrap();
        assert!(SignedPublicKey::from_slice(slice).is_err());
        assert!(SignedSecretKey::from_slice(slice).is_err());
    }
}

/// Tests workaround for Delta Chat core < 1.0.0
/// which parsed CRC24 at the end of ASCII Armor
/// as the part of the key.
/// Depending on the alignment and the number of
/// `=` characters at the end of the key,
/// this resulted in various number of garbage
/// octets at the end of the key, starting from 3 octets,
/// but possibly 4 or 5 and maybe more octets
/// if the key is imported multiple times.
#[test]
fn test_ignore_trailing_garbage() {
    // Test several variants of garbage.
    for garbage in [
        b"\x02\xfc\xaa\x38\x4b\x5c".as_slice(),
        b"\x02\xfc\xaa".as_slice(),
        b"\x01\x02\x03\x04\x05".as_slice(),
    ] {
        let private_key = KEYPAIR.clone();

        let mut binary = DcKey::to_bytes(&private_key);
        binary.extend(garbage);

        let private_key2 = SignedSecretKey::from_slice(&binary).expect("Failed to ignore garbage");

        assert_eq!(private_key.dc_fingerprint(), private_key2.dc_fingerprint());
    }
}

#[test]
fn test_base64_roundtrip() {
    let key = KEYPAIR.clone().to_public_key();
    let base64 = key.to_base64();
    let key2 = SignedPublicKey::from_base64(&base64).unwrap();
    assert_eq!(key, key2);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_load_self_generate_public() {
    let t = TestContext::new().await;
    add_pseudo_transport(&t, "alice@example.org").await.unwrap();
    let key = load_self_public_key(&t).await;
    assert!(key.is_ok());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_load_self_generate_secret() {
    let t = TestContext::new().await;
    add_pseudo_transport(&t, "alice@example.org").await.unwrap();
    let key = load_self_secret_key(&t).await;
    assert!(key.is_ok());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_load_self_generate_concurrent() {
    use std::thread;

    let t = TestContext::new().await;
    add_pseudo_transport(&t, "alice@example.org").await.unwrap();
    let thr0 = {
        let ctx = t.clone();
        thread::spawn(move || {
            tokio::runtime::Runtime::new()
                .unwrap()
                .block_on(load_self_public_key(&ctx))
        })
    };
    let thr1 = {
        let ctx = t.clone();
        thread::spawn(move || {
            tokio::runtime::Runtime::new()
                .unwrap()
                .block_on(load_self_public_key(&ctx))
        })
    };
    let res0 = thr0.join().unwrap();
    let res1 = thr1.join().unwrap();

    // Fingerprints must be the same, but OpenPGP certificate may differ for v6 keys
    // because of non-deterministic salted signatures.
    assert_eq!(res0.unwrap().fingerprint(), res1.unwrap().fingerprint());
}

/// Tests that setting a default key second time is not allowed.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_save_self_key_twice() {
    // Saving the same key twice should result in only one row in
    // the keypairs table.
    let t = TestContext::new().await;
    let ctx = Arc::new(t);

    let nrows = async || {
        ctx.sql
            .count("SELECT COUNT(*) FROM keypairs;", ())
            .await
            .unwrap()
    };
    assert_eq!(nrows().await, 0);
    store_self_keypair(&ctx, &KEYPAIR).await.unwrap();
    assert_eq!(nrows().await, 1);

    // Saving a second key fails.
    let res = store_self_keypair(&ctx, &KEYPAIR).await;
    assert!(res.is_err());

    assert_eq!(nrows().await, 1);
}

/// Tests that key signature timestamp
/// is not in the past compared to the primary key creation timestamp.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_signature_not_in_the_past() -> Result<()> {
    let mut tcm = TestContextManager::new();

    let t = &tcm.unconfigured().await;
    t.configure_addr("foo@example.org").await;

    SystemTime::shift(Duration::from_secs(600));

    let key = load_self_public_key(t).await?;
    assert!(key.details.direct_signatures[0].created().unwrap() >= key.primary_key.created_at());

    Ok(())
}

#[test]
fn test_fingerprint_from_str() {
    let res = Fingerprint::new(vec![
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
    ]);

    let fp: Fingerprint = "0102030405060708090A0B0c0d0e0F1011121314".parse().unwrap();
    assert_eq!(fp, res);

    let fp: Fingerprint = "zzzz 0102 0304 0506\n0708090a0b0c0D0E0F1011121314 yyy"
        .parse()
        .unwrap();
    assert_eq!(fp, res);

    assert!("1".parse::<Fingerprint>().is_err());
}

#[test]
fn test_fingerprint_hex() {
    let fp = Fingerprint::new(vec![
        1, 2, 4, 8, 16, 32, 64, 128, 255, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
    ]);
    assert_eq!(fp.hex(), "0102040810204080FF0A0B0C0D0E0F1011121314");
}

#[test]
fn test_fingerprint_to_string() {
    let fp = Fingerprint::new(vec![
        1, 2, 4, 8, 16, 32, 64, 128, 255, 1, 2, 4, 8, 16, 32, 64, 128, 255, 19, 20,
    ]);
    assert_eq!(
        fp.human_readable(),
        "0102 0408 1020 4080 FF01\n0204 0810 2040 80FF 1314"
    );
}

mod ensure_secret_key_exists {
    use super::*;

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_prexisting() {
        let t = TestContext::new_alice().await;
        assert!(ensure_secret_key_exists(&t).await.is_ok());
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_not_configured() {
        let t = TestContext::new().await;
        assert!(ensure_secret_key_exists(&t).await.is_err());
    }
}
