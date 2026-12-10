use super::*;

// The following three tests demonstrate, when made to fail, the log output being
// directed to the correct test output.

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_with_alice() {
    let alice = TestContext::builder().configure_alice().build(None).await;
    alice.ctx.emit_event(EventType::Info("hello".into()));
    // panic!("Alice fails");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_with_bob() {
    let bob = TestContext::builder().configure_bob().build(None).await;
    bob.ctx.emit_event(EventType::Info("there".into()));
    // panic!("Bob fails");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_with_both() {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;

    alice.ctx.emit_event(EventType::Info("hello".into()));
    bob.ctx.emit_event(EventType::Info("there".into()));
    // panic!("Both fail");
}

/// Checks that dropping the `TestContext` after the runtime does not panic,
/// e.g. that `TestContext::drop` does not assume the runtime still exists.
#[test]
fn test_new_test_context() {
    let runtime = tokio::runtime::Runtime::new().expect("unable to create tokio runtime");
    runtime.block_on(TestContext::new());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_id_offset() {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let fiona = tcm.fiona().await;

    // chat ids
    let alice_bob_chat = alice.create_chat(&bob).await;
    let bob_alice_chat = bob.create_chat(&alice).await;
    assert_ne!(alice_bob_chat.id, bob_alice_chat.id);

    // contact ids
    let alice_fiona_contact_id = alice.add_or_lookup_contact_id(&fiona).await;
    let fiona_fiona_contact_id = bob.add_or_lookup_contact_id(&fiona).await;
    assert_ne!(alice_fiona_contact_id, fiona_fiona_contact_id);

    // message ids
    let alice_group_id = alice
        .create_group_with_members("test group", &[&bob, &fiona])
        .await;
    let alice_sent_msg = alice.send_text(alice_group_id, "testing").await;
    let bob_received_id = bob.recv_msg(&alice_sent_msg).await;
    assert_ne!(alice_sent_msg.sender_msg_id, bob_received_id.id);
    let fiona_received_id = fiona.recv_msg(&alice_sent_msg).await;
    assert_ne!(bob_received_id.id, fiona_received_id.id);
}
