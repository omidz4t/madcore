//! Group and broadcast creation, membership management, and chat metadata updates.

use std::collections::BTreeSet;
use std::path::Path;

use anyhow::{Context as _, Result, bail, ensure};
use deltachat_contact_tools::{sanitize_bidi_characters, sanitize_single_line};

use super::{
    Chat, ChatId, MuteDuration, PARAM_BROADCAST_SECRET, SyncAction, SyncId, resend_msgs_ext,
    send_msg, sync as chat_sync,
};
use crate::blob::BlobObject;
use crate::chatlist_events;
use crate::config::Config;
use crate::constants::{self, Chattype, DC_RESEND_USER_AVATAR_DAYS};
use crate::contact::{Contact, ContactId};
use crate::context::Context;
use crate::events::EventType;
use crate::log::{LogExt, warn};
use crate::message::{Message, MsgId, Viewtype};
use crate::mimeparser::SystemMessage;
use crate::param::{Param, Params};
use crate::stock_str;
use crate::sync::{self, Sync::*};
use crate::tools::{create_broadcast_secret, create_id, normalize_text, time};

/// Returns whether a contact is in a chat or not.
pub async fn is_contact_in_chat(
    context: &Context,
    chat_id: ChatId,
    contact_id: ContactId,
) -> Result<bool> {
    // this function works for group and for single chats, however, it is more useful
    // for group chats.
    // ContactId::SELF may be used to check whether oneself
    // is in a group or incoming broadcast chat
    // (ContactId::SELF is not added to single chats or outgoing broadcast channels)

    let exists = context
        .sql
        .exists(
            "SELECT COUNT(*) FROM chats_contacts
             WHERE chat_id=? AND contact_id=?
             AND add_timestamp >= remove_timestamp",
            (chat_id, contact_id),
        )
        .await?;
    Ok(exists)
}

/// Loads the first active contact of a chat in a single SQL query.
///
/// Mirrors `get_chat_contacts(context, chat_id)` followed by `Contact::get_by_id(...)`
/// on its first entry, without performing two separate round-trips.
pub async fn load_first_chat_contact(
    context: &Context,
    chat_id: ChatId,
) -> Result<Option<Contact>> {
    let contact = context
        .sql
        .query_row_optional(
            "SELECT c.name, c.addr, c.origin, c.blocked, c.last_seen,
                    c.authname, c.param, c.status, c.is_bot, c.fingerprint,
                    cc.contact_id
               FROM chats_contacts cc
               INNER JOIN contacts c
                       ON c.id=cc.contact_id
              WHERE cc.chat_id=? AND cc.add_timestamp >= cc.remove_timestamp
              ORDER BY c.id=1, c.last_seen DESC, c.id DESC
              LIMIT 1;",
            (chat_id,),
            |row| {
                let contact_id: ContactId = row.get(10)?;
                Contact::from_row(contact_id, row)
            },
        )
        .await?;
    if let Some(mut contact) = contact {
        contact.finalize_loaded(context).await?;
        Ok(Some(contact))
    } else {
        Ok(None)
    }
}

/// Returns a vector of contact IDs for given chat ID.
pub async fn get_chat_contacts(context: &Context, chat_id: ChatId) -> Result<Vec<ContactId>> {
    // Single chats do not include SELF.  Group chats do (as it may happen that one is deleted from a
    // groupchat but the chats stays visible, moreover, this makes displaying lists easier)
    context
        .sql
        .query_map_vec(
            "SELECT cc.contact_id
               FROM chats_contacts cc
               LEFT JOIN contacts c
                      ON c.id=cc.contact_id
              WHERE cc.chat_id=? AND cc.add_timestamp >= cc.remove_timestamp
              ORDER BY c.id=1, c.last_seen DESC, c.id DESC;",
            (chat_id,),
            |row| {
                let contact_id: ContactId = row.get(0)?;
                Ok(contact_id)
            },
        )
        .await
}

/// Returns a vector of contact IDs for given chat ID that are no longer part of the group.
///
/// Members that have been removed recently are in the beginning of the list.
pub async fn get_past_chat_contacts(context: &Context, chat_id: ChatId) -> Result<Vec<ContactId>> {
    let now = time();
    context
        .sql
        .query_map_vec(
            "SELECT cc.contact_id
             FROM chats_contacts cc
             LEFT JOIN contacts c
                  ON c.id=cc.contact_id
             WHERE cc.chat_id=?
             AND cc.add_timestamp < cc.remove_timestamp
             AND ? < cc.remove_timestamp
             ORDER BY c.id=1, cc.remove_timestamp DESC, c.id DESC",
            (chat_id, now.saturating_sub(60 * 24 * 3600)),
            |row| {
                let contact_id: ContactId = row.get(0)?;
                Ok(contact_id)
            },
        )
        .await
}

/// Creates an encrypted group chat.
pub async fn create_group(context: &Context, name: &str) -> Result<ChatId> {
    create_group_ext(context, Sync, create_id(), name).await
}

/// Creates an unencrypted group chat.
pub async fn create_group_unencrypted(context: &Context, name: &str) -> Result<ChatId> {
    create_group_ext(context, Sync, String::new(), name).await
}

/// Creates a group chat.
///
/// * `sync` - Whether a multi-device synchronization message should be sent. Ignored for
///   unencrypted chats currently.
/// * `grpid` - Group ID. Iff nonempty, the chat is encrypted (with key-contacts).
/// * `name` - Chat name.
///
/// NB: Unencrypted chats with similar names and the same members are merged on other devices, but
/// usually users don't create such chats and look up the existing one instead, so chat split on the
/// first device is acceptable.
pub(crate) async fn create_group_ext(
    context: &Context,
    sync: sync::Sync,
    grpid: String,
    name: &str,
) -> Result<ChatId> {
    let mut chat_name = sanitize_single_line(name);
    if chat_name.is_empty() {
        // We can't just fail because the user would lose the work already done in the UI like
        // selecting members.
        error!(context, "Invalid chat name: {name}.");
        chat_name = "…".to_string();
    }

    let timestamp = time();
    let row_id = context
        .sql
        .insert(
            "INSERT INTO chats
        (type, name, name_normalized, grpid, param, created_timestamp)
        VALUES(?, ?, ?, ?, \'U=1\', ?)",
            (
                Chattype::Group,
                &chat_name,
                normalize_text(&chat_name),
                &grpid,
                timestamp,
            ),
        )
        .await?;

    let chat_id = ChatId::new(u32::try_from(row_id)?);
    add_to_chat_contacts_table(context, timestamp, chat_id, &[ContactId::SELF]).await?;

    context.emit_msgs_changed_without_ids();
    chatlist_events::emit_chatlist_changed(context);
    chatlist_events::emit_chatlist_item_changed(context, chat_id);

    if !grpid.is_empty() {
        // Add "Messages are end-to-end encrypted." message.
        chat_id.add_e2ee_notice(context, timestamp).await?;
    }

    if !context.get_config_bool(Config::Bot).await?
        && !context.get_config_bool(Config::SkipStartMessages).await?
    {
        let text = if !grpid.is_empty() {
            // Add "Others will only see this group after you sent a first message." message.
            stock_str::new_group_send_first_message(context)
        } else {
            // Add "Messages in this chat use classic email and are not encrypted." message.
            stock_str::chat_unencrypted_explanation(context)
        };
        chat_id.add_start_info_message(context, &text).await?;
    }
    if let (true, true) = (sync.into(), !grpid.is_empty()) {
        let id = SyncId::Grpid(grpid);
        let action = SyncAction::CreateGroupEncrypted(chat_name);
        chat_sync(context, id, action).await.log_err(context).ok();
    }
    Ok(chat_id)
}

/// Create a new, outgoing **broadcast channel**
/// (called "Channel" in the UI).
///
/// Broadcast channels are similar to groups on the sending device,
/// however, recipients get the messages in a read-only chat
/// and will not see who the other members are.
///
/// Called `broadcast` here rather than `channel`,
/// because the word "channel" already appears a lot in the code,
/// which would make it hard to grep for it.
///
/// Returns the created chat's id.
pub async fn create_broadcast(context: &Context, chat_name: String) -> Result<ChatId> {
    let grpid = create_id();
    let secret = create_broadcast_secret();
    create_out_broadcast_ext(context, Sync, grpid, chat_name, secret).await
}

const SQL_INSERT_BROADCAST_SECRET: &str =
    "INSERT INTO broadcast_secrets (chat_id, secret) VALUES (?, ?)
    ON CONFLICT(chat_id) DO UPDATE SET secret=excluded.secret";

pub(crate) async fn create_out_broadcast_ext(
    context: &Context,
    sync: sync::Sync,
    grpid: String,
    chat_name: String,
    secret: String,
) -> Result<ChatId> {
    let chat_name = sanitize_single_line(&chat_name);
    if chat_name.is_empty() {
        bail!("Invalid broadcast channel name: {chat_name}.");
    }

    let timestamp = time();
    let trans_fn = |t: &mut rusqlite::Transaction| -> Result<ChatId> {
        let cnt: u32 = t.query_row(
            "SELECT COUNT(*) FROM chats WHERE grpid=?",
            (&grpid,),
            |row| row.get(0),
        )?;
        ensure!(cnt == 0, "{cnt} chats exist with grpid {grpid}");
        let mut params: Params = Params::new();
        params.update_timestamp(Param::GroupNameTimestamp, time());

        t.execute(
            "INSERT INTO chats
            (type, name, name_normalized, grpid, created_timestamp, muted_until, param)
            VALUES(?, ?, ?, ?, ?, ?, ?)",
            (
                Chattype::OutBroadcast,
                &chat_name,
                normalize_text(&chat_name),
                &grpid,
                timestamp,
                MuteDuration::Forever,
                params.to_string(),
            ),
        )?;
        let chat_id = ChatId::new(t.last_insert_rowid().try_into()?);

        t.execute(SQL_INSERT_BROADCAST_SECRET, (chat_id, &secret))?;
        Ok(chat_id)
    };
    let chat_id = context.sql.transaction(trans_fn).await?;
    chat_id.add_e2ee_notice(context, timestamp).await?;

    context.emit_msgs_changed_without_ids();
    chatlist_events::emit_chatlist_changed(context);
    chatlist_events::emit_chatlist_item_changed(context, chat_id);

    if sync.into() {
        let id = SyncId::Grpid(grpid);
        let action = SyncAction::CreateOutBroadcast { chat_name, secret };
        chat_sync(context, id, action).await.log_err(context).ok();
    }

    Ok(chat_id)
}

pub(crate) async fn load_broadcast_secret(
    context: &Context,
    chat_id: ChatId,
) -> Result<Option<String>> {
    context
        .sql
        .query_get_value(
            "SELECT secret FROM broadcast_secrets WHERE chat_id=?",
            (chat_id,),
        )
        .await
}

pub(crate) async fn save_broadcast_secret(
    context: &Context,
    chat_id: ChatId,
    secret: &str,
) -> Result<()> {
    info!(context, "Saving broadcast secret for chat {chat_id}");
    context
        .sql
        .execute(SQL_INSERT_BROADCAST_SECRET, (chat_id, secret))
        .await?;

    Ok(())
}

pub(crate) async fn delete_broadcast_secret(context: &Context, chat_id: ChatId) -> Result<()> {
    info!(context, "Removing broadcast secret for chat {chat_id}");
    context
        .sql
        .execute("DELETE FROM broadcast_secrets WHERE chat_id=?", (chat_id,))
        .await?;

    Ok(())
}

/// Set chat contacts in the `chats_contacts` table.
pub(crate) async fn update_chat_contacts_table(
    context: &Context,
    timestamp: i64,
    id: ChatId,
    contacts: &BTreeSet<ContactId>,
) -> Result<()> {
    context
        .sql
        .transaction(move |transaction| {
            // Bump `remove_timestamp` to at least `now`
            // even for members from `contacts`.
            // We add members from `contacts` back below.
            transaction.execute(
                "UPDATE chats_contacts
                 SET remove_timestamp=MAX(add_timestamp+1, ?)
                 WHERE chat_id=?",
                (timestamp, id),
            )?;

            if !contacts.is_empty() {
                let mut statement = transaction.prepare(
                    "INSERT INTO chats_contacts (chat_id, contact_id, add_timestamp)
                     VALUES                     (?1,      ?2,         ?3)
                     ON CONFLICT (chat_id, contact_id)
                     DO UPDATE SET add_timestamp=remove_timestamp",
                )?;

                for contact_id in contacts {
                    // We bumped `add_timestamp` for existing rows above,
                    // so on conflict it is enough to set `add_timestamp = remove_timestamp`
                    // and this guarantees that `add_timestamp` is no less than `timestamp`.
                    statement.execute((id, contact_id, timestamp))?;
                }
            }
            Ok(())
        })
        .await?;
    Ok(())
}

/// Adds contacts to the `chats_contacts` table.
pub(crate) async fn add_to_chat_contacts_table(
    context: &Context,
    timestamp: i64,
    chat_id: ChatId,
    contact_ids: &[ContactId],
) -> Result<()> {
    context
        .sql
        .transaction(move |transaction| {
            let mut add_statement = transaction.prepare(
                "INSERT INTO chats_contacts (chat_id, contact_id, add_timestamp) VALUES(?1, ?2, ?3)
                 ON CONFLICT (chat_id, contact_id)
                 DO UPDATE SET add_timestamp=MAX(remove_timestamp, ?3)",
            )?;

            for contact_id in contact_ids {
                add_statement.execute((chat_id, contact_id, timestamp))?;
            }
            Ok(())
        })
        .await?;

    Ok(())
}

/// Removes a contact from the chat
/// by updating the `remove_timestamp`.
/// Returns whether the contact has been a chat member recently. If so, a removal message should be
/// sent.
pub(crate) async fn remove_from_chat_contacts_table(
    context: &Context,
    chat_id: ChatId,
    contact_id: ContactId,
) -> Result<bool> {
    let now = time();
    let is_past_member = context
        .sql
        .execute(
            "UPDATE chats_contacts
             SET remove_timestamp=MAX(add_timestamp+1, ?)
             WHERE chat_id=? AND contact_id=?",
            (now, chat_id, contact_id),
        )
        .await?
        > 0;
    Ok(is_past_member)
}

/// Removes a contact from the chat
/// without leaving a trace in the db.
/// Returns whether the contact was removed, even if it was a past contact. If so, a removal message
/// should be sent if the removal is issued by this device.
///
/// Note that if we call this function,
/// and then receive a message from another device
/// that doesn't know that this member was removed
/// then the group membership algorithm will wrongly re-add this member.
pub(crate) async fn remove_from_chat_contacts_table_without_trace(
    context: &Context,
    chat_id: ChatId,
    contact_id: ContactId,
) -> Result<bool> {
    let removed = context
        .sql
        .execute(
            "DELETE FROM chats_contacts
            WHERE chat_id=? AND contact_id=?",
            (chat_id, contact_id),
        )
        .await?
        > 0;
    Ok(removed)
}

/// Adds a contact to the chat.
/// If the group is promoted, also sends out a system message to all group members
pub async fn add_contact_to_chat(
    context: &Context,
    chat_id: ChatId,
    contact_id: ContactId,
) -> Result<()> {
    add_contact_to_chat_ext(context, Sync, chat_id, contact_id, false).await?;
    Ok(())
}

pub(crate) async fn add_contact_to_chat_ext(
    context: &Context,
    mut sync: sync::Sync,
    chat_id: ChatId,
    contact_id: ContactId,
    from_handshake: bool,
) -> Result<bool> {
    ensure!(!chat_id.is_special(), "can not add member to special chats");
    let contact = Contact::get_by_id(context, contact_id).await?;
    let mut msg = Message::new(Viewtype::default());

    chat_id.reset_gossiped_timestamp(context).await?;

    // this also makes sure, no contacts are added to special or single chats
    let mut chat = Chat::load_from_db(context, chat_id).await?;
    ensure!(
        chat.typ == Chattype::Group || (from_handshake && chat.typ == Chattype::OutBroadcast),
        "{chat_id} is not a group where one can add members",
    );
    ensure!(
        Contact::real_exists_by_id(context, contact_id).await? || contact_id == ContactId::SELF,
        "invalid contact_id {contact_id} for adding to group"
    );
    ensure!(
        chat.typ != Chattype::OutBroadcast || contact_id != ContactId::SELF,
        "Cannot add SELF to broadcast channel."
    );
    match chat.is_encrypted(context).await? {
        true => ensure!(
            contact.is_key_contact(),
            "Only key-contacts can be added to encrypted chats"
        ),
        false => ensure!(
            !contact.is_key_contact(),
            "Only address-contacts can be added to unencrypted chats"
        ),
    }

    if !chat.is_self_in_chat(context).await? {
        context.emit_event(EventType::ErrorSelfNotInGroup(
            "Cannot add contact to group; self not in group.".into(),
        ));
        warn!(
            context,
            "Can not add contact because the account is not part of the group/broadcast."
        );
        return Ok(false);
    }
    if from_handshake && chat.param.get_int(Param::Unpromoted).unwrap_or_default() == 1 {
        let now = time();
        chat.param
            .remove(Param::Unpromoted)
            .set_i64(Param::GroupNameTimestamp, now)
            .set_i64(Param::GroupDescriptionTimestamp, now);
        chat.update_param(context).await?;
    }
    if context.is_self_addr(contact.get_addr()).await? {
        // ourself is added using ContactId::SELF, do not add this address explicitly.
        // if SELF is not in the group, members cannot be added at all.
        warn!(
            context,
            "Invalid attempt to add self e-mail address to group."
        );
        return Ok(false);
    }

    if is_contact_in_chat(context, chat_id, contact_id).await? {
        if !from_handshake {
            return Ok(true);
        }
    } else {
        // else continue and send status mail
        add_to_chat_contacts_table(context, time(), chat_id, &[contact_id]).await?;
    }
    if chat.is_promoted() {
        msg.viewtype = Viewtype::Text;

        let contact_addr = contact.get_addr().to_lowercase();
        let added_by = ContactId::SELF;
        msg.text = stock_str::msg_add_member_local(context, contact.id, added_by).await;
        msg.param.set_cmd(SystemMessage::MemberAddedToGroup);
        msg.param.set(Param::Arg, contact_addr);
        msg.param.set_int(Param::Arg2, from_handshake.into());
        let fingerprint = contact.fingerprint().map(|f| f.hex());
        msg.param.set_optional(Param::Arg4, fingerprint);
        msg.param
            .set_int(Param::ContactAddedRemoved, contact.id.to_u32() as i32);
        if chat.typ == Chattype::OutBroadcast {
            let secret = load_broadcast_secret(context, chat_id)
                .await?
                .context("Failed to find broadcast shared secret")?;
            msg.param.set(PARAM_BROADCAST_SECRET, secret);

            // We don't show "member added" info-messages in channels,
            // because there can be a lot members added,
            // and these messages would clutter the timeline.
            msg.hidden = true;
        }
        send_msg(context, chat_id, &mut msg).await?;

        sync = Nosync;
    }
    context.emit_event(EventType::ChatModified(chat_id));
    if sync.into() {
        chat.sync_contacts(context).await.log_err(context).ok();
    }
    if chat.typ == Chattype::OutBroadcast {
        let msgs = get_broadcast_msgs_to_resend(context, chat_id).await?;
        resend_msgs_ext(context, &msgs, contact.fingerprint())
            .await
            .log_err(context)
            .ok();
    }
    Ok(true)
}

/// Get the messages to resend to a newly joined broadcast member.
///
/// These are the most recent messages plus some of the latest pinned messages.
///
/// Regarding webxdcs: It is not trivial to resend only the own status updates,
/// and it is not trivial to resend them only to the newly-joined member,
/// so that for now, webxdcs are not resend at all.
pub(super) async fn get_broadcast_msgs_to_resend(
    context: &Context,
    chat_id: ChatId,
) -> Result<Vec<MsgId>> {
    let msgs = context
        .sql
        .query_map_vec(
            "
SELECT id, timestamp FROM msgs WHERE id IN
    (
        SELECT id FROM msgs WHERE chat_id=?1 -- UNION requires simple SELECT statements without LIMIT; therefore the sub-SELECT
            AND pinned=1 AND hidden=0 AND type!=?2
            ORDER BY timestamp DESC, id DESC LIMIT ?3
    )
UNION SELECT id, timestamp FROM msgs WHERE id IN
    (
        SELECT id FROM msgs WHERE chat_id=?1
            AND hidden=0 AND type!=?2
            AND NOT (param GLOB '*\nS=*' OR param GLOB 'S=*' OR from_id=?4 OR to_id=?4) -- Exclude info and system messages
            ORDER BY timestamp DESC, id DESC LIMIT ?3
    )
ORDER BY timestamp DESC, id DESC -- final ORDER BY is needed as UNION does not guarantee ordering",
            (
                chat_id,
                Viewtype::Webxdc,
                constants::N_MSGS_TO_NEW_BROADCAST_MEMBER as u32,
                ContactId::INFO,
            ),
            |row: &rusqlite::Row| Ok(row.get::<_, MsgId>(0)?),
        )
        .await?
        .into_iter()
        .rev()
        .collect();
    Ok(msgs)
}

/// Returns true if an avatar should be attached in the given chat.
///
/// This function does not check if the avatar is set.
/// If avatar is not set and this function returns `true`,
/// a `Chat-User-Avatar: 0` header should be sent to reset the avatar.
#[expect(clippy::arithmetic_side_effects)]
pub(crate) async fn shall_attach_selfavatar(context: &Context, chat_id: ChatId) -> Result<bool> {
    let timestamp_some_days_ago = time() - DC_RESEND_USER_AVATAR_DAYS * 24 * 60 * 60;
    let needs_attach = context
        .sql
        .query_map(
            "SELECT c.selfavatar_sent
             FROM chats_contacts cc
             LEFT JOIN contacts c ON c.id=cc.contact_id
             WHERE cc.chat_id=? AND cc.contact_id!=? AND cc.add_timestamp >= cc.remove_timestamp",
            (chat_id, ContactId::SELF),
            |row| {
                let selfavatar_sent: i64 = row.get(0)?;
                Ok(selfavatar_sent)
            },
            |rows| {
                let mut needs_attach = false;
                for row in rows {
                    let selfavatar_sent = row?;
                    if selfavatar_sent < timestamp_some_days_ago {
                        needs_attach = true;
                    }
                }
                Ok(needs_attach)
            },
        )
        .await?;
    Ok(needs_attach)
}

/// Removes contact from the chat.
pub async fn remove_contact_from_chat(
    context: &Context,
    chat_id: ChatId,
    contact_id: ContactId,
) -> Result<()> {
    ensure!(
        !chat_id.is_special(),
        "bad chat_id, can not be special chat: {chat_id}"
    );
    ensure!(
        !contact_id.is_special() || contact_id == ContactId::SELF,
        "Cannot remove special contact"
    );

    let chat = Chat::load_from_db(context, chat_id).await?;
    if chat.typ == Chattype::InBroadcast {
        ensure!(
            contact_id == ContactId::SELF,
            "Cannot remove other member from incoming broadcast channel"
        );
        delete_broadcast_secret(context, chat_id).await?;
    }

    ensure!(
        matches!(
            chat.typ,
            Chattype::Group | Chattype::OutBroadcast | Chattype::InBroadcast
        ),
        "Cannot remove members from non-group chats."
    );

    if !chat.is_self_in_chat(context).await? {
        let err_msg =
            format!("Cannot remove contact {contact_id} from chat {chat_id}: self not in group.");
        context.emit_event(EventType::ErrorSelfNotInGroup(err_msg.clone()));
        bail!("{err_msg}");
    }

    let mut sync = Nosync;

    let removed = if chat.is_promoted() && chat.typ != Chattype::OutBroadcast {
        remove_from_chat_contacts_table(context, chat_id, contact_id).await?
    } else {
        remove_from_chat_contacts_table_without_trace(context, chat_id, contact_id).await?
    };
    if !removed {
        return Ok(());
    }

    // We do not return an error if the contact does not exist in the database.
    // This allows to delete dangling references to deleted contacts
    // in case of the database becoming inconsistent due to a bug.
    if let Some(contact) = Contact::get_by_id_optional(context, contact_id).await? {
        if chat.is_promoted() {
            let addr = contact.get_addr();
            let fingerprint = contact.fingerprint().map(|f| f.hex());

            let res =
                send_member_removal_msg(context, &chat, contact_id, addr, fingerprint.as_deref())
                    .await;

            if contact_id == ContactId::SELF {
                res?;
            } else if let Err(e) = res {
                warn!(
                    context,
                    "remove_contact_from_chat({chat_id}, {contact_id}): send_msg() failed: {e:#}."
                );
            }
        } else {
            sync = Sync;
        }
    }
    context.emit_event(EventType::ChatModified(chat_id));
    if sync.into() {
        chat.sync_contacts(context).await.log_err(context).ok();
    }

    Ok(())
}

async fn send_member_removal_msg(
    context: &Context,
    chat: &Chat,
    contact_id: ContactId,
    addr: &str,
    fingerprint: Option<&str>,
) -> Result<MsgId> {
    let mut msg = Message::new(Viewtype::Text);

    if contact_id == ContactId::SELF && chat.typ == Chattype::InBroadcast {
        msg.text = stock_str::msg_you_left_broadcast(context);
    } else {
        msg.text = stock_str::msg_del_member_local(context, contact_id, ContactId::SELF).await;
    }

    msg.param.set_cmd(SystemMessage::MemberRemovedFromGroup);
    msg.param.set(Param::Arg, addr.to_lowercase());
    msg.param.set_optional(Param::Arg4, fingerprint);
    msg.param
        .set(Param::ContactAddedRemoved, contact_id.to_u32());

    send_msg(context, chat.id, &mut msg).await
}

/// Set group or broadcast channel description.
///
/// If the group is already _promoted_ (any message was sent to the group),
/// or if this is a brodacast channel,
/// all members are informed by a special status message that is sent automatically by this function.
///
/// Sends out #DC_EVENT_CHAT_MODIFIED and #DC_EVENT_MSGS_CHANGED if a status message was sent.
///
/// See also [`get_chat_description`]
pub async fn set_chat_description(
    context: &Context,
    chat_id: ChatId,
    new_description: &str,
) -> Result<()> {
    set_chat_description_ext(context, Sync, chat_id, new_description).await
}

pub(super) async fn set_chat_description_ext(
    context: &Context,
    mut sync: sync::Sync,
    chat_id: ChatId,
    new_description: &str,
) -> Result<()> {
    let new_description = sanitize_bidi_characters(new_description.trim());

    ensure!(!chat_id.is_special(), "Invalid chat ID");

    let chat = Chat::load_from_db(context, chat_id).await?;
    ensure!(
        chat.typ == Chattype::Group || chat.typ == Chattype::OutBroadcast,
        "Can only set description for groups / broadcasts"
    );
    ensure!(
        !chat.grpid.is_empty(),
        "Cannot set description for ad hoc groups"
    );
    if !chat.is_self_in_chat(context).await? {
        context.emit_event(EventType::ErrorSelfNotInGroup(
            "Cannot set chat description; self not in group".into(),
        ));
        bail!("Cannot set chat description; self not in group");
    }

    let old_description = get_chat_description(context, chat_id).await?;
    if old_description == new_description {
        return Ok(());
    }

    context
        .sql
        .execute(
            "INSERT OR REPLACE INTO chats_descriptions(chat_id, description) VALUES(?, ?)",
            (chat_id, &new_description),
        )
        .await?;

    if chat.is_promoted() {
        let mut msg = Message::new(Viewtype::Text);
        msg.text = stock_str::msg_chat_description_changed(context, ContactId::SELF).await;
        msg.param.set_cmd(SystemMessage::GroupDescriptionChanged);

        msg.id = send_msg(context, chat_id, &mut msg).await?;
        context.emit_msgs_changed(chat_id, msg.id);
        sync = Nosync;
    }
    context.emit_event(EventType::ChatModified(chat_id));

    if sync.into() {
        chat.sync(context, SyncAction::SetDescription(new_description))
            .await
            .log_err(context)
            .ok();
    }

    Ok(())
}

/// Load the chat description from the database.
///
/// UIs show this in the profile page of the chat,
/// it is settable by [`set_chat_description`]
pub async fn get_chat_description(context: &Context, chat_id: ChatId) -> Result<String> {
    let description = context
        .sql
        .query_get_value(
            "SELECT description FROM chats_descriptions WHERE chat_id=?",
            (chat_id,),
        )
        .await?
        .unwrap_or_default();
    Ok(description)
}

/// Sets group, mailing list, or broadcast channel chat name.
///
/// If the group is already _promoted_ (any message was sent to the group),
/// or if this is a brodacast channel,
/// all members are informed by a special status message that is sent automatically by this function.
///
/// Sends out #DC_EVENT_CHAT_MODIFIED and #DC_EVENT_MSGS_CHANGED if a status message was sent.
pub async fn set_chat_name(context: &Context, chat_id: ChatId, new_name: &str) -> Result<()> {
    rename_ext(context, Sync, chat_id, new_name).await
}

pub(super) async fn rename_ext(
    context: &Context,
    mut sync: sync::Sync,
    chat_id: ChatId,
    new_name: &str,
) -> Result<()> {
    let new_name = sanitize_single_line(new_name);
    /* the function only sets the names of group chats; single chats get their names from the contacts */
    let mut success = false;

    ensure!(!new_name.is_empty(), "Invalid name");
    ensure!(!chat_id.is_special(), "Invalid chat ID");

    let chat = Chat::load_from_db(context, chat_id).await?;
    let mut msg = Message::new(Viewtype::default());

    if chat.typ == Chattype::Group
        || chat.typ == Chattype::Mailinglist
        || chat.typ == Chattype::OutBroadcast
    {
        if chat.name == new_name {
            success = true;
        } else if !chat.is_self_in_chat(context).await? {
            context.emit_event(EventType::ErrorSelfNotInGroup(
                "Cannot set chat name; self not in group".into(),
            ));
        } else {
            context
                .sql
                .execute(
                    "UPDATE chats SET name=?, name_normalized=? WHERE id=?",
                    (&new_name, normalize_text(&new_name), chat_id),
                )
                .await?;
            if chat.is_promoted()
                && !chat.is_mailing_list()
                && sanitize_single_line(&chat.name) != new_name
            {
                msg.viewtype = Viewtype::Text;
                msg.text = if chat.typ == Chattype::OutBroadcast {
                    stock_str::msg_broadcast_name_changed(context, &chat.name, &new_name)
                } else {
                    stock_str::msg_grp_name(context, &chat.name, &new_name, ContactId::SELF).await
                };
                msg.param.set_cmd(SystemMessage::GroupNameChanged);
                if !chat.name.is_empty() {
                    msg.param.set(Param::Arg, &chat.name);
                }
                msg.id = send_msg(context, chat_id, &mut msg).await?;
                context.emit_msgs_changed(chat_id, msg.id);
                sync = Nosync;
            }
            context.emit_event(EventType::ChatModified(chat_id));
            chatlist_events::emit_chatlist_item_changed(context, chat_id);
            success = true;
        }
    }

    if !success {
        bail!("Failed to set name");
    }
    if sync.into() && chat.name != new_name {
        let sync_name = new_name.to_string();
        chat.sync(context, SyncAction::Rename(sync_name))
            .await
            .log_err(context)
            .ok();
    }
    Ok(())
}

/// Sets a new profile image for the chat.
///
/// The profile image can only be set when you are a member of the
/// chat.  To remove the profile image pass an empty string for the
/// `new_image` parameter.
pub async fn set_chat_profile_image(
    context: &Context,
    chat_id: ChatId,
    new_image: &str, // XXX use PathBuf
) -> Result<()> {
    ensure!(!chat_id.is_special(), "Invalid chat ID");
    let mut chat = Chat::load_from_db(context, chat_id).await?;
    ensure!(
        chat.typ == Chattype::Group || chat.typ == Chattype::OutBroadcast,
        "Can only set profile image for groups / broadcasts"
    );
    ensure!(
        !chat.grpid.is_empty(),
        "Cannot set profile image for ad hoc groups"
    );
    /* we should respect this - whatever we send to the group, it gets discarded anyway! */
    if !chat.is_self_in_chat(context).await? {
        context.emit_event(EventType::ErrorSelfNotInGroup(
            "Cannot set chat profile image; self not in group.".into(),
        ));
        bail!("Failed to set profile image");
    }
    let mut msg = Message::new(Viewtype::Text);
    msg.param
        .set_int(Param::Cmd, SystemMessage::GroupImageChanged as i32);
    if new_image.is_empty() {
        chat.param.remove(Param::ProfileImage);
        msg.param.remove(Param::Arg);
        msg.text = if chat.typ == Chattype::OutBroadcast {
            stock_str::msg_broadcast_img_changed(context)
        } else {
            stock_str::msg_grp_img_deleted(context, ContactId::SELF).await
        };
    } else {
        let mut image_blob = BlobObject::create_and_deduplicate(
            context,
            Path::new(new_image),
            Path::new(new_image),
        )?;
        image_blob.recode_to_avatar_size(context).await?;
        chat.param.set(Param::ProfileImage, image_blob.as_name());
        msg.param.set(Param::Arg, image_blob.as_name());
        msg.text = if chat.typ == Chattype::OutBroadcast {
            stock_str::msg_broadcast_img_changed(context)
        } else {
            stock_str::msg_grp_img_changed(context, ContactId::SELF).await
        };
    }
    chat.update_param(context).await?;
    if chat.is_promoted() {
        msg.id = send_msg(context, chat_id, &mut msg).await?;
        context.emit_msgs_changed(chat_id, msg.id);
    }
    context.emit_event(EventType::ChatModified(chat_id));
    chatlist_events::emit_chatlist_item_changed(context, chat_id);
    Ok(())
}

#[cfg(test)]
#[path = "group.spec.rs"]
mod tests;
