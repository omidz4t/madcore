use super::*;
use crate::autorelay::login_param_from_host;
use crate::config::Config;
use crate::login_param::EnteredImapLoginParam;
use crate::test_utils::{TestContext, TestContextManager};
use crate::transport::add_pseudo_transport;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_panic_on_bad_credentials() {
    let t = TestContext::new().await;
    t.set_config(Config::Addr, Some("probably@unexistant.addr"))
        .await
        .unwrap();
    t.set_config(Config::MailPw, Some("123456")).await.unwrap();
    assert!(t.configure().await.is_err());

    t.assert_warns_or_errors(&["DNS resolution"]).await;
}

/// Tests that a configuration failing
/// before the first login attempt is still reported as a failure.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_early_configure_failure_is_reported() -> Result<()> {
    let t = TestContext::new().await;
    let mark_as_autorelay = false;
    let mut param = login_param_from_host("example.org", mark_as_autorelay);

    // An ongoing process, e.g. a backup import,
    // makes configuration fail without ever contacting a relay.
    let _ongoing = t.alloc_ongoing().await?;
    assert!(t.add_or_update_transport(&mut param).await.is_err());

    let event = t
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ConfigureProgress { .. }))
        .await;
    assert!(matches!(
        event,
        EventType::ConfigureProgress { progress: 0, .. }
    ));

    Ok(())
}

/// Tests that init_transports() fails on a bad code
/// and does nothing on a profile that already has a transport.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_init_transports() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = &tcm.unconfigured().await;
    assert!(t.init_transports(Some("not a qr code")).await.is_err());
    assert!(!t.is_configured().await?);

    let alice = &tcm.alice().await;
    let invite = "openpgp4fpr:79252762C34C5096AF57958F4FC3D21A81B0F0A7#a=cli%40invite.example&i=TbnwJ6lSvD5&s=0ejvbdFSQxB";
    alice.init_transports(Some(invite)).await?;
    let candidates = alice
        .sql
        .count("SELECT COUNT(*) FROM relay_candidates", ())
        .await?;
    assert_eq!(candidates, 0);
    assert_eq!(alice.count_transports().await?, 1);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_configured_param() -> Result<()> {
    let t = &TestContext::new().await;
    let entered_param = EnteredLoginParam {
        addr: "alice@example.org".to_string(),

        imap: EnteredImapLoginParam {
            user: "alice@example.net".to_string(),
            password: "foobar".to_string(),
            ..Default::default()
        },

        ..Default::default()
    };
    let skip_network = false;
    let configured_param = get_configured_param(t, &entered_param, skip_network).await?;
    assert_eq!(configured_param.imap_user, "alice@example.net");
    assert_eq!(configured_param.smtp_user, "");
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_relay_limit() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = &tcm.unconfigured().await;

    add_pseudo_transport(t, "primary@example.org").await?;
    assert_eq!(t.count_transports().await?, 1);
    t.check_relay_limit().await?;

    for i in 0..(MAX_RELAYS - 1) {
        add_pseudo_transport(t, &format!("transport{i}@example.org")).await?;
    }
    assert_eq!(t.count_transports().await?, MAX_RELAYS);
    assert_eq!(
        t.check_relay_limit().await.unwrap_err().to_string(),
        format!("You have reached the maximum number of relays ({MAX_RELAYS})")
    );

    t.delete_transport("transport0@example.org").await?;
    t.check_relay_limit().await?;

    Ok(())
}

/// Tests that if Alice adds maximum number of transports,
/// Bob sends messages to all of them.
///
/// This way we don't need to care about the order
/// of addresses advertised in the public key.
/// Previously the number of addresses
/// taken from the key was less than the maximum
/// number of advertised addresses.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_can_send_to_max_relays() -> Result<()> {
    let mut tcm = TestContextManager::new();

    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // One relay is added already by default.
    for i in 1..MAX_RELAYS {
        add_pseudo_transport(alice, &format!("transport{i}@example.org")).await?;
    }
    assert_eq!(alice.count_transports().await?, MAX_RELAYS);

    let bob_chat_id = bob.create_chat_id(alice).await;

    bob.set_config_bool(Config::BccSelf, false).await?;
    let sent = bob.send_text(bob_chat_id, "Hello!").await;
    assert_eq!(
        sent.recipients.split(' ').count(),
        MAX_RELAYS,
        "List of recipients is {}",
        sent.recipients
    );

    Ok(())
}
