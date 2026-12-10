use super::*;
use crate::{login_param::EnteredCertificateChecks, provider::Socket, qr::Qr};

macro_rules! login_options_just_pw {
    ($pw: expr) => {
        LoginOptions::V1 {
            mail_pw: $pw,
            imap_host: None,
            imap_port: None,
            imap_username: None,
            imap_password: None,
            imap_security: None,
            smtp_host: None,
            smtp_port: None,
            smtp_username: None,
            smtp_password: None,
            smtp_security: None,
            certificate_checks: None,
        }
    };
}

#[test]
fn minimal_no_options() -> Result<()> {
    let result = decode_login("dclogin://email@host.tld?p=123&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123".to_owned()));
    } else {
        bail!("wrong type")
    }
    let result = decode_login("dclogin://email@host.tld/?p=123456&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123456".to_owned()));
    } else {
        bail!("wrong type")
    }
    let result = decode_login("dclogin://email@host.tld/ignored/path?p=123456&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123456".to_owned()));
    } else {
        bail!("wrong type")
    }
    Ok(())
}
#[test]
fn minimal_no_options_no_double_slash() -> Result<()> {
    let result = decode_login("dclogin:email@host.tld?p=123&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123".to_owned()));
    } else {
        bail!("wrong type")
    }
    let result = decode_login("dclogin:email@host.tld/?p=123456&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123456".to_owned()));
    } else {
        bail!("wrong type")
    }
    let result = decode_login("dclogin:email@host.tld/ignored/path?p=123456&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(options, login_options_just_pw!("123456".to_owned()));
    } else {
        bail!("wrong type")
    }
    Ok(())
}

#[test]
fn no_version_set() {
    assert!(decode_login("dclogin:email@host.tld?p=123").is_err());
}

#[test]
fn invalid_version_set() {
    assert!(decode_login("dclogin:email@host.tld?p=123&v=").is_err());
    assert!(decode_login("dclogin:email@host.tld?p=123&v=%40").is_err());
    assert!(decode_login("dclogin:email@host.tld?p=123&v=-20").is_err());
    assert!(decode_login("dclogin:email@host.tld?p=123&v=hi").is_err());
}

#[test]
fn version_too_new() -> Result<()> {
    let result = decode_login("dclogin:email@host.tld/?p=123456&v=2")?;
    if let Qr::Login { options, .. } = result {
        assert_eq!(options, LoginOptions::UnsuportedVersion(2));
    } else {
        bail!("wrong type");
    }
    let result = decode_login("dclogin:email@host.tld/?p=123456&v=5")?;
    if let Qr::Login { options, .. } = result {
        assert_eq!(options, LoginOptions::UnsuportedVersion(5));
    } else {
        bail!("wrong type");
    }
    Ok(())
}

#[test]
fn all_advanced_options() -> Result<()> {
    let result = decode_login(
        "dclogin:email@host.tld?p=secret&v=1&ih=imap.host.tld&ip=4000&iu=max&ipw=87654&is=ssl&ic=1&sh=mail.host.tld&sp=3000&su=max@host.tld&spw=3242HS&ss=plain&sc=3",
    )?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(
            options,
            LoginOptions::V1 {
                mail_pw: "secret".to_owned(),
                imap_host: Some("imap.host.tld".to_owned()),
                imap_port: Some(4000),
                imap_username: Some("max".to_owned()),
                imap_password: Some("87654".to_owned()),
                imap_security: Some(Socket::Ssl),
                smtp_host: Some("mail.host.tld".to_owned()),
                smtp_port: Some(3000),
                smtp_username: Some("max@host.tld".to_owned()),
                smtp_password: Some("3242HS".to_owned()),
                smtp_security: Some(Socket::Plain),
                certificate_checks: Some(EnteredCertificateChecks::Strict),
            }
        );
    } else {
        bail!("wrong type")
    }
    Ok(())
}

#[test]
fn uri_encoded_login() -> Result<()> {
    let result = decode_login("dclogin:username@%5b192.168.1.1%5d?p=1234&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "username@[192.168.1.1]".to_owned());
        assert_eq!(options, login_options_just_pw!("1234".to_owned()));
    } else {
        bail!("wrong type")
    }
    Ok(())
}

#[test]
fn uri_encoded_password() -> Result<()> {
    let result = decode_login(
        "dclogin:email@host.tld?p=%7BDaehFl%3B%22as%40%21fhdodn5%24234%22%7B%7Dfg&v=1",
    )?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "email@host.tld".to_owned());
        assert_eq!(
            options,
            login_options_just_pw!("{DaehFl;\"as@!fhdodn5$234\"{}fg".to_owned())
        );
    } else {
        bail!("wrong type")
    }
    Ok(())
}

#[test]
fn email_with_plus_extension() -> Result<()> {
    let result = decode_login("dclogin:usename+extension@host?p=1234&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "usename+extension@host".to_owned());
        assert_eq!(options, login_options_just_pw!("1234".to_owned()));
    } else {
        bail!("wrong type")
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_decode_dclogin_ipv4() -> Result<()> {
    let result = decode_login("dclogin://test@[127.0.0.1]?p=1234&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(address, "test@[127.0.0.1]".to_owned());
        assert_eq!(options, login_options_just_pw!("1234".to_owned()));
    } else {
        unreachable!("wrong type");
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_decode_dclogin_ipv6() -> Result<()> {
    let result =
        decode_login("dclogin://test@[2001:0db8:85a3:0000:0000:8a2e:0370:7334]?p=1234&v=1")?;
    if let Qr::Login { address, options } = result {
        assert_eq!(
            address,
            "test@[2001:0db8:85a3:0000:0000:8a2e:0370:7334]".to_owned()
        );
        assert_eq!(options, login_options_just_pw!("1234".to_owned()));
    } else {
        unreachable!("wrong type");
    }
    Ok(())
}
