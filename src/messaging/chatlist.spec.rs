use super::*;
use crate::chat::save_msgs;
use crate::chat::{
    add_contact_to_chat, create_broadcast, create_group, get_chat_contacts,
    remove_contact_from_chat, send_text_msg, set_chat_name,
};
use crate::config::Config;

use crate::securejoin::get_securejoin_qr;
use crate::stock_str::StockMessage;
use crate::test_utils::TestContext;
use crate::test_utils::TestContextManager;
use crate::tools::SystemTime;
use std::time::Duration;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_try_load() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    let chat_id1 = create_group(bob, "a chat").await.unwrap();
    let chat_id2 = create_group(bob, "b chat").await.unwrap();
    let chat_id3 = create_group(bob, "c chat").await.unwrap();

    // check that the chatlist starts with the most recent message
    let chats = Chatlist::try_load(bob, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 3);
    assert_eq!(chats.get_chat_id(0).unwrap(), chat_id3);
    assert_eq!(chats.get_chat_id(1).unwrap(), chat_id2);
    assert_eq!(chats.get_chat_id(2).unwrap(), chat_id1);

    SystemTime::shift(Duration::from_secs(5));

    // New drafts are sorted to the top
    // We have to set a draft on the other two messages, too, as
    // chat timestamps are only exact to the second and sorting by timestamp
    // would not work.
    // Message timestamps are "smeared" and unique, so we don't have this problem
    // if we have any message (can be a draft) in all chats.
    // Instead of setting drafts for chat_id1 and chat_id3, we could also sleep
    // 2s here.
    for chat_id in &[chat_id1, chat_id3, chat_id2] {
        let mut msg = Message::new_text("hello".to_string());
        chat_id.set_draft(bob, Some(&mut msg)).await.unwrap();
    }

    let chats = Chatlist::try_load(bob, 0, None, None).await.unwrap();
    assert_eq!(chats.get_chat_id(0).unwrap(), chat_id2);

    // check chatlist query and archive functionality
    let chats = Chatlist::try_load(bob, 0, Some("b"), None).await.unwrap();
    assert_eq!(chats.len(), 1);

    // receive a message from alice
    let alice = &tcm.alice().await;
    let alice_chat_id = create_group(alice, "alice chat").await.unwrap();
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await
    .unwrap();
    send_text_msg(alice, alice_chat_id, "hi".into())
        .await
        .unwrap();
    let sent_msg = alice.pop_sent_msg().await;

    bob.recv_msg(&sent_msg).await;
    let chats = Chatlist::try_load(bob, 0, Some("is:unread"), None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 1);

    let chats = Chatlist::try_load(bob, DC_GCL_ARCHIVED_ONLY, None, None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 0);

    chat_id1
        .set_visibility(bob, ChatVisibility::Archived)
        .await
        .ok();
    let chats = Chatlist::try_load(bob, DC_GCL_ARCHIVED_ONLY, None, None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 1);

    let chat_id = create_group(bob, "Δ-chat").await.unwrap();
    let chats = Chatlist::try_load(bob, 0, Some("δ"), None).await?;
    assert_eq!(chats.len(), 1);
    assert_eq!(chats.ids[0].0, chat_id);
    set_chat_name(bob, chat_id, "abcδe").await?;
    let chats = Chatlist::try_load(bob, 0, Some("Δ"), None).await?;
    assert_eq!(chats.len(), 1);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sort_self_talk_up_on_forward() {
    let t = TestContext::new_alice().await;
    t.update_device_chats().await.unwrap();
    create_group(&t, "a chat").await.unwrap();

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 3);
    assert!(
        !Chat::load_from_db(&t, chats.get_chat_id(0).unwrap())
            .await
            .unwrap()
            .is_self_talk()
    );

    let chats = Chatlist::try_load(&t, DC_GCL_FOR_FORWARDING, None, None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 2); // device chat cannot be written and is skipped on forwarding
    assert!(
        Chat::load_from_db(&t, chats.get_chat_id(0).unwrap())
            .await
            .unwrap()
            .is_self_talk()
    );

    remove_contact_from_chat(&t, chats.get_chat_id(1).unwrap(), ContactId::SELF)
        .await
        .unwrap();
    let chats = Chatlist::try_load(&t, DC_GCL_FOR_FORWARDING, None, None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 1);
}

/// Test that DC_CHAT_TYPE_IN_BROADCAST are hidden
/// and DC_CHAT_TYPE_OUT_BROADCAST are shown in chatlist for forwarding.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_visiblity_on_forward() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let alice_broadcast_a_id = create_broadcast(alice, "Channel Alice".to_string()).await?;
    let qr = get_securejoin_qr(alice, Some(alice_broadcast_a_id))
        .await
        .unwrap();
    let bob_broadcast_a_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
    let bob_broadcast_b_id = create_broadcast(bob, "Channel Bob".to_string()).await?;

    let chats = Chatlist::try_load(bob, DC_GCL_FOR_FORWARDING, None, None)
        .await
        .unwrap();

    assert!(
        !chats
            .iter()
            .any(|(chat_id, _)| chat_id == &bob_broadcast_a_id),
        "alice broadcast is not shown in bobs forwarding chatlist"
    );
    assert!(
        chats
            .iter()
            .any(|(chat_id, _)| chat_id == &bob_broadcast_b_id),
        "bobs own broadcast is shown in his forwarding chatlist"
    );

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_search_special_chat_names() {
    let t = TestContext::new_alice().await;
    t.update_device_chats().await.unwrap();

    let chats = Chatlist::try_load(&t, 0, Some("t-1234-s"), None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 0);
    let chats = Chatlist::try_load(&t, 0, Some("t-5678-b"), None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 0);

    t.set_stock_translation(StockMessage::SavedMessages, "test-1234-save".to_string())
        .unwrap();
    let chats = Chatlist::try_load(&t, 0, Some("t-1234-s"), None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 1);

    t.set_stock_translation(StockMessage::DeviceMessages, "test-5678-babbel".to_string())
        .unwrap();
    let chats = Chatlist::try_load(&t, 0, Some("t-5678-b"), None)
        .await
        .unwrap();
    assert_eq!(chats.len(), 1);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_search_single_chat() -> anyhow::Result<()> {
    let mut tcm = TestContextManager::new();
    let t = tcm.alice().await;
    let bob = tcm.bob().await;
    bob.set_config(Config::Displayname, Some("Bob Authname"))
        .await?;

    tcm.send_recv(&bob, &t, "hello foo").await;

    let chats = Chatlist::try_load(&t, 0, Some("Bob Authname"), None).await?;
    // Contact request should be searchable
    assert_eq!(chats.len(), 1);

    let msg = t.get_last_msg().await;
    let chat_id = msg.get_chat_id();
    chat_id.accept(&t).await.unwrap();

    let contacts = get_chat_contacts(&t, chat_id).await?;
    let contact_id = *contacts.first().unwrap();
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "Bob Authname");

    // check, the single chat can be found using chatlist search query
    let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
    assert_eq!(chats.len(), 1);
    assert_eq!(chats.get_chat_id(0).unwrap(), chat_id);

    // change the name of the contact; this also changes the name of the single chat
    contact_id.set_name(&t, "Bob Nickname").await?;
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "Bob Nickname");
    let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
    assert_eq!(chats.len(), 0);
    let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
    assert_eq!(chats.len(), 1);

    // revert contact to authname, this again changes the name of the single chat
    contact_id.set_name(&t, "").await?;
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "Bob Authname");
    let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
    assert_eq!(chats.len(), 1);
    let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
    assert_eq!(chats.len(), 0);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_search_single_chat_without_authname() -> anyhow::Result<()> {
    let mut tcm = TestContextManager::new();
    let t = tcm.alice().await;
    let bob = tcm.bob().await;

    // receive a single chat message without authname set
    tcm.send_recv(&bob, &t, "hello foo").await;

    let msg = t.get_last_msg().await;
    let chat_id = msg.get_chat_id();
    chat_id.accept(&t).await.unwrap();
    let contacts = get_chat_contacts(&t, chat_id).await?;
    let contact_id = *contacts.first().unwrap();
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "bob@example.net");

    // check, the single chat can be found using chatlist search query
    let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
    assert_eq!(chats.len(), 1);
    assert_eq!(chats.get_chat_id(0)?, chat_id);

    // change the name of the contact; this also changes the name of the single chat
    contact_id.set_name(&t, "Bob Nickname").await?;
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "Bob Nickname");
    let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
    assert_eq!(chats.len(), 0); // email-addresses are searchable in contacts, not in chats
    let chats = Chatlist::try_load(&t, 0, Some("Bob Nickname"), None).await?;
    assert_eq!(chats.len(), 1);
    assert_eq!(chats.get_chat_id(0)?, chat_id);

    // revert name change, this again changes the name of the single chat to the email-address
    contact_id.set_name(&t, "").await?;
    let chat = Chat::load_from_db(&t, chat_id).await?;
    assert_eq!(chat.get_name(), "bob@example.net");
    let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
    assert_eq!(chats.len(), 1);
    let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
    assert_eq!(chats.len(), 0);

    // finally, also check that a simple substring-search is working with email-addresses
    let chats = Chatlist::try_load(&t, 0, Some("b@exa"), None).await?;
    assert_eq!(chats.len(), 1);
    let chats = Chatlist::try_load(&t, 0, Some("b@exac"), None).await?;
    assert_eq!(chats.len(), 0);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_summary_unwrap() {
    let t = TestContext::new().await;
    let chat_id1 = create_group(&t, "a chat").await.unwrap();

    let mut msg = Message::new_text("foo:\nbar \r\n test".to_string());
    chat_id1.set_draft(&t, Some(&mut msg)).await.unwrap();

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    let summary = chats.get_summary(&t, 0, None).await.unwrap();
    assert_eq!(summary.text, "foo: bar test"); // the linebreak should be removed from summary
}

/// Tests that summary does not fail to load
/// if the draft was deleted after loading the chatlist.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_summary_deleted_draft() {
    let t = TestContext::new().await;

    let chat_id = create_group(&t, "a chat").await.unwrap();
    let mut msg = Message::new_text("Foobar".to_string());
    chat_id.set_draft(&t, Some(&mut msg)).await.unwrap();

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    chat_id.set_draft(&t, None).await.unwrap();

    let summary_res = chats.get_summary(&t, 0, None).await;
    assert!(summary_res.is_ok());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_summary_for_saved_messages() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let chat_alice = alice.create_chat(&bob).await;

    send_text_msg(&alice, chat_alice.id, "hi".into()).await?;
    let sent1 = alice.pop_sent_msg().await;
    save_msgs(&alice, &[sent1.sender_msg_id]).await?;
    let chatlist = Chatlist::try_load(&alice, 0, None, None).await?;
    let summary = chatlist.get_summary(&alice, 0, None).await?;
    assert_eq!(summary.prefix.unwrap().to_string(), "Me");
    assert_eq!(summary.text, "hi");

    let msg = bob.recv_msg(&sent1).await;
    save_msgs(&bob, &[msg.id]).await?;
    let chatlist = Chatlist::try_load(&bob, 0, None, None).await?;
    let summary = chatlist.get_summary(&bob, 0, None).await?;
    assert_eq!(summary.prefix.unwrap().to_string(), "alice@example.org");
    assert_eq!(summary.text, "hi");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_summary_prefix_for_channel() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;

    let alice_chat_id = create_broadcast(&alice, "alice's channel".to_string()).await?;
    let qr = get_securejoin_qr(&alice, Some(alice_chat_id)).await?;
    tcm.exec_securejoin_qr(&bob, &alice, &qr).await;

    send_text_msg(&alice, alice_chat_id, "hi".into()).await?;
    let sent1 = alice.pop_sent_msg().await;
    let chatlist = Chatlist::try_load(&alice, 0, None, None).await?;
    let summary = chatlist.get_summary(&alice, 0, None).await?;
    assert!(summary.prefix.is_none());
    assert_eq!(summary.text, "hi");

    bob.recv_msg(&sent1).await;
    let chatlist = Chatlist::try_load(&bob, 0, None, None).await?;
    let summary = chatlist.get_summary(&bob, 0, None).await?;
    assert!(summary.prefix.is_none());
    assert_eq!(summary.text, "hi");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_load_broken() {
    let t = TestContext::new_bob().await;
    let chat_id1 = create_group(&t, "a chat").await.unwrap();
    create_group(&t, "b chat").await.unwrap();
    create_group(&t, "c chat").await.unwrap();

    // check that the chatlist starts with the most recent message
    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 3);

    // obfuscated one chat
    t.sql
        .execute("UPDATE chats SET type=10 WHERE id=?", (chat_id1,))
        .await
        .unwrap();

    // obfuscated chat can't be loaded
    assert!(Chat::load_from_db(&t, chat_id1).await.is_err());

    // chatlist loads fine
    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();

    // only corrupted chat fails to create summary
    assert!(chats.get_summary(&t, 0, None).await.is_ok());
    assert!(chats.get_summary(&t, 1, None).await.is_ok());
    assert!(chats.get_summary(&t, 2, None).await.is_err());
    assert_eq!(chats.get_index_for_id(chat_id1).unwrap(), 2);
}

async fn ground_truth_last_visible_msg(
    context: &Context,
    chat_id: ChatId,
) -> Result<Option<MsgId>> {
    context
        .sql
        .query_get_value(
            "SELECT id FROM msgs
                 WHERE (state=19 AND hidden=1 AND chat_id=?1)
                    OR (chat_id=?1 AND hidden=0 AND state IN (10,13,16,20,24,26))
                 ORDER BY timestamp DESC, id DESC LIMIT 1",
            (chat_id,),
        )
        .await
}

async fn assert_chat_last_msg_matches_ground_truth(
    context: &Context,
    chat_id: ChatId,
) -> Result<()> {
    let expected = ground_truth_last_visible_msg(context, chat_id).await?;
    let actual_single = get_last_message_for_chat(context, chat_id).await?;
    assert_eq!(
        actual_single, expected,
        "get_last_message_for_chat mismatch for {chat_id}"
    );

    let chatlist = Chatlist::try_load(context, DC_GCL_NO_SPECIALS, None, None).await?;
    if let Some(idx) = chatlist.get_index_for_id(chat_id) {
        assert_eq!(
            chatlist.get_msg_id(idx)?,
            expected,
            "Chatlist::try_load msg_id mismatch for {chat_id}"
        );
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_chat_last_msg_trigger_consistency() -> Result<()> {
    let t = TestContext::new_alice().await;
    let chat_a = create_group(&t, "Chat A").await?;
    let chat_b = create_group(&t, "Chat B").await?;

    // Initial state (groups start with E2EE info message).
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
    assert_chat_last_msg_matches_ground_truth(&t, chat_b).await?;

    // Insert visible message m1 and newer visible message m2 in Chat A.
    let m1 = send_text_msg(&t, chat_a, "first".to_string()).await?;
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
    SystemTime::shift(Duration::from_secs(2));
    let m2 = send_text_msg(&t, chat_a, "second".to_string()).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Insert a newer hidden non-draft message; must NOT replace m2.
    t.sql
            .execute(
                "INSERT INTO msgs (chat_id, from_id, to_id, timestamp, state, hidden, txt, mime_in_reply_to, mime_references)
                 VALUES (?, 1, 1, ?, 10, 1, 'hidden', '', '')",
                (chat_a, crate::tools::time() + 100),
            )
            .await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Insert an older visible message; must NOT replace m2.
    t.sql
            .execute(
                "INSERT INTO msgs (chat_id, from_id, to_id, timestamp, state, hidden, txt, mime_in_reply_to, mime_references)
                 VALUES (?, 1, 1, 1000, 16, 0, 'very old', '', '')",
                (chat_a,),
            )
            .await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Set a newer draft; draft becomes the last visible message.
    SystemTime::shift(Duration::from_secs(5));
    let mut draft = Message::new_text("draft text".to_string());
    chat_a.set_draft(&t, Some(&mut draft)).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(draft.id));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Update the existing draft's text & timestamp.
    SystemTime::shift(Duration::from_secs(5));
    draft.set_text("draft updated".to_string());
    chat_a.set_draft(&t, Some(&mut draft)).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(draft.id));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Delete the draft -> falls back to m2.
    chat_a.set_draft(&t, None).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Trash an older message (INSERT OR REPLACE -> ChatId::TRASH); m2 stays last.
    m1.trash(&t, true).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Trash the CURRENT last message m2 (INSERT OR REPLACE -> ChatId::TRASH);
    // trigger must recompute and fall back to the previous visible message.
    m2.trash(&t, true).await?;
    assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Send two fresh messages and test timestamp move backwards, hide, and chat move.
    SystemTime::shift(Duration::from_secs(5));
    let m3 = send_text_msg(&t, chat_a, "third".to_string()).await?;
    SystemTime::shift(Duration::from_secs(5));
    let m4 = send_text_msg(&t, chat_a, "fourth".to_string()).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m4));

    // Move m4's timestamp backwards below m3 -> m3 becomes last!
    t.sql
        .execute("UPDATE msgs SET timestamp=1 WHERE id=?", (m4,))
        .await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m3));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Hide m3 -> falls back cleanly.
    t.sql
        .execute("UPDATE msgs SET hidden=1 WHERE id=?", (m3,))
        .await?;
    assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m3));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Move a newest message from chat_a to chat_b -> updates BOTH chats!
    SystemTime::shift(Duration::from_secs(5));
    let m5 = send_text_msg(&t, chat_a, "movable".to_string()).await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m5));
    t.sql
        .execute("UPDATE msgs SET chat_id=? WHERE id=?", (chat_b, m5))
        .await?;
    assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m5));
    assert_eq!(get_last_message_for_chat(&t, chat_b).await?, Some(m5));
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
    assert_chat_last_msg_matches_ground_truth(&t, chat_b).await?;

    // Delete ALL messages from chat_a -> chat_last_msg row must be removed (returns None).
    t.sql
        .execute("DELETE FROM msgs WHERE chat_id=?", (chat_a,))
        .await?;
    assert_eq!(get_last_message_for_chat(&t, chat_a).await?, None);
    assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

    // Delete chat_b -> chat_last_msg row must be removed cleanly.
    chat_b.delete(&t).await?;
    let leftover: Option<MsgId> = t
        .sql
        .query_get_value(
            "SELECT msg_id FROM chat_last_msg WHERE chat_id=?",
            (chat_b,),
        )
        .await?;
    assert_eq!(leftover, None);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_chatlist_all_modes_ordering_and_filters() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    alice.update_device_chats().await?;

    let g1 = create_group(alice, "Alpha Group").await?;
    SystemTime::shift(Duration::from_secs(2));
    let g2 = create_group(alice, "Beta Group").await?;
    SystemTime::shift(Duration::from_secs(2));
    let g3 = create_group(alice, "Gamma Archived").await?;

    // Pin g1 and archive g3.
    g1.set_visibility(alice, ChatVisibility::Pinned).await?;
    g3.set_visibility(alice, ChatVisibility::Archived).await?;

    // Normal chatlist: ARCHIVED_LINK first, then pinned g1, then newer g2.
    let list = Chatlist::try_load(alice, 0, None, None).await?;
    assert_eq!(list.get_chat_id(0)?, ChatId::ARCHIVED_LINK);
    assert_eq!(list.get_chat_id(1)?, g1);
    assert!(list.get_index_for_id(g2).is_some());
    assert!(list.get_index_for_id(g3).is_none());

    // Summary of ARCHIVED_LINK returns default without error.
    let arch_summary = list.get_summary(alice, 0, None).await?;
    assert_eq!(arch_summary.text, "");
    assert!(arch_summary.prefix.is_none());

    // DC_GCL_NO_SPECIALS omits ARCHIVED_LINK.
    let no_spec = Chatlist::try_load(alice, DC_GCL_NO_SPECIALS, None, None).await?;
    assert_eq!(no_spec.get_chat_id(0)?, g1);
    assert!(no_spec.get_index_for_id(ChatId::ARCHIVED_LINK).is_none());

    // DC_GCL_ARCHIVED_ONLY returns only g3.
    let archived = Chatlist::try_load(alice, DC_GCL_ARCHIVED_ONLY, None, None).await?;
    assert_eq!(archived.len(), 1);
    assert_eq!(archived.get_chat_id(0)?, g3);

    // Contact filter returns shared chats with pinned first.
    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    add_contact_to_chat(alice, g1, bob_id).await?;
    add_contact_to_chat(alice, g2, bob_id).await?;
    let shared = Chatlist::try_load(alice, 0, None, Some(bob_id)).await?;
    assert_eq!(shared.len(), 2);
    assert_eq!(shared.get_chat_id(0)?, g1);
    assert_eq!(shared.get_chat_id(1)?, g2);

    // Unread filter (both standalone `is:unread` and combined `is:unread <name>`).
    // Note: Device messages also has fresh welcome messages from `update_device_chats()`.
    tcm.send_recv(bob, alice, "hello from bob").await;
    let unread = Chatlist::try_load(alice, 0, Some("is:unread"), None).await?;
    assert_eq!(unread.len(), 2);
    let unread_match = Chatlist::try_load(alice, 0, Some("is:unread bob"), None).await?;
    assert_eq!(unread_match.len(), 1);
    let unread_nomatch = Chatlist::try_load(alice, 0, Some("is:unread alpha"), None).await?;
    assert_eq!(unread_nomatch.len(), 0);

    // Forwarding chatlist puts Saved Messages first, then pinned g1, and skips Device Messages.
    let fwd = Chatlist::try_load(
        alice,
        DC_GCL_FOR_FORWARDING | DC_GCL_NO_SPECIALS,
        None,
        None,
    )
    .await?;
    assert!(
        Chat::load_from_db(alice, fwd.get_chat_id(0)?)
            .await?
            .is_self_talk()
    );
    assert_eq!(fwd.get_chat_id(1)?, g1);

    // If all non-archived chats are archived, DC_GCL_ADD_ALLDONE_HINT appends ALLDONE_HINT.
    let remaining = Chatlist::try_load(alice, DC_GCL_NO_SPECIALS, None, None).await?;
    for i in 0..remaining.len() {
        remaining
            .get_chat_id(i)?
            .set_visibility(alice, ChatVisibility::Archived)
            .await?;
    }
    let all_done = Chatlist::try_load(alice, DC_GCL_ADD_ALLDONE_HINT, None, None).await?;
    assert_eq!(all_done.len(), 2);
    assert_eq!(all_done.get_chat_id(0)?, ChatId::ARCHIVED_LINK);
    assert_eq!(all_done.get_chat_id(1)?, ChatId::ALLDONE_HINT);

    Ok(())
}
