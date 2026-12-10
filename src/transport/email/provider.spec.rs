use super::*;

#[test]
fn test_legacy_domain_overrides() -> Result<()> {
    let nauta = legacy_settings_for_addr("alice@nauta.cu")?;
    assert_eq!(nauta.max_smtp_rcpt_to, Some(20));
    assert!(nauta.disable_strict_tls);
    assert!(nauta.worse_media_quality);
    let servers = nauta.autoconfig_servers.unwrap();
    assert_eq!(servers.len(), 2);
    assert_eq!(servers[0].hostname, "imap.nauta.cu");
    assert_eq!(servers[1].hostname, "smtp.nauta.cu");

    let unknown = legacy_settings_for_addr("alice@example.org")?;
    assert_eq!(unknown.autoconfig_servers, None);
    assert_eq!(unknown.max_smtp_rcpt_to, None);
    assert!(!unknown.disable_strict_tls);
    assert!(!unknown.worse_media_quality);

    assert!(legacy_settings_for_addr("not-an-email").is_err());
    Ok(())
}
