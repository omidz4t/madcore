use super::*;

use crate::net::update_connection_history;
use crate::test_utils::TestContext;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sort_by_connection_timestamp() {
    let alice = &TestContext::new_alice().await;
    let now = time();

    let ipv6_addr = IpAddr::V6(Ipv6Addr::new(0x2a01, 0x4f8, 0x241, 0x4ce8, 0, 0, 0, 2));
    let ipv4_addr = IpAddr::V4(Ipv4Addr::new(116, 202, 233, 236));

    assert_eq!(
        sort_by_connection_timestamp(
            alice,
            vec![
                SocketAddr::new(ipv6_addr, 993),
                SocketAddr::new(ipv4_addr, 993)
            ],
            "imap",
            "nine.testrun.org"
        )
        .await
        .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 993),
            SocketAddr::new(ipv4_addr, 993)
        ]
    );
    update_connection_history(
        alice,
        "imap",
        "nine.testrun.org",
        993,
        "116.202.233.236",
        now,
    )
    .await
    .unwrap();
    assert_eq!(
        sort_by_connection_timestamp(
            alice,
            vec![
                SocketAddr::new(ipv6_addr, 993),
                SocketAddr::new(ipv4_addr, 993)
            ],
            "imap",
            "nine.testrun.org"
        )
        .await
        .unwrap(),
        vec![
            SocketAddr::new(ipv4_addr, 993),
            SocketAddr::new(ipv6_addr, 993),
        ]
    );

    assert_eq!(
        sort_by_connection_timestamp(
            alice,
            vec![
                SocketAddr::new(ipv6_addr, 465),
                SocketAddr::new(ipv4_addr, 465)
            ],
            "smtp",
            "nine.testrun.org"
        )
        .await
        .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 465),
            SocketAddr::new(ipv4_addr, 465),
        ]
    );
    update_connection_history(
        alice,
        "smtp",
        "nine.testrun.org",
        465,
        "116.202.233.236",
        now,
    )
    .await
    .unwrap();
    assert_eq!(
        sort_by_connection_timestamp(
            alice,
            vec![
                SocketAddr::new(ipv6_addr, 465),
                SocketAddr::new(ipv4_addr, 465)
            ],
            "smtp",
            "nine.testrun.org"
        )
        .await
        .unwrap(),
        vec![
            SocketAddr::new(ipv4_addr, 465),
            SocketAddr::new(ipv6_addr, 465),
        ]
    );

    update_connection_history(
        alice,
        "imap",
        "nine.testrun.org",
        993,
        "2a01:4f8:241:4ce8::2",
        now,
    )
    .await
    .unwrap();
    assert_eq!(
        sort_by_connection_timestamp(
            alice,
            vec![
                SocketAddr::new(ipv6_addr, 993),
                SocketAddr::new(ipv4_addr, 993)
            ],
            "imap",
            "nine.testrun.org"
        )
        .await
        .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 993),
            SocketAddr::new(ipv4_addr, 993)
        ]
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_lookup_cache() {
    let alice = &TestContext::new_alice().await;

    let ipv4_addr = IpAddr::V4(Ipv4Addr::new(116, 202, 233, 236));
    let ipv6_addr = IpAddr::V6(Ipv6Addr::new(0x2a01, 0x4f8, 0x241, 0x4ce8, 0, 0, 0, 2));

    let now = time();
    assert!(
        lookup_cache(alice, "nine.testrun.org", 587, "smtp", now)
            .await
            .unwrap()
            .is_empty()
    );

    update_cache(alice, "nine.testrun.org", "116.202.233.236", now)
        .await
        .unwrap();

    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 587, "smtp", now)
            .await
            .unwrap(),
        vec![SocketAddr::new(ipv4_addr, 587)]
    );

    // Cache should be returned for other ports and no ALPN as well,
    // port and ALPN should only affect the order
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 443, "", now)
            .await
            .unwrap(),
        vec![SocketAddr::new(ipv4_addr, 443)]
    );

    update_cache(alice, "nine.testrun.org", "2a01:4f8:241:4ce8::2", now + 30)
        .await
        .unwrap();

    // New DNS cache entry should go first.
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 443, "", now + 60)
            .await
            .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 443),
            SocketAddr::new(ipv4_addr, 443)
        ],
    );

    // After successful connection to SMTP over port 465 using IPv4 address,
    // IPv4 address has higher priority.
    update_connection_history(
        alice,
        "smtp",
        "nine.testrun.org",
        465,
        "116.202.233.236",
        now + 100,
    )
    .await
    .unwrap();
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 465, "smtp", now + 120)
            .await
            .unwrap(),
        vec![
            SocketAddr::new(ipv4_addr, 465),
            SocketAddr::new(ipv6_addr, 465)
        ]
    );

    // For other ports and ALPNs order remains the same.
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 993, "imap", now + 120)
            .await
            .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 993),
            SocketAddr::new(ipv4_addr, 993)
        ],
    );
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 465, "imap", now + 120)
            .await
            .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 465),
            SocketAddr::new(ipv4_addr, 465)
        ],
    );
    assert_eq!(
        lookup_cache(alice, "nine.testrun.org", 993, "smtp", now + 120)
            .await
            .unwrap(),
        vec![
            SocketAddr::new(ipv6_addr, 993),
            SocketAddr::new(ipv4_addr, 993)
        ],
    );
}

#[test]
fn test_merge_with_cache() {
    let first_addr = IpAddr::V4(Ipv4Addr::new(192, 168, 1, 1));
    let second_addr = IpAddr::V4(Ipv4Addr::new(192, 168, 1, 2));

    // If there is no cache, just return resolved addresses.
    {
        let resolved_addrs = vec![
            SocketAddr::new(first_addr, 993),
            SocketAddr::new(second_addr, 993),
        ];
        let cache = vec![];
        assert_eq!(
            merge_with_cache(resolved_addrs.clone(), cache),
            resolved_addrs
        );
    }

    // If cache contains address that is not in resolution results,
    // it is inserted in the merged result.
    {
        let resolved_addrs = vec![SocketAddr::new(first_addr, 993)];
        let cache = vec![SocketAddr::new(second_addr, 993)];
        assert_eq!(
            merge_with_cache(resolved_addrs, cache),
            vec![
                SocketAddr::new(first_addr, 993),
                SocketAddr::new(second_addr, 993),
            ]
        );
    }

    // If cache contains address that is already in resolution results,
    // it is not duplicated.
    {
        let resolved_addrs = vec![
            SocketAddr::new(first_addr, 993),
            SocketAddr::new(second_addr, 993),
        ];
        let cache = vec![SocketAddr::new(second_addr, 993)];
        assert_eq!(
            merge_with_cache(resolved_addrs, cache),
            vec![
                SocketAddr::new(first_addr, 993),
                SocketAddr::new(second_addr, 993),
            ]
        );
    }

    // If DNS resolvers returns a lot of results,
    // we should try cached results before going through all
    // the resolver results.
    {
        let resolved_addrs = vec![
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 1)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 2)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 3)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 4)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 5)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 6)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 7)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 8)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 9)), 993),
        ];
        let cache = vec![SocketAddr::new(second_addr, 993)];
        assert_eq!(
            merge_with_cache(resolved_addrs, cache),
            vec![
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 1)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 2)), 993),
                SocketAddr::new(second_addr, 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 3)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 4)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 5)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 6)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 7)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 8)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 9)), 993),
            ]
        );
    }

    // Even if cache already contains all the incorrect results
    // that resolver returns, this should not result in them being sorted to the top.
    // Cache has known to work result returned first,
    // so we should try it after the second result.
    {
        let resolved_addrs = vec![
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 1)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 2)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 3)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 4)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 5)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 6)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 7)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 8)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 9)), 993),
        ];
        let cache = vec![
            SocketAddr::new(second_addr, 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 9)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 8)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 7)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 6)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 5)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 4)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 3)), 993),
            SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 2)), 993),
        ];
        assert_eq!(
            merge_with_cache(resolved_addrs, cache),
            vec![
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 1)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 2)), 993),
                SocketAddr::new(second_addr, 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 9)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 8)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 7)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 6)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 5)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 4)), 993),
                SocketAddr::new(IpAddr::V4(Ipv4Addr::new(127, 0, 0, 3)), 993),
            ]
        );
    }
}
