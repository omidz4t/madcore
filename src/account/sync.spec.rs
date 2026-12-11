use std::time::Duration;

use anyhow::bail;

use super::*;
use crate::chat::{Chat, remove_contact_from_chat};
use crate::chatlist::Chatlist;
use crate::contact::{Contact, Origin};
use crate::securejoin::get_securejoin_qr;
use crate::test_utils::{self, TestContext, TestContextManager};
use crate::tools::SystemTime;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_config_sync_msgs() -> Result<()> {
    let t = TestContext::new_alice().await;
    assert_eq!(t.get_config_bool(Config::SyncMsgs).await?, false);
    assert_eq!(t.get_config_bool(Config::BccSelf).await?, true);
    assert_eq!(t.should_send_sync_msgs().await?, false);

    t.set_config_bool(Config::SyncMsgs, true).await?;
    assert_eq!(t.get_config_bool(Config::SyncMsgs).await?, true);
    assert_eq!(t.get_config_bool(Config::BccSelf).await?, true);
    assert_eq!(t.should_send_sync_msgs().await?, true);

    t.set_config_bool(Config::BccSelf, false).await?;
    assert_eq!(t.get_config_bool(Config::SyncMsgs).await?, true);
    assert_eq!(t.get_config_bool(Config::BccSelf).await?, false);
    assert_eq!(t.should_send_sync_msgs().await?, false);

    t.set_config_bool(Config::SyncMsgs, false).await?;
    assert_eq!(t.get_config_bool(Config::SyncMsgs).await?, false);
    assert_eq!(t.get_config_bool(Config::BccSelf).await?, false);
    assert_eq!(t.should_send_sync_msgs().await?, false);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_build_sync_json() -> Result<()> {
    let t = TestContext::new_alice().await;
    t.set_config_bool(Config::SyncMsgs, true).await?;

    assert!(t.build_sync_json().await?.is_none());

    // Having one test on `SyncData::AlterChat` is sufficient here as
    // `chat::SyncAction::SetMuted` introduces enums inside items and `SystemTime`. Let's avoid
    // in-depth testing of the serialiser here which is an external crate.
    t.add_sync_item_with_timestamp(
        SyncData::AlterChat {
            id: chat::SyncId::ContactAddr("bob@example.net".to_string()),
            action: chat::SyncAction::SetMuted(chat::MuteDuration::Until(
                SystemTime::UNIX_EPOCH + Duration::from_millis(42999),
            )),
        },
        1631781315,
    )
    .await?;

    t.add_sync_item_with_timestamp(
        SyncData::AddQrToken(QrTokenData {
            invitenumber: "testinvite".to_string(),
            auth: "testauth".to_string(),
            grpid: Some("group123".to_string()),
        }),
        1631781316,
    )
    .await?;
    t.add_sync_item_with_timestamp(
        SyncData::DeleteQrToken(QrTokenData {
            invitenumber: "123!?\":.;{}".to_string(),
            auth: "456".to_string(),
            grpid: None,
        }),
        1631781317,
    )
    .await?;

    let (serialized, ids) = t.build_sync_json().await?.unwrap();
    assert_eq!(
        serialized,
        r#"{"items":[
{"timestamp":1631781315,"data":{"AlterChat":{"id":{"ContactAddr":"bob@example.net"},"action":{"SetMuted":{"Until":{"secs_since_epoch":42,"nanos_since_epoch":999000000}}}}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"testinvite","auth":"testauth","grpid":"group123"}}},
{"timestamp":1631781317,"data":{"DeleteQrToken":{"invitenumber":"123!?\":.;{}","auth":"456","grpid":null}}}
]}"#
    );

    assert!(t.build_sync_json().await?.is_some());
    t.sql
        .execute(
            &format!("DELETE FROM multi_device_sync WHERE id IN ({ids})"),
            (),
        )
        .await?;
    assert!(t.build_sync_json().await?.is_none());

    let sync_items = t.parse_sync_items(serialized)?;
    assert_eq!(sync_items.items.len(), 3);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_build_sync_json_sync_msgs_off() -> Result<()> {
    let t = TestContext::new_alice().await;
    t.set_config_bool(Config::SyncMsgs, false).await?;
    t.add_sync_item(SyncData::AddQrToken(QrTokenData {
        invitenumber: "testinvite".to_string(),
        auth: "testauth".to_string(),
        grpid: Some("group123".to_string()),
    }))
    .await?;
    assert!(t.build_sync_json().await?.is_none());
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_parse_sync_items() -> Result<()> {
    let t = TestContext::new_alice().await;

    assert!(t.parse_sync_items(r#"{bad json}"#.to_string()).is_err());

    assert!(t.parse_sync_items(r#"{"badname":[]}"#.to_string()).is_err());

    for bad_item_example in [
        r#"{"items":[{"timestamp":1631781316,"data":{"BadItem":{"invitenumber":"in","auth":"a","grpid":null}}}]}"#,
        r#"{"items":[{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":123}}}]}"#, // `123` is invalid for `String`
        r#"{"items":[{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":true}}}]}"#, // `true` is invalid for `String`
        r#"{"items":[{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":[]}}}]}"#, // `[]` is invalid for `String`
        r#"{"items":[{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":{}}}}]}"#, // `{}` is invalid for `String`
        r#"{"items":[{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","grpid":null}}}]}"#, // missing field
        r#"{"items":[{"timestamp":1631781316,"data":{"AlterChat":{"id":{"ContactAddr":"bob@example.net"},"action":"Burn"}}}]}"#, // Unknown enum value
    ] {
        let sync_items = t.parse_sync_items(bad_item_example.to_string()).unwrap();
        assert_eq!(sync_items.items.len(), 1);
        assert!(matches!(sync_items.items[0].timestamp, 1631781316));
        assert!(matches!(
            sync_items.items[0].data,
            SyncDataOrUnknown::Unknown(_)
        ));
    }

    // Test enums inside items and SystemTime
    let sync_items = t.parse_sync_items(
            r#"{"items":[{"timestamp":1631781318,"data":{"AlterChat":{"id":{"ContactAddr":"bob@example.net"},"action":{"SetMuted":{"Until":{"secs_since_epoch":42,"nanos_since_epoch":999000000}}}}}}]}"#.to_string(),
        )?;
    assert_eq!(sync_items.items.len(), 1);
    let SyncDataOrUnknown::SyncData(AlterChat { id, action }) =
        &sync_items.items.first().unwrap().data
    else {
        bail!("bad item");
    };
    assert_eq!(
        *id,
        chat::SyncId::ContactAddr("bob@example.net".to_string())
    );
    assert_eq!(
        *action,
        chat::SyncAction::SetMuted(chat::MuteDuration::Until(
            SystemTime::UNIX_EPOCH + Duration::from_millis(42999)
        ))
    );

    // empty item list is okay
    assert_eq!(
        t.parse_sync_items(r#"{"items":[]}"#.to_string())?
            .items
            .len(),
        0
    );

    // to allow forward compatibility, additional fields should not break parsing
    let sync_items = t
            .parse_sync_items(
                r#"{"items":[
{"timestamp":1631781316,"data":{"DeleteQrToken":{"invitenumber":"in","auth":"yip","grpid":null}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":"yip","additional":123,"grpid":null}}}
]}"#
                .to_string(),
            )
            ?;
    assert_eq!(sync_items.items.len(), 2);

    let sync_items = t.parse_sync_items(
        r#"{"items":[
{"timestamp":1631781318,"data":{"AddQrToken":{"invitenumber":"in","auth":"yip","grpid":null}}}
],"additional":"field"}"#
            .to_string(),
    )?;

    assert_eq!(sync_items.items.len(), 1);
    if let SyncDataOrUnknown::SyncData(AddQrToken(token)) = &sync_items.items.first().unwrap().data
    {
        assert_eq!(token.invitenumber, "in");
        assert_eq!(token.auth, "yip");
        assert_eq!(token.grpid, None);
    } else {
        bail!("bad item");
    }

    // to allow backward compatibility, missing `Option<>` should not break parsing
    let sync_items = t.parse_sync_items(
               r#"{"items":[{"timestamp":1631781319,"data":{"AddQrToken":{"invitenumber":"in","auth":"a"}}}]}"#.to_string(),
           )
           ?;
    assert_eq!(sync_items.items.len(), 1);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_execute_sync_items() -> Result<()> {
    let t = TestContext::new_alice().await;

    assert!(!token::exists(&t, Namespace::Auth, "yip-auth").await?);

    let timestamp_sent = time();
    let sync_items = t
            .parse_sync_items(
                r#"{"items":[
{"timestamp":1631781315,"data":{"AlterChat":{"id":{"ContactAddr":"bob@example.net"},"action":"Block"}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"yip-in","auth":"a"}}},
{"timestamp":1631781316,"data":{"DeleteQrToken":{"invitenumber":"in","auth":"delete unexistent, shall continue"}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":"yip-auth"}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":"foo","grpid":"non-existent"}}},
{"timestamp":1631781316,"data":{"AddQrToken":{"invitenumber":"in","auth":"directly deleted"}}},
{"timestamp":1631781316,"data":{"DeleteQrToken":{"invitenumber":"in","auth":"directly deleted"}}}
]}"#
                .to_string(),
            )
            ?;
    t.execute_sync_items(&sync_items, timestamp_sent).await;

    assert!(
        Contact::lookup_id_by_addr(&t, "bob@example.net", Origin::Unknown)
            .await?
            .is_none()
    );
    assert!(!token::exists(&t, Namespace::InviteNumber, "yip-in").await?);
    assert!(!token::exists(&t, Namespace::Auth, "yip-auth").await?);
    assert!(!token::exists(&t, Namespace::Auth, "non-existent").await?);
    assert!(!token::exists(&t, Namespace::Auth, "directly deleted").await?);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_send_sync_msg() -> Result<()> {
    let alice = TestContext::new_alice().await;
    alice.set_config_bool(Config::SyncMsgs, true).await?;
    alice
        .add_sync_item(SyncData::AddQrToken(QrTokenData {
            invitenumber: "in".to_string(),
            auth: "testtoken".to_string(),
            grpid: None,
        }))
        .await?;
    let msg_id = alice.send_sync_msg().await?.unwrap();
    let msg = Message::load_from_db(&alice, msg_id).await?;
    let chat = Chat::load_from_db(&alice, msg.chat_id).await?;
    assert!(chat.is_self_talk());

    // check that the used self-talk is not visible to the user
    // but that creation will still work (in this case, the chat is empty)
    assert_eq!(Chatlist::try_load(&alice, 0, None, None).await?.len(), 0);
    let chat_id = ChatId::create_for_contact(&alice, ContactId::SELF).await?;
    let chat = Chat::load_from_db(&alice, chat_id).await?;
    assert!(chat.is_self_talk());
    assert_eq!(Chatlist::try_load(&alice, 0, None, None).await?.len(), 1);
    let msgs = chat::get_chat_msgs(&alice, chat_id).await?;
    assert_eq!(msgs.len(), 0);

    // let alice's other device receive and execute the sync message,
    // also here, self-talk should stay hidden
    let sent_msg = alice.pop_sent_msg().await;
    let alice2 = TestContext::new_alice().await;
    alice2.set_config_bool(Config::SyncMsgs, true).await?;
    alice2.recv_msg_trash(&sent_msg).await;
    assert!(token::exists(&alice2, token::Namespace::Auth, "testtoken").await?);
    assert_eq!(Chatlist::try_load(&alice2, 0, None, None).await?.len(), 0);

    // Sync messages are "auto-generated", but they mustn't make the self-contact a bot.
    let self_contact = alice2.add_or_lookup_contact(&alice2).await;
    assert!(!self_contact.is_bot());

    // the same sync message sent to bob must not be executed
    let bob = TestContext::new_bob().await;
    bob.recv_msg_ignored(&sent_msg).await;
    assert!(!token::exists(&bob, token::Namespace::Auth, "testtoken").await?);

    bob.assert_warn("missing key").await;
    bob.assert_warn("unencrypted message").await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_send_sync_msg_enables_bccself() -> Result<()> {
    for sync_message_sent in [false, true] {
        let alice1 = TestContext::new_alice().await;
        let alice2 = TestContext::new_alice().await;

        // SyncMsgs defaults to true on real devices, but in tests it defaults to false,
        // so we need to enable it
        alice1.set_config_bool(Config::SyncMsgs, true).await?;
        alice2.set_config_bool(Config::SyncMsgs, true).await?;

        alice1.set_config_bool(Config::BccSelf, true).await?;
        alice2.set_config_bool(Config::BccSelf, false).await?;

        let sent_msg = if sync_message_sent {
            alice1
                .add_sync_item(SyncData::AddQrToken(QrTokenData {
                    invitenumber: "in".to_string(),
                    auth: "testtoken".to_string(),
                    grpid: None,
                }))
                .await?;
            alice1.send_sync_msg().await?.unwrap();
            alice1.pop_sent_msg().await
        } else {
            let chat = alice1.get_self_chat().await;
            alice1.send_text(chat.id, "Hi").await
        };

        // BccSelf defaults to false.
        // When receiving a sync message from another device,
        // there obviously is a multi-device-setup, and BccSelf
        // should be enabled.
        assert_eq!(alice2.get_config_bool(Config::BccSelf).await?, false);

        alice2.recv_msg_opt(&sent_msg).await;
        assert_eq!(
            alice2.get_config_bool(Config::BccSelf).await?,
            // BccSelf should be enabled when receiving a sync message,
            // but not when receiving another outgoing message
            // because we might have forgotten it and it then it might have been forwarded to us again
            // (though of course this is very unlikely).
            sync_message_sent
        );
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_bot_no_sync_msgs() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    alice.set_config_bool(Config::SyncMsgs, true).await?;
    let chat_id = alice.create_chat(bob).await.id;

    chat::send_text_msg(alice, chat_id, "hi".to_string()).await?;
    alice
        .set_config(Config::Displayname, Some("Alice Human"))
        .await?;
    alice.send_sync_msg().await?;
    alice.pop_sent_msg().await;
    let msg = bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert_eq!(msg.text, "hi");

    alice.set_config_bool(Config::Bot, true).await?;
    chat::send_text_msg(alice, chat_id, "hi".to_string()).await?;
    alice
        .set_config(Config::Displayname, Some("Alice Bot"))
        .await?;
    let msg = bob.recv_msg(&alice.pop_sent_msg().await).await;
    assert_eq!(msg.text, "hi");
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_unpromoted_group_qr_sync() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    alice.set_config_bool(Config::SyncMsgs, true).await?;
    let alice_chatid = chat::create_group(alice, "the chat").await?;
    let qr = get_securejoin_qr(alice, Some(alice_chatid)).await?;

    // alice2 syncs the QR code token.
    let alice2 = &tcm.alice().await;
    alice2.set_config_bool(Config::SyncMsgs, true).await?;
    test_utils::sync(alice, alice2).await;

    let bob = &tcm.bob().await;
    tcm.exec_securejoin_qr(bob, alice, &qr).await;
    assert!(alice.send_sync_msg().await?.is_none());

    // Remove Bob because alice2 doesn't have their key.
    let alice_bob_id = alice.add_or_lookup_contact(bob).await.id;
    remove_contact_from_chat(alice, alice_chatid, alice_bob_id).await?;
    alice.pop_sent_msg().await;
    let sent = alice
        .send_text(alice_chatid, "Promoting group to another device")
        .await;
    alice2.recv_msg(&sent).await;

    let fiona = &tcm.fiona().await;
    tcm.exec_securejoin_qr(fiona, alice2, &qr).await;
    let msg = fiona.get_last_msg().await;
    assert_eq!(msg.text, "You were added by alice@example.org.");
    Ok(())
}
