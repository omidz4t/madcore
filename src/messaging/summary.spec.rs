use std::path::PathBuf;

use super::*;
use crate::chat::ChatId;
use crate::param::Param;
use crate::test_utils::TestContext;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_summary_text() {
    let forwarded = true;
    let emoji = true;
    let one_line = 2000;
    let no_forwarded = false;
    let no_emoji = false;
    let multi_line = 0;

    let d = TestContext::new_alice().await;
    let ctx = &d.ctx;
    let chat_id = ChatId::create_for_contact(ctx, ContactId::SELF)
        .await
        .unwrap();
    let some_text = " bla \t\n\tbla\n\t".to_string();

    async fn write_file_to_blobdir(d: &TestContext) -> PathBuf {
        let bytes = &[38, 209, 39, 29]; // Just some random bytes
        let file = d.get_blobdir().join("random_filename_392438");
        tokio::fs::write(&file, bytes).await.unwrap();
        file
    }

    let msg = Message::new_text(some_text.to_string());
    assert_summary_texts(&msg, ctx, "bla bla").await; // for simple text, the type is not added to the summary
    assert_eq!(
        msg.get_summary_text_ext(ctx, forwarded, emoji, multi_line)
            .await,
        "bla \t\n\tbla" // lineends are preserved, but text is still trimmed
    );

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Image);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.jpg"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "📷 Image").await; // file names are not added for images
    assert_eq!(
        msg.get_summary_text_ext(ctx, no_forwarded, no_emoji, one_line)
            .await,
        "Image"
    );

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Image);
    msg.set_text(some_text.to_string());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.jpg"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "📷 bla bla").await; // type is visible by emoji if text is set
    assert_eq!(
        msg.get_summary_text_ext(ctx, no_forwarded, no_emoji, one_line)
            .await,
        "bla bla"
    );
    assert_eq!(
        msg.get_summary_text_ext(ctx, forwarded, emoji, multi_line)
            .await,
        "📷 bla \t\n\tbla"
    );

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Video);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp4"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎥 Video").await; // file names are not added for videos

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Video);
    msg.set_text(some_text.to_string());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp4"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎥 bla bla").await; // type is visible by emoji if text is set

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Gif);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.gif"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "GIF").await; // file names are not added for GIFs

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Gif);
    msg.set_text(some_text.to_string());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.gif"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "GIF \u{2013} bla bla").await; // file names are not added for GIFs

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Sticker);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.png"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "Sticker").await; // file names are not added for stickers

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Voice);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp3"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎤 Voice message").await; // file names are not added for voice messages

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Voice);
    msg.set_text(some_text.clone());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp3"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎤 bla bla").await;

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Audio);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp3"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎵 foo.mp3").await; // file name is added for audio

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::Audio);
    msg.set_text(some_text.clone());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.mp3"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "🎵 foo.mp3 \u{2013} bla bla").await; // file name and text added for audio

    let mut msg = Message::new(Viewtype::File);
    let bytes = include_bytes!("../../assets/test-data/webxdc/with-minimal-manifest.xdc");
    msg.set_file_from_bytes(ctx, "foo.xdc", bytes).unwrap();
    chat_id.set_draft(ctx, Some(&mut msg)).await.unwrap();
    assert_eq!(msg.viewtype, Viewtype::Webxdc);
    assert_summary_texts(&msg, ctx, "📱 nice app!").await;
    msg.set_text(some_text.clone());
    chat_id.set_draft(ctx, Some(&mut msg)).await.unwrap();
    assert_summary_texts(&msg, ctx, "📱 nice app! \u{2013} bla bla").await;

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::File);
    msg.set_file_and_deduplicate(&d, &file, Some("foo.bar"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "📎 foo.bar").await; // file name is added for files

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::File);
    msg.set_text(some_text.clone());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.bar"))
        .unwrap();
    assert_summary_texts(&msg, ctx, "📎 foo.bar \u{2013} bla bla").await; // file name is added for files

    let mut msg = Message::new(Viewtype::Vcard);
    msg.set_file_from_bytes(ctx, "foo.vcf", b"").unwrap();
    chat_id.set_draft(ctx, Some(&mut msg)).await.unwrap();
    // If a vCard can't be parsed, the message becomes `Viewtype::File`.
    assert_eq!(msg.viewtype, Viewtype::File);
    assert_summary_texts(&msg, ctx, "📎 foo.vcf").await;
    msg.set_text(some_text.clone());
    assert_summary_texts(&msg, ctx, "📎 foo.vcf \u{2013} bla bla").await;

    for vt in [Viewtype::Vcard, Viewtype::File] {
        let mut msg = Message::new(vt);
        msg.set_file_from_bytes(
            ctx,
            "alice.vcf",
            b"BEGIN:VCARD\n\
                  VERSION:4.0\n\
                  FN:Alice Wonderland\n\
                  EMAIL;TYPE=work:alice@example.org\n\
                  END:VCARD",
        )
        .unwrap();
        chat_id.set_draft(ctx, Some(&mut msg)).await.unwrap();
        assert_eq!(msg.viewtype, Viewtype::Vcard);
        assert_summary_texts(&msg, ctx, "👤 Alice Wonderland").await;
    }

    // Forwarded
    let mut msg = Message::new_text(some_text.clone());
    msg.param.set_int(Param::Forwarded, 1);
    assert_eq!(msg.get_summary_text(ctx).await, "Forwarded: bla bla"); // for simple text, the type is not added to the summary
    assert_eq!(msg.get_summary_text_without_prefix(ctx).await, "bla bla"); // skipping prefix used for reactions summaries

    let file = write_file_to_blobdir(&d).await;
    let mut msg = Message::new(Viewtype::File);
    msg.set_text(some_text.clone());
    msg.set_file_and_deduplicate(&d, &file, Some("foo.bar"))
        .unwrap();
    msg.param.set_int(Param::Forwarded, 1);
    assert_eq!(
        msg.get_summary_text(ctx).await,
        "Forwarded: 📎 foo.bar \u{2013} bla bla"
    );
    assert_eq!(
        msg.get_summary_text_without_prefix(ctx).await,
        "📎 foo.bar \u{2013} bla bla"
    ); // skipping prefix used for reactions summaries
    assert_eq!(
        msg.get_summary_text_ext(ctx, no_forwarded, no_emoji, one_line)
            .await,
        "foo.bar \u{2013} bla bla"
    );
    assert_eq!(
        msg.get_summary_text_ext(ctx, forwarded, no_emoji, one_line)
            .await,
        "Forwarded: foo.bar \u{2013} bla bla"
    );
    d.assert_warn("Not a valid DeltaChat vCard").await;

    // If nothing else is present, but the message is a reply, we say so. needed for summary of draft
    let mut msg = Message::new_text("".to_string());
    msg.set_quote_text(Some(("blubb".to_string(), true)));
    assert_summary_texts(&msg, ctx, "Reply").await;
    assert_eq!(
        msg.get_summary_text_ext(ctx, no_forwarded, no_emoji, multi_line)
            .await,
        "Reply"
    );

    // If there is nothing, the summary is empty
    let msg = Message::new_text("".to_string());
    assert_summary_texts(&msg, ctx, "").await;
}
