//! Metadata for deferred post-message attachments in pre-messages.

use anyhow::{Context as _, Result};
use num_traits::ToPrimitive;
use serde::{Deserialize, Serialize};

use crate::context::Context;
use crate::log::warn;
use crate::message::Message;
use crate::message::Viewtype;
use crate::param::{Param, Params};

/// Metadata contained in Pre-Message that describes the Post-Message.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct PostMsgMetadata {
    /// size of the attachment in bytes
    pub(crate) size: u64,
    /// Real viewtype of message
    pub(crate) viewtype: Viewtype,
    /// the original file name
    pub(crate) filename: String,
    /// Width and height of the image or video
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) wh: Option<(i32, i32)>,
    /// Duration of audio file or video in milliseconds
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) duration: Option<i32>,
}

impl PostMsgMetadata {
    /// Returns `PostMsgMetadata` for messages with file attachment and `None` otherwise.
    pub(crate) async fn from_msg(context: &Context, message: &Message) -> Result<Option<Self>> {
        if !message.viewtype.has_file() {
            return Ok(None);
        }

        let size = message
            .get_filebytes(context)
            .await?
            .context("Unexpected: file has no size")?;
        let filename = message
            .param
            .get(Param::Filename)
            .unwrap_or_default()
            .to_owned();
        let filename = match message.viewtype {
            Viewtype::Webxdc => message
                .get_webxdc_info(context)
                .await
                .map(|info| info.name)
                .unwrap_or_else(|_| filename),
            _ => filename,
        };
        let wh = {
            match (
                message.param.get_int(Param::Width),
                message.param.get_int(Param::Height),
            ) {
                (None, None) => None,
                (Some(width), Some(height)) => Some((width, height)),
                wh => {
                    warn!(
                        context,
                        "Message {} misses width or height: {:?}.", message.id, wh
                    );
                    None
                }
            }
        };
        let duration = message.param.get_int(Param::Duration);

        Ok(Some(Self {
            size,
            filename,
            viewtype: message.viewtype,
            wh,
            duration,
        }))
    }

    pub(crate) fn to_header_value(&self) -> Result<String> {
        Ok(serde_json::to_string(&self)?)
    }

    pub(crate) fn try_from_header_value(value: &str) -> Result<Self> {
        Ok(serde_json::from_str(value)?)
    }
}

impl Params {
    /// Applies data from post_msg_metadata to Params
    pub(crate) fn apply_post_msg_metadata(
        &mut self,
        post_msg_metadata: &PostMsgMetadata,
    ) -> &mut Self {
        self.set(Param::PostMessageFileBytes, post_msg_metadata.size);
        if !post_msg_metadata.filename.is_empty() {
            self.set(Param::Filename, &post_msg_metadata.filename);
        }
        self.set_i64(
            Param::PostMessageViewtype,
            post_msg_metadata.viewtype.to_i64().unwrap_or_default(),
        );
        if let Some((width, height)) = post_msg_metadata.wh {
            self.set(Param::Width, width);
            self.set(Param::Height, height);
        }
        if let Some(duration) = post_msg_metadata.duration {
            self.set(Param::Duration, duration);
        }

        self
    }
}

#[cfg(test)]
#[path = "post_msg_metadata.spec.rs"]
mod tests;
