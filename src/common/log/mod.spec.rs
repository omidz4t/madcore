use super::*;

use anyhow::Result;

use crate::test_utils::TestContext;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_get_last_error() -> Result<()> {
    let t = TestContext::new().await;

    assert_eq!(t.get_last_error(), "");

    error!(t, "foo-error");
    t.assert_error("foo-error").await;
    assert_eq!(t.get_last_error(), "foo-error");

    warn!(t, "foo-warning");
    t.assert_warn("foo-warning").await;
    assert_eq!(t.get_last_error(), "foo-error");

    info!(t, "foo-info");
    assert_eq!(t.get_last_error(), "foo-error");

    error!(t, "bar-error");
    error!(t, "baz-error");
    t.assert_error("bar-error").await;
    t.assert_error("baz-error").await;
    assert_eq!(t.get_last_error(), "baz-error");

    Ok(())
}
