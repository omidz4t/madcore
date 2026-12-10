use super::*;
use crate::test_utils::TestContextManager;

#[expect(clippy::assertions_on_constants)]
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_quota_thresholds() -> anyhow::Result<()> {
    assert!(0 < QUOTA_WARN_THRESHOLD_PERCENTAGE);
    assert!(QUOTA_WARN_THRESHOLD_PERCENTAGE < QUOTA_ERROR_THRESHOLD_PERCENTAGE);
    assert!(QUOTA_ERROR_THRESHOLD_PERCENTAGE < 100);
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_quota_needs_update() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let t = &tcm.unconfigured().await;
    const TIMEOUT: u64 = 60;
    assert!(t.quota_needs_update(0, TIMEOUT).await);

    *t.quota.write().await = {
        let mut map = BTreeMap::new();
        map.insert(
            0,
            QuotaInfo {
                recent: Ok(Default::default()),
                modified: tools::Time::now() - Duration::from_secs(TIMEOUT + 1),
            },
        );
        map
    };
    assert!(t.quota_needs_update(0, TIMEOUT).await);

    *t.quota.write().await = {
        let mut map = BTreeMap::new();
        map.insert(
            0,
            QuotaInfo {
                recent: Ok(Default::default()),
                modified: tools::Time::now(),
            },
        );
        map
    };
    assert!(!t.quota_needs_update(0, TIMEOUT).await);

    Ok(())
}
