use super::*;
use crate::chat::{self, Chat, forward_msgs, save_msgs};

use crate::constants;
use crate::contact::ContactId;
use crate::message::Viewtype;
use crate::test_utils::{TestContext, TestContextManager, receive_encrypted_imf};

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_plain_unspecified() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_plain_unspecified.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html,
        r#"<!DOCTYPE html>
<html><head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<meta name="color-scheme" content="light dark" />
</head><body dir="auto" style="unicode-bidi: plaintext">
This message does not have Content-Type nor Subject.<br/>
</body></html>
"#
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_plain_iso88591() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_plain_iso88591.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html,
        r#"<!DOCTYPE html>
<html><head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<meta name="color-scheme" content="light dark" />
</head><body dir="auto" style="unicode-bidi: plaintext">
message with a non-UTF-8 encoding: äöüßÄÖÜ<br/>
</body></html>
"#
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_plain_flowed() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_plain_flowed.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert!(parser.plain.unwrap().flowed);
    assert_eq!(
        parser.html,
        r#"<!DOCTYPE html>
<html><head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<meta name="color-scheme" content="light dark" />
</head><body dir="auto" style="unicode-bidi: plaintext">
This line ends with a space and will be merged with the next one due to format=flowed.<br/>
<br/>
This line does not end with a space<br/>
and will be wrapped as usual.<br/>
</body></html>
"#
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_alt_plain() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_plain.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html,
        r#"<!DOCTYPE html>
<html><head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<meta name="color-scheme" content="light dark" />
</head><body dir="auto" style="unicode-bidi: plaintext">
mime-modified should not be set as there is no html and no special stuff;<br/>
although not being a delta-message.<br/>
test some special html-characters as &lt; &gt; and &amp; but also &quot; and &#x27; :)<br/>
</body></html>
"#
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_plain_escaped_footer() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_plain_escaped_footer.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html,
        r#"<!DOCTYPE html>
<html><head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<meta name="color-scheme" content="light dark" />
</head><body dir="auto" style="unicode-bidi: plaintext">
-- escaped footer 1<br/>
-- escaped footer 2<br/>
</body></html>
"#
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_html() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_html.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();

    // on windows, `\r\n` linends are returned from mimeparser,
    // however, rust multiline-strings use just `\n`;
    // therefore, we just remove `\r` before comparison.
    assert_eq!(
        parser.html.replace('\r', ""),
        r##"
<html>
  <p>mime-modified <b>set</b>; simplify is always regarded as lossy.</p>
</html>"##
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_alt_html() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_html.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html.replace('\r', ""), // see comment in test_htmlparse_html()
        r##"<html>
  <p>mime-modified <b>set</b>; simplify is always regarded as lossy.</p>
</html>
"##
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_alt_plain_html() {
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_plain_html.eml");
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert_eq!(
        parser.html.replace('\r', ""), // see comment in test_htmlparse_html()
        r##"<html>
  <p>
    this is <b>html</b>
  </p>
</html>
"##
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_htmlparse_apple_cid_jpg() {
    // load raw mime html-data with related image-part (cid:)
    // and make sure, Content-Id has angle-brackets that are removed correctly.
    let t = TestContext::new().await;
    let raw = include_bytes!("../../../assets/test-data/message/apple_cid_jpg.eml");
    let test = String::from_utf8_lossy(raw);
    assert!(test.contains("Content-Id: <8AE052EF-BC90-486F-BB78-58D3590308EC@fritz.box>"));
    assert!(test.contains("cid:8AE052EF-BC90-486F-BB78-58D3590308EC@fritz.box"));
    assert!(test.find("data:").is_none());

    // parsing converts cid: to data:
    let (parser, _) = HtmlMsgParser::from_bytes(&t.ctx, raw).unwrap();
    assert!(parser.html.contains("<html>"));
    assert!(!parser.html.contains("Content-Id:"));
    assert!(parser.html.contains("data:image/jpeg;base64,/9j/4AAQ"));
    assert!(!parser.html.contains("cid:"));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_html_invalid_msgid() {
    let t = TestContext::new().await;
    let msg_id = MsgId::new(100);
    assert!(msg_id.get_html(&t).await.is_err())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_html_forwarding() -> Result<()> {
    // alice receives a non-delta html-message from bob
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_plain_html.eml");
    let received = receive_encrypted_imf(alice, bob, raw).await?;
    let msg = Message::load_from_db(alice, received.msg_ids[0]).await?;
    assert_ne!(msg.get_from_id(), ContactId::SELF);
    assert!(!msg.is_forwarded());
    assert!(msg.get_text().contains("this is plain"));
    assert!(msg.has_html());
    let html = msg.get_id().get_html(alice).await.unwrap().unwrap();
    assert!(html.contains("this is <b>html</b>"));

    // alice: forward received html-message back to bob
    let chat_alice = alice.create_chat(bob).await;
    forward_msgs(alice, &[msg.get_id()], chat_alice.get_id())
        .await
        .unwrap();
    async fn check_sender(ctx: &TestContext, chat: &Chat) {
        let msg = ctx.get_last_msg_in(chat.get_id()).await;
        assert_eq!(msg.get_from_id(), ContactId::SELF);
        assert!(msg.is_forwarded());
        assert!(msg.get_text().contains("this is plain"));
        assert!(msg.has_html());
        let html = msg.get_id().get_html(ctx).await.unwrap().unwrap();
        assert!(html.contains("this is <b>html</b>"));
    }
    check_sender(alice, &chat_alice).await;

    // bob: check that bob also got the html-part of the forwarded message
    let chat_bob = bob.create_chat(alice).await;
    async fn check_receiver(ctx: &TestContext, chat: &Chat, sender: &TestContext) {
        let msg = ctx.recv_msg(&sender.pop_sent_msg().await).await;
        assert_eq!(chat.id, msg.chat_id);
        assert_ne!(msg.get_from_id(), ContactId::SELF);
        assert!(msg.is_forwarded());
        assert!(msg.get_text().contains("this is plain"));
        assert!(msg.has_html());
        let html = msg.get_id().get_html(ctx).await.unwrap().unwrap();
        assert!(html.contains("this is <b>html</b>"));
    }
    check_receiver(bob, &chat_bob, alice).await;

    // Let's say that the alice and bob profiles are on the same device,
    // so alice can forward the message to herself via bob profile!
    chat::forward_msgs_2ctx(alice, &[msg.get_id()], bob, chat_bob.get_id()).await?;
    check_sender(bob, &chat_bob).await;
    check_receiver(alice, &chat_alice, bob).await;

    // Check cross-profile forwarding of long outgoing messages.
    let line = "this text with 42 chars is just repeated.\n";
    let long_txt = line.repeat(constants::DC_DESIRED_TEXT_LEN / line.len() + 2);
    let mut msg = Message::new_text(long_txt);
    alice.send_msg(chat_alice.id, &mut msg).await;
    let msg = alice.get_last_msg_in(chat_alice.id).await;
    assert!(msg.has_html());
    let html = msg.id.get_html(alice).await?.unwrap();
    chat::forward_msgs_2ctx(alice, &[msg.get_id()], bob, chat_bob.get_id()).await?;
    let msg = bob.get_last_msg_in(chat_bob.id).await;
    assert!(msg.has_html());
    assert_eq!(msg.id.get_html(bob).await?.unwrap(), html);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_html_save_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    // Alice receives a non-delta html-message
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_plain_html.eml");
    let received = receive_encrypted_imf(alice, bob, raw).await?;
    let msg = Message::load_from_db(alice, received.msg_ids[0]).await?;

    // Alice saves the message
    let self_chat = alice.get_self_chat().await;
    save_msgs(alice, &[msg.id]).await?;
    let saved_msg = alice.get_last_msg_in(self_chat.get_id()).await;
    assert_ne!(saved_msg.id, msg.id);
    assert_eq!(saved_msg.get_original_msg_id(alice).await?.unwrap(), msg.id);
    assert!(!saved_msg.is_forwarded()); // UI should not flag "saved messages" as "forwarded"
    assert_ne!(saved_msg.get_from_id(), ContactId::SELF);
    assert_eq!(saved_msg.get_from_id(), msg.get_from_id());
    assert!(saved_msg.get_text().contains("this is plain"));
    assert!(saved_msg.has_html());
    let html = saved_msg.get_id().get_html(alice).await?.unwrap();
    assert!(html.contains("this is <b>html</b>"));

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_html_forwarding_to_saved_messages() {
    let mut tcm = TestContextManager::new();
    // Alice receives a non-delta html-message
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let raw = include_bytes!("../../../assets/test-data/message/text_alt_plain_html.eml");
    let received = receive_encrypted_imf(alice, bob, raw).await.unwrap();
    let msg = Message::load_from_db(alice, received.msg_ids[0])
        .await
        .unwrap();

    // forward the message to saved-messages
    let chat = alice.get_self_chat().await;
    forward_msgs(alice, &[msg.get_id()], chat.get_id())
        .await
        .unwrap();
    let msg = alice.pop_sent_msg().await;

    // receive the message on another device
    let alice = &tcm.alice().await;
    let msg = alice.recv_msg(&msg).await;
    assert_eq!(msg.chat_id, alice.get_self_chat().await.id);
    assert_eq!(msg.get_from_id(), ContactId::SELF);
    assert!(msg.get_showpadlock());
    assert!(msg.is_forwarded());
    assert!(msg.get_text().contains("this is plain"));
    assert!(msg.has_html());
    let html = msg.get_id().get_html(alice).await.unwrap().unwrap();
    assert!(html.contains("this is <b>html</b>"));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_set_html() {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // alice sends a message with html-part to bob
    let chat_id = alice.create_chat(bob).await.id;
    let mut msg = Message::new_text("plain text".to_string());
    msg.set_html(Some("<b>html</b> text".to_string()));
    assert!(msg.mime_modified);
    chat::send_msg(alice, chat_id, &mut msg).await.unwrap();

    // check the message is written correctly to alice's db
    let msg = alice.get_last_msg_in(chat_id).await;
    assert_eq!(msg.get_text(), "plain text");
    assert!(!msg.is_forwarded());
    assert!(msg.mime_modified);
    let html = msg.get_id().get_html(alice).await.unwrap().unwrap();
    assert!(html.contains("<b>html</b> text"));

    // let bob receive the message
    let chat_id = bob.create_chat(alice).await.id;
    let msg = bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert_eq!(msg.chat_id, chat_id);
    assert_eq!(msg.get_text(), "plain text");
    assert!(!msg.is_forwarded());
    assert!(msg.mime_modified);
    let html = msg.get_id().get_html(bob).await.unwrap().unwrap();
    assert!(html.contains("<b>html</b> text"));
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_cp1252_html() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let received = receive_encrypted_imf(
        alice,
        bob,
        include_bytes!("../../../assets/test-data/message/cp1252-html.eml"),
    )
    .await?;
    let msg = Message::load_from_db(alice, received.msg_ids[0]).await?;
    assert_eq!(msg.viewtype, Viewtype::Text);
    assert!(msg.text.contains("foo bar ä ö ü ß"));
    assert!(msg.has_html());
    let html = msg.get_id().get_html(alice).await?.unwrap();
    println!("{html}");
    assert!(html.contains("foo bar ä ö ü ß"));
    Ok(())
}
