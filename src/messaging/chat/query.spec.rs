use std::time::Duration;

use anyhow::Result;

use crate::chat::{
    Chat, ChatId, ChatItem, ChatVisibility, MuteDuration, create_group, get_chat_media,
    get_chat_msgs, markfresh_chat, marknoticed_all_chats, marknoticed_chat, send_msg,
    send_text_msg, set_muted,
};
use crate::chatlist::Chatlist;
use crate::events::{Event, EventType};
use crate::message::{self, Message, MessageState, MsgId, Viewtype, delete_msgs};
use crate::test_utils::{E2EE_INFO_MSGS, TestContext, TestContextManager};
use crate::tools::SystemTime;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_marknoticed_all_chats() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    tcm.section("alice: create chats & promote them by sending a message");

    let alice_chat_normal = alice
        .create_group_with_members("Chat (normal)", &[alice, bob])
        .await;
    send_text_msg(alice, alice_chat_normal, "Hi".to_string()).await?;

    let alice_chat_muted = alice
        .create_group_with_members("Chat (muted)", &[alice, bob])
        .await;
    send_text_msg(alice, alice_chat_muted, "Hi".to_string()).await?;
    set_muted(&alice.ctx, alice_chat_muted, MuteDuration::Forever).await?;

    let alice_chat_archived_and_muted = alice
        .create_group_with_members("Chat (archived and muted)", &[alice, bob])
        .await;
    send_text_msg(alice, alice_chat_archived_and_muted, "Hi".to_string()).await?;
    set_muted(
        &alice.ctx,
        alice_chat_archived_and_muted,
        MuteDuration::Forever,
    )
    .await?;
    alice_chat_archived_and_muted
        .set_visibility(&alice.ctx, ChatVisibility::Archived)
        .await?;

    tcm.section("bob: receive messages, accept all chats and send a reply to each message");

    while let Some(sent_msg) = alice.pop_sent_msg_opt().await {
        let bob_message = bob.recv_msg(&sent_msg).await;
        let bob_chat_id = bob_message.chat_id;
        bob_chat_id.accept(bob).await?;
        send_text_msg(bob, bob_chat_id, "reply".to_string()).await?;
    }

    tcm.section("alice: receive replies from bob");
    while let Some(sent_msg) = bob.pop_sent_msg_opt().await {
        alice.recv_msg(&sent_msg).await;
    }
    // ensure chats have unread messages
    assert_eq!(alice_chat_normal.get_fresh_msg_cnt(alice).await?, 1);
    assert_eq!(alice_chat_muted.get_fresh_msg_cnt(alice).await?, 1);
    assert_eq!(
        alice_chat_archived_and_muted
            .get_fresh_msg_cnt(alice)
            .await?,
        1
    );

    tcm.section("alice: mark as read");
    alice.evtracker.clear_events();
    marknoticed_all_chats(alice).await?;
    tcm.section("alice: check that chats are no longer unread and that chatlist update events were received");
    assert_eq!(alice_chat_normal.get_fresh_msg_cnt(alice).await?, 0);
    assert_eq!(alice_chat_muted.get_fresh_msg_cnt(alice).await?, 0);
    assert_eq!(
        alice_chat_archived_and_muted
            .get_fresh_msg_cnt(alice)
            .await?,
        0
    );

    let emitted_events = alice.evtracker.take_events();
    for event in &[
        EventType::ChatlistItemChanged {
            chat_id: Some(alice_chat_normal),
        },
        EventType::ChatlistItemChanged {
            chat_id: Some(alice_chat_muted),
        },
        EventType::ChatlistItemChanged {
            chat_id: Some(alice_chat_archived_and_muted),
        },
        EventType::ChatlistItemChanged {
            chat_id: Some(ChatId::ARCHIVED_LINK),
        },
    ] {
        assert!(emitted_events.iter().any(|Event { typ, .. }| typ == event));
    }

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_markfresh_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // alice sends a message to Bob
    let alice_chat = alice.create_chat(bob).await;
    let sent_msg1 = alice.send_text(alice_chat.id, "hi bob!").await;

    // bob received the message, fresh count is 1
    let bob_msg1 = bob.recv_msg(&sent_msg1).await;
    let bob_chat_id = bob_msg1.chat_id;
    bob_chat_id.accept(bob).await?;
    assert_eq!(bob_msg1.state, MessageState::InFresh);
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(bob).await?, 1);
    assert_eq!(bob.get_fresh_msgs().await?.len(), 1);

    // alice sends another message to bob, fresh count is 2
    let sent_msg2 = alice.send_text(alice_chat.id, "howdy?").await;
    let bob_msg2 = bob.recv_msg(&sent_msg2).await;
    let bob_msg1 = Message::load_from_db(bob, bob_msg1.id).await?;
    assert_eq!(bob_msg1.state, MessageState::InFresh);
    assert_eq!(bob_msg2.state, MessageState::InFresh);
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(bob).await?, 2);
    assert_eq!(bob.get_fresh_msgs().await?.len(), 2);

    // bob marks the chat as noticed, messages are no longer fresh, fresh count is 0
    marknoticed_chat(bob, bob_chat_id).await?;
    let bob_msg1 = Message::load_from_db(bob, bob_msg1.id).await?;
    let bob_msg2 = Message::load_from_db(bob, bob_msg2.id).await?;
    assert_ne!(bob_msg1.state, MessageState::InFresh);
    assert_ne!(bob_msg2.state, MessageState::InFresh);
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(bob).await?, 0);
    assert_eq!(bob.get_fresh_msgs().await?.len(), 0);

    // Marking a message as seen results to sending an MDN to the contact and self.
    message::markseen_msgs(bob, vec![bob_msg2.id]).await?;
    assert_eq!(
        bob.sql
            .count(
                "SELECT COUNT(*) FROM smtp_mdns WHERE from_id=?",
                (bob_msg2.from_id,)
            )
            .await?,
        1
    );

    // bob marks the chat as fresh again, fresh count is 1 again
    markfresh_chat(bob, bob_chat_id).await?;
    let bob_msg1 = Message::load_from_db(bob, bob_msg1.id).await?;
    let bob_msg2 = Message::load_from_db(bob, bob_msg2.id).await?;
    assert_ne!(bob_msg1.state, MessageState::InFresh);
    assert_eq!(bob_msg2.state, MessageState::InFresh);
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(bob).await?, 1);
    assert_eq!(bob.get_fresh_msgs().await?.len(), 1);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_archive_fresh_msgs() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;
    let dom = &tcm.dom().await;

    // receive some messages in archived+muted chats
    tcm.send_recv(bob, &t, "hello").await;
    let bob_chat_id = t.get_last_msg().await.get_chat_id();
    bob_chat_id.accept(&t).await?;
    set_muted(&t, bob_chat_id, MuteDuration::Forever).await?;
    bob_chat_id
        .set_visibility(&t, ChatVisibility::Archived)
        .await?;
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 0);

    tcm.send_recv(bob, &t, "hello").await;
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 1);

    tcm.send_recv(bob, &t, "hello").await;
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 1);

    tcm.send_recv(charlie, &t, "hello").await;
    let charlie_chat_id = t.get_last_msg().await.get_chat_id();
    charlie_chat_id.accept(&t).await?;
    set_muted(&t, charlie_chat_id, MuteDuration::Forever).await?;
    charlie_chat_id
        .set_visibility(&t, ChatVisibility::Archived)
        .await?;
    tcm.send_recv(charlie, &t, "hello").await;
    tcm.send_recv(charlie, &t, "hello").await;
    tcm.send_recv(charlie, &t, "hello").await;
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(&t).await?, 2);
    assert_eq!(charlie_chat_id.get_fresh_msg_cnt(&t).await?, 3);
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 2);

    // mark one of the archived+muted chats as noticed: check that the archive-link counter is changed as well
    t.evtracker.clear_events();
    marknoticed_chat(&t, charlie_chat_id).await?;
    let ev = t
        .evtracker
        .get_matching(|ev| {
            matches!(
                ev,
                EventType::MsgsChanged {
                    chat_id: ChatId::ARCHIVED_LINK,
                    ..
                }
            )
        })
        .await;
    assert_eq!(
        ev,
        EventType::MsgsChanged {
            chat_id: ChatId::ARCHIVED_LINK,
            msg_id: MsgId::new(0),
        }
    );
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(&t).await?, 2);
    assert_eq!(charlie_chat_id.get_fresh_msg_cnt(&t).await?, 0);
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 1);

    // receive some more messages
    tcm.send_recv(charlie, &t, "hello").await;
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(&t).await?, 2);
    assert_eq!(charlie_chat_id.get_fresh_msg_cnt(&t).await?, 1);
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 2);
    assert_eq!(t.get_fresh_msgs().await?.len(), 0);

    tcm.send_recv(dom, &t, "hello").await;
    let dom_chat_id = t.get_last_msg().await.get_chat_id();
    dom_chat_id.accept(&t).await?;
    assert_eq!(dom_chat_id.get_fresh_msg_cnt(&t).await?, 1);
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 2);
    assert_eq!(t.get_fresh_msgs().await?.len(), 1);

    // mark the archived-link as noticed: check that the real chats are noticed as well
    marknoticed_chat(&t, ChatId::ARCHIVED_LINK).await?;
    assert_eq!(bob_chat_id.get_fresh_msg_cnt(&t).await?, 0);
    assert_eq!(charlie_chat_id.get_fresh_msg_cnt(&t).await?, 0);
    assert_eq!(dom_chat_id.get_fresh_msg_cnt(&t).await?, 1);
    assert_eq!(ChatId::ARCHIVED_LINK.get_fresh_msg_cnt(&t).await?, 0);
    assert_eq!(t.get_fresh_msgs().await?.len(), 1);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_marknoticed_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let chat = alice.create_chat(bob).await;

    let bob_chat_id = bob.create_chat_id(alice).await;
    let sent = bob.send_text(bob_chat_id, "hello").await;
    alice.recv_msg(&sent).await;

    let chats = Chatlist::try_load(alice, 0, None, None).await?;
    assert_eq!(chats.len(), 1);
    assert_eq!(chats.get_chat_id(0)?, chat.id);
    assert_eq!(chat.id.get_fresh_msg_cnt(alice).await?, 1);
    assert_eq!(alice.get_fresh_msgs().await?.len(), 1);

    let msgs = get_chat_msgs(alice, chat.id).await?;
    assert_eq!(msgs.len(), 2);
    let msg_id = match msgs.last().unwrap() {
        ChatItem::Message { msg_id } => *msg_id,
        _ => MsgId::new_unset(),
    };
    let msg = message::Message::load_from_db(alice, msg_id).await?;
    assert_eq!(msg.state, MessageState::InFresh);

    marknoticed_chat(alice, chat.id).await?;

    let chats = Chatlist::try_load(alice, 0, None, None).await?;
    assert_eq!(chats.len(), 1);
    let msg = message::Message::load_from_db(alice, msg_id).await?;
    assert_eq!(msg.state, MessageState::InNoticed);
    assert_eq!(chat.id.get_fresh_msg_cnt(alice).await?, 0);
    assert_eq!(alice.get_fresh_msgs().await?.len(), 0);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_contact_request_fresh_messages() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = tcm.alice().await;
    let bob = &tcm.bob().await;

    let chats = Chatlist::try_load(&t, 0, None, None).await?;
    assert_eq!(chats.len(), 0);

    tcm.send_recv(bob, &t, "hello").await;

    let chats = Chatlist::try_load(&t, 0, None, None).await?;
    assert_eq!(chats.len(), 1);
    let chat_id = chats.get_chat_id(0).unwrap();
    assert!(
        Chat::load_from_db(&t, chat_id)
            .await
            .unwrap()
            .is_contact_request()
    );
    assert_eq!(chat_id.get_msg_cnt(&t).await?, E2EE_INFO_MSGS + 1);
    assert_eq!(chat_id.get_fresh_msg_cnt(&t).await?, 1);
    let msgs = get_chat_msgs(&t, chat_id).await?;
    assert_eq!(msgs.len(), E2EE_INFO_MSGS + 1);
    let msg_id = match msgs.last().unwrap() {
        ChatItem::Message { msg_id } => *msg_id,
        _ => MsgId::new_unset(),
    };
    let msg = message::Message::load_from_db(&t, msg_id).await?;
    assert_eq!(msg.state, MessageState::InFresh);

    // Contact requests are excluded from global badge.
    assert_eq!(t.get_fresh_msgs().await?.len(), 0);

    let chats = Chatlist::try_load(&t, 0, None, None).await?;
    assert_eq!(chats.len(), 1);
    let msg = message::Message::load_from_db(&t, msg_id).await?;
    assert_eq!(msg.state, MessageState::InFresh);
    assert_eq!(t.get_fresh_msgs().await?.len(), 0);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_chat_media() -> Result<()> {
    let t = TestContext::new_alice().await;
    let chat_id1 = create_group(&t, "foo").await?;
    let chat_id2 = create_group(&t, "bar").await?;

    assert_eq!(
        get_chat_media(
            &t,
            Some(chat_id1),
            Viewtype::Image,
            Viewtype::Sticker,
            Viewtype::Unknown
        )
        .await?
        .len(),
        0
    );

    async fn send_media(
        t: &TestContext,
        chat_id: ChatId,
        msg_type: Viewtype,
        name: &str,
        bytes: &[u8],
    ) -> Result<MsgId> {
        let file = t.get_blobdir().join(name);
        tokio::fs::write(&file, bytes).await?;
        let mut msg = Message::new(msg_type);
        msg.set_file_and_deduplicate(t, &file, Some(name))?;
        send_msg(t, chat_id, &mut msg).await
    }

    send_media(
        &t,
        chat_id1,
        Viewtype::Image,
        "a.jpg",
        include_bytes!("../../../assets/test-data/image/rectangle200x180-rotated.jpg"),
    )
    .await?;
    send_media(
        &t,
        chat_id1,
        Viewtype::Sticker,
        "b.png",
        include_bytes!("../../../assets/test-data/image/logo.png"),
    )
    .await?;
    let second_image_msg_id = send_media(
        &t,
        chat_id2,
        Viewtype::Image,
        "c.jpg",
        include_bytes!("../../../assets/test-data/image/avatar64x64.png"),
    )
    .await?;
    send_media(
        &t,
        chat_id2,
        Viewtype::Webxdc,
        "d.xdc",
        include_bytes!("../../../assets/test-data/webxdc/minimal.xdc"),
    )
    .await?;

    assert_eq!(
        get_chat_media(
            &t,
            Some(chat_id1),
            Viewtype::Image,
            Viewtype::Unknown,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        1
    );
    assert_eq!(
        get_chat_media(
            &t,
            Some(chat_id1),
            Viewtype::Sticker,
            Viewtype::Unknown,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        1
    );
    assert_eq!(
        get_chat_media(
            &t,
            Some(chat_id1),
            Viewtype::Sticker,
            Viewtype::Image,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        2
    );
    assert_eq!(
        get_chat_media(
            &t,
            Some(chat_id2),
            Viewtype::Webxdc,
            Viewtype::Unknown,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        1
    );
    assert_eq!(
        get_chat_media(
            &t,
            None,
            Viewtype::Image,
            Viewtype::Unknown,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        2
    );
    assert_eq!(
        get_chat_media(
            &t,
            None,
            Viewtype::Image,
            Viewtype::Sticker,
            Viewtype::Unknown,
        )
        .await?
        .len(),
        3
    );
    assert_eq!(
        get_chat_media(
            &t,
            None,
            Viewtype::Image,
            Viewtype::Sticker,
            Viewtype::Webxdc,
        )
        .await?
        .len(),
        4
    );

    // Delete an image.
    delete_msgs(&t, &[second_image_msg_id]).await?;
    assert_eq!(
        get_chat_media(
            &t,
            None,
            Viewtype::Image,
            Viewtype::Sticker,
            Viewtype::Webxdc,
        )
        .await?
        .len(),
        3
    );

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_chat_media_webxdc_order() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let chat = alice.create_chat(&bob).await;

    let mut instance1 = Message::new(Viewtype::Webxdc);
    instance1.set_file_from_bytes(
        &alice,
        "test1.xdc",
        include_bytes!("../../../assets/test-data/webxdc/minimal.xdc"),
    )?;
    let instance1_id = send_msg(&alice, chat.id, &mut instance1).await?;

    let mut instance2 = Message::new(Viewtype::Webxdc);
    instance2.set_file_from_bytes(
        &alice,
        "test2.xdc",
        include_bytes!("../../../assets/test-data/webxdc/minimal.xdc"),
    )?;
    let instance2_id = send_msg(&alice, chat.id, &mut instance2).await?;

    // list is ordered oldest to newest, check that
    let media = get_chat_media(
        &alice,
        Some(chat.id),
        Viewtype::Webxdc,
        Viewtype::Unknown,
        Viewtype::Unknown,
    )
    .await?;
    assert_eq!(media.first().unwrap(), &instance1_id);
    assert_eq!(media.get(1).unwrap(), &instance2_id);

    SystemTime::shift(Duration::from_secs(1));

    // add a status update for the other instance; that resorts the list
    alice
        .send_webxdc_status_update(instance1_id, r#"{"payload": {"foo": "bar"}}"#)
        .await?;
    let media = get_chat_media(
        &alice,
        Some(chat.id),
        Viewtype::Webxdc,
        Viewtype::Unknown,
        Viewtype::Unknown,
    )
    .await?;
    assert_eq!(media.first().unwrap(), &instance2_id);
    assert_eq!(media.get(1).unwrap(), &instance1_id);

    Ok(())
}

/// Tests that if the message arrives late,
/// it can still be sorted above the last seen message.
///
/// Versions 2.47 and below always sorted incoming messages
/// after the last seen message, but with
/// the introduction of multi-relay it is possible
/// that some messages arrive only to some relays
/// and are fetched after the already arrived seen message.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_late_message_above_seen() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;

    let alice_chat_id = alice
        .create_group_with_members("Group", &[bob, charlie])
        .await;
    let alice_sent = alice.send_text(alice_chat_id, "Hello everyone!").await;
    let bob_chat_id = bob.recv_msg(&alice_sent).await.chat_id;
    bob_chat_id.accept(bob).await?;
    let charlie_chat_id = charlie.recv_msg(&alice_sent).await.chat_id;
    charlie_chat_id.accept(charlie).await?;

    // Bob sends a message, but the message is delayed.
    let bob_sent = bob.send_text(bob_chat_id, "Hello from Bob!").await;
    SystemTime::shift(Duration::from_secs(1000));

    let charlie_sent = charlie
        .send_text(charlie_chat_id, "Hello from Charlie!")
        .await;

    // Alice immediately receives a message from Charlie and reads it.
    let alice_received_from_charlie = alice.recv_msg(&charlie_sent).await;
    assert_eq!(
        alice_received_from_charlie.get_text(),
        "Hello from Charlie!"
    );
    message::markseen_msgs(alice, vec![alice_received_from_charlie.id]).await?;

    // Bob message arrives later, it should be above the message from Charlie.
    let alice_received_from_bob = alice.recv_msg(&bob_sent).await;
    assert_eq!(alice_received_from_bob.get_text(), "Hello from Bob!");

    // The last message in the chat is still from Charlie.
    let last_msg = alice.get_last_msg_in(alice_chat_id).await;
    assert_eq!(last_msg.get_text(), "Hello from Charlie!");

    Ok(())
}
