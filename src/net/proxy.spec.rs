use super::*;
use crate::config::Config;
use crate::test_utils::TestContext;
use std::net::{Ipv4Addr, Ipv6Addr};

#[test]
fn test_socks5_url() {
    let proxy_config = ProxyConfig::from_url("socks5://127.0.0.1:9050").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            // IPv4 address is parsed as a domain and not url::Host::Ipv4.
            // This is expected: <https://github.com/servo/rust-url/issues/767>.
            // We only need a distinction for IPv6 to remove square brackets
            // before passing the address to `lookup_host()`.
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 9050,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "socks5://127.0.0.1:9050".to_string());

    let proxy_config = ProxyConfig::from_url("socks5://[::1]:9050").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            // IPv6 address should be recognized as IPv6 address and not "[::1]" hostname.
            // Otherwise we may try to resolve "[::1]" and fail to connect.
            host: url::Host::Ipv6(Ipv6Addr::LOCALHOST),
            port: 9050,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "socks5://[::1]:9050".to_string());

    let proxy_config = ProxyConfig::from_url("socks5://foo:bar@127.0.0.1:9150").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 9150,
            user_password: Some(("foo".to_string(), "bar".to_string()))
        })
    );

    let proxy_config = ProxyConfig::from_url("socks5://%66oo:b%61r@127.0.0.1:9150").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 9150,
            user_password: Some(("foo".to_string(), "bar".to_string()))
        })
    );

    let proxy_config = ProxyConfig::from_url("socks5://127.0.0.1:80").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 80,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("socks5://127.0.0.1").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 1080,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("socks5://127.0.0.1:1080").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("127.0.0.1".to_string()),
            port: 1080,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("socks5://my-proxy.example.org").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Socks5(Socks5Config {
            host: url::Host::Domain("my-proxy.example.org".to_string()),
            port: 1080,
            user_password: None
        })
    );
    assert_eq!(
        proxy_config.to_url(),
        "socks5://my-proxy.example.org:1080".to_string()
    );
}

#[test]
fn test_http_url() {
    let proxy_config = ProxyConfig::from_url("http://127.0.0.1").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("http://[::1]").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Ipv6(Ipv6Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "http://[::1]:80".to_string());

    let proxy_config = ProxyConfig::from_url("http://127.0.0.1:80").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "http://127.0.0.1:80".to_string());

    let proxy_config = ProxyConfig::from_url("http://[::1]:80").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Ipv6(Ipv6Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "http://[::1]:80".to_string());

    let proxy_config = ProxyConfig::from_url("http://127.0.0.1:443").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 443,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "http://127.0.0.1:443".to_string());

    let proxy_config = ProxyConfig::from_url("http://my-proxy.example.org").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Http(HttpConfig {
            host: url::Host::Domain("my-proxy.example.org".to_string()),
            port: 80,
            user_password: None
        })
    );
    assert_eq!(
        proxy_config.to_url(),
        "http://my-proxy.example.org:80".to_string()
    );
}

#[test]
fn test_https_url() {
    let proxy_config = ProxyConfig::from_url("https://127.0.0.1").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 443,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("https://127.0.0.1:80").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("https://[::1]:80").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Ipv6(Ipv6Addr::LOCALHOST),
            port: 80,
            user_password: None
        })
    );

    let proxy_config = ProxyConfig::from_url("https://127.0.0.1:443").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Ipv4(Ipv4Addr::LOCALHOST),
            port: 443,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "https://127.0.0.1:443".to_string());

    let proxy_config = ProxyConfig::from_url("https://[::1]:443").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Ipv6(Ipv6Addr::LOCALHOST),
            port: 443,
            user_password: None
        })
    );
    assert_eq!(proxy_config.to_url(), "https://[::1]:443".to_string());

    let proxy_config = ProxyConfig::from_url("https://my-proxy.example.org").unwrap();
    assert_eq!(
        proxy_config,
        ProxyConfig::Https(HttpConfig {
            host: url::Host::Domain("my-proxy.example.org".to_string()),
            port: 443,
            user_password: None
        })
    );
    assert_eq!(
        proxy_config.to_url(),
        "https://my-proxy.example.org:443".to_string()
    );
}

#[test]
fn test_http_connect_request() {
    assert_eq!(
        http_connect_request("example.org", 143, Some(("aladdin", "opensesame"))),
        "CONNECT example.org:143 HTTP/1.1\r\nHost: example.org:143\r\nProxy-Authorization: Basic YWxhZGRpbjpvcGVuc2VzYW1l\r\n\r\n"
    );
    assert_eq!(
        http_connect_request("example.net", 587, None),
        "CONNECT example.net:587 HTTP/1.1\r\nHost: example.net:587\r\n\r\n"
    );
}

#[test]
fn test_shadowsocks_url() {
    // Example URL from <https://shadowsocks.org/doc/sip002.html>.
    let proxy_config =
        ProxyConfig::from_url("ss://YWVzLTEyOC1nY206dGVzdA@192.168.100.1:8888#Example1").unwrap();
    assert!(matches!(proxy_config, ProxyConfig::Shadowsocks(_)));
}

#[test]
fn test_invalid_proxy_url() {
    assert!(ProxyConfig::from_url("foobar://127.0.0.1:9050").is_err());
    assert!(ProxyConfig::from_url("abc").is_err());

    // This caused panic before shadowsocks 1.22.0.
    assert!(ProxyConfig::from_url("ss://foo:bar@127.0.0.1:9999").is_err());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_socks5_migration() -> Result<()> {
    let t = TestContext::new().await;

    // Test that config is migrated on attempt to load even if disabled.
    t.set_config(Config::Socks5Host, Some("127.0.0.1")).await?;
    t.set_config(Config::Socks5Port, Some("9050")).await?;

    let proxy_config = ProxyConfig::load(&t).await?;
    // Even though proxy is not enabled, config should be migrated.
    assert_eq!(proxy_config, None);

    assert_eq!(
        t.get_config(Config::ProxyUrl).await?.unwrap(),
        "socks5://127.0.0.1:9050"
    );
    Ok(())
}

// Test SOCKS5 setting migration if proxy was never configured.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_socks5_migration_unconfigured() -> Result<()> {
    let t = TestContext::new().await;

    // Try to load config to trigger migration.
    assert_eq!(ProxyConfig::load(&t).await?, None);

    assert_eq!(t.get_config(Config::ProxyEnabled).await?, None);
    assert_eq!(
        t.get_config(Config::ProxyUrl).await?.unwrap(),
        String::new()
    );
    Ok(())
}

// Test SOCKS5 setting migration if SOCKS5 host is empty.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_socks5_migration_empty() -> Result<()> {
    let t = TestContext::new().await;

    t.set_config(Config::Socks5Host, Some("")).await?;

    // Try to load config to trigger migration.
    assert_eq!(ProxyConfig::load(&t).await?, None);

    assert_eq!(t.get_config(Config::ProxyEnabled).await?, None);
    assert_eq!(
        t.get_config(Config::ProxyUrl).await?.unwrap(),
        String::new()
    );
    Ok(())
}
