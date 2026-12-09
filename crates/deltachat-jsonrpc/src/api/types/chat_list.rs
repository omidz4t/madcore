use anyhow::{Context, Result};
use deltachat::chat::{Chat, ChatId, ChatVisibility, load_first_chat_contact};
use deltachat::chatlist::{Chatlist, get_last_message_for_chat};
use deltachat::constants::*;
use deltachat::contact::{Contact, ContactId};
use deltachat::message::{Message, MessageState};
use deltachat::summary::Summary;
use num_traits::cast::ToPrimitive;
use serde::Serialize;
use typescript_type_def::TypeDef;

use crate::api::types::contact::ContactFreshness;

use super::chat::JsonrpcChatType;
use super::color_int_to_hex_string;
use super::message::MessageViewtype;

#[derive(Serialize, TypeDef, schemars::JsonSchema)]
#[serde(tag = "kind")]
pub enum ChatListItemFetchResult {
    #[serde(rename_all = "camelCase")]
    ChatListItem {
        id: u32,
        name: String,
        /// deprecated 2026-01, use profile_image instead
        avatar_path: Option<String>,
        profile_image: Option<String>,
        color: String,
        chat_type: JsonrpcChatType,
        last_updated: Option<i64>,
        summary_text1: String,
        summary_text2: String,
        summary_status: u32,

        /// True if the chat is encrypted.
        /// This means that all messages in the chat are encrypted,
        /// and all contacts in the chat are "key-contacts",
        /// i.e. identified by the PGP key fingerprint.
        ///
        /// False if the chat is unencrypted.
        /// This means that all messages in the chat are unencrypted,
        /// and all contacts in the chat are "address-contacts",
        /// i.e. identified by the email address.
        /// The UI should mark this chat e.g. with a mail-letter icon.
        ///
        /// Unencrypted groups are called "ad-hoc groups"
        /// and the user can't add/remove members,
        /// create a QR invite code,
        /// or set an avatar.
        /// These options should therefore be disabled in the UI.
        ///
        /// Note that it can happen that an encrypted chat
        /// contains unencrypted messages that were received in core <= v1.159.*
        /// and vice versa.
        ///
        /// See also `is_key_contact` on `Contact`.
        is_encrypted: bool,
        /// deprecated 2025-07, use chat_type instead
        is_group: bool,
        fresh_message_counter: usize,
        is_self_talk: bool,
        is_device_talk: bool,
        is_sending_location: bool,
        /// deprecated 2026-01, load the chat and check `self_in_group` instead
        is_self_in_group: bool,
        /// deprecated 2026-01, use archived instead
        is_archived: bool,
        archived: bool,
        /// deprecated 2026-01, use pinned instead
        is_pinned: bool,
        pinned: bool,
        is_muted: bool,
        is_contact_request: bool,
        /// contact id if this is a dm chat (for view profile entry in context menu)
        dm_chat_contact: Option<u32>,
        freshness: ContactFreshness,
        last_message_type: Option<MessageViewtype>,
        last_message_id: Option<u32>,
    },
    #[serde(rename_all = "camelCase")]
    ArchiveLink { fresh_message_counter: usize },
    #[serde(rename_all = "camelCase")]
    Error { id: u32, error: String },
}

pub(crate) async fn get_chat_list_item_by_id(
    ctx: &deltachat::context::Context,
    entry: u32,
) -> Result<ChatListItemFetchResult> {
    let chat_id = ChatId::new(entry);
    let fresh_message_counter = chat_id.get_fresh_msg_cnt(ctx).await?;

    if chat_id.is_archived_link() {
        return Ok(ChatListItemFetchResult::ArchiveLink {
            fresh_message_counter,
        });
    }

    let last_msgid = get_last_message_for_chat(ctx, chat_id).await?;

    let chat = Chat::load_from_db(ctx, chat_id).await.context("chat")?;

    // Load the last message once and reuse it for summary, timestamp, and viewtype.
    let last_message = match last_msgid {
        Some(id) => Message::load_from_db_optional(ctx, id)
            .await
            .context("Loading message failed")
            .context("summary")?,
        None => None,
    };

    let summary = if let Some(lastmsg) = last_message
        .as_ref()
        .filter(|msg| msg.get_from_id() != ContactId::UNDEFINED)
    {
        let lastcontact = if lastmsg.get_from_id() != ContactId::SELF
            && lastmsg.get_state() != MessageState::OutDraft
            && !lastmsg.is_info()
            && lastmsg.get_override_sender_name().is_none()
            && (chat.get_type() == Chattype::Group
                || chat.get_type() == Chattype::Mailinglist
                || chat.is_self_talk())
        {
            Some(
                Contact::get_by_id(ctx, lastmsg.get_from_id())
                    .await
                    .context("loading contact failed")
                    .context("summary")?,
            )
        } else {
            None
        };
        Summary::new_with_reaction_details(ctx, lastmsg, &chat, lastcontact.as_ref())
            .await
            .context("summary")?
    } else {
        Chatlist::get_summary2(ctx, chat_id, None, Some(&chat))
            .await
            .context("summary")?
    };

    let summary_text1 = summary.prefix.map_or_else(String::new, |s| s.to_string());
    let summary_text2 = summary.text.to_owned();

    let visibility = chat.get_visibility();

    let (last_updated, message_type) = match &last_message {
        Some(last_message) => (
            Some(last_message.get_timestamp() * 1000),
            Some(last_message.get_viewtype().into()),
        ),
        None => (None, None),
    };

    // For single chats, load the peer contact once and derive dm_chat_contact, freshness,
    // encryption state, color, and profile image without repeating SQL queries.
    let (dm_chat_contact, freshness, is_encrypted, color_int, profile_image_path) =
        if chat.get_type() == Chattype::Single {
            let dm_contact = load_first_chat_contact(ctx, chat_id)
                .await
                .context("contact")?;
            let dm_chat_contact = dm_contact.as_ref().map(|c| c.id.to_u32());
            let freshness = dm_contact
                .as_ref()
                .map_or(ContactFreshness::Normal, |c| c.get_freshness().into());
            let is_encrypted = chat.is_self_talk()
                || match &dm_contact {
                    Some(c) => c.is_key_contact() || c.id == ContactId::DEVICE,
                    None => true,
                };
            let color_int = dm_contact.as_ref().map_or(0, |c| c.get_color());
            let profile_image_path = if chat.is_device_talk() || chat.is_self_talk() {
                chat.get_profile_image(ctx).await?
            } else if let Some(contact) = &dm_contact {
                if !is_encrypted && contact.id.is_special() {
                    chat.get_profile_image(ctx).await?
                } else {
                    contact.get_profile_image(ctx).await?
                }
            } else {
                None
            };
            (
                dm_chat_contact,
                freshness,
                is_encrypted,
                color_int,
                profile_image_path,
            )
        } else {
            let is_encrypted = chat.is_encrypted(ctx).await?;
            let color_int = chat.get_color(ctx).await?;
            let profile_image_path = chat.get_profile_image(ctx).await?;
            (
                None,
                ContactFreshness::Normal,
                is_encrypted,
                color_int,
                profile_image_path,
            )
        };

    let profile_image =
        profile_image_path.map(|path| path.to_str().unwrap_or("invalid/path").to_owned());
    let color = color_int_to_hex_string(color_int);

    Ok(ChatListItemFetchResult::ChatListItem {
        id: chat_id.to_u32(),
        name: chat.get_name().to_owned(),
        profile_image: profile_image.clone(),
        avatar_path: profile_image.clone(),
        color,
        chat_type: chat.get_type().into(),
        last_updated,
        summary_text1,
        summary_text2,
        summary_status: summary.state.to_u32().expect("impossible"), // idea and a function to transform the constant to strings? or return string enum
        is_encrypted,
        is_group: chat.get_type() == Chattype::Group,
        fresh_message_counter,
        is_self_talk: chat.is_self_talk(),
        is_device_talk: chat.is_device_talk(),
        is_self_in_group: chat.is_self_in_chat(ctx).await?,
        is_sending_location: chat.is_sending_locations(),
        archived: visibility == ChatVisibility::Archived,
        is_archived: visibility == ChatVisibility::Archived,
        pinned: visibility == ChatVisibility::Pinned,
        is_pinned: visibility == ChatVisibility::Pinned,
        is_muted: chat.is_muted(),
        is_contact_request: chat.is_contact_request(),
        dm_chat_contact,
        freshness,
        last_message_type: message_type,
        last_message_id: last_msgid.map(|id| id.to_u32()),
    })
}
