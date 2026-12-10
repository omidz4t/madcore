use std::time::Duration;

use anyhow::Result;

use crate::chat::{
    self, Chat, ChatId, ChatVisibility, add_contact_to_chat, add_to_chat_contacts_table,
    create_group, get_chat_contacts, is_contact_in_chat, remove_contact_from_chat, send_text_msg,
};
use crate::constants::{Blocked, Chattype};
use crate::contact::{Contact, ContactId, Origin};
use crate::context::Context;
use crate::download::DownloadState;
use crate::headerdef::{HeaderDef, HeaderDefMap as _};
use crate::message::{Message, MessageState, Viewtype};
use crate::receive_imf::receive_imf;
use crate::securejoin::get_securejoin_qr;
use crate::stock_str;
use crate::test_utils::{TestContext, TestContextManager};
use crate::tools::{SystemTime, time};

/// Regression test for two bugs:
///
/// 1. If you blocked some spammer using DC, the single chat messages with that contact
///    are not received, but they could easily bypass this restriction creating
///    a new group with only you two as member.
/// 2. A blocked group was sometimes not unblocked when an unblocked
///    contact sent a message into it.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_blocked_contact_creates_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let fiona = tcm.fiona().await;

    let chat = alice.create_chat(&bob).await;
    chat.id.block(&alice).await?;

    let group_id = bob
        .create_group_with_members("group name", &[&alice, &fiona])
        .await;

    let sent = bob.send_text(group_id, "Heyho, I'm a spammer!").await;
    let rcvd = alice.recv_msg(&sent).await;
    // Alice blocked Bob, so she shouldn't be notified.
    assert_eq!(rcvd.state, MessageState::InSeen);
    assert_eq!(rcvd.chat_blocked, Blocked::Yes);

    // Fiona didn't block Bob, though, so she gets the message
    let rcvd = fiona.recv_msg(&sent).await;
    assert_eq!(rcvd.chat_blocked, Blocked::Request);

    // Fiona writes to the group
    rcvd.chat_id.accept(&fiona).await?;
    let sent = fiona.send_text(rcvd.chat_id, "Hello from Fiona").await;

    // The group is unblocked now that Fiona sent a message to it
    let rcvd = alice.recv_msg(&sent).await;
    assert_eq!(rcvd.chat_blocked, Blocked::Request);
    // In order not to lose context, Bob's message should also be shown in the group
    let msgs = chat::get_chat_msgs(&alice, rcvd.chat_id).await?;
    assert_eq!(msgs.len(), 3);

    Ok(())
}

/// Tests that MUA user can add members to ad-hoc group.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mua_user_adds_member() -> Result<()> {
    let t = TestContext::new_alice().await;
    t.allow_unencrypted().await?;

    receive_imf(
        &t,
        b"From: alice@example.org\n\
          To: bob@example.com, charlie@example.net\n\
          Subject: foo\n\
          Message-ID: <Gr.gggroupiddd.12345678901@example.com>\n\
          Chat-Version: 1.0\n\
          Chat-Group-ID: gggroupiddd\n\
          Chat-Group-Name: foo\n\
          Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
          \n\
          hello\n",
        false,
    )
    .await?
    .unwrap();

    let msg = receive_imf(
        &t,
        b"From: bob@example.com\n\
          To: alice@example.org, charlie@example.net, fiona@example.net\n\
          Subject: foo\n\
          Message-ID: <raaaaandoooooooooommmm@example.com>\n\
          In-Reply-To: Gr.gggroupiddd.12345678901@example.com\n\
          Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
          \n\
          hello\n",
        false,
    )
    .await?
    .unwrap();

    let chat_id = msg.chat_id;
    let mut actual_chat_contacts = chat::get_chat_contacts(&t, chat_id).await?;
    actual_chat_contacts.sort();
    let mut expected_chat_contacts = vec![
        Contact::create(&t, "", "bob@example.com").await?,
        Contact::create(&t, "", "charlie@example.net").await?,
        Contact::create(&t, "", "fiona@example.net").await?,
        ContactId::SELF,
    ];
    expected_chat_contacts.sort();
    assert_eq!(actual_chat_contacts, expected_chat_contacts);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mua_user_adds_recipient_to_single_chat() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.allow_unencrypted().await?;

    // Alice sends a message to Bob, creating a single chat.
    let msg = receive_imf(
        &alice,
        b"Subject: =?utf-8?q?Message_from_alice=40example=2Eorg?=\r\n\
            From: alice@example.org\r\n\
            To: <bob@example.net>\r\n\
            Date: Mon, 12 Dec 2022 14:30:39 +0000\r\n\
            Message-ID: <Mr.alices_original_mail@example.org>\r\n\
            Chat-Version: 1.0\r\n\
            \r\n\
            tst\r\n",
        false,
    )
    .await?
    .unwrap();
    let single_chat = Chat::load_from_db(&alice, msg.chat_id).await?;
    assert_eq!(single_chat.typ, Chattype::Single);

    // Bob uses a classical MUA to answer in the single chat.
    let msg2 = receive_imf(
        &alice,
        b"Subject: Re: Message from alice\r\n\
            From: <bob@example.net>\r\n\
            To: <alice@example.org>\r\n\
            Date: Mon, 12 Dec 2022 14:31:39 +0000\r\n\
            Message-ID: <bobs_private_answer@example.net>\r\n\
            In-Reply-To: <Mr.alices_original_mail@example.org>\r\n\
            \r\n\
            Hi back!\r\n",
        false,
    )
    .await?
    .unwrap();
    assert_eq!(msg2.chat_id, single_chat.id);

    // Bob uses a classical MUA to answer again, this time adding a recipient.
    // This message should go to a newly created ad-hoc group.
    let msg3 = receive_imf(
        &alice,
        b"Subject: Re: Message from alice\r\n\
            From: <bob@example.net>\r\n\
            To: <alice@example.org>, <claire@example.org>\r\n\
            Date: Mon, 12 Dec 2022 14:32:39 +0000\r\n\
            Message-ID: <bobs_answer_to_two_recipients@example.net>\r\n\
            In-Reply-To: <Mr.alices_original_mail@example.org>\r\n\
            \r\n\
            Hi back!\r\n",
        false,
    )
    .await?
    .unwrap();
    assert_ne!(msg3.chat_id, single_chat.id);
    let group_chat = Chat::load_from_db(&alice, msg3.chat_id).await?;
    assert_eq!(group_chat.typ, Chattype::Group);
    assert_eq!(get_chat_contacts(&alice, group_chat.id).await?.len(), 3);

    // Bob uses a classical MUA to answer once more, adding another recipient.
    // This new recipient should also be added to the group.
    let msg4 = receive_imf(
        &alice,
        b"Subject: Re: Message from alice\r\n\
            From: <bob@example.net>\r\n\
            To: <alice@example.org>, <claire@example.org>, <fiona@example.net>\r\n\
            Date: Mon, 12 Dec 2022 14:33:39 +0000\r\n\
            Message-ID: <69573857-542f-0fx3-55da-1289be5e0efe@example.net>\r\n\
            In-Reply-To: <bobs_answer_to_two_recipients@example.net>\r\n\
            \r\n\
            Hi back!\r\n",
        false,
    )
    .await?
    .unwrap();
    assert_eq!(msg4.chat_id, group_chat.id);
    assert_eq!(get_chat_contacts(&alice, group_chat.id).await?.len(), 4);
    let fiona_contact_id =
        Contact::lookup_id_by_addr(&alice, "fiona@example.net", Origin::IncomingTo)
            .await?
            .unwrap();
    assert!(is_contact_in_chat(&alice, group_chat.id, fiona_contact_id).await?);
    let fiona_contact = Contact::get_by_id(&alice, fiona_contact_id).await?;
    assert_eq!(fiona_contact.is_key_contact(), false);

    Ok(())
}

/// If a message is Autocrypt-encrypted, unsigned Chat-Group-* headers have no effect.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_unsigned_chat_group_hdr() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let bob_addr = bob.get_primary_self_addr().await?;
    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    let alice_chat_id = create_group(alice, "foos").await?;
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let sent_msg = alice.pop_sent_msg().await;
    let bob_chat_id = bob.recv_msg(&sent_msg).await.chat_id;
    bob_chat_id.accept(bob).await?;
    send_text_msg(bob, bob_chat_id, "hi all!".to_string()).await?;
    let mut sent_msg = bob.pop_sent_msg().await;
    sent_msg.payload = sent_msg.payload.replace(
        "Chat-Version:",
        &format!("Chat-Group-Member-Removed: {bob_addr}\r\nChat-Version:"),
    );
    let chat_id = alice.recv_msg(&sent_msg).await.chat_id;
    assert_eq!(chat_id, alice_chat_id);
    assert_eq!(get_chat_contacts(alice, alice_chat_id).await?.len(), 2);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_sync_member_list_on_rejoin() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;

    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    let fiona_id = alice.add_or_lookup_contact_id(fiona).await;

    let alice_chat_id = create_group(alice, "foos").await?;
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;
    add_contact_to_chat(alice, alice_chat_id, fiona_id).await?;

    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let add = alice.pop_sent_msg().await;
    bob.recv_msg(&add).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 3);

    // remove bob from chat
    remove_contact_from_chat(alice, alice_chat_id, bob_id).await?;
    let remove_bob = alice.pop_sent_msg().await;
    bob.recv_msg(&remove_bob).await;

    // remove any other member
    remove_contact_from_chat(alice, alice_chat_id, fiona_id).await?;
    alice.pop_sent_msg().await;

    // re-add bob
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;
    let add2 = alice.pop_sent_msg().await;
    bob.recv_msg(&add2).await;

    // number of members in chat should have updated
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 2);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_group_contacts_goto_bottom() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;

    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    let fiona_id = alice.add_or_lookup_contact_id(fiona).await;

    let alice_chat_id = create_group(alice, "Testing contact list").await?;
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;
    add_contact_to_chat(alice, alice_chat_id, fiona_id).await?;

    send_text_msg(alice, alice_chat_id, "hello".to_string()).await?;
    bob.recv_msg(&alice.pop_sent_msg().await).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 3);
    assert_eq!(Contact::get_all(bob, 0, None).await?.len(), 0);
    bob_chat_id.accept(bob).await?;
    let contacts = Contact::get_all(bob, 0, None).await?;
    let bob_fiona_id = bob.add_or_lookup_contact_id(fiona).await;
    // Fiona hasn't been online, so she goes after Alice.
    assert_eq!(contacts.len(), 2);
    assert_eq!(contacts[1], bob_fiona_id);

    let bob_fiona_chat_id = ChatId::create_for_contact(bob, bob_fiona_id).await?;
    let contacts = Contact::get_all(bob, 0, None).await?;
    assert_eq!(contacts.len(), 2);
    assert_eq!(contacts[0], bob_fiona_id);

    send_text_msg(bob, bob_chat_id, "Hi all".to_string()).await?;
    bob.pop_sent_msg().await;
    let contacts = Contact::get_all(bob, 0, None).await?;
    assert_eq!(contacts[0], bob_fiona_id);

    remove_contact_from_chat(bob, bob_chat_id, bob_fiona_id).await?;
    bob.pop_sent_msg().await;
    let contacts = Contact::get_all(bob, 0, None).await?;
    // Fiona is still the 0th contact. This makes sense, maybe Bob is going to remove Alice from the
    // chat too, so no need to make Alice a more "important" contact yet.
    assert_eq!(contacts[0], bob_fiona_id);

    send_text_msg(bob, bob_chat_id, "Alice, jump up!".to_string()).await?;
    bob.pop_sent_msg().await;
    let contacts = Contact::get_all(bob, 0, None).await?;
    let bob_alice_id = bob.add_or_lookup_contact_id(alice).await;
    // As the group only contains Alice, the sent message promotes her in the contact list.
    assert_eq!(contacts[0], bob_alice_id);

    send_text_msg(bob, bob_fiona_chat_id, "Hi Fiona".to_string()).await?;
    bob.pop_sent_msg().await;
    let contacts = Contact::get_all(bob, 0, None).await?;
    // Alice is still the 0th contact because Fiona hasn't been online.
    assert_eq!(contacts[0], bob_alice_id);
    Ok(())
}

/// Test for the bug when remote group membership changes from outdated messages overrode local
/// ones. Especially that was a problem when a message is sent offline so that it doesn't
/// incorporate recent group membership changes.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_ignore_outdated_membership_changes() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let alice_bob_id = alice.add_or_lookup_contact_id(bob).await;
    let alice_chat_id = create_group(alice, "grp").await?;

    // Alice creates a group chat. Bob accepts it.
    add_contact_to_chat(alice, alice_chat_id, alice_bob_id).await?;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let msg = &alice.pop_sent_msg().await;
    bob.recv_msg(msg).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    bob_chat_id.accept(bob).await?;

    // Bob replies.
    send_text_msg(bob, bob_chat_id, "i'm bob".to_string()).await?;
    let msg = &bob.pop_sent_msg().await;

    SystemTime::shift(Duration::from_secs(3600));

    // Alice leaves.
    remove_contact_from_chat(alice, alice_chat_id, ContactId::SELF).await?;
    alice.pop_sent_msg().await;
    assert!(!is_contact_in_chat(alice, alice_chat_id, ContactId::SELF).await?);

    // Alice receives Bob's message, but it's outdated to add Alice back.
    alice.recv_msg(msg).await;
    assert!(!is_contact_in_chat(alice, alice_chat_id, ContactId::SELF).await?);

    SystemTime::shift(Duration::from_secs(3600));

    // Bob replies again, even after some time this does not add Alice back.
    //
    // Bob cannot learn from Alice that Alice has left the group
    // because Alice is not going to send more messages to the group.
    send_text_msg(bob, bob_chat_id, "i'm bob".to_string()).await?;
    let msg = &bob.pop_sent_msg().await;
    alice.recv_msg(msg).await;

    assert!(!is_contact_in_chat(alice, alice_chat_id, ContactId::SELF).await?);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_dont_recreate_contacts_on_add_remove() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;
    let charlie = &tcm.charlie().await;

    let alice_chat_id = create_group(alice, "Group").await?;

    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await?;

    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    bob_chat_id.accept(bob).await?;

    // alice adds a member
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(fiona).await,
    )
    .await?;

    // Bob adds a member.
    let bob_charlie = bob.add_or_lookup_contact_id(charlie).await;
    add_contact_to_chat(bob, bob_chat_id, bob_charlie).await?;

    alice.recv_msg(&bob.pop_sent_msg().await).await;

    // Bob didn't receive the addition of Fiona, but Alice mustn't remove Fiona from the members
    // list back. Instead, Bob must add Fiona from the next Alice's message to make their group
    // members view consistent.
    assert_eq!(get_chat_contacts(alice, alice_chat_id).await?.len(), 4);

    // Just a dumb check for remove_contact_from_chat(). Let's have it in this only place.
    remove_contact_from_chat(bob, bob_chat_id, bob_charlie).await?;
    alice.recv_msg(&bob.pop_sent_msg().await).await;
    assert_eq!(get_chat_contacts(alice, alice_chat_id).await?.len(), 3);

    SystemTime::shift(Duration::from_secs(3600));
    send_text_msg(alice, alice_chat_id, "Finally add Fiona please".to_string()).await?;
    bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 3);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_delayed_removal_is_ignored() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;
    let chat_id = create_group(alice, "Group").await?;
    let alice_bob = alice.add_or_lookup_contact_id(bob).await;
    let alice_fiona = alice.add_or_lookup_contact_id(fiona).await;
    // create chat with three members
    add_to_chat_contacts_table(alice, time(), chat_id, &[alice_bob, alice_fiona]).await?;

    send_text_msg(alice, chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    bob_chat_id.accept(bob).await?;

    // Bob removes Fiona.
    let bob_contact_fiona = bob.add_or_lookup_contact_id(fiona).await;
    remove_contact_from_chat(bob, bob_chat_id, bob_contact_fiona).await?;
    let remove_msg = bob.pop_sent_msg().await;

    SystemTime::shift(Duration::from_secs(1));

    // Bob adds new members Dom and Elena, but first addition message is lost.
    let dom = &tcm.dom().await;
    let elena = &tcm.elena().await;
    let bob_dom = bob.add_or_lookup_contact_id(dom).await;
    add_contact_to_chat(bob, bob_chat_id, bob_dom).await?;
    bob.pop_sent_msg().await;
    let bob_elena = bob.add_or_lookup_contact_id(elena).await;
    add_contact_to_chat(bob, bob_chat_id, bob_elena).await?;
    let add_msg = bob.pop_sent_msg().await;

    // Alice only receives the second member addition,
    // but this results in addition of both members
    // and removal of Fiona.
    alice.recv_msg(&add_msg).await;
    assert_eq!(get_chat_contacts(alice, chat_id).await?.len(), 4);

    SystemTime::shift(Duration::from_secs(1));

    // Alice re-adds Fiona.
    add_contact_to_chat(alice, chat_id, alice_fiona).await?;
    assert_eq!(get_chat_contacts(alice, chat_id).await?.len(), 5);

    // Delayed removal of Fiona by Bob shouldn't remove her.
    alice.recv_msg(&remove_msg).await;
    assert_eq!(get_chat_contacts(alice, chat_id).await?.len(), 5);

    alice
        .golden_test_chat(chat_id, "receive_imf_delayed_removal_is_ignored")
        .await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_dont_readd_with_normal_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;

    let alice_chat_id = create_group(alice, "Group").await?;

    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await?;

    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    bob_chat_id.accept(bob).await?;

    // Bob leaves, but Alice didn't receive Bob's leave message.
    remove_contact_from_chat(bob, bob_chat_id, ContactId::SELF).await?;
    bob.pop_sent_msg().await;
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 1);

    SystemTime::shift(Duration::from_secs(3600));
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(fiona).await,
    )
    .await?;
    bob.recv_msg(&alice.pop_sent_msg().await).await;

    // Bob received a message from Alice, but this should not re-add him to the group.
    assert!(!is_contact_in_chat(bob, bob_chat_id, ContactId::SELF).await?);

    // Bob got an update that Fiona is added nevertheless.
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 2);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mua_cant_remove() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.allow_unencrypted().await?;

    let now = time();

    // Alice creates chat with 3 contacts
    let date = chrono::DateTime::<chrono::Utc>::from_timestamp(now - 2000, 0)
        .unwrap()
        .to_rfc2822();
    let msg = receive_imf(
        &alice,
        format!(
            "Subject: =?utf-8?q?Message_from_alice=40example=2Eorg?=\r\n\
             From: alice@example.org\r\n\
             To: <bob@example.net>, <claire@example.org>, <fiona@example.org> \r\n\
            Date: {date}\r\n\
             Message-ID: <Mr.alices_original_mail@example.org>\r\n\
             Chat-Version: 1.0\r\n\
             \r\n\
            tst\r\n"
        )
        .as_bytes(),
        false,
    )
    .await?
    .unwrap();
    let alice_chat = Chat::load_from_db(&alice, msg.chat_id).await?;
    assert_eq!(alice_chat.typ, Chattype::Group);
    assert_eq!(alice_chat.member_list_is_stale(&alice).await?, false);

    // Bob uses a classical MUA to answer, removing a recipient.
    let date = chrono::DateTime::<chrono::Utc>::from_timestamp(now - 1000, 0)
        .unwrap()
        .to_rfc2822();
    let bob_removes = receive_imf(
        &alice,
        format!(
            "Subject: Re: Message from alice\r\n\
             From: <bob@example.net>\r\n\
             To: <alice@example.org>, <claire@example.org>\r\n\
            Date: {date}\r\n\
             Message-ID: <bobs_answer_to_two_recipients@example.net>\r\n\
             In-Reply-To: <Mr.alices_original_mail@example.org>\r\n\
             \r\n\
            Hi back!\r\n"
        )
        .as_bytes(),
        false,
    )
    .await?
    .unwrap();
    assert_eq!(bob_removes.chat_id, alice_chat.id);
    let group_chat = Chat::load_from_db(&alice, bob_removes.chat_id).await?;
    assert_eq!(group_chat.typ, Chattype::Group);
    assert_eq!(group_chat.member_list_is_stale(&alice).await?, false);
    assert_eq!(
        chat::get_chat_contacts(&alice, group_chat.id).await?.len(),
        4
    );

    // But if the parent message is missing, the message must goto a new ad-hoc group.
    let date = chrono::DateTime::<chrono::Utc>::from_timestamp(now, 0)
        .unwrap()
        .to_rfc2822();
    let bob_removes = receive_imf(
        &alice,
        format!(
            "Subject: Re: Message from alice\r\n\
             From: <bob@example.net>\r\n\
             To: <alice@example.org>, <claire@example.org>\r\n\
            Date: {date}\r\n\
             Message-ID: <bobs_answer_to_two_recipients_1@example.net>\r\n\
             In-Reply-To: <Mr.missing@example.org>\r\n\
             \r\n\
            Hi back!\r\n"
        )
        .as_bytes(),
        false,
    )
    .await?
    .unwrap();
    assert_ne!(bob_removes.chat_id, alice_chat.id);
    let group_chat = Chat::load_from_db(&alice, bob_removes.chat_id).await?;
    assert_eq!(group_chat.typ, Chattype::Group);
    assert_eq!(
        chat::get_chat_contacts(&alice, group_chat.id).await?.len(),
        3,
    );
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mua_can_add() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.allow_unencrypted().await?;

    let now = time();

    // Alice creates chat with 3 contacts
    let date = chrono::DateTime::<chrono::Utc>::from_timestamp(now - 2000, 0)
        .unwrap()
        .to_rfc2822();
    let msg = receive_imf(
        &alice,
        format!(
            "Subject: =?utf-8?q?Message_from_alice=40example=2Eorg?=\r\n\
             From: alice@example.org\r\n\
             To: <bob@example.net>, <claire@example.org>, <fiona@example.org> \r\n\
            Date: {date}\r\n\
             Message-ID: <Mr.alices_original_mail@example.org>\r\n\
             Chat-Version: 1.0\r\n\
             \r\n\
            Hi!\r\n"
        )
        .as_bytes(),
        false,
    )
    .await?
    .unwrap();
    let alice_chat = Chat::load_from_db(&alice, msg.chat_id).await?;
    assert_eq!(alice_chat.typ, Chattype::Group);
    assert_eq!(alice_chat.member_list_is_stale(&alice).await?, false);

    // Bob uses a classical MUA to answer, adding a recipient.
    let date = chrono::DateTime::<chrono::Utc>::from_timestamp(now - 1000, 0)
        .unwrap()
        .to_rfc2822();
    let bob_adds = receive_imf(
         &alice,
        format!("Subject: Re: Message from alice\r\n\
             From: <bob@example.net>\r\n\
             To: <alice@example.org>, <claire@example.org>, <fiona@example.org>, <greg@example.host>\r\n\
            Date: {date}\r\n\
             Message-ID: <bobs_answer_to_two_recipients@example.net>\r\n\
             In-Reply-To: <Mr.alices_original_mail@example.org>\r\n\
             \r\n\
            Hi back!\r\n").as_bytes(),
         false,
     )
     .await?
     .unwrap();

    let group_chat = Chat::load_from_db(&alice, bob_adds.chat_id).await?;
    assert_eq!(group_chat.typ, Chattype::Group);
    assert_eq!(
        chat::get_chat_contacts(&alice, group_chat.id).await?.len(),
        5
    );
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mua_can_readd() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.allow_unencrypted().await?;

    // Alice creates chat with 3 contacts.
    let msg = receive_imf(
        &alice,
        b"Subject: =?utf-8?q?Message_from_alice=40example=2Eorg?=\r\n\
            From: alice@example.org\r\n\
            To: <bob@example.net>, <claire@example.org>, <fiona@example.org> \r\n\
            Date: Mon, 12 Dec 2022 14:30:39 +0000\r\n\
            Message-ID: <Mr.alices_original_mail@example.org>\r\n\
            Chat-Version: 1.0\r\n\
            \r\n\
            Hi!\r\n",
        false,
    )
    .await?
    .unwrap();
    let alice_chat = Chat::load_from_db(&alice, msg.chat_id).await?;
    assert_eq!(alice_chat.typ, Chattype::Group);
    assert!(is_contact_in_chat(&alice, alice_chat.id, ContactId::SELF).await?);

    // And leaves it.
    remove_contact_from_chat(&alice, alice_chat.id, ContactId::SELF).await?;
    alice.pop_sent_msg().await;
    assert!(!is_contact_in_chat(&alice, alice_chat.id, ContactId::SELF).await?);

    // Bob uses a classical MUA to answer, adding Alice back.
    receive_imf(
        &alice,
        b"Subject: Re: Message from alice\r\n\
            From: <bob@example.net>\r\n\
            To: <alice@example.org>, <claire@example.org>, <fiona@example.org>\r\n\
            Date: Mon, 12 Dec 3000 14:32:39 +0000\r\n\
            Message-ID: <bobs_answer_to_two_recipients@example.net>\r\n\
            In-Reply-To: <Mr.alices_original_mail@example.org>\r\n\
            \r\n\
            Hi back!\r\n",
        false,
    )
    .await?
    .unwrap();
    assert!(is_contact_in_chat(&alice, alice_chat.id, ContactId::SELF).await?);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_member_left_does_not_create_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let alice_chat_id = create_group(alice, "Group").await?;
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await?;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    alice.pop_sent_msg().await;

    // Bob only received a message of Alice leaving the group.
    // This should not create the group.
    //
    // The reason is to avoid recreating deleted chats,
    // especially the chats that were created due to "split group" bugs
    // which some members simply deleted and some members left,
    // recreating the chat for others.
    remove_contact_from_chat(alice, alice_chat_id, ContactId::SELF).await?;
    bob.recv_msg_trash(&alice.pop_sent_msg().await).await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_recreate_member_list_on_missing_add_of_self() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let alice_chat_id = create_group(alice, "Group").await?;
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await?;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    alice.pop_sent_msg().await;

    send_text_msg(alice, alice_chat_id, "second message".to_string()).await?;

    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    assert!(!bob_chat_id.is_special());

    // Bob missed the message adding them, but must recreate the member list.
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 2);
    assert!(is_contact_in_chat(bob, bob_chat_id, ContactId::SELF).await?);

    // But if Bob just left, they mustn't recreate the member list even after missing a message.
    bob_chat_id.accept(bob).await?;
    remove_contact_from_chat(bob, bob_chat_id, ContactId::SELF).await?;
    bob.pop_sent_msg().await;
    send_text_msg(alice, alice_chat_id, "3rd message".to_string()).await?;
    alice.pop_sent_msg().await;
    send_text_msg(alice, alice_chat_id, "4th message".to_string()).await?;
    bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert!(!is_contact_in_chat(bob, bob_chat_id, ContactId::SELF).await?);

    // Even if some time passed, Bob must not be re-added back.
    SystemTime::shift(Duration::from_secs(3600));
    send_text_msg(alice, alice_chat_id, "5th message".to_string()).await?;
    alice.pop_sent_msg().await;
    send_text_msg(alice, alice_chat_id, "6th message".to_string()).await?;
    bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert!(!is_contact_in_chat(bob, bob_chat_id, ContactId::SELF).await?);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_keep_member_list_if_possibly_nomember() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let alice_chat_id = create_group(alice, "Group").await?;
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(bob).await,
    )
    .await?;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;

    let fiona = &tcm.fiona().await;
    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(fiona).await,
    )
    .await?;
    let fiona_chat_id = fiona.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    fiona_chat_id.accept(fiona).await?;

    SystemTime::shift(Duration::from_secs(60));
    chat::set_chat_name(fiona, fiona_chat_id, "Renamed").await?;

    // Message about chat name change from non-member is trashed.
    bob.recv_msg_trash(&fiona.pop_sent_msg().await).await;

    // Bob missed the message adding fiona, but mustn't recreate the member list or apply the group
    // name change.
    assert_eq!(get_chat_contacts(bob, bob_chat_id).await?.len(), 2);
    assert!(is_contact_in_chat(bob, bob_chat_id, ContactId::SELF).await?);
    let bob_alice_contact = bob.add_or_lookup_contact_id(alice).await;
    assert!(is_contact_in_chat(bob, bob_chat_id, bob_alice_contact).await?);
    let chat = Chat::load_from_db(bob, bob_chat_id).await?;
    assert_eq!(chat.get_name(), "Group");
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_pre_msg_group_consistency() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;
    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    let alice_chat_id = create_group(alice, "foos").await?;
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;

    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let add = alice.pop_sent_msg().await;
    bob.recv_msg(&add).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    bob_chat_id.accept(bob).await?;
    let contacts = get_chat_contacts(bob, bob_chat_id).await?;
    assert_eq!(contacts.len(), 2);

    add_contact_to_chat(
        alice,
        alice_chat_id,
        alice.add_or_lookup_contact_id(fiona).await,
    )
    .await?;
    // This message is lost.
    alice.pop_sent_msg().await;

    // Pre-message adds the new member.
    let file_bytes = include_bytes!("../../../../assets/test-data/image/screenshot.gif");
    let mut msg = Message::new(Viewtype::Image);
    msg.set_file_from_bytes(alice, "a.jpg", file_bytes)?;
    let full_msg = alice.send_msg(alice_chat_id, &mut msg).await;
    let pre_msg = alice.pop_sent_msg().await;
    let msg = bob.recv_msg(&pre_msg).await;
    assert_eq!(msg.download_state, DownloadState::Available);
    let contacts = get_chat_contacts(bob, bob_chat_id).await?;
    assert_eq!(contacts.len(), 3);

    remove_contact_from_chat(bob, bob_chat_id, bob.add_or_lookup_contact_id(fiona).await).await?;
    bob.pop_sent_msg().await;

    // Full message doesn't readd the removed member.
    bob.recv_msg_trash(&full_msg).await;
    let contacts = get_chat_contacts(bob, bob_chat_id).await?;
    assert_eq!(contacts.len(), 2);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_group_add_remove_member_missing_key() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let group_id = create_group(alice, "Group").await?;
    let alice_bob_id = alice.add_or_lookup_contact(bob).await.id;
    add_contact_to_chat(alice, group_id, alice_bob_id).await?;
    alice.send_text(group_id, "Hello!").await;
    alice.sql.execute("DELETE FROM public_keys", ()).await?;

    let fiona = &tcm.fiona().await;
    let alice_fiona_id = alice.add_or_lookup_contact(fiona).await.id;
    add_contact_to_chat(alice, group_id, alice_fiona_id).await?;

    // The message is not sent to Bob,
    // but member is added to the chat locally anyway.
    assert!(is_contact_in_chat(alice, group_id, alice_fiona_id).await?);
    let msg = alice.get_last_msg_in(group_id).await;
    assert!(msg.is_info());
    assert_eq!(
        msg.get_text(),
        stock_str::msg_add_member_local(alice, alice_fiona_id, ContactId::SELF).await
    );

    remove_contact_from_chat(alice, group_id, alice_bob_id).await?;
    assert!(!is_contact_in_chat(alice, group_id, alice_bob_id).await?);
    let msg = alice.get_last_msg_in(group_id).await;
    assert!(msg.is_info());
    assert_eq!(
        msg.get_text(),
        stock_str::msg_del_member_local(alice, alice_bob_id, ContactId::SELF).await
    );
    alice.assert_warn("Missing key for bob@example.net").await;
    alice.assert_warn("Missing key for bob@example.net").await;
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_dont_create_adhoc_group_on_member_removal() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    async fn get_chat_cnt(ctx: &Context) -> Result<usize> {
        ctx.sql
            .count("SELECT COUNT(*) FROM chats WHERE id>9", ())
            .await
    }
    let chat_cnt = get_chat_cnt(bob).await?;
    receive_imf(
        bob,
        b"From: Alice <alice@example.org>\n\
To: <bob@example.net>, <charlie@example.com>\n\
Chat-Version: 1.0\n\
Subject: subject\n\
Message-ID: <first@example.org>\n\
Date: Sun, 14 Nov 2021 00:10:00 +0000\
Content-Type: text/plain
Chat-Group-Member-Removed: charlie@example.com",
        false,
    )
    .await?;
    bob.assert_warn("unencrypted message").await;
    assert_eq!(get_chat_cnt(bob).await?, chat_cnt);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_unarchive_on_member_removal() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;
    let bob_id = alice.add_or_lookup_contact_id(bob).await;
    let fiona_id = alice.add_or_lookup_contact_id(fiona).await;
    let alice_chat_id = create_group(alice, "foos").await?;
    add_contact_to_chat(alice, alice_chat_id, bob_id).await?;
    add_contact_to_chat(alice, alice_chat_id, fiona_id).await?;

    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let msg = alice.pop_sent_msg().await;
    bob.recv_msg(&msg).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    bob_chat_id
        .set_visibility(bob, ChatVisibility::Archived)
        .await?;

    remove_contact_from_chat(alice, alice_chat_id, fiona_id).await?;
    let msg = alice.pop_sent_msg().await;
    bob.recv_msg(&msg).await;
    let bob_chat = Chat::load_from_db(bob, bob_chat_id).await?;
    assert_eq!(bob_chat.get_visibility(), ChatVisibility::Archived);

    remove_contact_from_chat(alice, alice_chat_id, bob_id).await?;
    let msg = alice.pop_sent_msg().await;
    bob.recv_msg(&msg).await;
    let bob_chat = Chat::load_from_db(bob, bob_chat_id).await?;
    assert_eq!(bob_chat.get_visibility(), ChatVisibility::Normal);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_op_member_added_is_trash() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;
    let alice_chat_id = alice.create_group_with_members("foos", &[bob]).await;
    send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
    let msg = alice.pop_sent_msg().await;
    bob.recv_msg(&msg).await;
    let bob_chat_id = bob.get_last_msg().await.chat_id;
    bob_chat_id.accept(bob).await?;

    let fiona_id = alice.add_or_lookup_contact_id(fiona).await;
    add_contact_to_chat(alice, alice_chat_id, fiona_id).await?;
    let msg = alice.pop_sent_msg().await;

    let fiona_id = bob.add_or_lookup_contact_id(fiona).await;
    add_contact_to_chat(bob, bob_chat_id, fiona_id).await?;
    bob.recv_msg_trash(&msg).await;
    let contacts = get_chat_contacts(bob, bob_chat_id).await?;
    assert_eq!(contacts.len(), 3);
    Ok(())
}

/// Tests that an ad-hoc group is created if the message
/// has no recipients even if it has unencrypted Chat-Group-ID.
///
/// Chat-Group-ID in unencrypted messages should be ignored.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_unencrypted_group_id_no_recipients() -> Result<()> {
    let t = &TestContext::new_alice().await;
    t.allow_unencrypted().await?;
    let raw = "From: alice@example.org
Subject: Group
Chat-Version: 1.0
Chat-Group-Name: Group
 name\u{202B}
Chat-Group-ID: GePFDkwEj2K
Message-ID: <foobar@localhost>

Hello!"
        .as_bytes();
    let received = receive_imf(t, raw, false).await?.unwrap();
    let msg = Message::load_from_db(t, *received.msg_ids.last().unwrap()).await?;
    assert_eq!(msg.from_id, ContactId::SELF);
    assert_eq!(msg.to_id, ContactId::SELF);
    let chat = Chat::load_from_db(t, msg.chat_id).await?;
    assert_eq!(chat.typ, Chattype::Group);
    assert!(!chat.is_encrypted(t).await?);
    assert!(chat.grpid.is_empty());

    // Check that the weird group name is sanitzied correctly:
    let mail = mailparse::parse_mail(raw).unwrap();
    assert_eq!(
        mail.headers
            .get_header(HeaderDef::ChatGroupName)
            .unwrap()
            .get_value_raw(),
        "Group\n name\u{202B}".as_bytes()
    );
    assert_eq!(chat.name, "Group name");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_group_name_with_newline() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let chat_id = create_group(alice, "Group\r\nwith\nnewlines").await?;
    add_contact_to_chat(alice, chat_id, alice.add_or_lookup_contact_id(bob).await).await?;
    send_text_msg(alice, chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;

    let chat = Chat::load_from_db(bob, bob_chat_id).await?;
    assert_eq!(chat.typ, Chattype::Group);
    assert_eq!(chat.name, "Group  with newlines");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_rename_chat_on_missing_message() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let charlie = tcm.charlie().await;
    let chat_id = create_group(&alice, "Group").await?;
    add_to_chat_contacts_table(
        &alice,
        time(),
        chat_id,
        &[alice.add_or_lookup_contact_id(&bob).await],
    )
    .await?;
    send_text_msg(&alice, chat_id, "populate".to_string()).await?;
    let bob_chat_id = bob.recv_msg(&alice.pop_sent_msg().await).await.chat_id;
    bob_chat_id.accept(&bob).await?;

    // Bob changes the group name. NB: If Bob does this too fast, it's not guaranteed that his group
    // name wins because "Group-Name-Timestamp" may not increase.
    SystemTime::shift(Duration::from_secs(3600));
    chat::set_chat_name(&bob, bob_chat_id, "Renamed").await?;
    bob.pop_sent_msg().await;

    // Bob adds a new member.
    let bob_charlie = bob.add_or_lookup_contact_id(&charlie).await;
    add_contact_to_chat(&bob, bob_chat_id, bob_charlie).await?;
    let add_msg = bob.pop_sent_msg().await;

    // Alice only receives the member addition.
    alice.recv_msg(&add_msg).await;
    let chat = Chat::load_from_db(&alice, chat_id).await?;
    assert_eq!(chat.get_name(), "Renamed");
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_rename_chat_after_creating_invite() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    for populate_before_securejoin in [false, true] {
        let alice_chat_id = create_group(alice, "Group").await?;
        let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await?;

        SystemTime::shift(Duration::from_secs(60));
        chat::set_chat_name(alice, alice_chat_id, "Renamed").await?;
        if populate_before_securejoin {
            send_text_msg(alice, alice_chat_id, "populate".to_string()).await?;
            alice.pop_sent_msg().await;
        }

        let bob_chat_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
        let bob_chat = Chat::load_from_db(bob, bob_chat_id).await?;
        assert_eq!(bob_chat.get_name(), "Renamed");
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_member_msg_downloaded() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;

    let alice_chat_id = chat::create_group(alice, "Group").await?;
    let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await?;

    tcm.exec_securejoin_qr(bob, alice, &qr).await;
    tcm.exec_securejoin_qr(fiona, alice, &qr).await;

    let fiona_chat_id = fiona.get_last_msg().await.chat_id;
    let fiona_sent_msg = fiona.send_text(fiona_chat_id, "Hi").await;

    let bob_msg = bob.recv_msg(&fiona_sent_msg).await;
    assert_eq!(bob_msg.download_state, DownloadState::Done);
    assert_eq!(bob_msg.text, "Hi");
    Ok(())
}

/// Tests that address-contacts are not added into a group
/// with key-contacts by a plaintext reply.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_address_contact_added_into_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let alice_chat_id = alice.create_group_with_members("Group", &[bob]).await;
    let bob_received_msg = bob
        .recv_msg(&alice.send_text(alice_chat_id, "Message").await)
        .await;
    let rfc724_mid = bob_received_msg.rfc724_mid;

    // Alice leaves the group so message from email address contact bob@example.com
    // does not fail the test for being non-member and is allowed to
    // modify the chat.
    remove_contact_from_chat(alice, alice_chat_id, ContactId::SELF).await?;

    // Wait 60 days so chatlist is stale.
    SystemTime::shift(Duration::from_secs(60 * 24 * 60 * 60 + 1));

    // Only Bob is the chat member.
    assert_eq!(
        chat::get_chat_contacts(alice, alice_chat_id).await?.len(),
        1
    );

    let msg = receive_imf(
        alice,
        format!(
            "From: bob@example.com\n\
          To: alice@example.net, charlie@example.net, fiona@example.net\n\
          Subject: foo\n\
          Message-ID: <something@example.com>\n\
          Chat-Version: 1.0\n\
          In-Reply-To: {rfc724_mid}\n\
          Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
          \n\
          Hello\n"
        )
        .as_bytes(),
        false,
    )
    .await?
    .unwrap();

    // Unencrypted message should not modify the chat member list.
    assert_eq!(
        chat::get_chat_contacts(alice, alice_chat_id).await?.len(),
        1
    );

    // Unencrypted message should not even be assigned to encrypted chat.
    assert_ne!(msg.chat_id, alice_chat_id);

    alice.assert_warn("unencrypted message").await;
    Ok(())
}

/// Tests that message is assigned to an ad hoc group
/// if the message has a `Chat-Group-ID` even
/// if there are only two members in a group.
///
/// Since key-contacts introduction all groups are encrypted,
/// but old versions running on other devices might still
/// create unencrypted groups.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing_plaintext_two_member_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;

    let msg = receive_imf(
        alice,
        b"From: alice@example.org\n\
          To: bob@example.net\n\
          Subject: foo\n\
          Message-ID: <something@example.com>\n\
          Chat-Version: 1.0\n\
          Chat-Group-ID: 8ud29aridt29arid\n\
          Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
          \n\
          Hello\n",
        false,
    )
    .await?
    .unwrap();

    let chat = Chat::load_from_db(alice, msg.chat_id).await?;
    assert_eq!(chat.typ, Chattype::Group);
    alice.assert_warn("unencrypted message").await;
    Ok(())
}

/// Tests Bob receiving a message from Alice
/// in a new group she just created
/// with only Alice and Bob.
///
/// The message has no Autocrypt-Gossip
/// headers and no Chat-Group-Member-Fpr header.
/// Such messages were created by core 1.159.5
/// when Alice has bcc_self disabled
/// as Chat-Group-Member-Fpr header did not exist
/// yet and Autocrypt-Gossip is not sent
/// as there is only one recipient
/// (Bob, and no additional Alice devices).
///
/// Bob should recognize self as being
/// a member of the group by just the e-mail address.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_group_introduction_no_gossip() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;

    let received = receive_imf(
        bob,
        include_bytes!("../../../../assets/test-data/message/group-introduction-no-gossip.eml"),
        false,
    )
    .await
    .unwrap()
    .unwrap();
    let msg = Message::load_from_db(bob, *received.msg_ids.last().unwrap())
        .await
        .unwrap();
    assert_eq!(msg.text, "I created a group");
    let chat = Chat::load_from_db(bob, msg.chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Group);
    assert_eq!(chat.blocked, Blocked::Request);
    assert_eq!(chat.name, "Group!");
    assert!(chat.is_encrypted(bob).await.unwrap());

    let contacts = get_chat_contacts(bob, chat.id).await?;
    assert_eq!(contacts.len(), 2);
    assert!(chat.is_self_in_chat(bob).await?);

    Ok(())
}

/// Tests that messages sent to unencrypted group
/// with only two members arrive in a group
/// and not in a single chat.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_small_unencrypted_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    alice.allow_unencrypted().await?;
    bob.allow_unencrypted().await?;

    let alice_chat_id = chat::create_group_unencrypted(alice, "Unencrypted group").await?;
    let alice_bob_id = alice.add_or_lookup_address_contact_id(bob).await;
    add_contact_to_chat(alice, alice_chat_id, alice_bob_id).await?;
    send_text_msg(alice, alice_chat_id, "Hello!".to_string()).await?;
    alice
        .assert_warn("No good message identifying the chat found")
        .await;

    let sent_msg = alice.pop_sent_msg().await;
    let bob_chat_id = bob.recv_msg(&sent_msg).await.chat_id;
    let bob_chat = Chat::load_from_db(bob, bob_chat_id).await?;

    assert_eq!(bob_chat.typ, Chattype::Group);
    assert_eq!(bob_chat.is_encrypted(bob).await?, false);

    bob_chat_id.accept(bob).await?;
    send_text_msg(bob, bob_chat_id, "Hello back!".to_string()).await?;
    let sent_msg = bob.pop_sent_msg().await;
    let alice_rcvd_msg = alice.recv_msg(&sent_msg).await;
    assert_eq!(alice_rcvd_msg.chat_id, alice_chat_id);

    Ok(())
}

/// Tests that if the sender includes self
/// in the `To` field, we do not count
/// it as a third recipient in addition to ourselves
/// and the sender and do not create a group chat.
///
/// This is a regression test.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_bcc_not_a_group() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    alice.allow_unencrypted().await.unwrap();

    let received = receive_imf(
        alice,
        b"From: \"\"<foobar@example.org>\n\
          To: <foobar@example.org>\n\
          Subject: Hello, this is not a group\n\
          Message-ID: <abcdef@example.org>\n\
          Chat-Version: 1.0\n\
          Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
          \n\
          hello\n",
        false,
    )
    .await?
    .unwrap();

    let received_chat = Chat::load_from_db(alice, received.chat_id).await?;
    assert_eq!(received_chat.typ, Chattype::Single);

    Ok(())
}
