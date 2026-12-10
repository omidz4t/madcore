use super::*;
use crate::chat::Chat;
use crate::test_utils;
use crate::test_utils::TestContextManager;
use crate::tools::time;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_params_update_timestamp() -> Result<()> {
    let mut params = Params::new();
    let ts = time();

    assert!(params.update_timestamp(Param::LastSubject, ts));
    assert!(params.update_timestamp(Param::LastSubject, ts)); // same timestamp -> update
    assert!(params.update_timestamp(Param::LastSubject, ts + 10));
    assert!(!params.update_timestamp(Param::LastSubject, ts)); // `ts` is now too old
    assert!(!params.update_timestamp(Param::LastSubject, 0));
    assert_eq!(params.get_i64(Param::LastSubject).unwrap(), ts + 10);

    assert!(params.update_timestamp(Param::GroupNameTimestamp, 0)); // stay unset -> update ...
    assert!(params.update_timestamp(Param::GroupNameTimestamp, 0)); // ... also on multiple calls
    assert_eq!(params.get_i64(Param::GroupNameTimestamp).unwrap(), 0);

    assert!(!params.update_timestamp(Param::AvatarTimestamp, -1));
    assert_eq!(params.get_i64(Param::AvatarTimestamp), None);

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_out_of_order_subject() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    test_utils::receive_encrypted_imf(
        alice,
        bob,
        b"From: Bob Authname <bob@example.net>\r\n\
              To: alice@example.org\r\n\
              Subject: updated subject\r\n\
              Message-ID: <msg2@example.org>\r\n\
              Chat-Version: 1.0\r\n\
              Date: Sun, 22 Mar 2021 23:37:57 +0000\r\n\
              \r\n\
              second message\r\n",
    )
    .await?;
    test_utils::receive_encrypted_imf(
        alice,
        bob,
        b"From: Bob Authname <bob@example.net>\r\n\
              To: alice@example.org\r\n\
              Subject: original subject\r\n\
              Message-ID: <msg1@example.org>\r\n\
              Chat-Version: 1.0\r\n\
              Date: Sun, 22 Mar 2021 22:37:57 +0000\r\n\
              \r\n\
              first message\r\n",
    )
    .await?;

    let msg = alice.get_last_msg().await;
    let chat = Chat::load_from_db(alice, msg.chat_id).await?;
    assert_eq!(
        chat.param.get(Param::LastSubject).unwrap(),
        "updated subject"
    );

    Ok(())
}
