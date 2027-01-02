//! # SMTP message sending

use anyhow::Context as _;
use async_smtp::{EmailAddress, Envelope, SendableEmail};

use super::{Connection, Submission};
use crate::config::Config;
use crate::context::Context;
use crate::tools;
use crate::transport::email::web::SubmitError;

type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, thiserror::Error)]
pub(super) enum Error {
    #[error("Send error: {}", _0)]
    SmtpSend(async_smtp::error::Error),
    #[error(transparent)]
    Web(#[from] SubmitError),
    #[error("{:#}", _0)]
    Other(#[from] anyhow::Error),
}

impl Connection {
    /// Send a prepared mail to recipients.
    /// On successful send out Ok() is returned.
    pub(super) async fn send(
        &mut self,
        context: &Context,
        recipients: &[EmailAddress],
        message: &[u8],
    ) -> Result<()> {
        if !context.get_config_bool(Config::Bot).await? {
            // Notify ratelimiter about sent message regardless of whether quota is exceeded or not.
            // Checking whether sending is allowed for low-priority messages should be done by the
            // caller.
            context.ratelimit.write().await.send();
        }

        match &mut self.transport {
            Submission::Smtp(transport) => {
                let envelope = Envelope::new(Some(self.from.clone()), recipients.to_vec())
                    .context("Envelope error")?;
                let mail = SendableEmail::new(envelope, message);
                transport.send(mail).await.map_err(Error::SmtpSend)?;
            }
            Submission::Web(api) => {
                let mime = std::str::from_utf8(message).context("WebSMTP requires UTF-8 mail")?;
                let recipients = recipients.iter().map(ToString::to_string).collect();
                api.submit(self.from.as_ref(), recipients, mime).await?;
            }
        }

        self.last_success = tools::Time::now();
        Ok(())
    }
}
