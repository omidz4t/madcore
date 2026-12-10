use super::*;
use crate::test_utils::TestContext;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_background_fetch_leaves_smtp_alone() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.start_io().await;
    alice.wait_for_all_work_done().await;

    let smtp = match *alice.scheduler.inner.read().await {
        InnerSchedulerState::Started(ref scheduler) => scheduler.smtp.state.connectivity.clone(),
        _ => panic!("scheduler is not running"),
    };
    smtp.set_working(&alice);

    alice.background_fetch().await?;
    assert!(!smtp.get_all_work_done());
    assert!(alice.scheduler.is_running().await);

    alice
        .assert_warns_or_errors(&[
            "No IMAP connection candidates provided",
            "IMAP got rate limited",
        ])
        .await;
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_combine_connectivities() {
    assert_eq!(combine_connectivities(&[]), Connectivity::NotConnected);
    assert_eq!(
        combine_connectivities(&[Connectivity::NotConnected]),
        Connectivity::NotConnected
    );
    assert_eq!(
        combine_connectivities(&[Connectivity::Connecting]),
        Connectivity::Connecting
    );
    assert_eq!(
        combine_connectivities(&[Connectivity::Working]),
        Connectivity::Working
    );
    assert_eq!(
        combine_connectivities(&[Connectivity::Connected]),
        Connectivity::Connected
    );
    assert_eq!(
        combine_connectivities(&[
            Connectivity::Working,
            Connectivity::Connected,
            Connectivity::NotConnected,
            Connectivity::Connecting
        ]),
        Connectivity::Working
    );
    assert_eq!(
        combine_connectivities(&[
            Connectivity::Connected,
            Connectivity::NotConnected,
            Connectivity::Connecting
        ]),
        Connectivity::Connected
    );
    assert_eq!(
        combine_connectivities(&[Connectivity::NotConnected, Connectivity::Connecting]),
        Connectivity::Connecting
    );
}
