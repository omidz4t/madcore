use num_traits::FromPrimitive;

use super::*;
use crate::chat::send_msg;
use crate::test_utils::TestContextManager;

#[test]
fn test_downloadstate_values() {
    // values may be written to disk and must not change
    assert_eq!(DownloadState::Done, DownloadState::default());
    assert_eq!(DownloadState::Done, DownloadState::from_i32(0).unwrap());
    assert_eq!(
        DownloadState::Available,
        DownloadState::from_i32(10).unwrap()
    );
    assert_eq!(DownloadState::Failure, DownloadState::from_i32(20).unwrap());
    assert_eq!(
        DownloadState::InProgress,
        DownloadState::from_i32(1000).unwrap()
    );
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_update_download_state() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let chat_id = t.create_chat_id(bob).await;

    let mut msg = Message::new_text("Hi Bob".to_owned());
    let msg_id = send_msg(t, chat_id, &mut msg).await?;
    let msg = Message::load_from_db(t, msg_id).await?;
    assert_eq!(msg.download_state(), DownloadState::Done);

    for s in &[
        DownloadState::Available,
        DownloadState::InProgress,
        DownloadState::Failure,
        DownloadState::Done,
        DownloadState::Done,
    ] {
        msg_id.update_download_state(t, *s).await?;
        let msg = Message::load_from_db(t, msg_id).await?;
        assert_eq!(msg.download_state(), *s);
    }
    t.sql
        .execute("DELETE FROM msgs WHERE id=?", (msg_id,))
        .await?;
    // Nothing to do is ok.
    msg_id.update_download_state(t, DownloadState::Done).await?;

    Ok(())
}
