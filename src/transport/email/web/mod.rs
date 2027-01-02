//! WebIMAP and WebSMTP mail access over HTTPS.

pub(crate) mod imap;

use anyhow::{Context as _, Result, ensure};
use bytes::Bytes;
use hyper::{HeaderMap, Method, StatusCode, header::HeaderValue};
use serde::Deserialize;
use serde::de::DeserializeOwned;
use serde_json::{Value, json};
use url::Url;

use crate::context::Context;
use crate::net::http::request_https;
use crate::transport::ConnectionCandidate;

#[derive(Clone)]
pub(crate) struct WebMail {
    context: Context,
    origin: Url,
    headers: HeaderMap,
    strict_tls: bool,
}

impl std::fmt::Debug for WebMail {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        formatter.debug_struct("WebMail").finish_non_exhaustive()
    }
}

#[derive(Deserialize)]
struct Mailbox {
    name: String,
}

#[derive(Deserialize)]
struct Summary {
    uid: u32,
    seq_num: u32,
    size: u32,
    #[serde(default)]
    flags: Vec<String>,
}

#[derive(Deserialize)]
struct Detail {
    uid: u32,
    body: String,
}

impl WebMail {
    pub(crate) fn new(
        context: &Context,
        candidate: &ConnectionCandidate,
        user: &str,
        password: &str,
        strict_tls: bool,
    ) -> Result<Self> {
        let mut origin = Url::parse("https://localhost")?;
        ensure!(
            !candidate.host.is_empty() && !candidate.host.contains(['/', '\\', '?', '#', '@', '%']),
            "Expected a host name or IP address for the HTTPS relay"
        );
        let host = if candidate.host.parse::<std::net::Ipv6Addr>().is_ok() {
            format!("[{}]", candidate.host)
        } else {
            candidate.host.clone()
        };
        ensure!(
            candidate.port != 0 && (!host.contains(':') || host.starts_with('[')),
            "Specify the HTTPS relay port separately from the host"
        );
        origin
            .set_host(Some(&host))
            .context("Invalid HTTPS relay host")?;
        origin
            .set_port(Some(candidate.port))
            .map_err(|()| anyhow::anyhow!("Invalid HTTPS relay port"))?;

        let mut address = HeaderValue::from_str(user).context("Invalid Web mail username")?;
        let mut secret = HeaderValue::from_str(password).context("Invalid Web mail password")?;
        address.set_sensitive(true);
        secret.set_sensitive(true);
        let mut headers = HeaderMap::new();
        headers.insert("x-email", address);
        headers.insert("x-password", secret);

        Ok(Self {
            context: context.clone(),
            origin,
            headers,
            strict_tls,
        })
    }

    async fn request(
        &self,
        method: Method,
        path: &str,
        query: &[(&str, &str)],
        body: Option<Value>,
    ) -> Result<(StatusCode, Bytes)> {
        let mut url = self.origin.clone();
        url.set_path(path);
        if !query.is_empty() {
            url.query_pairs_mut().extend_pairs(query);
        }
        let mut headers = self.headers.clone();
        let body = if let Some(value) = body {
            headers.insert(
                hyper::header::CONTENT_TYPE,
                HeaderValue::from_static("application/json"),
            );
            Bytes::from(serde_json::to_vec(&value)?)
        } else {
            Bytes::new()
        };

        request_https(&self.context, &url, method, headers, body, self.strict_tls)
            .await
            .with_context(|| format!("HTTPS relay request failed for {path}"))
    }

    async fn get<T: DeserializeOwned>(&self, path: &str, query: &[(&str, &str)]) -> Result<T> {
        let (status, body) = self.request(Method::GET, path, query, None).await?;
        ensure!(
            status == StatusCode::OK,
            "WebIMAP returned HTTP {status} for {path}"
        );
        serde_json::from_slice(&body)
            .with_context(|| format!("Invalid WebIMAP response for {path}"))
    }

    async fn check_inbox(&self) -> Result<()> {
        let mailboxes: Vec<Mailbox> = self.get("/webimap/mailboxes", &[]).await?;
        ensure!(
            mailboxes
                .iter()
                .any(|mailbox| mailbox.name.eq_ignore_ascii_case("INBOX")),
            "WebIMAP did not list INBOX"
        );
        Ok(())
    }

    async fn messages(&self, since: u32, wait: u8) -> Result<Vec<Summary>> {
        let mut messages: Vec<Summary> = self
            .get(
                "/webimap/messages",
                &[
                    ("mailbox", "INBOX"),
                    ("since_uid", &since.to_string()),
                    ("wait", &wait.to_string()),
                ],
            )
            .await?;
        messages.sort_unstable_by_key(|message| message.uid);
        Ok(messages)
    }

    async fn fetch(&self, uid: u32) -> Result<Option<String>> {
        let (status, body) = self
            .request(
                Method::GET,
                &format!("/webimap/message/{uid}"),
                &[("mailbox", "INBOX")],
                None,
            )
            .await?;
        if status == StatusCode::NOT_FOUND {
            // Another client can delete a message between list and fetch.
            self.check_inbox().await?;
            return Ok(None);
        }
        ensure!(
            status == StatusCode::OK,
            "WebIMAP fetch returned HTTP {status}"
        );
        let detail: Detail =
            serde_json::from_slice(&body).context("Invalid WebIMAP message detail")?;
        ensure!(
            detail.uid == uid,
            "WebIMAP returned an unexpected message UID"
        );
        Ok(Some(detail.body))
    }

    async fn store_seen(&self, uid: u32) -> Result<()> {
        let (status, _) = self
            .request(
                Method::POST,
                "/webimap/message/flags",
                &[],
                Some(json!({"mailbox": "INBOX", "uid": uid, "flags": ["\\Seen"], "op": "add"})),
            )
            .await?;
        ensure!(
            status == StatusCode::OK,
            "WebIMAP flag update returned HTTP {status}"
        );
        Ok(())
    }

    async fn delete(&self, uid: u32) -> Result<()> {
        let (status, body) = self
            .request(
                Method::DELETE,
                &format!("/webimap/messages/INBOX/{uid}"),
                &[],
                None,
            )
            .await?;
        if status == StatusCode::NOT_FOUND
            && serde_json::from_slice::<Value>(&body).is_ok_and(|value| {
                value.get("error").and_then(Value::as_str) == Some("message not found")
            })
        {
            return Ok(());
        }
        ensure!(
            status == StatusCode::OK,
            "WebIMAP delete returned HTTP {status}"
        );
        Ok(())
    }

    pub(crate) async fn probe_submission(&self, from: &str) -> Result<()> {
        let (status, body) = self
            .request(
                Method::POST,
                "/websmtp/send",
                &[],
                Some(json!({"from": from, "to": [], "body": ""})),
            )
            .await?;
        let response = serde_json::from_slice::<Value>(&body).unwrap_or_default();
        ensure!(
            status == StatusCode::BAD_REQUEST
                && response.get("error").and_then(Value::as_str) == Some("missing recipients"),
            "WebSMTP authentication probe failed (HTTP {status})"
        );
        Ok(())
    }

    pub(crate) async fn submit(
        &self,
        from: &str,
        to: Vec<String>,
        mime: &str,
    ) -> Result<(), SubmitError> {
        let (status, body) = self
            .request(
                Method::POST,
                "/websmtp/send",
                &[],
                Some(json!({"from": from, "to": to, "body": mime})),
            )
            .await
            .map_err(SubmitError::Retry)?;
        if matches!(
            status,
            StatusCode::BAD_REQUEST
                | StatusCode::FORBIDDEN
                | StatusCode::PAYLOAD_TOO_LARGE
                | StatusCode::UNPROCESSABLE_ENTITY
        ) {
            return Err(SubmitError::Rejected(status));
        }
        let result = || -> Result<()> {
            ensure!(status == StatusCode::OK, "WebSMTP returned HTTP {status}");
            let response =
                serde_json::from_slice::<Value>(&body).context("Invalid WebSMTP response")?;
            ensure!(
                response.get("status").and_then(Value::as_str) == Some("sent"),
                "WebSMTP did not acknowledge the submission"
            );
            Ok(())
        };
        result().map_err(SubmitError::Retry)
    }
}

#[derive(Debug, thiserror::Error)]
pub(crate) enum SubmitError {
    #[error("WebSMTP rejected submission (HTTP {0})")]
    Rejected(StatusCode),
    #[error("WebSMTP delivery will be retried: {0:#}")]
    Retry(anyhow::Error),
}
