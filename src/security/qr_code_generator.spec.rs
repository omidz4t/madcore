use testdir::testdir;

use crate::imex::BackupProvider;
use crate::qr::format_backup;
use crate::test_utils::TestContextManager;

use super::*;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_create_qr_svg() -> Result<()> {
    let t = &TestContextManager::new().alice().await;
    let svg = create_qr_svg(t, "this is a test QR code \" < > &").await?;
    assert!(svg.starts_with("<svg"));
    assert!(svg.ends_with("</svg>"));
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_overlay() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let overlay = get_overlay(alice, "hello").await?;
    assert!(matches!(overlay, Overlay::None));

    let overlay = get_overlay(alice, "socks5://127.0.0.1:9050").await?;
    assert!(matches!(overlay, Overlay::Icon(SHIELD_ICON)));

    let provider = BackupProvider::prepare(alice).await?;
    let overlay = get_overlay(alice, &format_backup(&provider.qr())?).await?;
    assert!(matches!(overlay, Overlay::Icon(MULTIDEVICE_ICON)));

    // Own contact QR code
    let qr = securejoin::get_securejoin_qr(alice, None).await?;
    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(
        overlay,
        Overlay::Avatar {
            image: None,
            fallback_letter: 'a',
            ..
        }
    ));

    let file = alice.dir.path().join("avatar.png");
    tokio::fs::write(
        &file,
        include_bytes!("../../assets/test-data/image/avatar64x64.png"),
    )
    .await?;
    alice
        .set_config(Config::Selfavatar, Some(file.to_str().unwrap()))
        .await?;
    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(overlay, Overlay::Avatar { image: Some(_), .. }));

    // Own group QR code
    let chat_id = crate::chat::create_group(alice, "Xyz").await?;
    let qr = securejoin::get_securejoin_qr(alice, Some(chat_id)).await?;
    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(
        overlay,
        Overlay::Avatar {
            fallback_letter: 'X',
            ..
        }
    ));

    // Someone else's contact QR code
    let qr = securejoin::get_securejoin_qr(bob, None).await?;
    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(
        overlay,
        Overlay::Avatar {
            image: None,
            fallback_letter: 'b',
            ..
        }
    ));

    // Someone else's group QR code, group unknown locally
    let chat_id = crate::chat::create_group(bob, "Bob's group").await?;
    let qr = securejoin::get_securejoin_qr(bob, Some(chat_id)).await?;
    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(overlay, Overlay::None));
    Ok(())
}

/// The own contact QR code shows the own avatar, never the "Saved Messages" icon.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_overlay_not_using_saved_messages_icon() -> Result<()> {
    let alice = &TestContextManager::new().alice().await;
    let saved_messages_chat = alice.get_self_chat().await;
    assert!(
        saved_messages_chat
            .get_profile_image(alice)
            .await?
            .is_some()
    );
    let qr = securejoin::get_securejoin_qr(alice, None).await?;

    let overlay = get_overlay(alice, &qr).await?;
    assert!(matches!(
        overlay,
        Overlay::Avatar {
            image: None,
            fallback_letter: 'a',
            ..
        }
    ));

    let file = alice.dir.path().join("avatar.png");
    tokio::fs::write(
        &file,
        include_bytes!("../../assets/test-data/image/avatar64x64.png"),
    )
    .await?;
    alice
        .set_config(Config::Selfavatar, Some(file.to_str().unwrap()))
        .await?;
    let avatar = tokio::fs::read(alice.get_config(Config::Selfavatar).await?.unwrap()).await?;
    let Overlay::Avatar { image, .. } = get_overlay(alice, &qr).await? else {
        panic!("own contact QR code has no avatar");
    };
    assert_eq!(image, Some(avatar));
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_svg_escaping() {
    let svg = inner_generate_secure_join_qr_code(
        "descr123 \" < > &",
        "qr-code-content",
        "#000000",
        None,
        'X',
    )
    .unwrap();
    assert!(svg.contains("descr123 &quot; &lt; &gt; &amp;"))
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_generate_backup_qr() {
    let dir = testdir!();
    let mut tcm = TestContextManager::new();
    let ctx = tcm.alice().await;
    let provider = BackupProvider::prepare(&ctx).await.unwrap();
    let qr = provider.qr();

    println!("{}", format_backup(&qr).unwrap());
    let rendered = generate_backup_qr(&ctx, &qr).await.unwrap();
    tokio::fs::write(dir.join("qr.svg"), &rendered)
        .await
        .unwrap();
    assert_eq!(rendered.get(..4), Some("<svg"));
}
