use super::*;

#[test]
fn test_expand_param_vector() {
    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Imap,
            hostname: "example.net".to_string(),
            port: 0,
            socket: Socket::Ssl,
            username: "foobar".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );

    assert_eq!(
        v,
        vec![ServerParams {
            protocol: Protocol::Imap,
            hostname: "example.net".to_string(),
            port: 993,
            socket: Socket::Ssl,
            username: "foobar".to_string(),
        }],
    );

    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Smtp,
            hostname: "example.net".to_string(),
            port: 123,
            socket: Socket::Automatic,
            username: "foobar".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );

    assert_eq!(
        v,
        vec![
            ServerParams {
                protocol: Protocol::Smtp,
                hostname: "example.net".to_string(),
                port: 123,
                socket: Socket::Ssl,
                username: "foobar".to_string(),
            },
            ServerParams {
                protocol: Protocol::Smtp,
                hostname: "example.net".to_string(),
                port: 123,
                socket: Socket::Starttls,
                username: "foobar".to_string(),
            },
        ],
    );

    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Smtp,
            hostname: "example.net".to_string(),
            port: 123,
            socket: Socket::Plain,
            username: "foobar".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );
    assert_eq!(
        v,
        vec![ServerParams {
            protocol: Protocol::Smtp,
            hostname: "example.net".to_string(),
            port: 123,
            socket: Socket::Plain,
            username: "foobar".to_string(),
        }],
    );

    // Test that "example.net" is tried after "*.example.net".
    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Imap,
            hostname: "".to_string(),
            port: 10480,
            socket: Socket::Ssl,
            username: "foobar".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );
    assert_eq!(
        v,
        vec![
            ServerParams {
                protocol: Protocol::Imap,
                hostname: "imap.example.net".to_string(),
                port: 10480,
                socket: Socket::Ssl,
                username: "foobar".to_string(),
            },
            ServerParams {
                protocol: Protocol::Imap,
                hostname: "mail.example.net".to_string(),
                port: 10480,
                socket: Socket::Ssl,
                username: "foobar".to_string(),
            },
            ServerParams {
                protocol: Protocol::Imap,
                hostname: "example.net".to_string(),
                port: 10480,
                socket: Socket::Ssl,
                username: "foobar".to_string(),
            }
        ],
    );

    // Test that TLS is preferred to STARTTLS
    // when the port and security are not set.
    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Smtp,
            hostname: "example.net".to_string(),
            port: 0,
            socket: Socket::Automatic,
            username: "foobar".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );
    assert_eq!(
        v,
        vec![
            ServerParams {
                protocol: Protocol::Smtp,
                hostname: "example.net".to_string(),
                port: 465,
                socket: Socket::Ssl,
                username: "foobar".to_string(),
            },
            ServerParams {
                protocol: Protocol::Smtp,
                hostname: "example.net".to_string(),
                port: 587,
                socket: Socket::Starttls,
                username: "foobar".to_string(),
            },
        ],
    );

    // Test that email address is used as the default username.
    // We do not try other usernames
    // such as the local part of the address
    // as this is very uncommon configuration
    // and not worth doubling the number of candidates to try.
    // If such configuration is used, email provider
    // should provide XML autoconfig.
    let v = expand_param_vector(
        vec![ServerParams {
            protocol: Protocol::Imap,
            hostname: "example.net".to_string(),
            port: 0,
            socket: Socket::Automatic,
            username: "".to_string(),
        }],
        "foobar@example.net",
        "example.net",
    );
    assert_eq!(
        v,
        vec![
            ServerParams {
                protocol: Protocol::Imap,
                hostname: "example.net".to_string(),
                port: 993,
                socket: Socket::Ssl,
                username: "foobar@example.net".to_string(),
            },
            ServerParams {
                protocol: Protocol::Imap,
                hostname: "example.net".to_string(),
                port: 143,
                socket: Socket::Starttls,
                username: "foobar@example.net".to_string(),
            },
        ],
    );
}
