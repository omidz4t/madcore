//! Message list queries, media queries, and noticed/fresh state updates.

use std::collections::BTreeMap;

use anyhow::{Result, ensure};

use super::{ChatId, ChatItem};
use crate::chatlist_events;
use crate::config::Config;
use crate::constants::Blocked;
use crate::context::Context;
use crate::ephemeral::start_chat_ephemeral_timers;
use crate::events::EventType;
use crate::message::{self, MessageState, MsgId, Viewtype};
use crate::receive_imf::ReceivedMsg;
use crate::tools::gm2local_offset;

/// Chat message list request options.
#[derive(Debug)]
pub struct MessageListOptions {
    /// Add day markers before each date regarding the local timezone.
    pub add_daymarker: bool,
}

/// Returns all messages belonging to the chat.
pub async fn get_chat_msgs(context: &Context, chat_id: ChatId) -> Result<Vec<ChatItem>> {
    get_chat_msgs_ext(
        context,
        chat_id,
        MessageListOptions {
            add_daymarker: false,
        },
    )
    .await
}

/// Returns messages belonging to the chat according to the given options,
/// sorted by oldest message first.
#[expect(clippy::arithmetic_side_effects)]
pub async fn get_chat_msgs_ext(
    context: &Context,
    chat_id: ChatId,
    options: MessageListOptions,
) -> Result<Vec<ChatItem>> {
    let MessageListOptions { add_daymarker } = options;
    let process_row = |row: &rusqlite::Row| Ok((row.get::<_, i64>(1)?, row.get::<_, MsgId>(0)?));
    let process_rows = |rows: rusqlite::AndThenRows<_>| {
        let mut ret = Vec::new();
        let mut last_day = 0;
        let cnv_to_local = gm2local_offset();

        for row in rows {
            let (ts, curr_id): (i64, MsgId) = row?;
            if add_daymarker {
                let curr_local_timestamp = ts + cnv_to_local;
                let secs_in_day = 86400;
                let curr_day = curr_local_timestamp / secs_in_day;
                if curr_day != last_day {
                    ret.push(ChatItem::DayMarker {
                        timestamp: curr_day * secs_in_day - cnv_to_local,
                    });
                    last_day = curr_day;
                }
            }
            ret.push(ChatItem::Message { msg_id: curr_id });
        }
        Ok(ret)
    };

    let items = context
        .sql
        .query_map(
            "SELECT m.id, m.timestamp
               FROM msgs m
              WHERE m.chat_id=?
                AND m.hidden=0
              ORDER BY m.timestamp, m.id;",
            (chat_id,),
            process_row,
            process_rows,
        )
        .await?;
    Ok(items)
}

/// Marks all unread messages in all chats as noticed.
/// Ignores messages from blocked contacts, but does not ignore messages in muted chats.
pub async fn marknoticed_all_chats(context: &Context) -> Result<()> {
    // The sql statement here is similar to the one in get_fresh_msgs
    let list = context
        .sql
        .query_map_vec(
            "SELECT DISTINCT(c.id)
                 FROM msgs m
                 INNER JOIN chats c
                        ON m.chat_id=c.id
                 WHERE m.state=?
                   AND m.hidden=0
                   AND m.chat_id>9
                   AND c.blocked=0;",
            (MessageState::InFresh,),
            |row| {
                let chat_id: ChatId = row.get(0)?;
                Ok(chat_id)
            },
        )
        .await?;

    for chat_id in list {
        marknoticed_chat(context, chat_id).await?;
    }

    Ok(())
}

/// Marks all messages in the chat as noticed.
/// If the given chat-id is the archive-link, marks all messages in all archived chats as noticed.
pub async fn marknoticed_chat(context: &Context, chat_id: ChatId) -> Result<()> {
    // "WHERE" below uses the index `(state, hidden, chat_id)`, see get_fresh_msg_cnt() for reasoning
    // the additional SELECT statement may speed up things as no write-blocking is needed.
    if chat_id.is_archived_link() {
        let chat_ids_in_archive = context
            .sql
            .query_map_vec(
                "SELECT DISTINCT(m.chat_id) FROM msgs m
                    LEFT JOIN chats c ON m.chat_id=c.id
                    WHERE m.state=10 AND m.hidden=0 AND m.chat_id>9 AND c.archived=1",
                (),
                |row| {
                    let chat_id: ChatId = row.get(0)?;
                    Ok(chat_id)
                },
            )
            .await?;
        if chat_ids_in_archive.is_empty() {
            return Ok(());
        }

        context
            .sql
            .transaction(|transaction| {
                let mut stmt = transaction.prepare(
                    "UPDATE msgs SET state=13 WHERE state=10 AND hidden=0 AND chat_id = ?",
                )?;
                for chat_id_in_archive in &chat_ids_in_archive {
                    stmt.execute((chat_id_in_archive,))?;
                }
                Ok(())
            })
            .await?;

        for chat_id_in_archive in chat_ids_in_archive {
            start_chat_ephemeral_timers(context, chat_id_in_archive).await?;
            context.emit_event(EventType::MsgsNoticed(chat_id_in_archive));
            chatlist_events::emit_chatlist_item_changed(context, chat_id_in_archive);
        }
    } else {
        start_chat_ephemeral_timers(context, chat_id).await?;

        let noticed_msgs_count = context
            .sql
            .execute(
                "UPDATE msgs
            SET state=?
          WHERE state=?
            AND hidden=0
            AND chat_id=?;",
                (MessageState::InNoticed, MessageState::InFresh, chat_id),
            )
            .await?;

        // This is to trigger emitting `MsgsNoticed` on other devices when reactions are noticed
        // locally (i.e. when the chat was opened locally).
        let hidden_messages = context
            .sql
            .query_map_vec(
                "SELECT id FROM msgs
                    WHERE state=?
                      AND hidden=1
                      AND chat_id=?
                    ORDER BY id LIMIT 100", // LIMIT to 100 in order to avoid blocking the UI too long, usually there will be less than 100 messages anyway
                (MessageState::InFresh, chat_id), // No need to check for InNoticed messages, because reactions are never InNoticed
                |row| {
                    let msg_id: MsgId = row.get(0)?;
                    Ok(msg_id)
                },
            )
            .await?;
        message::markseen_msgs(context, hidden_messages).await?;
        if noticed_msgs_count == 0 {
            return Ok(());
        }
    }

    context.emit_event(EventType::MsgsNoticed(chat_id));
    chatlist_events::emit_chatlist_item_changed(context, chat_id);
    context.on_archived_chats_maybe_noticed();
    Ok(())
}

/// Marks messages preceding outgoing messages as noticed.
///
/// In a chat, if there is an outgoing message, it can be assumed that all previous
/// messages were noticed. So, this function takes a Vec of messages that were
/// just received, and for all the outgoing messages, it marks all
/// previous messages as noticed.
pub(crate) async fn mark_old_messages_as_noticed(
    context: &Context,
    mut msgs: Vec<ReceivedMsg>,
) -> Result<()> {
    if context.get_config_bool(Config::TeamProfile).await? {
        return Ok(());
    }

    msgs.retain(|m| m.state.is_outgoing());
    if msgs.is_empty() {
        return Ok(());
    }

    let mut msgs_by_chat: BTreeMap<ChatId, ReceivedMsg> = BTreeMap::new();
    for msg in msgs {
        let chat_id = msg.chat_id;
        if let Some(existing_msg) = msgs_by_chat.get(&chat_id) {
            if msg.sort_timestamp > existing_msg.sort_timestamp {
                msgs_by_chat.insert(chat_id, msg);
            }
        } else {
            msgs_by_chat.insert(chat_id, msg);
        }
    }

    let changed_chats = context
        .sql
        .transaction(|transaction| {
            let mut changed_chats = Vec::new();
            for (_, msg) in msgs_by_chat {
                let changed_rows = transaction.execute(
                    "UPDATE msgs
            SET state=?
          WHERE state=?
            AND hidden=0
            AND chat_id=?
            AND timestamp<=?;",
                    (
                        MessageState::InNoticed,
                        MessageState::InFresh,
                        msg.chat_id,
                        msg.sort_timestamp,
                    ),
                )?;
                if changed_rows > 0 {
                    changed_chats.push(msg.chat_id);
                }
            }
            Ok(changed_chats)
        })
        .await?;

    if !changed_chats.is_empty() {
        info!(
            context,
            "Marking chats as noticed because there are newer outgoing messages: {changed_chats:?}."
        );
        context.on_archived_chats_maybe_noticed();
    }

    for c in changed_chats {
        start_chat_ephemeral_timers(context, c).await?;
        context.emit_event(EventType::MsgsNoticed(c));
        chatlist_events::emit_chatlist_item_changed(context, c);
    }

    Ok(())
}

/// Marks last incoming message in a chat as fresh.
pub async fn markfresh_chat(context: &Context, chat_id: ChatId) -> Result<()> {
    let affected_rows = context
        .sql
        .execute(
            "UPDATE msgs
                SET state=?1
              WHERE id=(SELECT id
                          FROM msgs
                         WHERE state IN (?1, ?2, ?3) AND hidden=0 AND chat_id=?4
                      ORDER BY timestamp DESC, id DESC
                         LIMIT 1)
                AND state!=?1",
            (
                MessageState::InFresh,
                MessageState::InNoticed,
                MessageState::InSeen,
                chat_id,
            ),
        )
        .await?;

    if affected_rows == 0 {
        return Ok(());
    }

    context.emit_msgs_changed_without_msg_id(chat_id);
    chatlist_events::emit_chatlist_item_changed(context, chat_id);

    Ok(())
}

/// Returns all database message IDs of the given types.
///
/// If `chat_id` is None, return messages from any chat.
///
/// `Viewtype::Unknown` can be used for `msg_type2` and `msg_type3`
/// if less than 3 viewtypes are requested.
pub async fn get_chat_media(
    context: &Context,
    chat_id: Option<ChatId>,
    msg_type: Viewtype,
    msg_type2: Viewtype,
    msg_type3: Viewtype,
) -> Result<Vec<MsgId>> {
    let is_webxdc_only = msg_type == Viewtype::Webxdc
        && msg_type2 == Viewtype::Unknown
        && msg_type3 == Viewtype::Unknown;

    let list = match (is_webxdc_only, chat_id) {
        (true, Some(chat_id)) => {
            if chat_id == ChatId::TRASH {
                return Ok(Vec::new());
            }
            context
                .sql
                .query_map_vec(
                    "SELECT id
                       FROM msgs
                      WHERE chat_id = ?
                        AND type = ?
                        AND hidden = 0
                      ORDER BY max(timestamp, timestamp_rcvd), id;",
                    (chat_id, Viewtype::Webxdc),
                    |row| row.get::<_, MsgId>(0).map_err(Into::into),
                )
                .await?
        }
        (true, None) => {
            context
                .sql
                .query_map_vec(
                    "SELECT id
                       FROM msgs
                      WHERE chat_id != ?
                        AND type = ?
                        AND hidden = 0
                      ORDER BY max(timestamp, timestamp_rcvd), id;",
                    (ChatId::TRASH, Viewtype::Webxdc),
                    |row| row.get::<_, MsgId>(0).map_err(Into::into),
                )
                .await?
        }
        (false, Some(chat_id)) => {
            if chat_id == ChatId::TRASH {
                return Ok(Vec::new());
            }
            let t2 = if msg_type2 != Viewtype::Unknown {
                msg_type2
            } else {
                msg_type
            };
            let t3 = if msg_type3 != Viewtype::Unknown {
                msg_type3
            } else {
                msg_type
            };
            context
                .sql
                .query_map_vec(
                    "SELECT id
                       FROM msgs
                      WHERE chat_id = ?
                        AND hidden = 0
                        AND type IN (?, ?, ?)
                      ORDER BY timestamp, id;",
                    (chat_id, msg_type, t2, t3),
                    |row| row.get::<_, MsgId>(0).map_err(Into::into),
                )
                .await?
        }
        (false, None) => {
            let t2 = if msg_type2 != Viewtype::Unknown {
                msg_type2
            } else {
                msg_type
            };
            let t3 = if msg_type3 != Viewtype::Unknown {
                msg_type3
            } else {
                msg_type
            };
            context
                .sql
                .query_map_vec(
                    "SELECT id
                       FROM msgs
                      WHERE chat_id != ?
                        AND hidden = 0
                        AND type IN (?, ?, ?)
                      ORDER BY timestamp, id;",
                    (ChatId::TRASH, msg_type, t2, t3),
                    |row| row.get::<_, MsgId>(0).map_err(Into::into),
                )
                .await?
        }
    };
    Ok(list)
}

pub(crate) async fn get_chat_cnt(context: &Context) -> Result<usize> {
    if context.sql.is_open().await {
        // no database, no chats - this is no error (needed eg. for information)
        let count = context
            .sql
            .count("SELECT COUNT(*) FROM chats WHERE id>9 AND blocked=0;", ())
            .await?;
        Ok(count)
    } else {
        Ok(0)
    }
}

/// Returns a tuple of `(chatid, blocked)`.
pub(crate) async fn get_chat_id_by_grpid(
    context: &Context,
    grpid: &str,
) -> Result<Option<(ChatId, Blocked)>> {
    ensure!(!grpid.is_empty(), "Can't lookup empty group ID");
    context
        .sql
        .query_row_optional(
            "SELECT id, blocked FROM chats WHERE grpid=?;",
            (grpid,),
            |row| {
                let chat_id = row.get::<_, ChatId>(0)?;

                let b = row.get::<_, Option<Blocked>>(1)?.unwrap_or_default();
                Ok((chat_id, b))
            },
        )
        .await
}

impl Context {
    /// Emits the appropriate `MsgsChanged` event. Should be called if the number of unnoticed
    /// archived chats could decrease. In general we don't want to make an extra db query to know if
    /// a noticed chat is archived. Emitting events should be cheap, a false-positive `MsgsChanged`
    /// is ok.
    pub(crate) fn on_archived_chats_maybe_noticed(&self) {
        self.emit_msgs_changed_without_msg_id(ChatId::ARCHIVED_LINK);
    }
}

#[cfg(test)]
#[path = "query.spec.rs"]
mod tests;
