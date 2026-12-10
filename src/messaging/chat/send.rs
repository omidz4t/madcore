//! Outgoing message preparation, rendering, queuing, and editing.

use std::path::Path;

use anyhow::{Context as _, Result, bail, ensure};
use chrono::TimeZone;
use deltachat_contact_tools::sanitize_bidi_characters;
use mail_builder::mime::MimePart;

use super::{CantSendReason, Chat, ChatId, add_device_msg, add_info_msg_with_cmd};
use crate::config::Config;
use crate::constants::{Chattype, EDITED_PREFIX};
use crate::contact::ContactId;
use crate::context::Context;
use crate::download::PRE_MSG_ATTACHMENT_SIZE_THRESHOLD;
use crate::ephemeral::Timer as EphemeralTimer;
use crate::log::LogExt;
use crate::message::{self, Message, MessageState, MsgId, Viewtype};
use crate::mimefactory::MimeFactory;
use crate::mimeparser::SystemMessage;
use crate::param::Param;
use crate::smtp::queue::{ToBeQueuedMail, enqueue_mail};
use crate::smtp::send_msg_to_smtp;
use crate::stock_str;
use crate::tools::{buf_compress, create_outgoing_rfc724_mid, normalize_text, time};
use crate::{ensure_and_debug_assert_eq, ensure_and_debug_assert_ne};

impl Chat {
    /// Adds missing values to the msg object,
    /// writes the record to the database.
    ///
    /// If `update_msg_id` is set, that record is reused;
    /// if `update_msg_id` is None, a new record is created.
    pub(super) async fn prepare_msg_raw(
        &mut self,
        context: &Context,
        msg: &mut Message,
        update_msg_id: Option<MsgId>,
    ) -> Result<()> {
        let mut to_id = 0;
        let mut location_id = 0;

        if msg.rfc724_mid.is_empty() {
            msg.rfc724_mid = create_outgoing_rfc724_mid();
        }

        if self.typ == Chattype::Single {
            if let Some(id) = context
                .sql
                .query_get_value(
                    "SELECT contact_id FROM chats_contacts WHERE chat_id=?;",
                    (self.id,),
                )
                .await?
            {
                to_id = id;
            } else {
                error!(
                    context,
                    "Cannot send message, contact for {} not found.", self.id,
                );
                bail!("Cannot set message, contact for {} not found.", self.id);
            }
        } else if self.param.get_int(Param::Unpromoted).unwrap_or_default() == 1 {
            ensure_and_debug_assert_eq!(self.typ, Chattype::Group,);
            msg.param.set_int(Param::AttachChatAvatarAndDescription, 1);
            self.param
                .remove(Param::Unpromoted)
                .set_i64(Param::GroupNameTimestamp, msg.timestamp_sort)
                .set_i64(Param::GroupDescriptionTimestamp, msg.timestamp_sort);
            self.update_param(context).await?;
        }

        let is_bot = context.get_config_bool(Config::Bot).await?;
        msg.param.set_optional(Param::Bot, is_bot.then_some("1"));

        // Set "In-Reply-To:" to identify the message to which the composed message is a reply.
        // Set "References:" to identify the "thread" of the conversation.
        // Both according to [RFC 5322 3.6.4, page 25](https://www.rfc-editor.org/rfc/rfc5322#section-3.6.4).
        let new_references;
        if self.is_self_talk() {
            // As self-talks are mainly used to transfer data between devices,
            // we do not set In-Reply-To/References in this case.
            new_references = String::new();
        } else if let Some((parent_rfc724_mid, parent_in_reply_to, parent_references)) =
            // We don't filter `OutPending` and `OutFailed` messages because the new message for
            // which `parent_query()` is done may assume that it will be received in a context
            // affected by those messages, e.g. they could add new members to a group and the
            // new message will contain them in "To:". Anyway recipients must be prepared to
            // orphaned references.
            self
                .id
                .get_parent_mime_headers(context, MessageState::OutPending)
                .await?
        {
            // "In-Reply-To:" is not changed if it is set manually.
            // This does not affect "References:" header, it will contain "default parent" (the
            // latest message in the thread) anyway.
            if msg.in_reply_to.is_none() && !parent_rfc724_mid.is_empty() {
                msg.in_reply_to = Some(parent_rfc724_mid.clone());
            }

            // Use parent `In-Reply-To` as a fallback
            // in case parent message has no `References` header
            // as specified in RFC 5322:
            // > If the parent message does not contain
            // > a "References:" field but does have an "In-Reply-To:" field
            // > containing a single message identifier, then the "References:" field
            // > will contain the contents of the parent's "In-Reply-To:" field
            // > followed by the contents of the parent's "Message-ID:" field (if
            // > any).
            let parent_references = if parent_references.is_empty() {
                parent_in_reply_to
            } else {
                parent_references
            };

            // The whole list of messages referenced may be huge.
            // Only take 2 recent references and add third from `In-Reply-To`.
            let mut references_vec: Vec<&str> = parent_references.rsplit(' ').take(2).collect();
            references_vec.reverse();

            if !parent_rfc724_mid.is_empty()
                && !references_vec.contains(&parent_rfc724_mid.as_str())
            {
                references_vec.push(&parent_rfc724_mid)
            }

            if references_vec.is_empty() {
                // As a fallback, use our Message-ID,
                // same as in the case of top-level message.
                new_references = msg.rfc724_mid.clone();
            } else {
                new_references = references_vec.join(" ");
            }
        } else {
            // This is a top-level message.
            // Add our Message-ID as first references.
            // This allows us to identify replies to our message even if
            // email server such as Outlook changes `Message-ID:` header.
            // MUAs usually keep the first Message-ID in `References:` header unchanged.
            new_references = msg.rfc724_mid.clone();
        }

        // add independent location to database
        if msg.param.exists(Param::SetLatitude)
            && let Ok(row_id) = context
                .sql
                .insert(
                    "INSERT INTO locations \
                     (timestamp,from_id,chat_id, latitude,longitude,independent)\
                     VALUES (?,?,?, ?,?,1);",
                    (
                        msg.timestamp_sort,
                        ContactId::SELF,
                        self.id,
                        msg.param.get_float(Param::SetLatitude).unwrap_or_default(),
                        msg.param.get_float(Param::SetLongitude).unwrap_or_default(),
                    ),
                )
                .await
        {
            location_id = row_id;
        }

        let ephemeral_timer = if msg.param.get_cmd() == SystemMessage::EphemeralTimerChanged {
            EphemeralTimer::Disabled
        } else {
            self.id.get_ephemeral_timer(context).await?
        };
        let ephemeral_timestamp = match ephemeral_timer {
            EphemeralTimer::Disabled => 0,
            EphemeralTimer::Enabled { duration } => {
                let now = msg.timestamp_sort;
                ensure_and_debug_assert_ne!(now, 0, "Message sorting timestamp must not be zero");
                now.saturating_add(i64::from(duration.get()))
            }
        };

        let new_mime_headers = if msg.mime_modified {
            msg.param.get(Param::SendHtml).map(|s| s.to_string())
        } else {
            None
        };
        let new_mime_headers: Option<String> = new_mime_headers.map(|s| {
            let html_part = MimePart::new("text/html", s);
            let mut buffer = Vec::new();
            html_part.write_part(&mut buffer);
            String::from_utf8_lossy(&buffer).to_string()
        });
        let new_mime_headers = match new_mime_headers {
            Some(h) => Some(tokio::task::block_in_place(move || {
                buf_compress(h.as_bytes())
            })?),
            None => None,
        };

        msg.chat_id = self.id;
        msg.from_id = ContactId::SELF;

        // add message to the database
        if let Some(update_msg_id) = update_msg_id {
            context
                .sql
                .execute(
                    "UPDATE msgs
                     SET rfc724_mid=?, chat_id=?, from_id=?, to_id=?, timestamp=?, type=?,
                         state=?, txt=?, txt_normalized=?, subject=?, param=?,
                         hidden=?, mime_in_reply_to=?, mime_references=?, mime_modified=?,
                         mime_headers=?, mime_compressed=1, location_id=?, ephemeral_timer=?,
                         ephemeral_timestamp=?
                     WHERE id=?;",
                    params_slice![
                        msg.rfc724_mid,
                        msg.chat_id,
                        msg.from_id,
                        to_id,
                        msg.timestamp_sort,
                        msg.viewtype,
                        msg.state,
                        msg.text,
                        normalize_text(&msg.text),
                        &msg.subject,
                        msg.param.to_string(),
                        msg.hidden,
                        msg.in_reply_to.as_deref().unwrap_or_default(),
                        new_references,
                        new_mime_headers.is_some(),
                        new_mime_headers.unwrap_or_default(),
                        location_id as i32,
                        ephemeral_timer,
                        ephemeral_timestamp,
                        update_msg_id
                    ],
                )
                .await?;
            msg.id = update_msg_id;
        } else {
            let raw_id = context
                .sql
                .insert(
                    "INSERT INTO msgs (
                        rfc724_mid,
                        chat_id,
                        from_id,
                        to_id,
                        timestamp,
                        type,
                        state,
                        txt,
                        txt_normalized,
                        subject,
                        param,
                        hidden,
                        mime_in_reply_to,
                        mime_references,
                        mime_modified,
                        mime_headers,
                        mime_compressed,
                        location_id,
                        ephemeral_timer,
                        ephemeral_timestamp)
                        VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,1,?,?,?);",
                    params_slice![
                        msg.rfc724_mid,
                        msg.chat_id,
                        msg.from_id,
                        to_id,
                        msg.timestamp_sort,
                        msg.viewtype,
                        msg.state,
                        msg.text,
                        normalize_text(&msg.text),
                        &msg.subject,
                        msg.param.to_string(),
                        msg.hidden,
                        msg.in_reply_to.as_deref().unwrap_or_default(),
                        new_references,
                        new_mime_headers.is_some(),
                        new_mime_headers.unwrap_or_default(),
                        location_id as i32,
                        ephemeral_timer,
                        ephemeral_timestamp
                    ],
                )
                .await?;
            context.new_msgs_notify.notify_one();
            msg.id = MsgId::new(u32::try_from(raw_id)?);

            context
                .update_webxdc_integration_database(msg, context)
                .await?;
        }
        context.scheduler.interrupt_ephemeral_task().await;
        Ok(())
    }
}

pub(super) async fn prepare_msg_blob(context: &Context, msg: &mut Message) -> Result<()> {
    if msg.viewtype == Viewtype::Text || msg.viewtype == Viewtype::Call {
        // the caller should check if the message text is empty
        return Ok(());
    }
    if !msg.viewtype.has_file() {
        bail!("Cannot send messages of type #{}.", msg.viewtype);
    }

    let viewtype_orig = msg.viewtype;
    let mut blob = msg
        .param
        .get_file_blob(context)?
        .with_context(|| format!("attachment missing for message of type #{}", msg.viewtype))?;
    let mut maybe_image = false;

    if msg.viewtype == Viewtype::File || msg.viewtype == Viewtype::Image {
        // Correct the type, take care not to correct already very special
        // formats as GIF or VOICE.
        //
        // Typical conversions:
        // - from FILE to AUDIO/VIDEO/IMAGE
        // - from FILE/IMAGE to GIF */
        if let Some((better_type, _)) = message::guess_msgtype_from_suffix(msg) {
            if better_type == Viewtype::Image {
                maybe_image = true;
            } else if better_type != Viewtype::Webxdc
                || context
                    .ensure_sendable_webxdc_file(&blob.to_abs_path())
                    .await
                    .is_ok()
            {
                msg.viewtype = better_type;
            }
        }
    } else if msg.viewtype == Viewtype::Webxdc {
        context
            .ensure_sendable_webxdc_file(&blob.to_abs_path())
            .await?;
    }

    if msg.viewtype == Viewtype::Vcard {
        msg.try_set_vcard(context, &blob.to_abs_path()).await?;
    }
    if msg.viewtype == Viewtype::File && maybe_image || msg.viewtype == Viewtype::Image {
        let new_name = blob
            .check_or_recode_image(context, msg.get_filename(), &mut msg.viewtype)
            .await?;
        msg.param.set(Param::Filename, new_name);
        msg.param.set(Param::File, blob.as_name());
    }

    if !msg.param.exists(Param::MimeType)
        && let Some((viewtype, mime)) = message::guess_msgtype_from_suffix(msg)
    {
        // If we unexpectedly didn't recognize the file as image, don't send it as such,
        // either the format is unsupported or the image is corrupted.
        let mime = match viewtype != Viewtype::Image
            || matches!(msg.viewtype, Viewtype::Image | Viewtype::Sticker)
        {
            true => mime,
            false => "application/octet-stream",
        };
        msg.param.set(Param::MimeType, mime);
    }

    msg.try_calc_and_set_dimensions(context).await?;

    let filename = msg.get_filename().context("msg has no file")?;
    let suffix = Path::new(&filename)
        .extension()
        .and_then(|e| e.to_str())
        .unwrap_or("dat");
    // Get file name to use for sending. For privacy purposes, we do not transfer the original
    // filenames e.g. for images; these names are normally not needed and contain timestamps,
    // running numbers, etc.
    let filename: String = match viewtype_orig {
        Viewtype::Voice => format!(
            "voice-message_{}.{suffix}",
            chrono::Utc
                .timestamp_opt(msg.timestamp_sort, 0)
                .single()
                .map_or_else(
                    || "YY-mm-dd_hh:mm:ss".to_string(),
                    |ts| ts.format("%Y-%m-%d_%H-%M-%S").to_string()
                ),
        ),
        Viewtype::Image | Viewtype::Gif => format!(
            "image_{}.{suffix}",
            chrono::Utc
                .timestamp_opt(msg.timestamp_sort, 0)
                .single()
                .map_or_else(
                    || "YY-mm-dd_hh:mm:ss".to_string(),
                    |ts| ts.format("%Y-%m-%d_%H-%M-%S").to_string(),
                ),
        ),
        Viewtype::Video => format!(
            "video_{}.{suffix}",
            chrono::Utc
                .timestamp_opt(msg.timestamp_sort, 0)
                .single()
                .map_or_else(
                    || "YY-mm-dd_hh:mm:ss".to_string(),
                    |ts| ts.format("%Y-%m-%d_%H-%M-%S").to_string()
                ),
        ),
        _ => filename,
    };
    msg.param.set(Param::Filename, filename);

    info!(
        context,
        "Attaching \"{}\" for message type #{}.",
        blob.to_abs_path().display(),
        msg.viewtype
    );

    Ok(())
}

/// Sends a message object to a chat.
///
/// Sends the event #DC_EVENT_MSGS_CHANGED on success.
/// However, this does not imply, the message really reached the recipient -
/// sending may be delayed eg. due to network problems. However, from your
/// view, you're done with the message. Sooner or later it will find its way.
pub async fn send_msg(context: &Context, chat_id: ChatId, msg: &mut Message) -> Result<MsgId> {
    ensure!(
        !chat_id.is_special(),
        "chat_id cannot be a special chat: {chat_id}"
    );

    if msg.state != MessageState::Undefined {
        msg.param.remove(Param::GuaranteeE2ee);
        msg.param.remove(Param::ForcePlaintext);
        // create_send_msg_jobs() will update `param` in the db.
    }

    // protect all system messages against RTLO attacks
    if msg.is_system_message() {
        msg.text = sanitize_bidi_characters(&msg.text);
    }

    if !prepare_send_msg(context, chat_id, msg).await?.is_empty() {
        if !msg.hidden {
            context.emit_msgs_changed(msg.chat_id, msg.id);
        }

        if msg.param.exists(Param::SetLatitude) {
            context.emit_location_changed(Some(ContactId::SELF)).await?;
        }

        context.scheduler.interrupt_smtp().await;
    }

    Ok(msg.id)
}

/// Tries to send a message synchronously.
///
/// Creates jobs in the `smtp` table, then drectly opens an SMTP connection and sends the
/// message. If this fails, the jobs remain in the database for later sending.
pub async fn send_msg_sync(context: &Context, chat_id: ChatId, msg: &mut Message) -> Result<MsgId> {
    let rowids = prepare_send_msg(context, chat_id, msg).await?;
    if rowids.is_empty() {
        return Ok(msg.id);
    }
    let mut smtp = crate::smtp::Smtp::new();
    for rowid in rowids {
        send_msg_to_smtp(context, &mut smtp, rowid)
            .await
            .context("failed to send message, queued for later sending")?;
    }
    context.emit_msgs_changed(msg.chat_id, msg.id);
    Ok(msg.id)
}

/// Prepares a message to be sent out.
///
/// Returns row ids of the `smtp` table.
pub(super) async fn prepare_send_msg(
    context: &Context,
    chat_id: ChatId,
    msg: &mut Message,
) -> Result<Vec<i64>> {
    let mut chat = Chat::load_from_db(context, chat_id).await?;

    let skip_fn = |reason: &CantSendReason| match reason {
        CantSendReason::ContactRequest => {
            // Allow securejoin messages.
            // If the chat is a contact request, let the user accept it later.
            msg.param.get_cmd() == SystemMessage::SecurejoinMessage
        }
        // Allow to send "Member removed" messages so we can leave the group/broadcast.
        // Necessary checks should be made anyway before removing contact
        // from the chat.
        CantSendReason::NotAMember => msg.param.get_cmd() == SystemMessage::MemberRemovedFromGroup,
        CantSendReason::InBroadcast => {
            msg.param.get_int(Param::Reaction).unwrap_or_default() != 0
                || matches!(
                    msg.param.get_cmd(),
                    SystemMessage::MemberRemovedFromGroup
                        | SystemMessage::SecurejoinMessage
                        | SystemMessage::IrohNodeAddr
                )
        }
        CantSendReason::MissingKey => msg
            .param
            .get_bool(Param::ForcePlaintext)
            .unwrap_or_default(),
        _ => false,
    };
    if let Some(reason) = chat.why_cant_send_ext(context, &skip_fn).await? {
        bail!("Cannot send to {chat_id}: {reason}");
    }

    // Check a quote reply is not leaking data from other chats.
    // This is meant as a last line of defence, the UI should check that before as well.
    // (We allow Chattype::Single in general for "Reply Privately";
    // checking for exact contact_id will produce false positives when ppl just left the group)
    if chat.typ != Chattype::Single
        && !context.get_config_bool(Config::Bot).await?
        && let Some(quoted_message) = msg.quoted_message(context).await?
        && quoted_message.chat_id != chat_id
    {
        bail!(
            "Quote of message from {} cannot be sent to {chat_id}",
            quoted_message.chat_id
        );
    }

    // check current MessageState for drafts (to keep msg_id) ...
    let update_msg_id = if msg.state == MessageState::OutDraft {
        msg.hidden = false;
        if !msg.id.is_special() && msg.chat_id == chat_id {
            Some(msg.id)
        } else {
            None
        }
    } else {
        None
    };

    if msg.state == MessageState::Undefined
        // Legacy SecureJoin "v*-request" messages are unencrypted.
        && msg.param.get_cmd() != SystemMessage::SecurejoinMessage
        && chat.is_encrypted(context).await?
    {
        msg.param.set_int(Param::GuaranteeE2ee, 1);
        if !msg.id.is_unset() {
            msg.update_param(context).await?;
        }
    }
    msg.state = MessageState::OutPending;

    msg.timestamp_sort = time();
    prepare_msg_blob(context, msg).await?;
    if !msg.hidden {
        chat_id.unarchive_if_not_muted(context, msg.state).await?;
    }
    chat.prepare_msg_raw(context, msg, update_msg_id).await?;

    let row_ids = create_send_msg_jobs(context, msg)
        .await
        .context("Failed to create send jobs")?;
    if !row_ids.is_empty() {
        donation_request_maybe(context).await.log_err(context).ok();
    }
    Ok(row_ids)
}

/// Renders the Message or splits it into Pre- and Post-Message.
///
/// Pre-Message is a small message with metadata which announces a larger Post-Message.
/// Post-Messages are not downloaded in the background.
///
/// If pre-message is not necessary, this returns `None` as the 0th value.
pub(super) async fn render_mime_message_and_pre_message(
    context: &Context,
    msg: &mut Message,
    mimefactory: MimeFactory,
    bcc_self: bool,
) -> Result<(Option<ToBeQueuedMail>, ToBeQueuedMail)> {
    let needs_pre_message = msg.viewtype.has_file()
        && mimefactory.will_be_encrypted() // unencrypted is likely email, we don't want to spam by sending multiple messages
        && msg
            .get_filebytes(context)
            .await?
            .context("filebytes not available, even though message has attachment")?
            > PRE_MSG_ATTACHMENT_SIZE_THRESHOLD;

    if needs_pre_message {
        info!(
            context,
            "Message {} is large and will be split into pre- and post-messages.", msg.id,
        );

        let mut mimefactory_post_msg = mimefactory.clone();
        mimefactory_post_msg.set_as_post_message();
        let (queued_msg, side_effects) =
            Box::pin(mimefactory_post_msg.into_queued_mail(context, bcc_self))
                .await
                .context("Failed to render post-message")?;

        let mut mimefactory_pre_msg = mimefactory;
        mimefactory_pre_msg.set_as_pre_message_for(&queued_msg.rfc724_mid);
        let (queued_pre_msg, pre_side_effects) =
            Box::pin(mimefactory_pre_msg.into_queued_mail(context, bcc_self))
                .await
                .context("pre-message failed to render")?;

        Ok((
            Some((queued_pre_msg, pre_side_effects)),
            (queued_msg, side_effects),
        ))
    } else {
        let (queued_msg, side_effects) =
            Box::pin(mimefactory.into_queued_mail(context, bcc_self)).await?;

        Ok((None, (queued_msg, side_effects)))
    }
}

/// Constructs jobs for sending a message and inserts them into the `smtp` table.
///
/// Updates the message `GuaranteeE2ee` parameter and persists it
/// in the database depending on whether the message
/// is added to the outgoing queue as encrypted or not.
///
/// Returns row ids if `smtp` table jobs were created or an empty `Vec` otherwise.
///
/// The caller has to interrupt SMTP loop or otherwise process new rows.
pub(super) async fn create_send_msg_jobs(context: &Context, msg: &mut Message) -> Result<Vec<i64>> {
    let now = time();

    let cmd = msg.param.get_cmd();
    if cmd == SystemMessage::GroupNameChanged || cmd == SystemMessage::GroupDescriptionChanged {
        msg.chat_id
            .update_timestamp(
                context,
                if cmd == SystemMessage::GroupNameChanged {
                    Param::GroupNameTimestamp
                } else {
                    Param::GroupDescriptionTimestamp
                },
                msg.timestamp_sort,
            )
            .await?;
    }

    let needs_encryption = msg.param.get_bool(Param::GuaranteeE2ee).unwrap_or_default()
        || (!msg
            .param
            .get_bool(Param::ForcePlaintext)
            .unwrap_or_default()
            && context.get_config_bool(Config::ForceEncryption).await?);
    let mimefactory = match MimeFactory::from_msg(context, msg.clone()).await {
        Ok(mf) => mf,
        Err(err) => {
            // Mark message as failed
            message::set_msg_failed(context, msg, &err.to_string())
                .await
                .ok();
            return Err(err);
        }
    };
    let recipients = mimefactory.recipients();
    debug_assert!(!recipients.iter().any(|s| s.is_empty()));
    let bcc_self = context.get_config_bool(Config::BccSelf).await?;

    // Default Webxdc integrations are hidden messages and must not be sent out:
    if (msg.param.get_int(Param::WebxdcIntegration).is_some() && msg.hidden)
        // This may happen eg. for groups with only SELF and bcc_self disabled:
        || (!bcc_self && recipients.is_empty())
    {
        info!(
            context,
            "Message {} has no recipient, skipping smtp-send.", msg.id
        );
        msg.param.set_int(Param::GuaranteeE2ee, 1);
        msg.update_param(context).await?;
        msg.id.set_delivered(context).await?;
        msg.state = MessageState::OutDelivered;
        return Ok(Vec::new());
    }

    let is_encrypted = mimefactory.will_be_encrypted();
    let (queued_pre_msg_pair, queued_msg_pair) =
        match render_mime_message_and_pre_message(context, msg, mimefactory, bcc_self).await {
            Ok(res) => Ok(res),
            Err(err) => {
                message::set_msg_failed(context, msg, &err.to_string()).await?;
                Err(err)
            }
        }?;

    if let Some((pre_msg, _)) = &queued_pre_msg_pair {
        msg.pre_rfc724_mid = pre_msg.rfc724_mid.clone();
    }

    let (queued_msg, side_effects) = queued_msg_pair;

    if needs_encryption && !is_encrypted {
        let addr = context.get_primary_self_addr().await?;
        let text =
            stock_str::unencrypted_email(context, addr.split('@').nth(1).unwrap_or_default()).await;
        message::set_msg_failed(context, msg, &text).await?;
        add_info_msg_with_cmd(
            context,
            msg.chat_id,
            &text,
            SystemMessage::InvalidUnencryptedMail,
            Some(msg.timestamp_sort),
            msg.timestamp_sort,
            None,
            None,
            None,
            None,
        )
        .await?;
        bail!(
            "e2e encryption unavailable {} - {:?}",
            msg.id,
            needs_encryption
        );
    }

    msg.subject.clone_from(&side_effects.subject);
    if is_encrypted {
        msg.param.set_int(Param::GuaranteeE2ee, 1);
    } else {
        msg.param.remove(Param::GuaranteeE2ee);
    }

    context
        .sql
        .transaction(|transaction| {
            // Sort the message to the bottom. Employ `msgs_index7` to compute `timestamp`.
            transaction.execute(
                "
    UPDATE msgs SET
        timestamp=(
            SELECT MAX(timestamp) FROM msgs INDEXED BY msgs_index7 WHERE
                -- From `InFresh` to `OutDelivered` inclusive, except `OutDraft`.
                state IN(10,13,16,18,20,24,26) AND
                hidden IN(0,1) AND
                chat_id=? AND
                id<=?
        ),
        pre_rfc724_mid=?, subject=?, param=?
    WHERE id=?
                ",
                (
                    msg.chat_id,
                    msg.id,
                    &msg.pre_rfc724_mid,
                    &msg.subject,
                    msg.param.to_string(),
                    msg.id,
                ),
            )?;

            let mut row_ids = Vec::new();
            if let Some((queued_pre_msg, pre_side_effects)) = queued_pre_msg_pair {
                let row_id = enqueue_mail(
                    transaction,
                    now,
                    msg.id,
                    &queued_pre_msg,
                    Some(&pre_side_effects),
                )
                .context("Failed to enqueue pre-message")?;
                row_ids.push(row_id)
            }
            row_ids.push(
                enqueue_mail(transaction, now, msg.id, &queued_msg, Some(&side_effects))
                    .context("Failed to enqueue message")?,
            );
            Ok(row_ids)
        })
        .await
}

/// Sends a text message to the given chat.
///
/// Returns database ID of the sent message.
pub async fn send_text_msg(
    context: &Context,
    chat_id: ChatId,
    text_to_send: String,
) -> Result<MsgId> {
    ensure!(
        !chat_id.is_special(),
        "bad chat_id, can not be a special chat: {chat_id}"
    );

    let mut msg = Message::new_text(text_to_send);
    send_msg(context, chat_id, &mut msg).await
}

/// Sends chat members a request to edit the given message's text.
pub async fn send_edit_request(context: &Context, msg_id: MsgId, new_text: String) -> Result<()> {
    let mut original_msg = Message::load_from_db(context, msg_id).await?;
    ensure!(
        original_msg.from_id == ContactId::SELF,
        "Can edit only own messages"
    );
    ensure!(!original_msg.is_info(), "Cannot edit info messages");
    ensure!(!original_msg.has_html(), "Cannot edit HTML messages");
    ensure!(original_msg.viewtype != Viewtype::Call, "Cannot edit calls");
    ensure!(
        !original_msg.text.is_empty(), // avoid complexity in UI element changes. focus is typos and rewordings
        "Cannot add text"
    );
    ensure!(!new_text.trim().is_empty(), "Edited text cannot be empty");
    if original_msg.text == new_text {
        info!(context, "Text unchanged.");
        return Ok(());
    }

    save_text_edit_to_db(context, &mut original_msg, &new_text, &[]).await?;

    let mut edit_msg = Message::new_text(EDITED_PREFIX.to_owned() + &new_text); // prefix only set for nicer display in Non-Delta-MUAs
    edit_msg.set_quote(context, Some(&original_msg)).await?; // quote only set for nicer display in Non-Delta-MUAs
    if original_msg.get_showpadlock() {
        edit_msg.param.set_int(Param::GuaranteeE2ee, 1);
    }
    edit_msg
        .param
        .set(Param::TextEditFor, original_msg.rfc724_mid);
    edit_msg.hidden = true;
    send_msg(context, original_msg.chat_id, &mut edit_msg).await?;
    Ok(())
}

pub(crate) async fn save_text_edit_to_db(
    context: &Context,
    original_msg: &mut Message,
    new_text: &str,
    mime_headers: &[u8],
) -> Result<()> {
    original_msg.param.set_int(Param::IsEdited, 1);
    context
        .sql
        .execute(
            "
UPDATE msgs SET txt=?, txt_normalized=?, param=?, mime_headers=?, mime_modified=? WHERE id=?",
            (
                new_text,
                normalize_text(new_text),
                original_msg.param.to_string(),
                mime_headers,
                !mime_headers.is_empty(),
                original_msg.id,
            ),
        )
        .await?;
    context.emit_msgs_changed(original_msg.chat_id, original_msg.id);
    Ok(())
}

async fn donation_request_maybe(context: &Context) -> Result<()> {
    let secs_between_checks = 30 * 24 * 60 * 60;
    let now = time();
    let ts = context
        .get_config_i64(Config::DonationRequestNextCheck)
        .await?;
    if ts > now {
        return Ok(());
    }
    let msg_cnt = context.sql.count(
        "SELECT COUNT(*) FROM msgs WHERE state>=? AND hidden=0",
        (MessageState::OutDelivered,),
    );
    let ts = if ts == 0 || msg_cnt.await? < 100 {
        now.saturating_add(secs_between_checks)
    } else {
        let mut msg = Message::new_text(stock_str::donation_request(context));
        add_device_msg(context, None, Some(&mut msg)).await?;
        i64::MAX
    };
    context
        .set_config_internal(Config::DonationRequestNextCheck, Some(&ts.to_string()))
        .await
}

#[cfg(test)]
#[path = "send.spec.rs"]
mod tests;
