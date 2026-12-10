use super::*;
use std::time::Duration;

use crate::sql::housekeeping;
use crate::test_utils::TestContext;
use crate::tools::SystemTime;

#[test]
fn test_origin_form() {
    let url = "https://_cm0.localchat/autoconfig?emailaddress=x%40_cm0.localchat"
        .parse()
        .unwrap();
    assert_eq!(
        origin_form(&url),
        "/autoconfig?emailaddress=x%40_cm0.localchat"
    );

    let url = "https://example.org".parse().unwrap();
    assert_eq!(origin_form(&url), "/");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_http_cache() -> Result<()> {
    let t = &TestContext::new().await;

    assert_eq!(http_cache_get(t, "https://webxdc.org/").await?, None);

    let html_response = Response {
        blob: b"<!DOCTYPE html> ...".to_vec(),
        mimetype: Some("text/html".to_string()),
        encoding: None,
    };

    let xdc_response = Response {
        blob: b"PK...".to_vec(),
        mimetype: Some("application/octet-stream".to_string()),
        encoding: None,
    };
    let xdc_editor_url = "https://apps.testrun.org/webxdc-editor-v3.2.0.xdc";
    let xdc_pixel_url = "https://apps.testrun.org/webxdc-pixel-v2.xdc";

    http_cache_put(t, "https://webxdc.org/", &html_response).await?;

    assert_eq!(http_cache_get(t, xdc_editor_url).await?, None);
    assert_eq!(http_cache_get(t, xdc_pixel_url).await?, None);
    assert_eq!(
        http_cache_get(t, "https://webxdc.org/").await?,
        Some((html_response.clone(), false))
    );

    http_cache_put(t, xdc_editor_url, &xdc_response).await?;
    http_cache_put(t, xdc_pixel_url, &xdc_response).await?;
    assert_eq!(
        http_cache_get(t, xdc_editor_url).await?,
        Some((xdc_response.clone(), false))
    );
    assert_eq!(
        http_cache_get(t, xdc_pixel_url).await?,
        Some((xdc_response.clone(), false))
    );

    assert_eq!(
        http_cache_get(t, "https://webxdc.org/").await?,
        Some((html_response.clone(), false))
    );

    // HTML is stale after 1 hour, but .xdc is not.
    SystemTime::shift(Duration::from_secs(3600 + 100));
    assert_eq!(
        http_cache_get(t, "https://webxdc.org/").await?,
        Some((html_response.clone(), true))
    );
    assert_eq!(
        http_cache_get(t, xdc_editor_url).await?,
        Some((xdc_response.clone(), false))
    );

    // Stale cache entry can be renewed
    // even before housekeeping removes old one.
    http_cache_put(t, "https://webxdc.org/", &html_response).await?;
    assert_eq!(
        http_cache_get(t, "https://webxdc.org/").await?,
        Some((html_response.clone(), false))
    );

    // 35 days later pixel .xdc expires because we did not request it for 35 days and 1 hour.
    // But editor is still there because we did not request it for just 35 days.
    // We have not renewed the editor however, so it becomes stale.
    SystemTime::shift(Duration::from_secs(3600 * 24 * 35 - 100));

    // Run housekeeping to test that it does not delete the blob too early.
    housekeeping(t).await?;

    assert_eq!(
        http_cache_get(t, xdc_editor_url).await?,
        Some((xdc_response.clone(), true))
    );
    assert_eq!(http_cache_get(t, xdc_pixel_url).await?, None);

    // If we get the blob the second time quickly, it shouldn't be stale because it's supposed
    // that we've already run a revalidation task which will update the blob soon.
    assert_eq!(
        http_cache_get(t, xdc_editor_url).await?,
        Some((xdc_response.clone(), false))
    );
    // But if the revalidation task hasn't succeeded after some time, the blob is stale again
    // even if we continue to get it frequently.
    for i in (0..100).rev() {
        SystemTime::shift(Duration::from_secs(6));
        if let Some((_, true)) = http_cache_get(t, xdc_editor_url).await? {
            break;
        }
        assert!(i > 0);
    }

    // Test that if the file is accidentally removed from the blobdir,
    // there is no error when trying to load the cache entry.
    for entry in std::fs::read_dir(t.get_blobdir())? {
        let entry = entry.unwrap();
        let path = entry.path();
        std::fs::remove_file(path).expect("Failed to remove blob");
    }

    assert_eq!(
        http_cache_get(t, xdc_editor_url)
            .await
            .context("Failed to get no cache response")?,
        None
    );

    t.assert_warn("os error 2").await;
    Ok(())
}
