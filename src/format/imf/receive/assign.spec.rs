use anyhow::Result;

use super::super::tests::GRP_MAIL;
use super::*;
use crate::chat::{self, Chat, get_chat_contacts};
use crate::chatlist::Chatlist;
use crate::config::Config;
use crate::constants::{Blocked, Chattype};
use crate::contact::{Contact, ContactId};
use crate::context::Context;
use crate::headerdef::HeaderDef;
use crate::message::Message;
use crate::mimeparser::MimeMessage;
use crate::receive_imf::{ReceivedMsg, receive_imf};
use crate::test_utils::{
    self, E2EE_INFO_MSGS, TestContext, TestContextManager, get_chat_msg, receive_encrypted_imf,
};
use crate::tools::time;

static MSGRMSG: &[u8] =
    b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                    From: Bob <bob@example.net>\n\
                    To: alice@example.org\n\
                    Chat-Version: 1.0\n\
                    Subject: Chat: hello\n\
                    Message-ID: <Mr.1111@example.net>\n\
                    Date: Sun, 22 Mar 2020 22:37:55 +0000\n\
                    \n\
                    hello\n";

static SINGLE_NOREPLY_MAIL: &[u8] =
    b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                    From: Bob <bob@example.net>\n\
                    To: alice@example.org\n\
                    Subject: Chat: hello\n\
                    Message-ID: <2222@example.net>\n\
                    Date: Sun, 22 Mar 2020 22:37:56 +0000\n\
                    \n\
                    hello\n";

/// Receives `GRP_MAIL`, sent by Bob to Alice and Charlie, on Alice's device.
async fn receive_grp_mail(
    alice: &TestContext,
    bob: &TestContext,
    charlie: &TestContext,
) -> Result<Option<ReceivedMsg>> {
    let raw = test_utils::encrypt_raw_message(bob, &[alice, charlie], GRP_MAIL).await?;
    receive_imf(alice, raw.as_bytes(), false).await
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_adhoc_group_show_accepted_contact_accepted() {
    let mut tcm = TestContextManager::new();
    let t = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;

    // accept Bob by accepting a delta-message from Bob
    receive_encrypted_imf(t, bob, MSGRMSG).await.unwrap();
    let chats = Chatlist::try_load(t, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 1);
    let chat_id = chats.get_chat_id(0).unwrap();
    assert!(!chat_id.is_special());
    let chat = chat::Chat::load_from_db(t, chat_id).await.unwrap();
    assert!(chat.is_contact_request());
    chat_id.accept(t).await.unwrap();
    let chat = chat::Chat::load_from_db(t, chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Single);
    assert_eq!(chat.name, "Bob");
    assert_eq!(chat::get_chat_contacts(t, chat_id).await.unwrap().len(), 1);
    assert_eq!(
        chat::get_chat_msgs(t, chat_id).await.unwrap().len(),
        E2EE_INFO_MSGS + 1
    );

    // receive a non-delta-message from Bob, shows up because of the show_emails setting
    receive_encrypted_imf(t, bob, SINGLE_NOREPLY_MAIL)
        .await
        .unwrap();

    assert_eq!(
        chat::get_chat_msgs(t, chat_id).await.unwrap().len(),
        E2EE_INFO_MSGS + 2
    );

    // let Bob create an adhoc-group by a non-delta-message, shows up because of the show_emails setting
    receive_grp_mail(t, bob, charlie).await.unwrap();
    let chats = Chatlist::try_load(t, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 2);
    let chat_id = chats.get_chat_id(0).unwrap();
    let chat = chat::Chat::load_from_db(t, chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Group);
    assert_eq!(chat.name, "group with Alice, Bob and Charlie");
    // The encrypted message created an unencrypted ad-hoc group where self is not a member,
    // i.e. only Bob and Charlie are members:
    assert_eq!(chat::get_chat_contacts(t, chat_id).await.unwrap().len(), 2);
    assert!(!chat.is_self_in_chat(t).await.unwrap());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_adhoc_group_show_all() {
    let mut tcm = TestContextManager::new();
    let t = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;
    receive_grp_mail(t, bob, charlie).await.unwrap();

    // adhoc-group with unknown contacts with show_emails=all will show up in a single chat
    let chats = Chatlist::try_load(t, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 1);
    let chat_id = chats.get_chat_id(0).unwrap();
    let chat = chat::Chat::load_from_db(t, chat_id).await.unwrap();
    assert!(chat.is_contact_request());
    chat_id.accept(t).await.unwrap();
    let chat = chat::Chat::load_from_db(t, chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Group);
    assert_eq!(chat.name, "group with Alice, Bob and Charlie");
    // The encrypted message created an unencrypted ad-hoc group where self is not a member,
    // i.e. only Bob and Charlie are members:
    assert_eq!(chat::get_chat_contacts(t, chat_id).await.unwrap().len(), 2);
    assert!(!chat.is_self_in_chat(t).await.unwrap());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_dont_assign_to_trash_by_parent() {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;

    tcm.section("Receive a message");
    let encrypted_message = test_utils::encrypt_raw_message(
        charlie,
        &[alice, bob],
        b"From: Charlie <charlie@example.net>\r\n\
          To: alice@example.org, bob@example.org\r\n\
          Subject: Hi\r\n\
          Message-ID: <4444@example.org>\r\n\
          \r\n\
          hello\r\n",
    )
    .await
    .unwrap();
    receive_imf(alice, encrypted_message.as_bytes(), false)
        .await
        .unwrap();
    let chat_id = alice.get_last_msg().await.chat_id;
    chat_id.accept(alice).await.unwrap();
    let msg = get_chat_msg(alice, chat_id, 0, 1).await; // Make sure that the message is actually in the chat
    assert!(!msg.chat_id.is_special());
    assert_eq!(msg.text, "Hi – hello");

    tcm.section("Delete the message");
    msg.id.trash(alice, false).await.unwrap();

    let msgs = chat::get_chat_msgs(alice, chat_id).await.unwrap();
    assert_eq!(msgs.len(), 0);

    tcm.section("Receive a message that is a reply to the deleted message");
    let encrypted_message = test_utils::encrypt_raw_message(
        charlie,
        &[alice, bob],
        b"From: Charlie <charlie@example.net>\r\n\
          To: alice@example.org, bob@example.org\r\n\
          Subject: Re: Hi\r\n\
          Message-ID: <5555@example.org>\r\n\
          In-Reply-To: <4444@example.org\r\n\
          \r\n\
          Reply\r\n",
    )
    .await
    .unwrap();
    receive_imf(alice, encrypted_message.as_bytes(), false)
        .await
        .unwrap();
    let msg = alice.get_last_msg().await;
    assert!(!msg.chat_id.is_special()); // Esp. check that the chat_id is not TRASH
    assert_eq!(msg.text, "Reply");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_unencrypted_name_in_self_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    bob.set_config(Config::Displayname, Some("Bob Smith"))
        .await?;
    let chat_id = bob.get_self_chat().await.id;
    let msg = bob.send_text(chat_id, "Happy birthday to me").await;
    assert_eq!(msg.payload.contains("Bob Smith"), false);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_smtp_job_for_self_chat() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    bob.set_config_bool(Config::BccSelf, false).await?;
    let chat_id = bob.get_self_chat().await.id;
    let mut msg = Message::new_text("Happy birthday to me".to_string());
    chat::send_msg(bob, chat_id, &mut msg).await?;
    assert!(bob.pop_sent_msg_opt().await.is_none());

    bob.set_config_bool(Config::BccSelf, true).await?;
    let mut msg = Message::new_text("Happy birthday to me".to_string());
    chat::send_msg(bob, chat_id, &mut msg).await?;
    assert!(bob.pop_sent_msg_opt().await.is_some());

    Ok(())
}

/// Encrypts `raw` from `sender` to `recipients` and receives it on `receiver`.
async fn encrypt_and_receive(
    receiver: &TestContext,
    sender: &TestContext,
    recipients: &[&TestContext],
    raw: &[u8],
) {
    let raw = test_utils::encrypt_raw_message(sender, recipients, raw)
        .await
        .unwrap();
    receive_imf(receiver, raw.as_bytes(), false).await.unwrap();
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_chat_assignment_private_chat_reply() {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;
    let dom = &tcm.dom().await;
    for outgoing_has_multiple_recipients in [true, false] {
        let t = &tcm.alice().await;

        encrypt_and_receive(
            t,
            t,
            &if outgoing_has_multiple_recipients {
                vec![bob, charlie, dom]
            } else {
                vec![bob, charlie]
            },
            format!(
                r#"Subject: =?utf-8?q?single_reply-to?=
Chat-Group-ID: eJ_llQIXf0K
Chat-Group-Name: =?utf-8?q?single_reply-to?=
References: <Gr.iy1KCE2y65_.mH2TM52miv9@testrun.org>
Chat-Version: 1.0
Message-ID: <Gr.iy1KCE2y65_.mH2TM52miv9@testrun.org>
Date: Fri, 28 May 2021 10:15:05 +0000
To: Bob <bob@example.net>, Charlie <charlie@example.net>{}
From: Alice <alice@example.org>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no
Content-Transfer-Encoding: quoted-printable

Hello, I've just created the group "single reply-to" for us."#,
                if outgoing_has_multiple_recipients {
                    ", <dom@example.net>"
                } else {
                    ""
                }
            )
            .as_bytes(),
        )
        .await;
        let group_msg = t.get_last_msg().await;
        assert_eq!(
            group_msg.text,
            "Hello, I've just created the group \"single reply-to\" for us."
        );
        let group_chat = Chat::load_from_db(t, group_msg.chat_id).await.unwrap();
        assert_eq!(group_chat.typ, Chattype::Group);
        assert_eq!(group_chat.name, "single reply-to");

        encrypt_and_receive(
            t,
            bob,
            &[t],
            br#"Subject: =?utf-8?q?Re=3A_single_reply-to?=
MIME-Version: 1.0
In-Reply-To: <Gr.iy1KCE2y65_.mH2TM52miv9@testrun.org>
Date: Sat, 03 Jul 2021 20:00:26 +0000
Chat-Version: 1.0
Message-ID: <Mr.CJFwF5hwn8W.Pd-GGH5m32k@gmx.de>
To: <alice@example.org>
From: <bob@example.net>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no
Content-Transfer-Encoding: quoted-printable

> Hello, I've just created the group "single reply-to" for us.

Private reply

=2D-
Sent with my Delta Chat Messenger: https://delta.chat

"#,
        )
        .await;

        let private_msg = t.get_last_msg().await;
        assert_eq!(private_msg.text, "Private reply");
        let private_chat = Chat::load_from_db(t, private_msg.chat_id).await.unwrap();
        assert_eq!(private_chat.typ, Chattype::Single);
        assert_ne!(private_msg.chat_id, group_msg.chat_id);
    }
}

pub(in super::super) async fn get_parent_message(
    context: &Context,
    mime_parser: &MimeMessage,
) -> Result<Option<Message>> {
    super::get_parent_message(
        context,
        mime_parser.get_header(HeaderDef::References),
        mime_parser.get_header(HeaderDef::InReplyTo),
    )
    .await
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_parent_message() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let mime = br#"Subject: First
Message-ID: first@example.net
To: Alice <alice@example.org>
From: Bob <bob@example.net>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no

First."#;
    test_utils::receive_encrypted_imf(alice, bob, mime).await?;
    let first = alice.get_last_msg().await;
    let mime = br#"Subject: Second
Message-ID: second@example.net
To: Alice <alice@example.org>
From: Bob <bob@example.net>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no

First."#;
    test_utils::receive_encrypted_imf(alice, bob, mime).await?;
    let second = alice.get_last_msg().await;
    let mime = br#"Subject: Third
Message-ID: third@example.net
To: Alice <alice@example.org>
From: Bob <bob@example.net>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no

First."#;
    test_utils::receive_encrypted_imf(alice, bob, mime).await?;
    let third = alice.get_last_msg().await;

    let mime = br#"Subject: Message with references.
Message-ID: second@example.net
To: Alice <alice@example.org>
From: Bob <bob@example.net>
In-Reply-To: <third@example.net>
References: <second@example.net> <nonexistent@example.net> <first@example.net>
Content-Type: text/plain; charset=utf-8; format=flowed; delsp=no

Message with references."#;
    let encrypted_mime = test_utils::encrypt_raw_message(bob, &[alice], mime).await?;
    let mime_parser = MimeMessage::from_bytes(alice, encrypted_mime.as_bytes()).await?;

    let parent = get_parent_message(alice, &mime_parser).await?.unwrap();
    assert_eq!(parent.id, first.id);

    message::delete_msgs(alice, &[first.id]).await?;
    let parent = get_parent_message(alice, &mime_parser).await?.unwrap();
    assert_eq!(parent.id, second.id);

    message::delete_msgs(alice, &[second.id]).await?;
    let parent = get_parent_message(alice, &mime_parser).await?.unwrap();
    assert_eq!(parent.id, third.id);

    message::delete_msgs(alice, &[third.id]).await?;
    let parent = get_parent_message(alice, &mime_parser).await?;
    assert!(parent.is_none());

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing_private_reply_multidevice() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = tcm.alice().await;
    let alice2 = tcm.alice().await;
    let bob = tcm.bob().await;
    let charlie = tcm.charlie().await;

    // =============== Bob creates a group ===============
    let group_id = chat::create_group(&bob, "Group").await?;
    chat::add_to_chat_contacts_table(
        &bob,
        time(),
        group_id,
        &[
            bob.add_or_lookup_contact_id(&alice1).await,
            bob.add_or_lookup_contact_id(&charlie).await,
        ],
    )
    .await?;

    // =============== Bob sends the first message to the group ===============
    let sent = bob.send_text(group_id, "Hello all!").await;
    alice1.recv_msg(&sent).await;
    alice2.recv_msg(&sent).await;

    // =============== Alice answers privately with device 1 ===============
    let received = alice1.get_last_msg().await;
    let alice1_bob_contact = alice1.add_or_lookup_contact(&bob).await;
    assert_eq!(received.from_id, alice1_bob_contact.id);
    assert_eq!(received.to_id, ContactId::SELF);
    assert!(!received.hidden);
    assert_eq!(received.text, "Hello all!");
    assert_eq!(received.in_reply_to, None);
    assert_eq!(received.chat_blocked, Blocked::Request);

    let received_group = Chat::load_from_db(&alice1, received.chat_id).await?;
    assert_eq!(received_group.typ, Chattype::Group);
    assert_eq!(received_group.name, "Group");
    assert_eq!(received_group.can_send(&alice1).await?, false); // Can't send because it's Blocked::Request

    let mut msg_out = Message::new_text("Private reply".to_string());

    assert_eq!(received_group.blocked, Blocked::Request);
    msg_out.set_quote(&alice1, Some(&received)).await?;
    let alice1_bob_chat = alice1.create_chat(&bob).await;
    let sent2 = alice1.send_msg(alice1_bob_chat.id, &mut msg_out).await;
    alice2.recv_msg(&sent2).await;

    // =============== Alice's second device receives the message ===============
    let received = alice2.get_last_msg().await;

    // That's a regression test for https://github.com/chatmail/core/issues/2949:
    assert_eq!(received.chat_id, alice2.get_chat(&bob).await.id);

    let alice2_bob_contact = alice2.add_or_lookup_contact(&bob).await;
    assert_eq!(received.from_id, ContactId::SELF);
    assert_eq!(received.to_id, alice2_bob_contact.id);
    assert!(!received.hidden);
    assert_eq!(received.text, "Private reply");
    assert_eq!(
        received.parent(&alice2).await?.unwrap().text,
        "Hello all!".to_string()
    );
    assert_eq!(received.chat_blocked, Blocked::Not);

    let received_chat = Chat::load_from_db(&alice2, received.chat_id).await?;
    assert_eq!(received_chat.typ, Chattype::Single);
    assert_eq!(received_chat.name, "bob@example.net");
    assert_eq!(received_chat.can_send(&alice2).await?, true);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_private_reply_to_blocked_account() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;

    tcm.section("Bob creates a group");
    let group_id = chat::create_group(&bob, "Group").await?;
    chat::add_to_chat_contacts_table(
        &bob,
        time(),
        group_id,
        &[bob.add_or_lookup_contact(&alice).await.id],
    )
    .await?;

    tcm.section("Bob sends the first message to the group");
    let sent = bob.send_text(group_id, "Hello all!").await;
    alice.recv_msg(&sent).await;

    let chats = Chatlist::try_load(&bob, 0, None, None).await?;
    assert_eq!(chats.len(), 1);

    tcm.section("Bob blocks Alice");
    Contact::block(&bob, bob.add_or_lookup_contact(&alice).await.id).await?;

    tcm.section("Alice replies private to Bob");
    let received = alice.get_last_msg().await;
    assert_eq!(received.text, "Hello all!");

    let received_group = Chat::load_from_db(&alice, received.chat_id).await?;
    assert_eq!(received_group.typ, Chattype::Group);

    let mut msg_out = Message::new_text("Private reply".to_string());
    msg_out.set_quote(&alice, Some(&received)).await?;

    let alice_bob_chat = alice.create_chat(&bob).await;
    let sent2 = alice.send_msg(alice_bob_chat.id, &mut msg_out).await;
    bob.recv_msg(&sent2).await;

    // check that no contact request was created
    let chats = Chatlist::try_load(&bob, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 1);
    let chat_id = chats.get_chat_id(0).unwrap();
    let chat = Chat::load_from_db(&bob, chat_id).await.unwrap();

    // since only chat is a group, no new open chat has been created
    assert_eq!(chat.typ, Chattype::Group);
    let received = bob.get_last_msg().await;
    assert_eq!(received.text, "Hello all!");

    tcm.section("Bob unblocks Alice");
    // test if the blocked chat is restored correctly
    Contact::unblock(&bob, bob.add_or_lookup_contact(&alice).await.id).await?;
    let chats = Chatlist::try_load(&bob, 0, None, None).await.unwrap();
    assert_eq!(chats.len(), 2);
    let chat_id = chats.get_chat_id(0).unwrap();
    let chat = Chat::load_from_db(&bob, chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Single);
    let received = bob.get_last_msg().await;
    assert_eq!(received.text, "Private reply");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_adhoc_grp_name_no_prefix() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let charlie = &tcm.charlie().await;

    let raw = test_utils::encrypt_raw_message(
        bob,
        &[alice, charlie],
        b"Subject: Re: Once upon a time this was with the only Re: here\n\
          From: <bob@example.net>\n\
          To: <charlie@example.net>, <alice@example.org>\n\
          Date: Mon, 12 Dec 3000 14:32:39 +0000\n\
          Message-ID: <thisone@example.net>\n\
          In-Reply-To: <previous@example.net>\n\
          \n\
          Adding Alice the Delta Chat lover",
    )
    .await?;
    let chat_id = receive_imf(alice, raw.as_bytes(), false)
        .await?
        .unwrap()
        .chat_id;
    let chat = Chat::load_from_db(alice, chat_id).await.unwrap();
    assert_eq!(
        chat.get_name(),
        "Once upon a time this was with the only Re: here"
    );
    Ok(())
}

/// Tests reception of an encrypted group message
/// without Chat-Group-ID.
///
/// The message should be displayed as
/// encrypted and have key-contact `from_id`,
/// but all group members should be address-contacts.
///
/// Due to a bug in v2.10.0 this resulted
/// in creation of an ad hoc group with a key-contact.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_encrypted_adhoc_group_message() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // Bob receives encrypted message from Alice
    // sent to multiple recipients,
    // but without a group ID.
    let received = receive_imf(
        bob,
        include_bytes!("../../../../assets/test-data/message/encrypted-group-without-id.eml"),
        false,
    )
    .await?
    .unwrap();
    let msg = Message::load_from_db(bob, *received.msg_ids.last().unwrap())
        .await
        .unwrap();

    let chat = Chat::load_from_db(bob, msg.chat_id).await.unwrap();
    assert_eq!(chat.typ, Chattype::Group);
    assert_eq!(chat.is_encrypted(bob).await?, false);

    let contact_ids = get_chat_contacts(bob, chat.id).await?;
    assert_eq!(contact_ids.len(), 2);
    assert!(!chat.is_self_in_chat(bob).await?);

    // Since the group is unencrypted, all contacts have
    // to be address-contacts.
    for contact_id in contact_ids {
        let contact = Contact::get_by_id(bob, contact_id).await?;
        assert_eq!(contact.is_key_contact(), false);
    }

    // `from_id` of the message corresponds to key-contact of Alice
    // even though the message is assigned to unencrypted chat.
    let alice_contact_id = bob.add_or_lookup_contact_id(alice).await;
    assert_eq!(msg.from_id, alice_contact_id);

    Ok(())
}
