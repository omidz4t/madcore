use std::time::Duration;
use strum::IntoEnumIterator;

use anyhow::Result;

use super::*;
use crate::chat::{
    Chat, ChatId, ChatIdBlocked, ChatItem, ChatVisibility, MuteDuration, add_contact_to_chat,
    create_broadcast, create_group, get_chat_contacts, get_chat_msgs, get_past_chat_contacts,
    remove_contact_from_chat, set_chat_name, set_chat_profile_image, set_muted,
};
use crate::chatlist::Chatlist;
use crate::config::Config;
use crate::constants::{Blocked, Chattype};
use crate::contact::{Contact, ContactId, Origin};
use crate::events::EventType;
use crate::message::Message;
use crate::mimeparser::SystemMessage;
use crate::receive_imf::receive_imf;
use crate::securejoin::{get_securejoin_qr, join_securejoin};
use crate::test_utils::{
    AVATAR_64x64_BYTES, AVATAR_64x64_DEDUPLICATED, TestContext, TestContextManager, sync,
};
use crate::tools::SystemTime;

/// Test that, if the broadcast channel owner has multiple devices
/// and they have diverging views on the recipients,
/// it is synced when sending a member-addition message.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_recipients_sync1() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;
    for a in &[alice1, alice2] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }

    // Alice1 creates a broadcast and adds Bob, but for some reason
    // (e.g. because alice2 runs an older version of DC),
    // Alice2 doesn't get to know about it
    let a1_broadcast_id = create_broadcast(alice1, "Channel".to_string()).await?;
    alice1.send_sync_msg().await.unwrap();
    alice1.pop_sent_msg().await;

    let qr = get_securejoin_qr(alice1, Some(a1_broadcast_id))
        .await
        .unwrap();
    tcm.exec_securejoin_qr(bob, alice1, &qr).await;

    // The first sync message got lost, so, alice2 doesn't know about the channel now
    sync(alice1, alice2).await;
    let a2_chatlist = Chatlist::try_load(alice2, 0, Some("Channel"), None).await?;
    assert!(a2_chatlist.is_empty());
    alice2.assert_warn("No chat for grpid").await;

    // Alice1 adds Charlie to the broadcast channel,
    // and now, Alice2 receives the messages
    join_securejoin(charlie, &qr).await.unwrap();

    let request = charlie.pop_sent_msg().await;
    alice1.recv_msg_trash(&request).await;
    alice2.recv_msg_trash(&request).await;

    let vc_pubkey = alice1.pop_sent_msg().await;
    charlie.recv_msg_trash(&vc_pubkey).await;

    let request_with_auth = charlie.pop_sent_msg().await;
    alice1.recv_msg_trash(&request_with_auth).await;
    alice2.recv_msg_trash(&request_with_auth).await;
    alice2.assert_warn("unknown grpid").await;

    let member_added = alice1.pop_sent_msg().await;
    alice2.recv_msg_trash(&member_added).await;
    let _c_member_added = charlie.recv_msg(&member_added).await;

    // Alice1 will now sync the full member list to Alice2:
    sync(alice1, alice2).await;
    let a2_bob_contact = alice2.add_or_lookup_contact_id(bob).await;
    let a2_charlie_contact = alice2.add_or_lookup_contact_id(charlie).await;
    let a2_chatlist = Chatlist::try_load(alice2, 0, Some("Channel"), None).await?;
    let a2_chat_id = a2_chatlist.get_chat_id(0).unwrap();

    // Also for Alice2, no info message should be shown;
    // she should see only the "Messages are end-to-end encrypted" message.
    let a2_chat_msgs = get_chat_msgs(alice2, a2_chat_id).await?;
    assert_eq!(a2_chat_msgs.len(), 1);
    let ChatItem::Message { msg_id } = a2_chat_msgs[0] else {
        unreachable!()
    };
    let a2_msg = Message::load_from_db(alice2, msg_id).await?;
    assert_eq!(a2_msg.get_info_type(), SystemMessage::ChatE2ee);

    let a2_chat_members = get_chat_contacts(alice2, a2_chat_id).await?;
    assert!(a2_chat_members.contains(&a2_bob_contact));
    assert!(a2_chat_members.contains(&a2_charlie_contact));
    assert_eq!(a2_chat_members.len(), 2);

    Ok(())
}

/// Test that, if the broadcast channel owner has multiple devices
/// and they have diverging views on the recipients,
/// sync messages only add members but don't remove them.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_recipients_sync2() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;
    for a in &[alice1, alice2] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }

    let a1_broadcast_id = create_broadcast(alice1, "Channel".to_string()).await?;
    sync(alice1, alice2).await;

    tcm.section("Alice1 adds Bob, but Alice2 misses it for some reason");
    let qr = get_securejoin_qr(alice1, Some(a1_broadcast_id))
        .await
        .unwrap();
    tcm.exec_securejoin_qr(bob, alice1, &qr).await;

    tcm.section("Alice2 adds Charlie, but Alice1 misses it for some reason");
    let a2_broadcast_id = Chatlist::try_load(alice2, 0, Some("Channel"), None)
        .await?
        .get_chat_id(0)
        .unwrap();
    let qr = get_securejoin_qr(alice2, Some(a2_broadcast_id))
        .await
        .unwrap();
    tcm.exec_securejoin_qr(charlie, alice2, &qr).await;

    tcm.section("The sync messages should correct the problem");
    sync(alice1, alice2).await;
    sync(alice2, alice1).await;

    for (alice, broadcast_id) in [(alice1, a1_broadcast_id), (alice2, a2_broadcast_id)] {
        let bob_contact = alice.add_or_lookup_contact_id(bob).await;
        let charlie_contact = alice.add_or_lookup_contact_id(charlie).await;

        let chat_members = get_chat_contacts(alice, broadcast_id).await?;
        assert!(chat_members.contains(&bob_contact));
        assert!(chat_members.contains(&charlie_contact));
        assert_eq!(chat_members.len(), 2);
    }

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_broadcast_avatar_and_name() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;

    alice1.set_config_bool(Config::SyncMsgs, true).await?;
    alice2.set_config_bool(Config::SyncMsgs, true).await?;

    tcm.section("Alice1 creates broadcast channel.");
    let a1_broadcast_id = create_broadcast(alice1, "foo".to_string()).await?;

    tcm.section("The channel syncs to her second device");
    sync(alice1, alice2).await;

    let a1_broadcast_chat = Chat::load_from_db(alice1, a1_broadcast_id).await?;
    let a2_broadcast_id = get_chat_id_by_grpid(alice2, &a1_broadcast_chat.grpid)
        .await?
        .unwrap()
        .0;
    let a2_broadcast_chat = Chat::load_from_db(alice2, a2_broadcast_id).await?;
    assert_eq!(a2_broadcast_chat.get_name(), "foo".to_string());

    set_chat_name(alice1, a1_broadcast_id, "New name").await?;
    let sent = alice1.pop_sent_msg().await;
    let rcvd = alice2.recv_msg(&sent).await;
    assert_eq!(rcvd.chat_id, a2_broadcast_id);
    assert_eq!(rcvd.param.get_cmd(), SystemMessage::GroupNameChanged);
    assert_eq!(
        rcvd.text,
        r#"Channel name changed from "foo" to "New name"."#
    );

    let a2_broadcast_chat = Chat::load_from_db(alice2, a2_broadcast_id).await?;
    assert_eq!(a2_broadcast_chat.get_name(), "New name".to_string());

    let file = alice2.get_blobdir().join("avatar.png");
    tokio::fs::write(&file, AVATAR_64x64_BYTES).await?;
    set_chat_profile_image(alice2, a2_broadcast_id, file.to_str().unwrap()).await?;

    let sent = alice2.pop_sent_msg().await;
    let rcvd = alice1.recv_msg(&sent).await;
    assert_eq!(rcvd.chat_id, a1_broadcast_id);
    assert_eq!(rcvd.param.get_cmd(), SystemMessage::GroupImageChanged);
    assert_eq!(rcvd.text, "Channel image changed.");

    let a1_broadcast_chat = Chat::load_from_db(alice1, a1_broadcast_id).await?;
    let avatar = a1_broadcast_chat.get_profile_image(alice1).await?.unwrap();
    assert_eq!(avatar.file_name().unwrap(), AVATAR_64x64_DEDUPLICATED);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_blocked() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = &tcm.bob().await;

    let ba_chat = bob.create_chat(alice0).await;
    let sent_msg = bob.send_text(ba_chat.id, "hi").await;
    let a0b_chat_id = alice0.recv_msg(&sent_msg).await.chat_id;
    alice1.recv_msg(&sent_msg).await;
    let a0b_contact_id = alice0.add_or_lookup_contact_id(bob).await;

    assert_eq!(alice1.get_chat(bob).await.blocked, Blocked::Request);
    a0b_chat_id.accept(alice0).await?;
    sync(alice0, alice1).await;
    assert_eq!(alice1.get_chat(bob).await.blocked, Blocked::Not);
    a0b_chat_id.block(alice0).await?;
    sync(alice0, alice1).await;
    assert_eq!(alice1.get_chat(bob).await.blocked, Blocked::Yes);
    a0b_chat_id.unblock(alice0).await?;
    sync(alice0, alice1).await;
    assert_eq!(alice1.get_chat(bob).await.blocked, Blocked::Not);

    // Unblocking a single chat doesn't unblock the contact currently.
    Contact::unblock(alice0, a0b_contact_id).await?;

    assert!(!alice1.add_or_lookup_contact(bob).await.is_blocked());
    Contact::block(alice0, a0b_contact_id).await?;
    sync(alice0, alice1).await;
    assert!(alice1.add_or_lookup_contact(bob).await.is_blocked());
    Contact::unblock(alice0, a0b_contact_id).await?;
    sync(alice0, alice1).await;
    assert!(!alice1.add_or_lookup_contact(bob).await.is_blocked());

    // Test accepting and blocking groups. This way we test:
    // - Group chats synchronisation.
    // - That blocking a group deletes it on other devices.
    let fiona = TestContext::new_fiona().await;
    let fiona_grp_chat_id = fiona.create_group_with_members("grp", &[alice0]).await;
    let sent_msg = fiona.send_text(fiona_grp_chat_id, "hi").await;
    let a0_grp_chat_id = alice0.recv_msg(&sent_msg).await.chat_id;
    let a1_grp_chat_id = alice1.recv_msg(&sent_msg).await.chat_id;
    let a1_grp_chat = Chat::load_from_db(alice1, a1_grp_chat_id).await?;
    assert_eq!(a1_grp_chat.blocked, Blocked::Request);
    a0_grp_chat_id.accept(alice0).await?;
    sync(alice0, alice1).await;
    let a1_grp_chat = Chat::load_from_db(alice1, a1_grp_chat_id).await?;
    assert_eq!(a1_grp_chat.blocked, Blocked::Not);
    a0_grp_chat_id.block(alice0).await?;
    sync(alice0, alice1).await;
    assert!(Chat::load_from_db(alice1, a1_grp_chat_id).await.is_err());
    assert!(
        !alice1
            .sql
            .exists("SELECT COUNT(*) FROM chats WHERE id=?", (a1_grp_chat_id,))
            .await?
    );

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_accept_before_first_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = &tcm.bob().await;

    let ba_chat = bob.create_chat(alice0).await;
    let sent_msg = bob.send_text(ba_chat.id, "hi").await;
    let rcvd_msg = alice0.recv_msg(&sent_msg).await;
    let a0b_chat_id = rcvd_msg.chat_id;
    let a0b_contact_id = rcvd_msg.from_id;
    assert_eq!(
        Chat::load_from_db(alice0, a0b_chat_id).await?.blocked,
        Blocked::Request
    );
    a0b_chat_id.accept(alice0).await?;
    let a0b_contact = Contact::get_by_id(alice0, a0b_contact_id).await?;
    assert_eq!(a0b_contact.origin, Origin::CreateChat);
    assert_eq!(alice0.get_chat(bob).await.blocked, Blocked::Not);

    sync(alice0, alice1).await;
    let alice1_contacts = Contact::get_all(alice1, 0, None).await?;
    assert_eq!(alice1_contacts.len(), 1);
    let a1b_contact_id = alice1_contacts[0];
    let a1b_contact = Contact::get_by_id(alice1, a1b_contact_id).await?;
    assert_eq!(a1b_contact.get_addr(), "");
    assert_eq!(a1b_contact.origin, Origin::CreateChat);
    let a1b_chat = alice1.get_chat(bob).await;
    assert_eq!(a1b_chat.blocked, Blocked::Not);
    let chats = Chatlist::try_load(alice1, 0, None, None).await?;
    assert_eq!(chats.len(), 1);

    let rcvd_msg = alice1.recv_msg(&sent_msg).await;
    assert_eq!(rcvd_msg.chat_id, a1b_chat.id);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_block_before_first_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = &tcm.bob().await;

    let ba_chat = bob.create_chat(alice0).await;
    let sent_msg = bob.send_text(ba_chat.id, "hi").await;
    let rcvd_msg = alice0.recv_msg(&sent_msg).await;
    let a0b_chat_id = rcvd_msg.chat_id;
    let a0b_contact_id = rcvd_msg.from_id;
    assert_eq!(
        Chat::load_from_db(alice0, a0b_chat_id).await?.blocked,
        Blocked::Request
    );
    a0b_chat_id.block(alice0).await?;
    let a0b_contact = Contact::get_by_id(alice0, a0b_contact_id).await?;
    assert_eq!(a0b_contact.origin, Origin::IncomingUnknownFrom);
    assert_eq!(
        Chat::load_from_db(alice0, a0b_chat_id).await?.blocked,
        Blocked::Yes
    );

    sync(alice0, alice1).await;
    let alice1_contacts = Contact::get_all(alice1, 0, None).await?;
    assert_eq!(alice1_contacts.len(), 0);

    let rcvd_msg = alice1.recv_msg(&sent_msg).await;
    let a1b_contact_id = rcvd_msg.from_id;
    let a1b_contact = Contact::get_by_id(alice1, a1b_contact_id).await?;
    assert_eq!(a1b_contact.origin, Origin::IncomingUnknownFrom);
    let ChatIdBlocked {
        id: a1b_chat_id,
        blocked: a1b_chat_blocked,
    } = ChatIdBlocked::lookup_by_contact(alice1, a1b_contact_id)
        .await?
        .unwrap();
    assert_eq!(a1b_chat_blocked, Blocked::Yes);
    assert_eq!(rcvd_msg.chat_id, a1b_chat_id);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_delete_chat() -> Result<()> {
    let alice0 = &TestContext::new_alice().await;
    let alice1 = &TestContext::new_alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = TestContext::new_bob().await;

    let ba_chat = bob.create_chat(alice0).await;
    let sent_msg = bob.send_text(ba_chat.id, "hi").await;
    let a0b_chat_id = alice0.recv_msg(&sent_msg).await.chat_id;
    let a1b_chat_id = alice1.recv_msg(&sent_msg).await.chat_id;
    a0b_chat_id.accept(alice0).await?;
    sync(alice0, alice1).await;
    a0b_chat_id.delete(alice0).await?;
    sync(alice0, alice1).await;
    alice1.assert_no_chat(a1b_chat_id).await;
    alice1
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ChatDeleted { .. }))
        .await;

    let bob_grp_chat_id = bob.create_group_with_members("grp", &[alice0]).await;
    let sent_msg = bob.send_text(bob_grp_chat_id, "hi").await;
    let a0_grp_chat_id = alice0.recv_msg(&sent_msg).await.chat_id;
    let a1_grp_chat_id = alice1.recv_msg(&sent_msg).await.chat_id;
    a0_grp_chat_id.accept(alice0).await?;
    sync(alice0, alice1).await;
    a0_grp_chat_id.delete(alice0).await?;
    sync(alice0, alice1).await;
    alice1.assert_no_chat(a1_grp_chat_id).await;
    alice0
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ChatDeleted { .. }))
        .await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_adhoc_grp() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
        a.allow_unencrypted().await?;
    }

    let mut chat_ids = Vec::new();
    for a in [alice0, alice1] {
        let msg = receive_imf(
            a,
            b"Subject: =?utf-8?q?Message_from_alice=40example=2Eorg?=\r\n\
                    From: alice@example.org\r\n\
                    To: <bob@example.net>, <fiona@example.org> \r\n\
                    Date: Mon, 2 Dec 2023 16:59:39 +0000\r\n\
                    Message-ID: <Mr.alices_original_mail@example.org>\r\n\
                    Chat-Version: 1.0\r\n\
                    \r\n\
                    hi\r\n",
            false,
        )
        .await?
        .unwrap();
        chat_ids.push(msg.chat_id);
    }
    let chat1 = Chat::load_from_db(alice1, chat_ids[1]).await?;
    assert_eq!(chat1.typ, Chattype::Group);
    assert!(chat1.grpid.is_empty());

    // Test synchronisation on chat blocking because it causes chat deletion currently and thus
    // requires generating a sync message in advance.
    chat_ids[0].block(alice0).await?;
    sync(alice0, alice1).await;
    assert!(Chat::load_from_db(alice1, chat_ids[1]).await.is_err());
    assert!(
        !alice1
            .sql
            .exists("SELECT COUNT(*) FROM chats WHERE id=?", (chat_ids[1],))
            .await?
    );

    Ok(())
}

/// Tests syncing of chat visibility on a self-chat. This way we test:
/// - Self-chat synchronisation.
/// - That sync messages don't unarchive the self-chat.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_visibility() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let a0self_chat_id = alice0.get_self_chat().await.id;

    assert_eq!(
        alice1.get_self_chat().await.get_visibility(),
        ChatVisibility::Normal
    );
    let mut visibilities = ChatVisibility::iter().chain(std::iter::once(ChatVisibility::Normal));
    visibilities.next();
    for v in visibilities {
        a0self_chat_id.set_visibility(alice0, v).await?;
        sync(alice0, alice1).await;
        for a in [alice0, alice1] {
            assert_eq!(a.get_self_chat().await.get_visibility(), v);
        }
    }
    Ok(())
}

/// Tests syncing of chat visibility on device message chat.
///
/// Previously due to a bug pinning "Device Messages"
/// chat resulted in creation of `device@localhost` chat
/// on another device.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_device_messages_visibility() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }

    let device_chat_id0 = ChatId::get_for_contact(alice0, ContactId::DEVICE).await?;
    device_chat_id0
        .set_visibility(alice0, ChatVisibility::Pinned)
        .await?;

    sync(alice0, alice1).await;

    let device_chat_id1 = ChatId::get_for_contact(alice1, ContactId::DEVICE).await?;
    let device_chat1 = Chat::load_from_db(alice1, device_chat_id1).await?;
    assert_eq!(device_chat1.get_visibility(), ChatVisibility::Pinned);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_muted() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = TestContext::new_bob().await;
    let a0b_chat_id = alice0.create_chat(&bob).await.id;
    alice1.create_chat(&bob).await;

    assert_eq!(
        alice1.get_chat(&bob).await.mute_duration,
        MuteDuration::NotMuted
    );
    let mute_durations = [
        MuteDuration::Forever,
        MuteDuration::Until(SystemTime::now() + Duration::from_secs(42)),
        MuteDuration::NotMuted,
    ];
    for m in mute_durations {
        set_muted(alice0, a0b_chat_id, m).await?;
        sync(alice0, alice1).await;
        let m = match m {
            MuteDuration::Until(time) => MuteDuration::Until(
                SystemTime::UNIX_EPOCH
                    + Duration::from_secs(time.duration_since(SystemTime::UNIX_EPOCH)?.as_secs()),
            ),
            _ => m,
        };
        assert_eq!(alice1.get_chat(&bob).await.mute_duration, m);
    }
    Ok(())
}

/// Tests that synchronizing broadcast channels via sync-messages works
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_broadcast_and_send_message() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;
    for a in [alice1, alice2] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = &tcm.bob().await;
    let a1b_contact_id = alice1.add_or_lookup_contact(bob).await.id;

    tcm.section("Alice creates a channel on her first device");
    let a1_broadcast_id = create_broadcast(alice1, "Channel".to_string()).await?;

    tcm.section("The channel syncs to her second device");
    sync(alice1, alice2).await;
    let a1_broadcast_chat = Chat::load_from_db(alice1, a1_broadcast_id).await?;
    let a2_broadcast_id = get_chat_id_by_grpid(alice2, &a1_broadcast_chat.grpid)
        .await?
        .unwrap()
        .0;
    let a2_broadcast_chat = Chat::load_from_db(alice2, a2_broadcast_id).await?;
    assert_eq!(a2_broadcast_chat.get_type(), Chattype::OutBroadcast);
    assert_eq!(a2_broadcast_chat.get_name(), a1_broadcast_chat.get_name());
    assert!(get_chat_contacts(alice2, a2_broadcast_id).await?.is_empty());

    tcm.section("Bob scans Alice's QR code, both of Alice's devices answer");
    let qr = get_securejoin_qr(alice1, Some(a1_broadcast_id))
        .await
        .unwrap();
    sync(alice1, alice2).await; // Sync QR code
    let bob_broadcast_id = tcm
        .exec_securejoin_qr_multi_device(bob, &[alice1, alice2], &qr)
        .await;
    bob.assert_warn("Could not find symmetric secret for session key")
        .await;
    bob.assert_warn("unencrypted message").await;

    let a2b_contact_id = alice2.add_or_lookup_contact_no_key(bob).await.id;
    assert_eq!(
        get_chat_contacts(alice2, a2_broadcast_id).await?,
        vec![a2b_contact_id]
    );

    tcm.section("Alice's second device sends a message to the channel");
    let sent_msg = alice2.send_text(a2_broadcast_id, "hi").await;
    let msg = bob.recv_msg(&sent_msg).await;
    let chat = Chat::load_from_db(bob, msg.chat_id).await?;
    assert_eq!(chat.get_type(), Chattype::InBroadcast);
    let msg = alice1.recv_msg(&sent_msg).await;
    assert_eq!(msg.chat_id, a1_broadcast_id);

    tcm.section("Alice's first device removes Bob");
    remove_contact_from_chat(alice1, a1_broadcast_id, a1b_contact_id).await?;
    let sent = alice1.pop_sent_msg().await;

    tcm.section("Alice's second device receives the removal-message");
    alice2.recv_msg(&sent).await;
    assert!(get_chat_contacts(alice2, a2_broadcast_id).await?.is_empty());
    assert!(
        get_past_chat_contacts(alice2, a2_broadcast_id)
            .await?
            .is_empty()
    );

    tcm.section("Bob receives the removal-message");
    bob.recv_msg(&sent).await;
    let bob_chat = Chat::load_from_db(bob, bob_broadcast_id).await?;
    assert!(!bob_chat.is_self_in_chat(bob).await?);

    bob.golden_test_chat(bob_broadcast_id, "test_sync_broadcast_bob")
        .await;

    // Alice1 and Alice2 are supposed to show the chat in the same way:
    alice1
        .golden_test_chat(a1_broadcast_id, "test_sync_broadcast_alice1")
        .await;
    alice2
        .golden_test_chat(a2_broadcast_id, "test_sync_broadcast_alice2")
        .await;

    tcm.section("Alice's first device deletes the chat");
    a1_broadcast_id.delete(alice1).await?;
    sync(alice1, alice2).await;
    alice2.assert_no_chat(a2_broadcast_id).await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_name() -> Result<()> {
    let alice0 = &TestContext::new_alice().await;
    let alice1 = &TestContext::new_alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let a0_broadcast_id = create_broadcast(alice0, "Channel".to_string()).await?;
    sync(alice0, alice1).await;
    let a0_broadcast_chat = Chat::load_from_db(alice0, a0_broadcast_id).await?;

    set_chat_name(alice0, a0_broadcast_id, "Broadcast channel 42").await?;

    let sent = alice0.pop_sent_msg().await;
    let rcvd = alice1.recv_msg(&sent).await;
    assert_eq!(rcvd.from_id, ContactId::SELF);
    assert_eq!(rcvd.to_id, ContactId::SELF);
    assert_eq!(
        rcvd.text,
        "Channel name changed from \"Channel\" to \"Broadcast channel 42\"."
    );
    assert_eq!(rcvd.param.get_cmd(), SystemMessage::GroupNameChanged);
    let a1_broadcast_id = get_chat_id_by_grpid(alice1, &a0_broadcast_chat.grpid)
        .await?
        .unwrap()
        .0;
    assert_eq!(rcvd.chat_id, a1_broadcast_id);

    let a1_broadcast_chat = Chat::load_from_db(alice1, a1_broadcast_id).await?;
    assert_eq!(a1_broadcast_chat.get_type(), Chattype::OutBroadcast);
    assert_eq!(a1_broadcast_chat.get_name(), "Broadcast channel 42");
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_create_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice0 = &tcm.alice().await;
    let alice1 = &tcm.alice().await;
    for a in [alice0, alice1] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }
    let bob = &tcm.bob().await;
    let a0_bob_contact_id = alice0.add_or_lookup_contact_id(bob).await;
    let a1_bob_contact_id = alice1.add_or_lookup_contact_id(bob).await;
    let a0_chat_id = create_group(alice0, "grp").await?;
    sync(alice0, alice1).await;
    let a0_chat = Chat::load_from_db(alice0, a0_chat_id).await?;
    let a1_chat_id = get_chat_id_by_grpid(alice1, &a0_chat.grpid)
        .await?
        .unwrap()
        .0;
    let a1_chat = Chat::load_from_db(alice1, a1_chat_id).await?;
    assert_eq!(a1_chat.get_type(), Chattype::Group);
    assert_eq!(a1_chat.is_promoted(), false);
    assert_eq!(a1_chat.get_name(), "grp");

    set_chat_name(alice0, a0_chat_id, "renamed").await?;
    sync(alice0, alice1).await;
    let a1_chat = Chat::load_from_db(alice1, a1_chat_id).await?;
    assert_eq!(a1_chat.is_promoted(), false);
    assert_eq!(a1_chat.get_name(), "renamed");

    add_contact_to_chat(alice0, a0_chat_id, a0_bob_contact_id).await?;
    sync(alice0, alice1).await;
    let a1_chat = Chat::load_from_db(alice1, a1_chat_id).await?;
    assert_eq!(a1_chat.is_promoted(), false);
    assert_eq!(
        get_chat_contacts(alice1, a1_chat_id).await?,
        [a1_bob_contact_id, ContactId::SELF]
    );

    // Let's test a contact removal from another device.
    remove_contact_from_chat(alice1, a1_chat_id, a1_bob_contact_id).await?;
    sync(alice1, alice0).await;
    let a0_chat = Chat::load_from_db(alice0, a0_chat_id).await?;
    assert_eq!(a0_chat.is_promoted(), false);
    assert_eq!(
        get_chat_contacts(alice0, a0_chat_id).await?,
        [ContactId::SELF]
    );

    let sent_msg = alice0.send_text(a0_chat_id, "hi").await;
    let msg = alice1.recv_msg(&sent_msg).await;
    assert_eq!(msg.chat_id, a1_chat_id);
    assert_eq!(a1_chat_id.is_promoted(alice1).await?, true);
    Ok(())
}

/// Regression test:
///
/// Pinning a chat that didn't complete securejoin on one device
/// should not cause a blank chat to be displayed on other device.
/// Such chat should be marked as blocked until the first message is sent.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_no_blank_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;
    let bob = &tcm.bob().await;

    for a in [alice1, alice2] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
        a.set_config_bool(Config::BccSelf, true).await?;
    }

    let qr = get_securejoin_qr(bob, None).await?;

    // Scan QR on alice1 and pin the resulting chat.
    let chat_id = tcm.exec_securejoin_qr(alice1, bob, &qr).await;
    chat_id
        .set_visibility(&alice1.ctx, ChatVisibility::Pinned)
        .await?;

    // alice2 should receive a sync item about changing visibility of a chat it doesn't know about.
    sync(alice1, alice2).await;

    // Chat created on alice2 should be blocked (hidden)
    let chat = Chat::load_from_db(&alice2.ctx, chat_id).await?;
    assert_eq!(chat.blocked, Blocked::Yes);
    assert_eq!(chat.get_name(), "");
    assert_eq!(chat.visibility, ChatVisibility::Pinned);

    // First message should unblock and fill missing data on other device.
    let msg = alice1.send_text(chat_id, "meow").await;

    alice2.recv_msg(&msg).await;
    let chat = Chat::load_from_db(&alice2.ctx, chat_id).await?;
    assert_eq!(chat.blocked, Blocked::Not);
    assert_eq!(chat.get_name(), "bob@example.net");
    assert_eq!(chat.visibility, ChatVisibility::Pinned);

    Ok(())
}
