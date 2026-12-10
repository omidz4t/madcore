use super::*;
use crate::test_utils::TestContext;
use pretty_assertions::assert_eq;

#[test]
fn test_entered_certificate_checks_display() {
    use std::string::ToString;

    assert_eq!(
        "accept_invalid_certificates".to_string(),
        EnteredCertificateChecks::AcceptInvalidCertificates.to_string()
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_entered_login_param() -> Result<()> {
    let t = &TestContext::new().await;

    t.set_config(Config::Addr, Some("alice@example.org"))
        .await?;
    t.set_config(Config::MailPw, Some("foobarbaz")).await?;

    let param = EnteredLoginParam::load_legacy(t).await?;
    assert_eq!(param.addr, "alice@example.org");
    assert_eq!(
        param.certificate_checks,
        EnteredCertificateChecks::Automatic
    );

    t.set_config(Config::ImapCertificateChecks, Some("1"))
        .await?;
    let param = EnteredLoginParam::load_legacy(t).await?;
    assert_eq!(param.certificate_checks, EnteredCertificateChecks::Strict);

    // Fail to load invalid settings, but do not panic.
    t.set_config(Config::ImapCertificateChecks, Some("999"))
        .await?;
    assert!(EnteredLoginParam::load_legacy(t).await.is_err());

    Ok(())
}
