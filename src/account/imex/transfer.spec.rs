use std::time::Duration;

use crate::chat::{ChatId, ChatItem, get_chat_msgs, send_msg};
use crate::contact::ContactId;
use crate::message::{Viewtype, delete_msgs};
use crate::sql::housekeeping;
use crate::test_utils::TestContextManager;
use crate::tools::SystemTime;

use super::*;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_send_receive() -> Result<()> {
    let mut tcm = TestContextManager::new();

    // Create first device.
    let ctx0 = tcm.alice().await;

    // Write a message in the self chat
    let self_chat = ctx0.get_self_chat().await;
    let mut msg = Message::new_text("hi there".to_string());
    send_msg(&ctx0, self_chat.id, &mut msg).await.unwrap();

    // Send an attachment in the self chat
    let file = ctx0.get_blobdir().join("hello.txt");
    fs::write(&file, "i am attachment").await.unwrap();
    let mut msg = Message::new(Viewtype::File);
    msg.set_file_and_deduplicate(&ctx0, &file, Some("hello.txt"))
        .unwrap();
    send_msg(&ctx0, self_chat.id, &mut msg).await.unwrap();

    // Prepare to transfer backup.
    let provider = BackupProvider::prepare(&ctx0).await.unwrap();

    // Set up second device.
    let ctx1 = tcm.unconfigured().await;
    get_backup(&ctx1, provider.qr()).await.unwrap();

    // Make sure the provider finishes without an error.
    tokio::time::timeout(Duration::from_secs(30), provider)
        .await
        .expect("timed out")
        .expect("error in provider");

    // Check that we have the self message.
    let self_chat = ctx1.get_self_chat().await;
    let msgs = get_chat_msgs(&ctx1, self_chat.id).await.unwrap();
    assert_eq!(msgs.len(), 2);
    let ChatItem::Message { msg_id } = msgs.first().unwrap() else {
        panic!("wrong chat item");
    };
    let msg = Message::load_from_db(&ctx1, *msg_id).await.unwrap();
    let text = msg.get_text();
    assert_eq!(text, "hi there");
    let ChatItem::Message { msg_id } = msgs.get(1).unwrap() else {
        panic!("wrong chat item");
    };
    let msg = Message::load_from_db(&ctx1, *msg_id).await.unwrap();

    let path = msg.get_file(&ctx1).unwrap();
    assert_eq!(
        // That's the hash of the file:
        path.with_file_name("ac1d2d284757656a8d41dc40aae4136.txt"),
        path
    );
    assert_eq!("hello.txt", msg.get_filename().unwrap());
    let text = fs::read_to_string(&path).await.unwrap();
    assert_eq!(text, "i am attachment");

    let path = path.with_file_name("saved.txt");
    msg.save_file(&ctx1, &path).await.unwrap();
    let text = fs::read_to_string(&path).await.unwrap();
    assert_eq!(text, "i am attachment");
    assert!(msg.save_file(&ctx1, &path).await.is_err());

    // Check that both received the ImexProgress events.
    for ctx in [&ctx0, &ctx1] {
        ctx.evtracker
            .get_matching(|ev| matches!(ev, EventType::ImexProgress(1)))
            .await;
        ctx.evtracker
            .get_matching(|ev| matches!(ev, EventType::ImexProgress(1000)))
            .await;
    }

    // When deleting the backup transfer message on the sending device,
    // it is re-added once on housekeeping,
    // but not within the first hour after the transfer.
    let device_chat_id = ChatId::get_for_contact(&ctx0, ContactId::DEVICE).await?;
    let original_msg = ctx0.get_last_msg_in(device_chat_id).await;
    assert_eq!(original_msg.text, backup_transfer_msg_body(&ctx0));
    delete_msgs(&ctx0, &[original_msg.id]).await?;
    housekeeping(&ctx0).await?;
    assert!(get_chat_msgs(&ctx0, device_chat_id).await?.is_empty()); // re-adding not done in first hour

    SystemTime::shift(Duration::from_secs(60 * 60));
    housekeeping(&ctx0).await?;
    let readded_msg = ctx0.get_last_msg_in(device_chat_id).await;
    assert_ne!(readded_msg.id, original_msg.id);
    assert_eq!(readded_msg.get_text(), original_msg.get_text());
    assert_eq!(readded_msg.get_timestamp(), original_msg.get_timestamp());
    assert!(readded_msg.get_sort_timestamp() > original_msg.get_sort_timestamp());

    delete_msgs(&ctx0, &[readded_msg.id]).await?;
    housekeeping(&ctx0).await?;
    let device_msgs = get_chat_msgs(&ctx0, device_chat_id).await?;
    assert!(device_msgs.is_empty()); // re-adding is done only once

    Ok(())
}

/// Tests that trying to accidentally overwrite a profile
/// that is in use will fail.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_cant_overwrite_profile_in_use() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let ctx0 = &tcm.alice().await;
    let ctx1 = &tcm.bob().await;

    // Prepare to transfer backup.
    let provider = BackupProvider::prepare(ctx0).await?;

    // Try to overwrite an existing profile.
    let err = get_backup(ctx1, provider.qr()).await.unwrap_err();
    assert!(format!("{err:#}").contains("Cannot import backups to accounts in use"));
    ctx1.assert_error("Cannot import backups to accounts in use")
        .await;

    // ctx0 is supposed to also finish, and emit an error:
    provider.await.unwrap();
    ctx0.evtracker
        .get_matching(|e| matches!(e, EventType::Error(_)))
        .await;
    ctx0.assert_error("Error while handling backup connection")
        .await;

    assert_eq!(ctx1.get_primary_self_addr().await?, "bob@example.net");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_drop_provider() {
    let mut tcm = TestContextManager::new();
    let ctx = tcm.alice().await;

    let provider = BackupProvider::prepare(&ctx).await.unwrap();
    drop(provider);
    ctx.evtracker
        .get_matching(|ev| matches!(ev, EventType::ImexProgress(0)))
        .await;
}
