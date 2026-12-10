use anyhow::Result;

use crate::chat::{self, CantSendReason, Chat, ChatId, ChatItem, send_text_msg};
use crate::chatlist::Chatlist;
use crate::config::Config;
use crate::constants::Chattype;
use crate::contact::{Contact, ContactId, Origin};
use crate::context::Context;
use crate::imap::prefetch_should_download;
use crate::imex::{ImexMode, imex};
use crate::key::{self};
use crate::message::{Message, MessageState, MsgId, Viewtype};
use crate::mimefactory;
use crate::mimeparser::MimeMessage;
use crate::receive_imf::receive_imf;
use crate::smtp;
use crate::test_utils::{
    self, TestContext, TestContextManager, alice_keypair, receive_encrypted_imf,
};

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing() -> Result<()> {
    let context = TestContext::new_alice().await;
    let raw = b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                From: alice@example.org\n\
                \n\
                hello";
    let mimeparser = MimeMessage::from_bytes(&context.ctx, &raw[..]).await?;
    assert_eq!(mimeparser.incoming, false);
    Ok(())
}

pub(super) static GRP_MAIL: &[u8] =
    b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                    From: bob@example.net\n\
                    To: alice@example.org, charlie@example.net\n\
                    Subject: group with Alice, Bob and Charlie\n\
                    Message-ID: <3333@example.net>\n\
                    Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
                    \n\
                    hello\n";

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mdn_and_alias() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = tcm.alice().await;
    let bob = tcm.bob().await;
    let alice_chat = alice.create_chat(&bob).await;
    let sent = alice.send_text(alice_chat.id, "alice -> bob").await;
    let msg_id = sent.sender_msg_id;
    receive_imf(
        &alice,
        format!(
            "Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
             From: bob@example.net\n\
             To: alicechat@example.org\n\
             Subject: message opened\n\
             Date: Sun, 22 Mar 2020 23:37:57 +0000\n\
             Chat-Version: 1.0\n\
             Message-ID: <aranudiaerudiaduiaertd@example.com>\n\
             Content-Type: multipart/report; report-type=disposition-notification; boundary=\"SNIPP\"\n\
             \n\
             \n\
             --SNIPP\n\
             Content-Type: text/plain; charset=utf-8\n\
             \n\
             Read receipts do not guarantee sth. was read.\n\
             \n\
             \n\
             --SNIPP\n\
             Content-Type: message/disposition-notification\n\
             \n\
             Final-Recipient: rfc822;bob@example.com\n\
             Original-Message-ID: <{msg_id}>\n\
             Disposition: manual-action/MDN-sent-automatically; displayed\n\
             \n\
             \n\
             --SNIPP--",
        )
        .as_bytes(),
        false,
    )
    .await?;

    let chats = Chatlist::try_load(&alice, 0, None, None).await?;
    assert_eq!(chats.len(), 1);
    alice.assert_warn("unencrypted message").await;
    Ok(())
}

/// Tests that an MDN referencing no message is trashed early:
/// there is nothing it could ever be applied to,
/// so it must not create a contact or a chat on the way.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mdn_without_message_reference() -> Result<()> {
    let alice = TestContext::new_alice().await;

    let contacts = Contact::get_real_cnt(&alice).await?;
    let chatlist_len = Chatlist::try_load(&alice, 0, None, None).await?.len();

    receive_encrypted_imf(
        &alice,
        &TestContext::new_bob().await,
        include_bytes!("../../../../assets/test-data/message/mdn_without_message_reference.eml"),
    )
    .await?;

    assert_eq!(Contact::get_real_cnt(&alice).await?, contacts);
    assert_eq!(
        Chatlist::try_load(&alice, 0, None, None).await?.len(),
        chatlist_len
    );
    Ok(())
}

/// If there is no Message-Id header, we generate a random id.
/// But there is no point in adding a trash entry in the database
/// if the email is malformed (e.g. because `From` is missing)
/// with this random id we just generated.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_no_message_id_header() {
    let t = TestContext::new_alice().await;

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    assert!(chats.get_msg_id(0).is_err());

    let received = receive_imf(
        &t,
        b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
              To: bob@example.com\n\
              Subject: foo\n\
              Chat-Version: 1.0\n\
              Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
              \n\
              hello\n",
        false,
    )
    .await
    .unwrap();
    assert!(received.is_none());

    assert!(
        !t.sql
            .exists(
                "SELECT COUNT(*) FROM msgs WHERE chat_id=?;",
                (ChatId::TRASH,),
            )
            .await
            .unwrap()
    );

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    // Check that the message is not shown to the user:
    assert!(chats.is_empty());

    t.assert_warn("No from in message").await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_tiscali() {
    let msg = "Delivery status notification –       This is an automatically generated Delivery Status Notification.      \n\nDelivery to the following recipients was aborted after 2 second(s):\n\n  * shenauithz@testrun.org";
    let (t, _) = test_parse_ndn(
        "alice@tiscali.it",
        "shenauithz@testrun.org",
        "Mr.un2NYERi1RM.lbQ5F9q-QyJ@tiscali.it",
        include_bytes!("../../../../assets/test-data/message/tiscali_ndn.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn("DSN without action").await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_testrun() {
    let msg = "Undelivered Mail Returned to Sender – This is the mail system at host hq5.merlinux.eu.\n\nI\'m sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It\'s attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<hcksocnsofoejx@five.chat>: host mail.five.chat[195.62.125.103] said: 550 5.1.1\n    <hcksocnsofoejx@five.chat>: Recipient address rejected: User unknown in\n    virtual mailbox table (in reply to RCPT TO command)";
    let (t, _) = test_parse_ndn(
        "alice@testrun.org",
        "hcksocnsofoejx@five.chat",
        "Mr.A7pTA5IgrUA.q4bP41vAJOp@testrun.org",
        include_bytes!("../../../../assets/test-data/message/testrun_ndn.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_yahoo() {
    let msg = "Failure Notice – Sorry, we were unable to deliver your message to the following address.\n\n<haeclirth.sinoenrat@yahoo.com>:\n554: delivery error: dd Not a valid recipient - atlas117.free.mail.ne1.yahoo.com [...]";
    let (t, _) = test_parse_ndn(
        "alice@yahoo.com",
        "haeclirth.sinoenrat@yahoo.com",
        "1680295672.3657931.1591783872936@mail.yahoo.com",
        include_bytes!("../../../../assets/test-data/message/yahoo_ndn.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_gmail() {
    let msg = "Delivery Status Notification (Failure) – ** Die Adresse wurde nicht gefunden **\n\nIhre Nachricht wurde nicht an assidhfaaspocwaeofi@gmail.com zugestellt, weil die Adresse nicht gefunden wurde oder keine E-Mails empfangen kann.\n\nHier erfahren Sie mehr: https://support.google.com/mail/?p=NoSuchUser\n\nAntwort:\n\n550 5.1.1 The email account that you tried to reach does not exist. Please try double-checking the recipient\'s email address for typos or unnecessary spaces. Learn more at https://support.google.com/mail/?p=NoSuchUser i18sor6261697wrs.38 - gsmtp";
    let (t, _) = test_parse_ndn(
            "alice@gmail.com",
            "assidhfaaspocwaeofi@gmail.com",
            "CABXKi8zruXJc_6e4Dr087H5wE7sLp+u250o0N2q5DdjF_r-8wg@mail.gmail.com",
            include_bytes!("../../../../assets/test-data/message/gmail_ndn.eml"),
            Some("Delivery Status Notification (Failure) – ** Die Adresse wurde nicht gefunden **\n\nIhre Nachricht wurde nicht an assidhfaaspocwaeofi@gmail.com zugestellt, weil die Adresse nicht gefunden wurde oder keine E-Mails empfangen kann.\n\nHier erfahren Sie mehr: https://support.google.com/mail/?p=NoSuchUser\n\nAntwort:\n\n550 5.1.1 The email account that you tried to reach does not exist. Please try double-checking the recipient\'s email address for typos or unnecessary spaces. Learn more at https://support.google.com/mail/?p=NoSuchUser i18sor6261697wrs.38 - gsmtp"),
        )
        .await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_gmx() {
    let msg = "Mail delivery failed: returning message to sender – This message was created automatically by mail delivery software.\n\nA message that you sent could not be delivered to one or more of\nits recipients. This is a permanent error. The following address(es)\nfailed:\n\nsnaerituhaeirns@gmail.com:\nSMTP error from remote server for RCPT TO command, host: gmail-smtp-in.l.google.com (66.102.1.27) reason: 550-5.1.1 The email account that you tried to reach does not exist. Please\n try\n550-5.1.1 double-checking the recipient\'s email address for typos or\n550-5.1.1 unnecessary spaces. Learn more at\n550 5.1.1  https://support.google.com/mail/?p=NoSuchUser f6si2517766wmc.21\n9 - gsmtp [...]";
    let (t, _) = test_parse_ndn(
        "alice@gmx.com",
        "snaerituhaeirns@gmail.com",
        "9c9c2a32-056b-3592-c372-d7e8f0bd4bc2@gmx.de",
        include_bytes!("../../../../assets/test-data/message/gmx_ndn.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_posteo() {
    let msg = "Undelivered Mail Returned to Sender – This is the mail system at host mout01.posteo.de.\n\nI\'m sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It\'s attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<hanerthaertidiuea@gmx.de>: host mx01.emig.gmx.net[212.227.17.5] said: 550\n    Requested action not taken: mailbox unavailable (in reply to RCPT TO\n    command)";
    let (t, _) = test_parse_ndn(
        "alice@posteo.org",
        "hanerthaertidiuea@gmx.de",
        "04422840-f884-3e37-5778-8192fe22d8e1@posteo.de",
        include_bytes!("../../../../assets/test-data/message/posteo_ndn.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn(msg).await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_testrun_2() {
    let msg = "Undelivered Mail Returned to Sender – This is the mail system at host hq5.merlinux.eu.\n\nI'm sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It's attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<bob@example.org>: Host or domain name not found. Name service error for\n    name=echedelyr.tk type=AAAA: Host not found";
    let (t, _) = test_parse_ndn(
        "alice@example.org",
        "bob@example.org",
        "Mr.5xqflwt0YFv.IXDFfHauvWx@testrun.org",
        include_bytes!("../../../../assets/test-data/message/testrun_ndn_2.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn(msg).await;
}

/// Tests that text part is not squashed into OpenPGP attachment.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_with_attachment() {
    let msg = "Undelivered Mail Returned to Sender – This is the mail system at host relay01.example.org.\n\nI'm sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It's attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<bob@example.net>: host mx2.example.net[80.241.60.215] said: 552 5.2.2\n    <bob@example.net>: Recipient address rejected: Mailbox quota exceeded (in\n    reply to RCPT TO command)\n\n<bob2@example.net>: host mx1.example.net[80.241.60.212] said: 552 5.2.2\n    <bob2@example.net>: Recipient address rejected: Mailbox quota\n    exceeded (in reply to RCPT TO command)";
    let (t, _) = test_parse_ndn(
        "alice@example.org",
        "bob@example.net",
        "Mr.I6Da6dXcTel.TroC5J3uSDH@example.org",
        include_bytes!("../../../../assets/test-data/message/ndn_with_attachment.eml"),
        Some(msg),
    )
    .await;
    t.assert_warn("Missing attachment").await;
    t.assert_warn(msg).await;
}

/// Test that DSN is not treated as NDN if Action: is not "failed"
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_dsn_relayed() {
    test_parse_ndn(
        "anon_1@posteo.de",
        "anon_2@gmx.at",
        "8b7b1a9d0c8cc588c7bcac47f5687634@posteo.de",
        include_bytes!("../../../../assets/test-data/message/dsn_relayed.eml"),
        None,
    )
    .await;
}

// ndn = Non Delivery Notification
async fn test_parse_ndn(
    self_addr: &str,
    foreign_addr: &str,
    rfc724_mid_outgoing: &str,
    raw_ndn: &[u8],
    error_msg: Option<&str>,
) -> (TestContext, MsgId) {
    let t = TestContext::new().await;
    t.configure_addr(self_addr).await;
    t.allow_unencrypted().await.unwrap();

    receive_imf(
        &t,
        format!(
            "Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                From: {self_addr}\n\
                To: {foreign_addr}\n\
                Subject: foo\n\
                Message-ID: <{rfc724_mid_outgoing}>\n\
                Chat-Version: 1.0\n\
                Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
                \n\
                hello\n"
        )
        .as_bytes(),
        false,
    )
    .await
    .unwrap();

    let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
    let msg_id = chats.get_msg_id(0).unwrap().unwrap();

    // Check that the ndn would be downloaded:
    let headers = mailparse::parse_mail(raw_ndn).unwrap().headers;
    assert!(
        prefetch_should_download(&t, &headers, "some-other-message-id", std::iter::empty(),)
            .await
            .unwrap()
    );

    receive_imf(&t, raw_ndn, false).await.unwrap();
    let msg = Message::load_from_db(&t, msg_id).await.unwrap();

    assert_eq!(
        msg.state,
        if error_msg.is_some() {
            MessageState::OutFailed
        } else {
            MessageState::OutDelivered
        }
    );

    assert_eq!(msg.error(), error_msg.map(|error| error.to_string()));
    (t, msg_id)
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_resend_after_ndn() -> Result<()> {
    let (t, msg_id) = test_parse_ndn(
            "alice@testrun.org",
            "hcksocnsofoejx@five.chat",
            "Mr.A7pTA5IgrUA.q4bP41vAJOp@testrun.org",
            include_bytes!("../../../../assets/test-data/message/testrun_ndn.eml"),
            Some("Undelivered Mail Returned to Sender – This is the mail system at host hq5.merlinux.eu.\n\nI\'m sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It\'s attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<hcksocnsofoejx@five.chat>: host mail.five.chat[195.62.125.103] said: 550 5.1.1\n    <hcksocnsofoejx@five.chat>: Recipient address rejected: User unknown in\n    virtual mailbox table (in reply to RCPT TO command)"),
        )
        .await;
    chat::resend_msgs(&t, &[msg_id]).await?;
    t.assert_warn("Undelivered Mail Returned to Sender").await;
    let msg = Message::load_from_db(&t, msg_id).await?;
    assert_eq!(msg.state, MessageState::OutPending);
    assert_eq!(msg.error(), None);
    // Alice receives a BCC-self copy of their message.
    receive_imf(
        &t,
        "To: hcksocnsofoejx@five.chat\n\
        From: alice@testrun.org\n\
        Date: Today, 2 January 2024 00:00:00 -300\n\
        Message-ID: Mr.A7pTA5IgrUA.q4bP41vAJOp@testrun.org\n\
        \n\
        hi"
        .as_bytes(),
        false,
    )
    .await?;
    let msg = t.get_last_msg().await;
    assert_eq!(msg.state, MessageState::OutDelivered);
    assert_eq!(msg.error(), None);
    Ok(())
}

// an NDN in a group does not make the whole message as failed
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_ndn_group_msg() -> Result<()> {
    let t = TestContext::new().await;
    t.configure_addr("alice@gmail.com").await;
    t.allow_unencrypted().await?;

    receive_imf(
        &t,
        b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                 From: alice@gmail.com\n\
                 To: bob@example.com, assidhfaaspocwaeofi@gmail.com\n\
                 Subject: foo\n\
                 Message-ID: <CADWx9Cs32Wa7Gy-gM0bvbq54P_FEHe7UcsAV=yW7sVVW=fiMYQ@mail.gmail.com>\n\
                 Chat-Version: 1.0\n\
                 Chat-Group-ID: abcde\n\
                 Chat-Group-Name: foo\n\
                 Chat-Disposition-Notification-To: alice@example.org\n\
                 Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
                 \n\
                 hello\n",
        false,
    )
    .await?;

    let chats = Chatlist::try_load(&t, 0, None, None).await?;
    let msg_id = chats.get_msg_id(0)?.unwrap();

    let raw = include_bytes!("../../../../assets/test-data/message/gmail_ndn_group.eml");
    receive_imf(&t, raw, false).await?;

    let msg = Message::load_from_db(&t, msg_id).await?;

    assert_eq!(msg.state, MessageState::OutDelivered);

    let msgs = chat::get_chat_msgs(&t, msg.chat_id).await?;
    assert!(matches!(
        *msgs.last().unwrap(),
        ChatItem::Message { msg_id } if msg_id == msg.id
    ));

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_concat_multiple_ndns() -> Result<()> {
    let t = TestContext::new().await;
    t.configure_addr("alice@posteo.org").await;
    t.allow_unencrypted().await?;
    let mid = "1234@mail.gmail.com";
    receive_imf(
        &t,
        b"Received: (Postfix, from userid 1000); Mon, 4 Dec 2006 14:51:39 +0100 (CET)\n\
                 From: alice@posteo.org\n\
                 To: hanerthaertidiuea@gmx.de\n\
                 Subject: foo\n\
                 Message-ID: <1234@mail.gmail.com>\n\
                 Chat-Version: 1.0\n\
                 Chat-Disposition-Notification-To: alice@example.org\n\
                 Date: Sun, 22 Mar 2020 22:37:57 +0000\n\
                 \n\
                 hello\n",
        false,
    )
    .await?;

    let chats = Chatlist::try_load(&t, 0, None, None).await?;
    let msg_id = chats.get_msg_id(0)?.unwrap();

    let raw = include_str!("../../../../assets/test-data/message/posteo_ndn.eml");
    let raw = raw.replace(
        "Message-ID: <04422840-f884-3e37-5778-8192fe22d8e1@posteo.de>",
        &format!("Message-ID: <{mid}>"),
    );
    receive_imf(&t, raw.as_bytes(), false).await?;

    let msg = Message::load_from_db(&t, msg_id).await?;

    let err = "Undelivered Mail Returned to Sender – This is the mail system at host mout01.posteo.de.\n\nI'm sorry to have to inform you that your message could not\nbe delivered to one or more recipients. It's attached below.\n\nFor further assistance, please send mail to postmaster.\n\nIf you do so, please include this problem report. You can\ndelete your own text from the attached returned message.\n\n                   The mail system\n\n<hanerthaertidiuea@gmx.de>: host mx01.emig.gmx.net[212.227.17.5] said: 550\n    Requested action not taken: mailbox unavailable (in reply to RCPT TO\n    command)".to_string();
    assert_eq!(msg.error(), Some(err.clone()));
    assert_eq!(msg.state, MessageState::OutFailed);

    let raw = raw.replace(
        "Message-Id: <20200609184422.DCB6B1200DD@mout01.posteo.de>",
        "Message-Id: <next@mout01.posteo.de>",
    );
    receive_imf(&t, raw.as_bytes(), false).await?;
    let msg = Message::load_from_db(&t, msg_id).await?;

    assert_eq!(msg.error(), Some([err.clone(), err.clone()].join("\n\n")));

    t.assert_warn(&err).await;
    t.assert_warn(&err).await;
    Ok(())
}

pub(super) async fn encrypt_and_load_imf(
    context: &TestContext,
    from: &TestContext,
    imf_raw: &[u8],
) -> Message {
    let received_msg = receive_encrypted_imf(context, from, imf_raw)
        .await
        .expect("receive_imf failure");
    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];
    Message::load_from_db(context, msg_id).await.unwrap()
}

pub(super) async fn load_imf_email(context: &Context, imf_raw: &[u8]) -> Message {
    let received_msg = receive_imf(context, imf_raw, false)
        .await
        .expect("receive_imf failure")
        .expect("No message received");
    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];
    Message::load_from_db(context, msg_id).await.unwrap()
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_duplicate_message() -> Result<()> {
    // Test that duplicate messages are ignored based on the Message-ID
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let bob_contact_id = alice.add_or_lookup_contact_id(bob).await;

    let first_message = b"Received: from [127.0.0.1]
Subject: First message
Message-ID: <first@example.net>
To: Alice <alice@example.org>
From: Bob1 <bob@example.net>
Chat-Version: 1.0

Message content

-- 
First signature";

    let second_message = b"Received: from [127.0.0.1]
Subject: Second message
Message-ID: <second@example.net>
To: Alice <alice@example.org>
From: Bob2 <bob@example.net>
Chat-Version: 1.0

Message content

-- 
Second signature";

    let first_message = test_utils::encrypt_raw_message(bob, &[alice], first_message).await?;
    receive_imf(alice, first_message.as_bytes(), false).await?;
    let contact = Contact::get_by_id(alice, bob_contact_id).await?;
    assert_eq!(contact.get_status(), "First signature");
    assert_eq!(contact.get_display_name(), "Bob1");

    receive_encrypted_imf(alice, bob, second_message).await?;
    let contact = Contact::get_by_id(alice, bob_contact_id).await?;
    assert_eq!(contact.get_status(), "Second signature");
    assert_eq!(contact.get_display_name(), "Bob2");

    // Duplicate message, should be ignored
    let received = receive_imf(alice, first_message.as_bytes(), false).await?;
    assert!(received.is_none());

    // No change because last message is duplicate of the first.
    let contact = Contact::get_by_id(alice, bob_contact_id).await?;
    assert_eq!(contact.get_status(), "Second signature");
    assert_eq!(contact.get_display_name(), "Bob2");

    Ok(())
}

/// Test a message with RFC 1847 encapsulation as created by Thunderbird.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_rfc1847_encapsulation() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // Bob gets Alice's key via vCard.
    bob.add_or_lookup_contact_id(alice).await;

    // Alice sends a message to Bob using Thunderbird.
    let raw = include_bytes!("../../../../assets/test-data/message/rfc1847_encapsulation.eml");

    let msg = load_imf_email(bob, raw).await;
    assert!(msg.get_showpadlock());

    Ok(())
}

/// Tests that contact request is accepted automatically on outgoing message.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_accept_outgoing() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = tcm.alice().await;
    let alice2 = tcm.alice().await;
    let bob1 = tcm.bob().await;
    let bob2 = tcm.bob().await;

    let bob1_chat = bob1.create_chat(&alice1).await;
    let sent = bob1.send_text(bob1_chat.id, "Hello!").await;

    let alice1_msg = alice1.recv_msg(&sent).await;
    alice2.recv_msg(&sent).await;
    bob2.recv_msg(&sent).await;
    assert_eq!(alice1_msg.text, "Hello!");
    let alice1_chat = chat::Chat::load_from_db(&alice1, alice1_msg.chat_id).await?;
    assert!(alice1_chat.is_contact_request());

    let alice2_msg = alice2.get_last_msg().await;
    assert_eq!(alice2_msg.text, "Hello!");
    let alice2_chat = chat::Chat::load_from_db(&alice2, alice2_msg.chat_id).await?;
    assert!(alice2_chat.is_contact_request());

    let bob1_msg = bob1.get_last_msg().await;
    assert_eq!(bob1_msg.text, "Hello!");
    let bob1_chat = chat::Chat::load_from_db(&bob1, bob1_msg.chat_id).await?;
    assert!(!bob1_chat.is_contact_request());

    let bob2_msg = bob2.get_last_msg().await;
    assert_eq!(bob2_msg.text, "Hello!");
    let bob2_chat = chat::Chat::load_from_db(&bob2, bob2_msg.chat_id).await?;
    assert!(!bob2_chat.is_contact_request());

    // Alice sends reply.
    alice1_msg.chat_id.accept(&alice1).await.unwrap();
    let sent = alice1.send_text(alice1_chat.id, "Hi!").await;
    alice2.recv_msg(&sent).await;

    // Second device automatically accepts the contact request.
    let alice2_chat = chat::Chat::load_from_db(&alice2, alice2_msg.chat_id).await?;
    assert!(!alice2_chat.is_contact_request());

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing_undecryptable() -> Result<()> {
    let alice = &TestContext::new().await;
    alice.configure_addr("alice@example.org").await;
    alice.allow_unencrypted().await?;

    let raw = include_bytes!("../../../../assets/test-data/message/thunderbird_with_autocrypt.eml");
    receive_imf(alice, raw, false).await?;

    // Undecryptable message does not even create a contact.
    let bob_contact_id =
        Contact::lookup_id_by_addr(alice, "bob@example.net", Origin::OutgoingTo).await?;
    assert!(bob_contact_id.is_none());

    let dev_chat_id = ChatId::lookup_by_contact(alice, ContactId::DEVICE)
        .await?
        .unwrap();
    let dev_msg = alice.get_last_msg_in(dev_chat_id).await;
    assert!(dev_msg.error().is_none());
    assert!(
        dev_msg
            .text
            .starts_with("⚠️ It seems you are using Delta Chat on multiple devices that cannot decrypt each other's outgoing messages. To fix this, on the older device use \"Settings / Add Second Device\" and follow the instructions. (Error:")
    );

    let raw =
        include_bytes!("../../../../assets/test-data/message/thunderbird_encrypted_signed.eml");
    receive_imf(alice, raw, false).await?;

    let bob_contact_id =
        Contact::lookup_id_by_addr(alice, "bob@example.net", Origin::OutgoingTo).await?;
    assert!(bob_contact_id.is_none());
    // The device message mustn't be added too frequently.
    assert_eq!(alice.get_last_msg_in(dev_chat_id).await.id, dev_msg.id);

    alice.assert_warn("decryption failed").await;
    alice.assert_warn("decryption failed").await;
    Ok(())
}

/// Tests reception of an encrypted message from Thunderbird with an Autocrypt header.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_thunderbird_autocrypt() -> Result<()> {
    let t = TestContext::new_bob().await;

    let raw = include_bytes!("../../../../assets/test-data/message/thunderbird_with_autocrypt.eml");
    let received_msg = receive_imf(&t, raw, false).await?.unwrap();

    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];

    let message = Message::load_from_db(&t, msg_id).await?;
    assert!(message.get_showpadlock());
    assert_eq!(
        message.text,
        "Test – This is encrypted, signed, and has an Autocrypt Header without prefer-encrypt=mutual."
    );

    Ok(())
}

/// Tests that a message without an Autocrypt header is assigned to the key-contact
/// by using the signature Issuer Fingerprint.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_issuer_fingerprint() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let alice_contact_id = bob.add_or_lookup_contact_id(alice).await;

    let raw = include_bytes!("../../../../assets/test-data/message/encrypted-signed.eml");
    let received_msg = receive_imf(bob, raw, false).await?.unwrap();

    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];

    let message = Message::load_from_db(bob, msg_id).await?;
    assert!(message.get_showpadlock());

    let from_id = message.from_id;
    assert_eq!(from_id, alice_contact_id);

    Ok(())
}

/// Tests reception of a message from Thunderbird with attached key.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_prefer_encrypt_mutual_if_encrypted() -> Result<()> {
    let t = TestContext::new_bob().await;

    // The message has public key attached *and* Autocrypt header.
    //
    // Autocrypt header is used to check the signature.
    //
    // At the time of the writing (2025-04-30, introduction of key-contacts)
    // signature checking does not work without the Autocrypt header.
    let raw = include_bytes!(
        "../../../../assets/test-data/message/thunderbird_encrypted_signed_with_pubkey.eml"
    );
    let received_msg = receive_imf(&t, raw, false).await?.unwrap();

    // Attached key does not appear as an attachment,
    // there is only one part.
    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];

    let message = Message::load_from_db(&t, msg_id).await?;
    assert!(message.get_showpadlock());

    assert_eq!(message.text, "encrypted+signed+pubkey");

    // The signature of the message without the Autocrypt header
    // cannot be checked, so the message is treated as unencrypted and trashed,
    // even though it is encrypted and signed.
    //
    // This could be fixed by looking up
    // the key by the issuer fingerprint
    // which is present in the detached signature,
    // but this is not done yet.
    let raw =
        include_bytes!("../../../../assets/test-data/message/thunderbird_encrypted_signed.eml");
    let received_msg = receive_imf(&t, raw, false).await?.unwrap();
    assert!(received_msg.chat_id.is_trash());
    t.assert_warn("Fetched unencrypted message, ignoring").await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_thunderbird_autocrypt_unencrypted() -> Result<()> {
    let bob = &TestContext::new_bob().await;
    bob.allow_unencrypted().await?;

    // Thunderbird message with Autocrypt header and a signature,
    // but not encrypted.
    let raw = include_bytes!(
        "../../../../assets/test-data/message/thunderbird_with_autocrypt_unencrypted.eml"
    );
    let received_msg = receive_imf(bob, raw, false).await?.unwrap();

    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];
    let msg = Message::load_from_db(bob, msg_id).await?;
    assert!(!msg.get_showpadlock());

    // The message should arrive as address-contact
    let alice_id = msg.from_id;
    let alice_contact = Contact::get_by_id(bob, alice_id).await?;
    assert!(!alice_contact.is_key_contact());

    let raw =
        include_bytes!("../../../../assets/test-data/message/thunderbird_signed_unencrypted.eml");
    let received_msg = receive_imf(bob, raw, false).await?.unwrap();

    assert_eq!(received_msg.msg_ids.len(), 1);
    let msg_id = received_msg.msg_ids[0];
    let msg = Message::load_from_db(bob, msg_id).await?;
    assert!(!msg.get_showpadlock());

    let alice_id = msg.from_id;
    let alice_contact = Contact::get_by_id(bob, alice_id).await?;
    assert!(!alice_contact.is_key_contact());

    Ok(())
}

/// Alice receives an encrypted, but unsigned message.
///
/// Test that the message is treated as unencrypted and trashed.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_thunderbird_unsigned() -> Result<()> {
    let alice = TestContext::new_alice().await;

    // Alice receives an unsigned message from Bob.
    let raw =
        include_bytes!("../../../../assets/test-data/message/thunderbird_encrypted_unsigned.eml");
    let received = receive_imf(&alice, raw, false).await?.unwrap();
    assert!(received.chat_id.is_trash());
    alice
        .assert_warn("Fetched unencrypted message, ignoring")
        .await;

    Ok(())
}

/// Bob receives an encrypted unsigned message with only an unencrypted Subject.
///
/// Test that the message is displayed without any errors,
/// but also without a padlock, but with the Subject.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_thunderbird_unsigned_with_unencrypted_subject() -> Result<()> {
    let bob = TestContext::new_bob().await;
    bob.allow_unencrypted().await.unwrap();

    let raw = include_bytes!(
        "../../../../assets/test-data/message/thunderbird_encrypted_unsigned_with_unencrypted_subject.eml"
    );
    receive_imf(&bob, raw, false).await?;

    let msg = bob.get_last_msg().await;
    assert!(!msg.get_showpadlock());
    assert!(msg.error().is_none());
    assert_eq!(msg.get_subject(), "Hello!");

    Ok(())
}

/// Tests that DC takes the correct Message-ID from the encrypted message part, not the unencrypted
/// one messed up by the server.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_messed_up_message_id() -> Result<()> {
    let t = TestContext::new_bob().await;

    let raw = include_bytes!("../../../../assets/test-data/message/messed_up_message_id.eml");
    let msg = load_imf_email(&t, raw).await;
    assert_eq!(
        msg.rfc724_mid,
        "0bb9ffe1-2596-d997-95b4-1fef8cc4808e@example.org"
    );

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_ignore_protected_headers_in_outer_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let bob_chat_id = tcm.send_recv_accept(alice, bob, "hi").await.chat_id;
    send_text_msg(bob, bob_chat_id, "hi all!".to_string()).await?;
    let mut sent_msg = bob.pop_sent_msg().await;
    sent_msg.payload = sent_msg.payload.replace(
        "Chat-Version:",
        "Auto-Submitted: auto-generated\r\nChat-Version:",
    );
    alice.recv_msg(&sent_msg).await;
    let ab_contact = alice.add_or_lookup_contact(bob).await;
    assert!(!ab_contact.is_bot());
    Ok(())
}

/// Malice can pretend they have the same address as Alice and sends a message encrypted to Alice's
/// key but signed with another one. Alice must detect that this message is wrongly signed and not
/// treat it as Autocrypt-encrypted.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing_msg_forgery() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let export_dir = tempfile::tempdir().unwrap();
    let alice = &tcm.alice().await;
    let alice_addr = &alice.get_primary_self_addr().await?;
    imex(alice, ImexMode::ExportSelfKeys, export_dir.path(), None).await?;
    // We need Bob only to encrypt the forged message to Alice's key, actually Bob doesn't
    // participate in the scenario.
    let bob = &tcm.unconfigured().await;
    assert_eq!(crate::key::load_self_secret_keyring(bob).await?.len(), 0);
    bob.configure_addr("bob@example.net").await;
    imex(bob, ImexMode::ImportSelfKeys, export_dir.path(), None).await?;
    assert_eq!(crate::key::load_self_secret_keyring(bob).await?.len(), 1);
    bob.assert_warn("Failed to import secret key").await;
    let malice = &tcm.unconfigured().await;
    malice.configure_addr(alice_addr).await;

    let malice_chat_id = tcm
        .send_recv_accept(bob, malice, "hi from bob")
        .await
        .chat_id;
    assert_eq!(crate::key::load_self_secret_keyring(bob).await?.len(), 1);

    let sent_msg = malice.send_text(malice_chat_id, "hi from malice").await;
    let msg = alice.recv_msg_opt(&sent_msg).await;
    assert!(msg.is_none());
    alice.assert_warn("unencrypted message").await;
    Ok(())
}

/// Tests that second device assigns outgoing encrypted messages
/// to a single chat with key-contact even if the key of the contact is unknown.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_recv_outgoing_msg_before_securejoin() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let bob = &tcm.bob().await;
    let a0 = &tcm.alice().await;
    let a1 = &tcm.alice().await;

    tcm.execute_securejoin(bob, a0).await;
    let chat_id_a0_bob = a0.create_chat_id(bob).await;
    let sent_msg = a0.send_text(chat_id_a0_bob, "Hi").await;

    // Device a1 does not have Bob's key.
    // Message is still received in an encrypted single chat with Bob.
    // a1 learns the fingerprint of Bob from the Intended Recipient Fingerprint packet,
    // but not the key.
    let msg_a1 = a1.recv_msg(&sent_msg).await;
    assert!(msg_a1.get_showpadlock());
    let chat_a1 = Chat::load_from_db(a1, msg_a1.chat_id).await?;
    assert_eq!(chat_a1.typ, Chattype::Single);
    assert!(chat_a1.is_encrypted(a1).await?);

    // Cannot send because a1 does not have Bob's key.
    assert!(!chat_a1.can_send(a1).await?);
    assert_eq!(
        chat_a1.why_cant_send(a1).await?,
        Some(CantSendReason::MissingKey)
    );

    assert_eq!(
        chat::get_chat_contacts(a1, chat_a1.id).await?,
        [a1.add_or_lookup_contact_id_no_key(bob).await]
    );
    assert!(!chat_a1.can_send(a1).await?);

    let a1_chat_id = a1.create_chat_id(bob).await;
    assert_eq!(a1_chat_id, msg_a1.chat_id);
    Ok(())
}

/// Tests that outgoing message cannot be assigned to a single chat
/// without the intended recipient fingerprint.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_recv_outgoing_msg_no_intended_recipient_fingerprint() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;

    let payload = include_bytes!(
        "../../../../assets/test-data/message/alice_to_bob_no_intended_recipient_fingerprint.eml"
    );

    // Alice does not have Bob's key.
    // Message is encrypted, but is received in ad hoc group with Bob's address.
    let rcvd_msg = receive_imf(alice, payload, false).await?.unwrap();
    alice
        .assert_warn("No key-contact looked up. Downgrading to AdHocGroup.")
        .await;
    let msg_alice = Message::load_from_db(alice, rcvd_msg.msg_ids[0]).await?;

    assert!(msg_alice.get_showpadlock());
    let chat_alice = Chat::load_from_db(alice, msg_alice.chat_id).await?;
    assert_eq!(chat_alice.typ, Chattype::Group);
    assert!(!chat_alice.is_encrypted(alice).await?);

    // Cannot send because Bob's key is unknown.
    assert!(!chat_alice.can_send(alice).await?);
    assert_eq!(
        chat_alice.why_cant_send(alice).await?,
        Some(CantSendReason::NotAMember)
    );

    Ok(())
}

/// Tests that the sender's own Autocrypt header counts like received gossip:
/// members do not re-gossip a key that its owner just distributed themselves.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_autocrypt_header_suppresses_gossip() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let fiona = &tcm.fiona().await;

    let alice_chat_id = alice
        .create_group_with_members("Group", &[bob, fiona])
        .await;
    let sent = alice.send_text(alice_chat_id, "Hello group").await;

    // Alice's first message gossips the other members' keys.
    let msg = bob.recv_msg(&sent).await;
    assert!(!bob.parse_msg(&sent).await.gossiped_keys.is_empty());

    // Bob got Alice's key from her Autocrypt header
    // and the other members' keys from her gossip,
    // so Bob has nothing left to gossip.
    let bob_chat_id = msg.chat_id;
    bob_chat_id.accept(bob).await?;
    let sent = bob.send_text(bob_chat_id, "Hello back").await;
    assert!(fiona.parse_msg(&sent).await.gossiped_keys.is_empty());

    Ok(())
}

/// Tests that outgoing encrypted messages are detected
/// by verifying own signature, completely ignoring From address.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_outgoing_determined_by_signature() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // alice_dev2: same key, different address.
    let different_from = "very@different.from";
    assert!(!alice.is_self_addr(different_from).await?);
    let alice_dev2 = &tcm.unconfigured().await;
    alice_dev2.configure_addr(different_from).await;
    key::store_self_keypair(alice_dev2, &alice_keypair()).await?;
    assert_ne!(alice.get_primary_self_addr().await?, different_from);

    // Send message from alice_dev2 and check alice sees it as outgoing
    let chat_id = alice_dev2.create_chat_id(bob).await;
    let sent_msg = alice_dev2.send_text(chat_id, "hello from new device").await;
    let msg = alice.recv_msg(&sent_msg).await;
    assert_eq!(msg.state, MessageState::OutDelivered);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_mark_message_as_delivered_only_after_sent_out_fully() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    alice.set_config_bool(Config::BccSelf, true).await?;
    let alice_chat_id = alice.create_chat_id(bob).await;

    let file_bytes = include_bytes!("../../../../assets/test-data/image/screenshot.gif");
    let mut msg = Message::new(Viewtype::Image);
    msg.set_file_from_bytes(alice, "a.jpg", file_bytes)?;
    let msg_id = chat::send_msg(alice, alice_chat_id, &mut msg)
        .await
        .unwrap();

    let (pre_msg_id, pre_msg_payload) = first_row_in_smtp_queue(alice).await;
    assert_eq!(msg_id, pre_msg_id);
    assert!(pre_msg_payload.len() < file_bytes.len());

    assert_eq!(msg_id.get_state(alice).await?, MessageState::OutPending);
    // Alice receives her own pre-message because of bcc_self
    // This should not yet mark the message as delivered,
    // because not everything was sent,
    // but it does remove the pre-message from the SMTP queue
    receive_imf(alice, pre_msg_payload.as_bytes(), false).await?;
    assert_eq!(msg_id.get_state(alice).await?, MessageState::OutPending);

    let (post_msg_id, post_msg_payload) = first_row_in_smtp_queue(alice).await;
    assert_eq!(msg_id, post_msg_id);
    assert!(post_msg_payload.len() > file_bytes.len());

    assert_eq!(msg_id.get_state(alice).await?, MessageState::OutPending);
    // Alice receives her own post-message because of bcc_self
    // This should now mark the message as delivered,
    // because everything was sent by now.
    receive_imf(alice, post_msg_payload.as_bytes(), false).await?;
    assert_eq!(msg_id.get_state(alice).await?, MessageState::OutDelivered);

    Ok(())
}

/// Queries the first sent message in the SMTP queue
/// without removing it from the SMTP queue.
/// This simulates the case that a message is successfully sent out,
/// but the 'OK' answer from the server doesn't arrive,
/// so that the SMTP row stays in the database.
pub(crate) async fn first_row_in_smtp_queue(context: &TestContext) -> (MsgId, String) {
    let (rowid, msg_id) = context
        .sql
        .query_row_optional(
            "SELECT id, msg_id FROM smtp2 ORDER BY id LIMIT 1",
            (),
            |row| {
                let rowid: i64 = row.get(0)?;
                let msg_id: MsgId = row.get(1)?;
                Ok((rowid, msg_id))
            },
        )
        .await
        .expect("query_row_optional failed")
        .expect("No SMTP row found");
    let query_only = true;
    let queued_mail = context
        .sql
        .transaction_ext(query_only, |transaction| {
            smtp::queue::load_queued_mail(transaction, rowid)
        })
        .await
        .unwrap();
    let rendered_mail = mimefactory::render_queued_mail_with_context(queued_mail, context)
        .await
        .unwrap();

    (msg_id, rendered_mail.message)
}
