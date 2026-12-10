use crate::config::Config;
use crate::context::Context;
use crate::message;
use crate::message::{Message, Viewtype};
use crate::test_utils::TestContext;
use anyhow::Result;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_default_integrations_are_single_device() -> Result<()> {
    let t = TestContext::new_alice().await;
    t.set_config_bool(Config::BccSelf, false).await?;

    let bytes = include_bytes!("../../../assets/test-data/webxdc/minimal.xdc");
    let file = t.get_blobdir().join("maps.xdc");
    tokio::fs::write(&file, bytes).await.unwrap();
    t.set_webxdc_integration(file.to_str().unwrap()).await?;

    // default integrations are shipped with the apps and should not be sent over the wire
    let sent = t.pop_sent_msg_opt().await;
    assert!(sent.is_none());

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_overwrite_default_integration() -> Result<()> {
    let t = TestContext::new_alice().await;
    let self_chat = &t.get_self_chat().await;
    assert!(t.init_webxdc_integration(None).await?.is_none());

    async fn assert_integration(t: &Context, name: &str) -> Result<()> {
        let integration_id = t.init_webxdc_integration(None).await?.unwrap();
        let integration = Message::load_from_db(t, integration_id).await?;
        let integration_info = integration.get_webxdc_info(t).await?;
        assert_eq!(integration_info.name, name);
        Ok(())
    }

    // set default integration
    let bytes = include_bytes!("../../../assets/test-data/webxdc/with-manifest-and-png-icon.xdc");
    let file = t.get_blobdir().join("maps.xdc");
    tokio::fs::write(&file, bytes).await.unwrap();
    t.set_webxdc_integration(file.to_str().unwrap()).await?;
    assert_integration(&t, "with some icon").await?;

    // send a maps.xdc with insufficient manifest
    let mut msg = Message::new(Viewtype::Webxdc);
    msg.set_file_from_bytes(
        &t,
        "mapstest.xdc",
        include_bytes!("../../../assets/test-data/webxdc/mapstest-integration-unset.xdc"),
    )?;
    t.send_msg(self_chat.id, &mut msg).await;
    assert_integration(&t, "with some icon").await?; // still the default integration

    // send a maps.xdc with manifest including the line `request_integration = "map"`
    let mut msg = Message::new(Viewtype::Webxdc);
    msg.set_file_from_bytes(
        &t,
        "mapstest.xdc",
        include_bytes!("../../../assets/test-data/webxdc/mapstest-integration-set.xdc"),
    )?;
    let sent = t.send_msg(self_chat.id, &mut msg).await;
    let info = msg.get_webxdc_info(&t).await?;
    assert!(info.summary.contains("Used as map"));
    assert_integration(&t, "Maps Test 2").await?;

    // when maps.xdc is received on another device, the integration is not accepted (needs to be forwarded again)
    let t2 = TestContext::new_alice().await;
    let msg2 = t2.recv_msg(&sent).await;
    let info = msg2.get_webxdc_info(&t2).await?;
    assert!(info.summary.contains("To use as map,"));
    assert!(t2.init_webxdc_integration(None).await?.is_none());

    // deleting maps.xdc removes the user's integration - the UI will go back to default calling set_webxdc_integration() then
    message::delete_msgs(&t, &[msg.id]).await?;
    assert!(t.init_webxdc_integration(None).await?.is_none());

    Ok(())
}
