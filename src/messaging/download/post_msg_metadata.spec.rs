use anyhow::Result;
use pretty_assertions::assert_eq;

use crate::{
    message::{Message, Viewtype},
    test_utils::{TestContextManager, create_test_image},
};

use super::PostMsgMetadata;

/// Build from message with file attachment
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_build_from_file_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;

    let mut file_msg = Message::new(Viewtype::File);
    file_msg.set_file_from_bytes(alice, "test.bin", &vec![0u8; 1_000_000])?;
    let post_msg_metadata = PostMsgMetadata::from_msg(alice, &file_msg).await?;
    assert_eq!(
        post_msg_metadata,
        Some(PostMsgMetadata {
            size: 1_000_000,
            viewtype: Viewtype::File,
            filename: "test.bin".to_string(),
            wh: None,
            duration: None,
        })
    );
    Ok(())
}

/// Build from message with image attachment
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_build_from_image_msg() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let mut image_msg = Message::new(Viewtype::Image);

    let (width, height) = (1080, 1920);
    let test_img = create_test_image(width, height)?;
    image_msg.set_file_from_bytes(alice, "vacation.png", &test_img)?;
    // this is usually done while sending,
    // but we don't send it here, so we need to call it ourself
    image_msg.try_calc_and_set_dimensions(alice).await?;
    let post_msg_metadata = PostMsgMetadata::from_msg(alice, &image_msg).await?;
    assert_eq!(
        post_msg_metadata,
        Some(PostMsgMetadata {
            size: 1816098,
            viewtype: Viewtype::Image,
            filename: "vacation.png".to_string(),
            wh: Some((width as i32, height as i32)),
            duration: None,
        })
    );

    Ok(())
}

/// Test that serialisation results in expected format
#[test]
fn test_serialize_to_header() -> Result<()> {
    assert_eq!(
        PostMsgMetadata {
            size: 1_000_000,
            viewtype: Viewtype::File,
            filename: "test.bin".to_string(),
            wh: None,
            duration: None,
        }
        .to_header_value()?,
        "{\"size\":1000000,\"viewtype\":\"File\",\"filename\":\"test.bin\"}"
    );
    assert_eq!(
        PostMsgMetadata {
            size: 5_342_765,
            viewtype: Viewtype::Image,
            filename: "vacation.png".to_string(),
            wh: Some((1080, 1920)),
            duration: None,
        }
        .to_header_value()?,
        "{\"size\":5342765,\"viewtype\":\"Image\",\"filename\":\"vacation.png\",\"wh\":[1080,1920]}"
    );
    assert_eq!(
        PostMsgMetadata {
            size: 5_000,
            viewtype: Viewtype::Audio,
            filename: "audio-DD-MM-YY.ogg".to_string(),
            wh: None,
            duration: Some(152_310),
        }
        .to_header_value()?,
        "{\"size\":5000,\"viewtype\":\"Audio\",\"filename\":\"audio-DD-MM-YY.ogg\",\"duration\":152310}"
    );

    Ok(())
}

/// Test that deserialisation from expected format works
/// This test will become important for compatibility between versions in the future
#[test]
fn test_deserialize_from_header() -> Result<()> {
    assert_eq!(
        serde_json::from_str::<PostMsgMetadata>(
            "{\"size\":1000000,\"viewtype\":\"File\",\"filename\":\"test.bin\",\"wh\":null,\"duration\":null}"
        )?,
        PostMsgMetadata {
            size: 1_000_000,
            viewtype: Viewtype::File,
            filename: "test.bin".to_string(),
            wh: None,
            duration: None,
        }
    );
    assert_eq!(
        serde_json::from_str::<PostMsgMetadata>(
            "{\"size\":5342765,\"viewtype\":\"Image\",\"filename\":\"vacation.png\",\"wh\":[1080,1920]}"
        )?,
        PostMsgMetadata {
            size: 5_342_765,
            viewtype: Viewtype::Image,
            filename: "vacation.png".to_string(),
            wh: Some((1080, 1920)),
            duration: None,
        }
    );
    assert_eq!(
        serde_json::from_str::<PostMsgMetadata>(
            "{\"size\":5000,\"viewtype\":\"Audio\",\"filename\":\"audio-DD-MM-YY.ogg\",\"duration\":152310}"
        )?,
        PostMsgMetadata {
            size: 5_000,
            viewtype: Viewtype::Audio,
            filename: "audio-DD-MM-YY.ogg".to_string(),
            wh: None,
            duration: Some(152_310),
        }
    );

    Ok(())
}
