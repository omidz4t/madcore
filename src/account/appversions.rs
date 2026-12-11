//! Get version information of clients (`DCP-0024 §4.2`).
//!
//! Used by clients to inform about updates.
//! The version information comes in via IMAP METADATA,
//! (as JSON) and is parsed to `AppVersionInfo`.
use crate::accounts::Accounts;
use crate::log::warn;
use anyhow::Result;
use serde::Deserialize;

/// Version information of clients as used on the wire.
#[derive(Debug, Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct AppVersionInfo {
    /// Array of clients with version information.
    clients: Vec<AppClient>,
}

/// Version information of a single client, eg. "deltachat" or "ubuntutouch".
#[derive(Debug, Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct AppClient {
    /// ID how the client identifies itself, eg. "deltachat" or "ubuntutouch"
    client_id: String,

    /// Array of sources for that client.
    sources: Vec<AppSource>,
}

/// Version information of a single source of a client, eg. "gplay" or "fdroid".
#[derive(Debug, Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct AppSource {
    /// ID how the client identifies a source, eg. "gplay" or "fdroid"
    source_id: String,

    /// Always increasing version number.
    pub version_integer: u32,

    /// Any version string.
    pub version_string: String,

    /// Where to download that version.
    pub download_url: String,
}

/// Sanitize version string for safe display/use by UIs.
///
/// Replaces untypical characters by `-`
/// and truncates to at most 16 characters.
/// This is to avoid to inject long text, unexpected content, formatting, homoglyphs.
///
/// Note, that UI should still take care to not linkify versions numbers -
/// they may still look like phone numbers or IP-addresses.
fn sanitize_version_string(version_string: &str) -> String {
    version_string
        .trim()
        .to_lowercase()
        .replace(|c: char| !c.is_ascii_alphanumeric() && c != '.', "-")
        .chars()
        .take(16)
        .collect()
}

/// Get version information of a specific client and source.
///
/// Iterates over all accounts and all transports,
/// checking version information set by IMAP METADATA,
/// and returns the source with the highest `version_integer`.
///
/// If no matching version information is available at all, `None` is returned.
pub async fn get_app_version(
    accounts: &Accounts,
    client_id: &str,
    source_id: &str,
) -> Result<Option<AppSource>> {
    let mut best: Option<AppSource> = None;

    for account_id in accounts.get_all() {
        let Some(context) = accounts.get_account(account_id) else {
            continue;
        };
        for metadata in context.metadata.read().await.values() {
            let Some(json) = &metadata.app_versions else {
                continue;
            };
            let app_versions: AppVersionInfo = match serde_json::from_str(json) {
                Ok(app_versions) => app_versions,
                Err(err) => {
                    warn!(context, "Failed to parse appversions: {err:#}.");
                    continue;
                }
            };
            let candidate = app_versions
                .clients
                .into_iter()
                .find(|c| c.client_id == client_id)
                .and_then(|c| c.sources.into_iter().find(|s| s.source_id == source_id));

            if let Some(mut candidate) = candidate
                && best
                    .as_ref()
                    .is_none_or(|b| candidate.version_integer > b.version_integer)
            {
                candidate.version_string = sanitize_version_string(&candidate.version_string);
                if candidate.version_string.is_empty() {
                    warn!(context, "version_string missing.");
                    continue;
                }
                best = Some(candidate);
            }
        }
    }

    Ok(best)
}

#[cfg(test)]
#[path = "appversions.spec.rs"]
mod tests;
