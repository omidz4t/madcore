use std::time::Duration;

use tokio::task;

use super::*;
use crate::config::Config;
use crate::test_utils::{TestContext, TestContextManager, alice_keypair};

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_export_public_key_to_asc_file() {
    let context = TestContext::new().await;
    let key = alice_keypair().to_public_key();
    let blobdir = Path::new("$BLOBDIR");
    let filename = export_key_to_asc_file(&context.ctx, blobdir, None, &key)
        .await
        .unwrap();
    assert!(filename.starts_with("public-key-default-"));
    assert!(filename.ends_with(".asc"));
    let blobdir = context.ctx.get_blobdir().to_str().unwrap();
    let filename = format!("{blobdir}/{filename}");
    let bytes = tokio::fs::read(&filename).await.unwrap();

    assert_eq!(bytes, key.to_asc().into_bytes());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_import_private_key_exported_to_asc_file() {
    let context = TestContext::new().await;
    let key = alice_keypair();
    let blobdir = Path::new("$BLOBDIR");
    let filename = export_key_to_asc_file(&context.ctx, blobdir, None, &key)
        .await
        .unwrap();
    let fingerprint = filename
        .strip_prefix("private-key-default-")
        .unwrap()
        .strip_suffix(".asc")
        .unwrap();
    assert_eq!(fingerprint, key.dc_fingerprint().hex());
    let blobdir = context.ctx.get_blobdir().to_str().unwrap();
    let filename = format!("{blobdir}/{filename}");
    let bytes = tokio::fs::read(&filename).await.unwrap();

    assert_eq!(bytes, key.to_asc().into_bytes());

    let alice = &TestContext::new().await;
    if let Err(err) = imex(alice, ImexMode::ImportSelfKeys, Path::new(&filename), None).await {
        panic!("got error on import: {err:#}");
    }
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_export_and_import_key_from_dir() {
    let export_dir = tempfile::tempdir().unwrap();

    let context = TestContext::new_alice().await;
    if let Err(err) = imex(
        &context.ctx,
        ImexMode::ExportSelfKeys,
        export_dir.path(),
        None,
    )
    .await
    {
        panic!("got error on export: {err:#}");
    }

    let context2 = TestContext::new().await;
    if let Err(err) = imex(
        &context2.ctx,
        ImexMode::ImportSelfKeys,
        export_dir.path(),
        None,
    )
    .await
    {
        panic!("got error on import: {err:#}");
    }
    context2.assert_warn("Failed to import secret key").await;
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_import_second_key() -> Result<()> {
    let alice = &TestContext::new_alice().await;
    let chat = alice.create_chat(alice).await;
    let sent = alice.send_text(chat.id, "Encrypted with old key").await;
    let export_dir = tempfile::tempdir()?;

    let alice = &TestContext::new().await;
    alice.configure_addr("alice@example.org").await;
    imex(alice, ImexMode::ExportSelfKeys, export_dir.path(), None).await?;

    let alice = &TestContext::new_alice().await;
    let old_key = key::load_self_secret_key(alice).await?;

    assert!(
        imex(alice, ImexMode::ImportSelfKeys, export_dir.path(), None)
            .await
            .is_err()
    );

    // Importing a second key is not allowed anymore,
    // even as a non-default key.
    assert_eq!(key::load_self_secret_key(alice).await?, old_key);
    assert_eq!(key::load_self_secret_keyring(alice).await?, vec![old_key]);

    let msg = alice.recv_msg(&sent).await;
    assert!(msg.get_showpadlock());
    assert_eq!(msg.chat_id, alice.get_self_chat().await.id);
    assert_eq!(msg.get_text(), "Encrypted with old key");

    alice
        .assert_warns_or_errors(&[
            "rPGP error: unexpected block type: PGP PUBLIC KEY BLOCK",
            "UNIQUE constraint failed",
            "IMEX failed to complete",
            "No private keys found in",
        ])
        .await;

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_export_and_import_backup() -> Result<()> {
    let backup_dir = tempfile::tempdir().unwrap();

    let context1 = TestContext::new_alice().await;
    assert!(context1.is_configured().await?);

    let context2 = TestContext::new().await;
    assert!(!context2.is_configured().await?);
    assert!(has_backup(&context2, backup_dir.path()).await.is_err());

    // export from context1
    assert!(
        imex(&context1, ImexMode::ExportBackup, backup_dir.path(), None)
            .await
            .is_ok()
    );
    let _event = context1
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(1000)))
        .await;

    // import to context2
    let backup = has_backup(&context2, backup_dir.path()).await?;

    // Import of unencrypted backup with incorrect "foobar" backup passphrase fails.
    assert!(
        imex(
            &context2,
            ImexMode::ImportBackup,
            backup.as_ref(),
            Some("foobar".to_string())
        )
        .await
        .is_err()
    );
    context2.assert_error("file is not a database").await;
    context2.assert_warn("IMEX failed to complete").await;

    assert!(
        imex(&context2, ImexMode::ImportBackup, backup.as_ref(), None)
            .await
            .is_ok()
    );
    let _event = context2
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(1000)))
        .await;

    assert!(context2.is_configured().await?);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_export_import_chatmail_backup() -> Result<()> {
    let backup_dir = tempfile::tempdir().unwrap();

    let context1 = &TestContext::new_alice().await;

    // `bcc_self` is enabled by default for test contexts. Unset it.
    context1.set_config(Config::BccSelf, None).await?;

    // Check that the settings are displayed correctly.
    assert_eq!(
        context1.get_config(Config::BccSelf).await?,
        Some("0".to_string())
    );

    assert_eq!(context1.get_config_bool(Config::IsMuted).await?, false);
    context1.set_config_bool(Config::IsMuted, true).await?;
    assert_eq!(context1.get_config_bool(Config::IsMuted).await?, true);

    imex(context1, ImexMode::ExportBackup, backup_dir.path(), None).await?;
    let _event = context1
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(1000)))
        .await;

    let context2 = &TestContext::new().await;
    let backup = has_backup(context2, backup_dir.path()).await?;
    imex(context2, ImexMode::ImportBackup, backup.as_ref(), None).await?;
    let _event = context2
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(1000)))
        .await;
    assert!(context2.is_configured().await?);
    for ctx in [context1, context2] {
        // BccSelf should be enabled automatically when exporting a backup
        assert_eq!(ctx.get_config_bool(Config::BccSelf).await?, true);
        assert_eq!(ctx.get_config_bool(Config::IsMuted).await?, true);
    }
    Ok(())
}

/// Tests that [`crate::qr::DCBACKUP_VERSION`] is checked correctly.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_import_backup_fails_because_of_dcbackup_version() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let context1 = tcm.alice().await;
    let context2 = tcm.unconfigured().await;

    assert!(context1.is_configured().await?);
    assert!(!context2.is_configured().await?);

    let backup_dir = tempfile::tempdir().unwrap();

    tcm.section("export from context1");
    assert!(
        imex(&context1, ImexMode::ExportBackup, backup_dir.path(), None)
            .await
            .is_ok()
    );
    let _event = context1
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(1000)))
        .await;
    let backup = has_backup(&context2, backup_dir.path()).await?;
    let modified_backup = backup_dir.path().join("modified_backup.tar");

    tcm.section("Change backup_version to be higher than DCBACKUP_VERSION");
    {
        let unpack_dir = tempfile::tempdir().unwrap();
        let mut ar = Archive::new(File::open(&backup).await?);
        ar.unpack(&unpack_dir).await?;

        let sql = sql::Sql::new(unpack_dir.path().join(DBFILE_BACKUP_NAME));
        sql.open(&context2, "".to_string()).await?;
        assert_eq!(
            sql.get_raw_config_int("backup_version").await?.unwrap(),
            DCBACKUP_VERSION
        );
        sql.set_raw_config_int("backup_version", DCBACKUP_VERSION + 1)
            .await?;
        sql.close().await;

        let modified_backup_file = File::create(&modified_backup).await?;
        let mut builder = tokio_tar::Builder::new(modified_backup_file);
        builder.append_dir_all("", unpack_dir.path()).await?;
        builder.finish().await?;
    }

    tcm.section("import to context2");
    let err = imex(&context2, ImexMode::ImportBackup, &modified_backup, None)
        .await
        .unwrap_err();
    assert!(err.to_string().starts_with(
        "This profile is from a newer version of Delta Chat. Please update Delta Chat and try again"
    ));

    // Some UIs show the error from the event to the user.
    // Therefore, it must also be a user-facing string, rather than some technical info:
    context2.assert_error("This profile is from a newer version of Delta Chat. Please update Delta Chat and try again").await;

    context2.assert_warn("IMEX failed to complete").await;

    context2
        .evtracker
        .get_matching(|evt| matches!(evt, EventType::ImexProgress(0)))
        .await;

    assert!(!context2.is_configured().await?);

    Ok(())
}

/// This is a regression test for
/// https://github.com/deltachat/deltachat-android/issues/2263
/// where the config cache wasn't reset properly after a backup.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_import_backup_reset_config_cache() -> Result<()> {
    let backup_dir = tempfile::tempdir()?;
    let context1 = TestContext::new_alice().await;
    let context2 = TestContext::new().await;
    assert!(!context2.is_configured().await?);

    // export from context1
    imex(&context1, ImexMode::ExportBackup, backup_dir.path(), None).await?;

    // import to context2
    let backup = has_backup(&context2, backup_dir.path()).await?;
    let context2_cloned = context2.clone();
    let handle = task::spawn(async move {
        imex(
            &context2_cloned,
            ImexMode::ImportBackup,
            backup.as_ref(),
            None,
        )
        .await
        .unwrap();
    });

    while !handle.is_finished() {
        // The database is still unconfigured;
        // fill the config cache with the old value.
        context2.is_configured().await.ok();
        tokio::time::sleep(Duration::from_micros(1)).await;
    }

    // Assert that the config cache has the new value now.
    assert!(context2.is_configured().await?);

    Ok(())
}

/// Tests importing a backup from Delta Chat 1.30.3 for Android (core v1.86.0).
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_import_ancient_backup() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let context = &tcm.unconfigured().await;

    let backup_path = Path::new("assets/test-data/core-1.86.0-backup.tar");
    imex(context, ImexMode::ImportBackup, backup_path, None).await?;

    Ok(())
}
