use mailparse::MailHeaderMap as _;

use super::*;
use crate::test_utils::TestContext;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mixed_up_mime() -> Result<()> {
    // "Mixed Up" mail as received when sending an encrypted
    // message using Delta Chat Desktop via ProtonMail IMAP/SMTP
    // Bridge.
    let mixed_up_mime = include_bytes!("../../assets/test-data/message/protonmail-mixed-up.eml");
    let mail = mailparse::parse_mail(mixed_up_mime)?;
    assert!(get_autocrypt_mime(&mail).is_none());
    assert!(get_mixed_up_mime(&mail).is_some());
    assert!(get_attachment_mime(&mail).is_none());

    // Same "Mixed Up" mail repaired by Thunderbird 78.9.0.
    //
    // It added `X-Enigmail-Info: Fixed broken PGP/MIME message`
    // header although the repairing is done by the built-in
    // OpenPGP support, not Enigmail.
    let repaired_mime = include_bytes!("../../assets/test-data/message/protonmail-repaired.eml");
    let mail = mailparse::parse_mail(repaired_mime)?;
    assert!(get_autocrypt_mime(&mail).is_some());
    assert!(get_mixed_up_mime(&mail).is_none());
    assert!(get_attachment_mime(&mail).is_none());

    // Another form of "Mixed Up" mail created by Google Workspace,
    // where original message is turned into attachment to empty plaintext message.
    let attachment_mime =
        include_bytes!("../../assets/test-data/message/google-workspace-mixed-up.eml");
    let mail = mailparse::parse_mail(attachment_mime)?;
    assert!(get_autocrypt_mime(&mail).is_none());
    assert!(get_mixed_up_mime(&mail).is_none());
    assert!(get_attachment_mime(&mail).is_some());

    let bob = TestContext::new_bob().await;
    let (mut decrypted, expected_sender_fingerprint) = decrypt(&bob, &mail).await?.unwrap();
    assert_eq!(expected_sender_fingerprint, None);
    let decrypted = decrypted.as_data_vec()?;
    let decrypted = mailparse::parse_mail(&decrypted)?;
    assert_eq!(decrypted.ctype.mimetype, "multipart/signed");
    let signed_part = &decrypted.subparts[0];
    assert_eq!(
        signed_part.headers.get_first_value("Subject").unwrap(),
        "Hello, Bob!"
    );
    assert_eq!(
        signed_part.subparts[0].get_body()?,
        "Hello from Thunderbird!\r\n\r\n"
    );

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mixed_up_mime_long() -> Result<()> {
    // Long "mixed-up" mail as received when sending an encrypted message using Delta Chat
    // Desktop via MS Exchange (actually made with TB though).
    let mixed_up_mime = include_bytes!("../../assets/test-data/message/mixed-up-long.eml");

    let bob = TestContext::new_bob().await;
    let mail = mailparse::parse_mail(mixed_up_mime)?;
    let (mut decrypted, expected_sender_fingerprint) = decrypt(&bob, &mail).await?.unwrap();
    assert_eq!(expected_sender_fingerprint, None);
    let decrypted = decrypted.as_data_vec()?;
    let decrypted = mailparse::parse_mail(&decrypted)?;
    assert_eq!(decrypted.ctype.mimetype, "multipart/signed");
    let text_part = &decrypted.subparts[0].subparts[0];
    assert_eq!(text_part.ctype.mimetype, "text/plain");
    let text = text_part.get_body()?;
    assert!(text.starts_with("//! # Blob directory management."));
    assert!(text.len() > 50000);

    assert!(get_autocrypt_mime(&mail).is_none());
    assert!(get_mixed_up_mime(&mail).is_some());
    assert!(get_attachment_mime(&mail).is_none());

    Ok(())
}
