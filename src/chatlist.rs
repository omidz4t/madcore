//! # Chat list module.

use anyhow::{Context as _, Result, ensure};
use std::sync::LazyLock;

use crate::chat::{
    Chat, ChatId, ChatVisibility, special_chat_names_need_update_conn, update_special_chat_names,
};
use crate::constants::{
    Blocked, Chattype, DC_GCL_ADD_ALLDONE_HINT, DC_GCL_ARCHIVED_ONLY, DC_GCL_FOR_FORWARDING,
    DC_GCL_NO_SPECIALS,
};
use crate::contact::{Contact, ContactId};
use crate::context::Context;
use crate::log::warn;
use crate::message::{Message, MessageState, MsgId};
use crate::param::{Param, Params};
use crate::stock_str;
use crate::summary::Summary;
use crate::tools::IsNoneOrEmpty;

/// Regex to find out if a query should filter by unread messages.
pub static IS_UNREAD_FILTER: LazyLock<regex::Regex> =
    LazyLock::new(|| regex::Regex::new(r"\bis:unread\b").unwrap());

/// An object representing a single chatlist in memory.
///
/// Chatlist objects contain chat IDs and, if possible, message IDs belonging to them.
/// The chatlist object is not updated; if you want an update, you have to recreate the object.
///
/// For a **typical chat overview**, the idea is to get the list of all chats via dc_get_chatlist()
/// without any listflags (see below) and to implement a "virtual list" or so
/// (the count of chats is known by chatlist.len()).
///
/// Only for the items that are in view (the list may have several hundreds chats),
/// the UI should call chatlist.get_summary() then.
/// chatlist.get_summary() provides all elements needed for painting the item.
///
/// On a click of such an item, the UI should change to the chat view
/// and get all messages from this view via dc_get_chat_msgs().
/// Again, a "virtual list" is created (the count of messages is known)
/// and for each messages that is scrolled into view, dc_get_msg() is called then.
///
/// Why no listflags?
/// Without listflags, dc_get_chatlist() adds the archive "link" automatically as needed.
/// The UI can just render these items differently then.
#[derive(Debug)]
pub struct Chatlist {
    /// Stores pairs of `chat_id, message_id`
    ids: Vec<(ChatId, Option<MsgId>)>,
}

#[derive(Clone, Copy)]
struct ChatlistRow {
    chat_id: ChatId,
    msg_id: Option<MsgId>,
    priority: u8,
    sort_ts: i64,
}

fn lookup_single_chat_by_contact_conn(
    conn: &rusqlite::Connection,
    contact_id: ContactId,
) -> Result<ChatId> {
    let mut stmt = conn.prepare_cached(
        "SELECT c.id
           FROM chats c
          INNER JOIN chats_contacts j ON c.id=j.chat_id
          WHERE c.type=100  -- 100 = Chattype::Single
            AND c.id>9      -- 9 = ChatId::LAST_SPECIAL
            AND j.contact_id=?
          LIMIT 1;",
    )?;
    match stmt.query_row((contact_id,), |row| row.get(0)) {
        Ok(chat_id) => Ok(chat_id),
        Err(rusqlite::Error::QueryReturnedNoRows) => Ok(ChatId::default()),
        Err(err) => Err(err.into()),
    }
}

fn has_archived_chats_conn(conn: &rusqlite::Connection) -> Result<bool> {
    let mut stmt = conn.prepare_cached(
        "SELECT 1 FROM chats WHERE blocked!=? AND archived=? LIMIT 1;",
    )?;
    match stmt.query_row((Blocked::Yes, ChatVisibility::Archived), |_| Ok(true)) {
        Ok(exists) => Ok(exists),
        Err(rusqlite::Error::QueryReturnedNoRows) => Ok(false),
        Err(err) => Err(err.into()),
    }
}

fn sort_and_collect(
    rows: &mut [ChatlistRow],
    prefix_archived_link: bool,
    add_alldone_hint: bool,
) -> Vec<(ChatId, Option<MsgId>)> {
    rows.sort_unstable_by(|a, b| {
        b.priority
            .cmp(&a.priority)
            .then_with(|| b.sort_ts.cmp(&a.sort_ts))
            .then_with(|| b.msg_id.cmp(&a.msg_id))
            .then_with(|| a.chat_id.cmp(&b.chat_id))
    });
    let extra = usize::from(prefix_archived_link).saturating_add(usize::from(
        prefix_archived_link && rows.is_empty() && add_alldone_hint,
    ));
    let mut ids = Vec::with_capacity(rows.len().saturating_add(extra));
    if prefix_archived_link {
        ids.push((ChatId::ARCHIVED_LINK, None));
        if rows.is_empty() && add_alldone_hint {
            ids.push((ChatId::ALLDONE_HINT, None));
        }
    }
    ids.extend(rows.iter().map(|r| (r.chat_id, r.msg_id)));
    ids
}

async fn run_chatlist_search(
    context: &Context,
    flag_for_forwarding: bool,
    only_unread: bool,
    str_like_cmd: Option<String>,
    check_names: Option<(String, String)>,
) -> Result<Option<Vec<(ChatId, Option<MsgId>)>>> {
    context
        .sql
        .call(true, move |conn| {
            if let Some((dev_name, sav_name)) = check_names
                && special_chat_names_need_update_conn(conn, &dev_name, &sav_name)?
            {
                return Ok(None);
            }
            let skip_id = if flag_for_forwarding {
                lookup_single_chat_by_contact_conn(conn, ContactId::DEVICE)?
            } else {
                ChatId::new(0)
            };
            let mut rows = Vec::new();
            let mut collect_rows = |mut iter: rusqlite::Rows<'_>| -> Result<()> {
                while let Some(row) = iter.next()? {
                    let chat_id: ChatId = row.get(0)?;
                    let created_ts: i64 = row.get(1)?;
                    let msg_id: Option<MsgId> = row.get(2)?;
                    let msg_ts: Option<i64> = row.get(3)?;
                    rows.push(ChatlistRow {
                        chat_id,
                        msg_id,
                        priority: 0,
                        sort_ts: msg_ts.filter(|&ts| ts != 0).unwrap_or(created_ts),
                    });
                }
                Ok(())
            };

            match (only_unread, str_like_cmd) {
                (true, None) => {
                    // Loose index scan over `msgs_index7(state, hidden, chat_id, timestamp)`:
                    // jumps directly from one unread `chat_id` to the next in O(U log M)
                    // instead of probing every chat in `chats`.
                    let mut stmt = conn.prepare_cached(
                        "WITH RECURSIVE unread_chats(cid) AS (
                             SELECT MIN(chat_id) FROM msgs
                             WHERE state = ?1 AND hidden = 0 AND chat_id > 9
                             UNION ALL
                             SELECT (
                                 SELECT MIN(chat_id) FROM msgs
                                 WHERE state = ?1 AND hidden = 0 AND chat_id > unread_chats.cid
                             )
                             FROM unread_chats
                             WHERE unread_chats.cid IS NOT NULL
                         )
                         SELECT c.id, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM unread_chats u
                         INNER JOIN chats c ON c.id = u.cid
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE u.cid IS NOT NULL
                           AND c.id != ?2
                           AND c.blocked != 1",
                    )?;
                    collect_rows(stmt.query((MessageState::InFresh, skip_id))?)?;
                }
                (false, Some(like_cmd)) => {
                    let mut stmt = conn.prepare_cached(
                        "SELECT c.id, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM chats c
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE c.id > 9 AND c.id != ?
                           AND c.blocked != 1
                           AND IFNULL(c.name_normalized, c.name) LIKE ?",
                    )?;
                    collect_rows(stmt.query((skip_id, like_cmd))?)?;
                }
                (true, Some(like_cmd)) => {
                    let mut stmt = conn.prepare_cached(
                        "WITH RECURSIVE unread_chats(cid) AS (
                             SELECT MIN(chat_id) FROM msgs
                             WHERE state = ?1 AND hidden = 0 AND chat_id > 9
                             UNION ALL
                             SELECT (
                                 SELECT MIN(chat_id) FROM msgs
                                 WHERE state = ?1 AND hidden = 0 AND chat_id > unread_chats.cid
                             )
                             FROM unread_chats
                             WHERE unread_chats.cid IS NOT NULL
                         )
                         SELECT c.id, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM unread_chats u
                         INNER JOIN chats c ON c.id = u.cid
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE u.cid IS NOT NULL
                           AND c.id != ?2
                           AND c.blocked != 1
                           AND IFNULL(c.name_normalized, c.name) LIKE ?3",
                    )?;
                    collect_rows(stmt.query((MessageState::InFresh, skip_id, like_cmd))?)?;
                }
                (false, None) => {}
            }
            Ok(Some(sort_and_collect(&mut rows, false, false)))
        })
        .await
}

impl Chatlist {
    /// Get a list of chats.
    /// The list can be filtered by query parameters.
    ///
    /// The list is already sorted and starts with the most recent chat in use.
    /// The sorting takes care of invalid sending dates, drafts and chats without messages.
    /// Clients should not try to re-sort the list as this would be an expensive action
    /// and would result in inconsistencies between clients.
    ///
    /// To get information about each entry, use eg. chatlist.get_summary().
    ///
    /// By default, the function adds some special entries to the list.
    /// These special entries can be identified by the ID returned by chatlist.get_chat_id():
    /// - ChatId::ARCHIVED_LINK (6) - this special chat is present if the user has
    ///   archived *any* chat using dc_set_chat_visibility(). The UI should show a link as
    ///   "Show archived chats", if the user clicks this item, the UI should show a
    ///   list of all archived chats that can be created by this function hen using
    ///   the DC_GCL_ARCHIVED_ONLY flag.
    /// - ChatId::ALLDONE_HINT (7) - this special chat is present
    ///   if DC_GCL_ADD_ALLDONE_HINT is added to listflags
    ///   and if there are only archived chats.
    ///
    /// The `listflags` is a combination of flags:
    /// - if the flag DC_GCL_ARCHIVED_ONLY is set, only archived chats are returned.
    ///   if DC_GCL_ARCHIVED_ONLY is not set, only unarchived chats are returned and
    ///   the pseudo-chat ChatId::ARCHIVED_LINK is added if there are *any* archived
    ///   chats
    /// - the flag DC_GCL_FOR_FORWARDING sorts "Saved messages" to the top of the chatlist
    ///   and hides the device-chat, contact requests and incoming broadcasts.
    ///   typically used on forwarding, may be combined with DC_GCL_NO_SPECIALS
    /// - if the flag DC_GCL_NO_SPECIALS is set, archive link is not added
    ///   to the list (may be used eg. for selecting chats on forwarding, the flag is
    ///   not needed when DC_GCL_ARCHIVED_ONLY is already set)
    /// - if the flag DC_GCL_ADD_ALLDONE_HINT is set, ChatId::ALLDONE_HINT
    ///   is added as needed.
    ///
    /// `query`: An optional query for filtering the list. Only chats matching this query
    /// are returned. When `is:unread` is contained in the query, the chatlist is
    /// filtered such that only chats with unread messages show up.
    ///
    /// `query_contact_id`: An optional contact ID for filtering the list. Only chats including this contact ID
    /// are returned.
    pub async fn try_load(
        context: &Context,
        listflags: usize,
        query: Option<&str>,
        query_contact_id: Option<ContactId>,
    ) -> Result<Self> {
        let flag_archived_only = 0 != listflags & DC_GCL_ARCHIVED_ONLY;
        let flag_for_forwarding = 0 != listflags & DC_GCL_FOR_FORWARDING;
        let flag_no_specials = 0 != listflags & DC_GCL_NO_SPECIALS;
        let flag_add_alldone_hint = 0 != listflags & DC_GCL_ADD_ALLDONE_HINT;

        // The list starts with the newest chats.
        //
        // The query shows messages from blocked contacts in
        // groups. Otherwise it would be hard to follow conversations.
        let ids = if let Some(query_contact_id) = query_contact_id {
            // show chats shared with a given contact
            context
                .sql
                .call(true, move |conn| {
                    let mut stmt = conn.prepare_cached(
                        "SELECT c.id, c.archived, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM chats c
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE c.id > 9
                           AND c.blocked != 1
                           AND c.id IN (
                               SELECT chat_id FROM chats_contacts
                               WHERE contact_id = ? AND add_timestamp >= remove_timestamp
                           )",
                    )?;
                    let mut rows = Vec::new();
                    let mut iter = stmt.query((query_contact_id,))?;
                    while let Some(row) = iter.next()? {
                        let chat_id: ChatId = row.get(0)?;
                        let archived: ChatVisibility = row.get(1)?;
                        let created_ts: i64 = row.get(2)?;
                        let msg_id: Option<MsgId> = row.get(3)?;
                        let msg_ts: Option<i64> = row.get(4)?;
                        rows.push(ChatlistRow {
                            chat_id,
                            msg_id,
                            priority: u8::from(archived == ChatVisibility::Pinned),
                            sort_ts: msg_ts.filter(|&ts| ts != 0).unwrap_or(created_ts),
                        });
                    }
                    Ok(sort_and_collect(&mut rows, false, false))
                })
                .await?
        } else if flag_archived_only {
            // show archived chats
            // (this includes the archived device-chat; we could skip it,
            // however, then the number of archived chats do not match, which might be even more irritating.
            // and adapting the number requires larger refactorings and seems not to be worth the effort)
            context
                .sql
                .call(true, move |conn| {
                    let mut stmt = conn.prepare_cached(
                        "SELECT c.id, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM chats c
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE c.id > 9
                           AND c.blocked != 1
                           AND c.archived = 1",
                    )?;
                    let mut rows = Vec::new();
                    let mut iter = stmt.query(())?;
                    while let Some(row) = iter.next()? {
                        let chat_id: ChatId = row.get(0)?;
                        let created_ts: i64 = row.get(1)?;
                        let msg_id: Option<MsgId> = row.get(2)?;
                        let msg_ts: Option<i64> = row.get(3)?;
                        rows.push(ChatlistRow {
                            chat_id,
                            msg_id,
                            priority: 0,
                            sort_ts: msg_ts.filter(|&ts| ts != 0).unwrap_or(created_ts),
                        });
                    }
                    Ok(sort_and_collect(&mut rows, false, false))
                })
                .await?
        } else if let Some(query) = query {
            let trimmed = query.trim();
            ensure!(!trimmed.is_empty(), "query mustn't be empty");
            let only_unread =
                trimmed.contains("is:unread") && IS_UNREAD_FILTER.is_match(trimmed);
            let query_text = if only_unread {
                IS_UNREAD_FILTER.replace(trimmed, "").trim().to_string()
            } else {
                trimmed.to_string()
            };

            let str_like_cmd = (!query_text.is_empty())
                .then(|| format!("%{}%", query_text.to_lowercase()));
            let check_names = (!query_text.is_empty())
                .then(|| (stock_str::device_messages(context), stock_str::saved_messages(context)));

            if let Some(ids) = run_chatlist_search(
                context,
                flag_for_forwarding,
                only_unread,
                str_like_cmd.clone(),
                check_names,
            )
            .await?
            {
                ids
            } else {
                // Special chat names changed (e.g. via set_stock_translation); persist and re-run.
                if let Err(err) = update_special_chat_names(context).await {
                    warn!(context, "Cannot update special chat names: {err:#}.")
                }
                run_chatlist_search(context, flag_for_forwarding, only_unread, str_like_cmd, None)
                    .await?
                    .unwrap_or_default()
            }
        } else if flag_for_forwarding {
            context
                .sql
                .call(true, move |conn| {
                    let skip_id = lookup_single_chat_by_contact_conn(conn, ContactId::DEVICE)?;
                    let sort_id_up = lookup_single_chat_by_contact_conn(conn, ContactId::SELF)?;
                    let has_archived = !flag_no_specials && has_archived_chats_conn(conn)?;

                    let mut stmt = conn.prepare_cached(
                        "SELECT c.id, c.type, c.param, c.archived, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM chats c
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE c.id > 9 AND c.id != ?
                           AND c.blocked = 0
                           AND c.archived != ?
                           AND c.type != ?
                           AND (c.type != ? OR EXISTS (
                               SELECT 1 FROM chats_contacts cc
                               WHERE cc.chat_id = c.id
                                 AND cc.contact_id = ?
                                 AND cc.add_timestamp >= cc.remove_timestamp
                           ))",
                    )?;
                    let mut rows = Vec::new();
                    let mut iter = stmt.query((
                        skip_id,
                        ChatVisibility::Archived,
                        Chattype::InBroadcast,
                        Chattype::Group,
                        ContactId::SELF,
                    ))?;
                    while let Some(row) = iter.next()? {
                        let chat_id: ChatId = row.get(0)?;
                        let typ: Chattype = row.get(1)?;
                        if typ == Chattype::Mailinglist {
                            let has_list_post = match row.get_ref(2)? {
                                rusqlite::types::ValueRef::Text(buf) if !buf.is_empty() => {
                                    std::str::from_utf8(buf)
                                        .ok()
                                        .and_then(|s| s.parse::<Params>().ok())
                                        .is_some_and(|p| !p.get(Param::ListPost).is_none_or_empty())
                                }
                                _ => false,
                            };
                            if !has_list_post {
                                continue;
                            }
                        }
                        let archived: ChatVisibility = row.get(3)?;
                        let created_ts: i64 = row.get(4)?;
                        let msg_id: Option<MsgId> = row.get(5)?;
                        let msg_ts: Option<i64> = row.get(6)?;
                        let priority = (u8::from(chat_id == sort_id_up) << 1)
                            | u8::from(archived == ChatVisibility::Pinned);
                        rows.push(ChatlistRow {
                            chat_id,
                            msg_id,
                            priority,
                            sort_ts: msg_ts.filter(|&ts| ts != 0).unwrap_or(created_ts),
                        });
                    }
                    Ok(sort_and_collect(
                        &mut rows,
                        has_archived,
                        flag_add_alldone_hint,
                    ))
                })
                .await?
        } else {
            // show normal chatlist
            context
                .sql
                .call(true, move |conn| {
                    let has_archived = !flag_no_specials && has_archived_chats_conn(conn)?;
                    let mut stmt = conn.prepare_cached(
                        "SELECT c.id, c.archived, c.created_timestamp, clm.msg_id, clm.timestamp
                         FROM chats c
                         LEFT JOIN chat_last_msg clm ON clm.chat_id = c.id
                         WHERE c.id > 9
                           AND (c.blocked = 0 OR c.blocked = 2)
                           AND c.archived != ?",
                    )?;
                    let mut rows = Vec::new();
                    let mut iter = stmt.query((ChatVisibility::Archived,))?;
                    while let Some(row) = iter.next()? {
                        let chat_id: ChatId = row.get(0)?;
                        let archived: ChatVisibility = row.get(1)?;
                        let created_ts: i64 = row.get(2)?;
                        let msg_id: Option<MsgId> = row.get(3)?;
                        let msg_ts: Option<i64> = row.get(4)?;
                        rows.push(ChatlistRow {
                            chat_id,
                            msg_id,
                            priority: u8::from(archived == ChatVisibility::Pinned),
                            sort_ts: msg_ts.filter(|&ts| ts != 0).unwrap_or(created_ts),
                        });
                    }
                    Ok(sort_and_collect(
                        &mut rows,
                        has_archived,
                        flag_add_alldone_hint,
                    ))
                })
                .await?
        };

        Ok(Chatlist { ids })
    }

    /// Find out the number of chats.
    pub fn len(&self) -> usize {
        self.ids.len()
    }

    /// Returns true if chatlist is empty.
    pub fn is_empty(&self) -> bool {
        self.ids.is_empty()
    }

    /// Get a single chat ID of a chatlist.
    ///
    /// To get the message object from the message ID, use dc_get_chat().
    pub fn get_chat_id(&self, index: usize) -> Result<ChatId> {
        let (chat_id, _msg_id) = self
            .ids
            .get(index)
            .context("chatlist index is out of range")?;
        Ok(*chat_id)
    }

    /// Get a single message ID of a chatlist.
    ///
    /// To get the message object from the message ID, use dc_get_msg().
    pub fn get_msg_id(&self, index: usize) -> Result<Option<MsgId>> {
        let (_chat_id, msg_id) = self
            .ids
            .get(index)
            .context("chatlist index is out of range")?;
        Ok(*msg_id)
    }

    /// Returns a summary for a given chatlist index.
    pub async fn get_summary(
        &self,
        context: &Context,
        index: usize,
        chat: Option<&Chat>,
    ) -> Result<Summary> {
        // The summary is created by the chat, not by the last message.
        // This is because we may want to display drafts here or stuff as
        // "is typing".
        // Also, sth. as "No messages" would not work if the summary comes from a message.
        let (chat_id, lastmsg_id) = self
            .ids
            .get(index)
            .context("chatlist index is out of range")?;
        Chatlist::get_summary2(context, *chat_id, *lastmsg_id, chat).await
    }

    /// Returns a summary for a given chatlist item.
    pub async fn get_summary2(
        context: &Context,
        chat_id: ChatId,
        lastmsg_id: Option<MsgId>,
        chat: Option<&Chat>,
    ) -> Result<Summary> {
        if chat_id.is_archived_link() {
            return Ok(Default::default());
        }
        if chat.is_some() && lastmsg_id.is_none() {
            return Ok(Summary {
                text: stock_str::no_messages(context),
                ..Default::default()
            });
        }

        let (chat_loaded, lastmsg, mut lastcontact) = if let Some(chat) = chat {
            let chat_typ = chat.typ;
            let is_self_talk = chat.is_self_talk();
            let chat_visibility = chat.visibility;
            let chat_blocked = chat.blocked;
            let (lastmsg, lastcontact) = context
                .sql
                .call(true, move |conn| {
                    let lastmsg = if let Some(lastmsg_id) = lastmsg_id {
                        Message::load_from_conn_for_summary(
                            context,
                            conn,
                            lastmsg_id,
                            chat_visibility,
                            chat_blocked,
                        )
                        .context("Loading message failed")?
                    } else {
                        None
                    };
                    let lastcontact = load_summary_contact_conn(
                        conn,
                        lastmsg.as_ref(),
                        chat_typ,
                        is_self_talk,
                    )?;
                    Ok((lastmsg, lastcontact))
                })
                .await?;
            (None, lastmsg, lastcontact)
        } else {
            let (loaded_chat, lastmsg, lastcontact) = context
                .sql
                .call(true, move |conn| {
                    let loaded_chat = Chat::load_from_conn_raw(conn, chat_id)?;
                    let lastmsg = if let Some(lastmsg_id) = lastmsg_id {
                        Message::load_from_conn_for_summary(
                            context,
                            conn,
                            lastmsg_id,
                            loaded_chat.visibility,
                            loaded_chat.blocked,
                        )
                        .context("Loading message failed")?
                    } else {
                        None
                    };
                    let lastcontact = load_summary_contact_conn(
                        conn,
                        lastmsg.as_ref(),
                        loaded_chat.typ,
                        loaded_chat.is_self_talk(),
                    )?;
                    Ok((loaded_chat, lastmsg, lastcontact))
                })
                .await?;
            (Some(loaded_chat), lastmsg, lastcontact)
        };

        let chat = chat
            .or(chat_loaded.as_ref())
            .context("Chat must be loaded")?;

        if let Some(contact) = &mut lastcontact
            && (contact.id == ContactId::SELF || contact.id == ContactId::DEVICE)
        {
            contact.finalize_loaded(context).await?;
        }

        if let Some(lastmsg) = lastmsg.filter(|msg| msg.from_id != ContactId::UNDEFINED) {
            Summary::new_with_reaction_details(context, &lastmsg, chat, lastcontact.as_ref()).await
        } else {
            Ok(Summary {
                text: stock_str::no_messages(context),
                ..Default::default()
            })
        }
    }

    /// Returns chatlist item position for the given chat ID.
    pub fn get_index_for_id(&self, id: ChatId) -> Option<usize> {
        self.ids.iter().position(|(chat_id, _)| chat_id == &id)
    }

    /// An iterator visiting all chatlist items.
    pub fn iter(&self) -> impl Iterator<Item = &(ChatId, Option<MsgId>)> {
        self.ids.iter()
    }
}

fn load_summary_contact_conn(
    conn: &rusqlite::Connection,
    lastmsg: Option<&Message>,
    chat_typ: Chattype,
    is_self_talk: bool,
) -> Result<Option<Contact>> {
    let Some(lastmsg) = lastmsg else {
        return Ok(None);
    };
    if lastmsg.from_id == ContactId::SELF
        || lastmsg.from_id == ContactId::UNDEFINED
        || lastmsg.state == MessageState::OutDraft
        || lastmsg.is_info()
        || lastmsg.param.exists(Param::OverrideSenderDisplayname)
    {
        return Ok(None);
    }
    if chat_typ == Chattype::Group || chat_typ == Chattype::Mailinglist || is_self_talk {
        let from_id = lastmsg.from_id;
        let contact = Contact::load_from_conn_raw(conn, from_id)?
            .with_context(|| format!("contact {from_id} not found"))
            .context("loading contact failed")?;
        Ok(Some(contact))
    } else {
        Ok(None)
    }
}

/// Returns the number of archived chats
pub async fn get_archived_cnt(context: &Context) -> Result<usize> {
    let count = context
        .sql
        .count(
            "SELECT COUNT(*) FROM chats WHERE blocked!=? AND archived=?;",
            (Blocked::Yes, ChatVisibility::Archived),
        )
        .await?;
    Ok(count)
}

/// Gets the last message of a chat, the message that would also be displayed in the ChatList
/// Used for passing to `deltachat::chatlist::Chatlist::get_summary2`
pub async fn get_last_message_for_chat(
    context: &Context,
    chat_id: ChatId,
) -> Result<Option<MsgId>> {
    if !chat_id.is_special() {
        return context
            .sql
            .query_get_value(
                "SELECT msg_id FROM chat_last_msg WHERE chat_id=?",
                (chat_id,),
            )
            .await;
    }
    context
        .sql
        .query_get_value(
            "SELECT id FROM msgs WHERE id IN (
                 (SELECT id FROM msgs
                   WHERE chat_id=?2 AND hidden=0
                   ORDER BY timestamp DESC, id DESC LIMIT 1),
                 (SELECT id FROM msgs
                   WHERE state=?1 AND hidden=1 AND chat_id=?2
                   ORDER BY timestamp DESC, id DESC LIMIT 1)
             ) ORDER BY timestamp DESC, id DESC LIMIT 1",
            (MessageState::OutDraft, chat_id),
        )
        .await
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chat::save_msgs;
    use crate::chat::{
        add_contact_to_chat, create_broadcast, create_group, get_chat_contacts,
        remove_contact_from_chat, send_text_msg, set_chat_name,
    };
    use crate::config::Config;

    use crate::securejoin::get_securejoin_qr;
    use crate::stock_str::StockMessage;
    use crate::test_utils::TestContext;
    use crate::test_utils::TestContextManager;
    use crate::tools::SystemTime;
    use std::time::Duration;

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_try_load() -> Result<()> {
        let mut tcm = TestContextManager::new();
        let bob = &tcm.bob().await;
        let chat_id1 = create_group(bob, "a chat").await.unwrap();
        let chat_id2 = create_group(bob, "b chat").await.unwrap();
        let chat_id3 = create_group(bob, "c chat").await.unwrap();

        // check that the chatlist starts with the most recent message
        let chats = Chatlist::try_load(bob, 0, None, None).await.unwrap();
        assert_eq!(chats.len(), 3);
        assert_eq!(chats.get_chat_id(0).unwrap(), chat_id3);
        assert_eq!(chats.get_chat_id(1).unwrap(), chat_id2);
        assert_eq!(chats.get_chat_id(2).unwrap(), chat_id1);

        SystemTime::shift(Duration::from_secs(5));

        // New drafts are sorted to the top
        // We have to set a draft on the other two messages, too, as
        // chat timestamps are only exact to the second and sorting by timestamp
        // would not work.
        // Message timestamps are "smeared" and unique, so we don't have this problem
        // if we have any message (can be a draft) in all chats.
        // Instead of setting drafts for chat_id1 and chat_id3, we could also sleep
        // 2s here.
        for chat_id in &[chat_id1, chat_id3, chat_id2] {
            let mut msg = Message::new_text("hello".to_string());
            chat_id.set_draft(bob, Some(&mut msg)).await.unwrap();
        }

        let chats = Chatlist::try_load(bob, 0, None, None).await.unwrap();
        assert_eq!(chats.get_chat_id(0).unwrap(), chat_id2);

        // check chatlist query and archive functionality
        let chats = Chatlist::try_load(bob, 0, Some("b"), None).await.unwrap();
        assert_eq!(chats.len(), 1);

        // receive a message from alice
        let alice = &tcm.alice().await;
        let alice_chat_id = create_group(alice, "alice chat").await.unwrap();
        add_contact_to_chat(
            alice,
            alice_chat_id,
            alice.add_or_lookup_contact_id(bob).await,
        )
        .await
        .unwrap();
        send_text_msg(alice, alice_chat_id, "hi".into())
            .await
            .unwrap();
        let sent_msg = alice.pop_sent_msg().await;

        bob.recv_msg(&sent_msg).await;
        let chats = Chatlist::try_load(bob, 0, Some("is:unread"), None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 1);

        let chats = Chatlist::try_load(bob, DC_GCL_ARCHIVED_ONLY, None, None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 0);

        chat_id1
            .set_visibility(bob, ChatVisibility::Archived)
            .await
            .ok();
        let chats = Chatlist::try_load(bob, DC_GCL_ARCHIVED_ONLY, None, None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 1);

        let chat_id = create_group(bob, "Δ-chat").await.unwrap();
        let chats = Chatlist::try_load(bob, 0, Some("δ"), None).await?;
        assert_eq!(chats.len(), 1);
        assert_eq!(chats.ids[0].0, chat_id);
        set_chat_name(bob, chat_id, "abcδe").await?;
        let chats = Chatlist::try_load(bob, 0, Some("Δ"), None).await?;
        assert_eq!(chats.len(), 1);
        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_sort_self_talk_up_on_forward() {
        let t = TestContext::new_alice().await;
        t.update_device_chats().await.unwrap();
        create_group(&t, "a chat").await.unwrap();

        let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
        assert_eq!(chats.len(), 3);
        assert!(
            !Chat::load_from_db(&t, chats.get_chat_id(0).unwrap())
                .await
                .unwrap()
                .is_self_talk()
        );

        let chats = Chatlist::try_load(&t, DC_GCL_FOR_FORWARDING, None, None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 2); // device chat cannot be written and is skipped on forwarding
        assert!(
            Chat::load_from_db(&t, chats.get_chat_id(0).unwrap())
                .await
                .unwrap()
                .is_self_talk()
        );

        remove_contact_from_chat(&t, chats.get_chat_id(1).unwrap(), ContactId::SELF)
            .await
            .unwrap();
        let chats = Chatlist::try_load(&t, DC_GCL_FOR_FORWARDING, None, None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 1);
    }

    /// Test that DC_CHAT_TYPE_IN_BROADCAST are hidden
    /// and DC_CHAT_TYPE_OUT_BROADCAST are shown in chatlist for forwarding.
    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_broadcast_visiblity_on_forward() -> Result<()> {
        let mut tcm = TestContextManager::new();
        let alice = &tcm.alice().await;
        let bob = &tcm.bob().await;

        let alice_broadcast_a_id = create_broadcast(alice, "Channel Alice".to_string()).await?;
        let qr = get_securejoin_qr(alice, Some(alice_broadcast_a_id))
            .await
            .unwrap();
        let bob_broadcast_a_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
        let bob_broadcast_b_id = create_broadcast(bob, "Channel Bob".to_string()).await?;

        let chats = Chatlist::try_load(bob, DC_GCL_FOR_FORWARDING, None, None)
            .await
            .unwrap();

        assert!(
            !chats
                .iter()
                .any(|(chat_id, _)| chat_id == &bob_broadcast_a_id),
            "alice broadcast is not shown in bobs forwarding chatlist"
        );
        assert!(
            chats
                .iter()
                .any(|(chat_id, _)| chat_id == &bob_broadcast_b_id),
            "bobs own broadcast is shown in his forwarding chatlist"
        );

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_search_special_chat_names() {
        let t = TestContext::new_alice().await;
        t.update_device_chats().await.unwrap();

        let chats = Chatlist::try_load(&t, 0, Some("t-1234-s"), None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 0);
        let chats = Chatlist::try_load(&t, 0, Some("t-5678-b"), None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 0);

        t.set_stock_translation(StockMessage::SavedMessages, "test-1234-save".to_string())
            .unwrap();
        let chats = Chatlist::try_load(&t, 0, Some("t-1234-s"), None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 1);

        t.set_stock_translation(StockMessage::DeviceMessages, "test-5678-babbel".to_string())
            .unwrap();
        let chats = Chatlist::try_load(&t, 0, Some("t-5678-b"), None)
            .await
            .unwrap();
        assert_eq!(chats.len(), 1);
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_search_single_chat() -> anyhow::Result<()> {
        let mut tcm = TestContextManager::new();
        let t = tcm.alice().await;
        let bob = tcm.bob().await;
        bob.set_config(Config::Displayname, Some("Bob Authname"))
            .await?;

        tcm.send_recv(&bob, &t, "hello foo").await;

        let chats = Chatlist::try_load(&t, 0, Some("Bob Authname"), None).await?;
        // Contact request should be searchable
        assert_eq!(chats.len(), 1);

        let msg = t.get_last_msg().await;
        let chat_id = msg.get_chat_id();
        chat_id.accept(&t).await.unwrap();

        let contacts = get_chat_contacts(&t, chat_id).await?;
        let contact_id = *contacts.first().unwrap();
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "Bob Authname");

        // check, the single chat can be found using chatlist search query
        let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
        assert_eq!(chats.len(), 1);
        assert_eq!(chats.get_chat_id(0).unwrap(), chat_id);

        // change the name of the contact; this also changes the name of the single chat
        contact_id.set_name(&t, "Bob Nickname").await?;
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "Bob Nickname");
        let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
        assert_eq!(chats.len(), 0);
        let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
        assert_eq!(chats.len(), 1);

        // revert contact to authname, this again changes the name of the single chat
        contact_id.set_name(&t, "").await?;
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "Bob Authname");
        let chats = Chatlist::try_load(&t, 0, Some("bob authname"), None).await?;
        assert_eq!(chats.len(), 1);
        let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
        assert_eq!(chats.len(), 0);

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_search_single_chat_without_authname() -> anyhow::Result<()> {
        let mut tcm = TestContextManager::new();
        let t = tcm.alice().await;
        let bob = tcm.bob().await;

        // receive a single chat message without authname set
        tcm.send_recv(&bob, &t, "hello foo").await;

        let msg = t.get_last_msg().await;
        let chat_id = msg.get_chat_id();
        chat_id.accept(&t).await.unwrap();
        let contacts = get_chat_contacts(&t, chat_id).await?;
        let contact_id = *contacts.first().unwrap();
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "bob@example.net");

        // check, the single chat can be found using chatlist search query
        let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
        assert_eq!(chats.len(), 1);
        assert_eq!(chats.get_chat_id(0)?, chat_id);

        // change the name of the contact; this also changes the name of the single chat
        contact_id.set_name(&t, "Bob Nickname").await?;
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "Bob Nickname");
        let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
        assert_eq!(chats.len(), 0); // email-addresses are searchable in contacts, not in chats
        let chats = Chatlist::try_load(&t, 0, Some("Bob Nickname"), None).await?;
        assert_eq!(chats.len(), 1);
        assert_eq!(chats.get_chat_id(0)?, chat_id);

        // revert name change, this again changes the name of the single chat to the email-address
        contact_id.set_name(&t, "").await?;
        let chat = Chat::load_from_db(&t, chat_id).await?;
        assert_eq!(chat.get_name(), "bob@example.net");
        let chats = Chatlist::try_load(&t, 0, Some("bob@example.net"), None).await?;
        assert_eq!(chats.len(), 1);
        let chats = Chatlist::try_load(&t, 0, Some("bob nickname"), None).await?;
        assert_eq!(chats.len(), 0);

        // finally, also check that a simple substring-search is working with email-addresses
        let chats = Chatlist::try_load(&t, 0, Some("b@exa"), None).await?;
        assert_eq!(chats.len(), 1);
        let chats = Chatlist::try_load(&t, 0, Some("b@exac"), None).await?;
        assert_eq!(chats.len(), 0);

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_get_summary_unwrap() {
        let t = TestContext::new().await;
        let chat_id1 = create_group(&t, "a chat").await.unwrap();

        let mut msg = Message::new_text("foo:\nbar \r\n test".to_string());
        chat_id1.set_draft(&t, Some(&mut msg)).await.unwrap();

        let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
        let summary = chats.get_summary(&t, 0, None).await.unwrap();
        assert_eq!(summary.text, "foo: bar test"); // the linebreak should be removed from summary
    }

    /// Tests that summary does not fail to load
    /// if the draft was deleted after loading the chatlist.
    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_get_summary_deleted_draft() {
        let t = TestContext::new().await;

        let chat_id = create_group(&t, "a chat").await.unwrap();
        let mut msg = Message::new_text("Foobar".to_string());
        chat_id.set_draft(&t, Some(&mut msg)).await.unwrap();

        let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
        chat_id.set_draft(&t, None).await.unwrap();

        let summary_res = chats.get_summary(&t, 0, None).await;
        assert!(summary_res.is_ok());
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_get_summary_for_saved_messages() -> Result<()> {
        let mut tcm = TestContextManager::new();
        let alice = tcm.alice().await;
        let bob = tcm.bob().await;
        let chat_alice = alice.create_chat(&bob).await;

        send_text_msg(&alice, chat_alice.id, "hi".into()).await?;
        let sent1 = alice.pop_sent_msg().await;
        save_msgs(&alice, &[sent1.sender_msg_id]).await?;
        let chatlist = Chatlist::try_load(&alice, 0, None, None).await?;
        let summary = chatlist.get_summary(&alice, 0, None).await?;
        assert_eq!(summary.prefix.unwrap().to_string(), "Me");
        assert_eq!(summary.text, "hi");

        let msg = bob.recv_msg(&sent1).await;
        save_msgs(&bob, &[msg.id]).await?;
        let chatlist = Chatlist::try_load(&bob, 0, None, None).await?;
        let summary = chatlist.get_summary(&bob, 0, None).await?;
        assert_eq!(summary.prefix.unwrap().to_string(), "alice@example.org");
        assert_eq!(summary.text, "hi");

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_no_summary_prefix_for_channel() -> Result<()> {
        let mut tcm = TestContextManager::new();
        let alice = tcm.alice().await;
        let bob = tcm.bob().await;

        let alice_chat_id = create_broadcast(&alice, "alice's channel".to_string()).await?;
        let qr = get_securejoin_qr(&alice, Some(alice_chat_id)).await?;
        tcm.exec_securejoin_qr(&bob, &alice, &qr).await;

        send_text_msg(&alice, alice_chat_id, "hi".into()).await?;
        let sent1 = alice.pop_sent_msg().await;
        let chatlist = Chatlist::try_load(&alice, 0, None, None).await?;
        let summary = chatlist.get_summary(&alice, 0, None).await?;
        assert!(summary.prefix.is_none());
        assert_eq!(summary.text, "hi");

        bob.recv_msg(&sent1).await;
        let chatlist = Chatlist::try_load(&bob, 0, None, None).await?;
        let summary = chatlist.get_summary(&bob, 0, None).await?;
        assert!(summary.prefix.is_none());
        assert_eq!(summary.text, "hi");

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_load_broken() {
        let t = TestContext::new_bob().await;
        let chat_id1 = create_group(&t, "a chat").await.unwrap();
        create_group(&t, "b chat").await.unwrap();
        create_group(&t, "c chat").await.unwrap();

        // check that the chatlist starts with the most recent message
        let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();
        assert_eq!(chats.len(), 3);

        // obfuscated one chat
        t.sql
            .execute("UPDATE chats SET type=10 WHERE id=?", (chat_id1,))
            .await
            .unwrap();

        // obfuscated chat can't be loaded
        assert!(Chat::load_from_db(&t, chat_id1).await.is_err());

        // chatlist loads fine
        let chats = Chatlist::try_load(&t, 0, None, None).await.unwrap();

        // only corrupted chat fails to create summary
        assert!(chats.get_summary(&t, 0, None).await.is_ok());
        assert!(chats.get_summary(&t, 1, None).await.is_ok());
        assert!(chats.get_summary(&t, 2, None).await.is_err());
        assert_eq!(chats.get_index_for_id(chat_id1).unwrap(), 2);
    }

    async fn ground_truth_last_visible_msg(
        context: &Context,
        chat_id: ChatId,
    ) -> Result<Option<MsgId>> {
        context
            .sql
            .query_get_value(
                "SELECT id FROM msgs
                 WHERE (state=19 AND hidden=1 AND chat_id=?1)
                    OR (chat_id=?1 AND hidden=0 AND state IN (10,13,16,20,24,26))
                 ORDER BY timestamp DESC, id DESC LIMIT 1",
                (chat_id,),
            )
            .await
    }

    async fn assert_chat_last_msg_matches_ground_truth(
        context: &Context,
        chat_id: ChatId,
    ) -> Result<()> {
        let expected = ground_truth_last_visible_msg(context, chat_id).await?;
        let actual_single = get_last_message_for_chat(context, chat_id).await?;
        assert_eq!(
            actual_single, expected,
            "get_last_message_for_chat mismatch for {chat_id}"
        );

        let chatlist = Chatlist::try_load(context, DC_GCL_NO_SPECIALS, None, None).await?;
        if let Some(idx) = chatlist.get_index_for_id(chat_id) {
            assert_eq!(
                chatlist.get_msg_id(idx)?,
                expected,
                "Chatlist::try_load msg_id mismatch for {chat_id}"
            );
        }
        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_chat_last_msg_trigger_consistency() -> Result<()> {
        let t = TestContext::new_alice().await;
        let chat_a = create_group(&t, "Chat A").await?;
        let chat_b = create_group(&t, "Chat B").await?;

        // Initial state (groups start with E2EE info message).
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
        assert_chat_last_msg_matches_ground_truth(&t, chat_b).await?;

        // Insert visible message m1 and newer visible message m2 in Chat A.
        let m1 = send_text_msg(&t, chat_a, "first".to_string()).await?;
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
        SystemTime::shift(Duration::from_secs(2));
        let m2 = send_text_msg(&t, chat_a, "second".to_string()).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Insert a newer hidden non-draft message; must NOT replace m2.
        t.sql
            .execute(
                "INSERT INTO msgs (chat_id, from_id, to_id, timestamp, state, hidden, txt, mime_in_reply_to, mime_references)
                 VALUES (?, 1, 1, ?, 10, 1, 'hidden', '', '')",
                (chat_a, crate::tools::time() + 100),
            )
            .await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Insert an older visible message; must NOT replace m2.
        t.sql
            .execute(
                "INSERT INTO msgs (chat_id, from_id, to_id, timestamp, state, hidden, txt, mime_in_reply_to, mime_references)
                 VALUES (?, 1, 1, 1000, 16, 0, 'very old', '', '')",
                (chat_a,),
            )
            .await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Set a newer draft; draft becomes the last visible message.
        SystemTime::shift(Duration::from_secs(5));
        let mut draft = Message::new_text("draft text".to_string());
        chat_a.set_draft(&t, Some(&mut draft)).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(draft.id));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Update the existing draft's text & timestamp.
        SystemTime::shift(Duration::from_secs(5));
        draft.set_text("draft updated".to_string());
        chat_a.set_draft(&t, Some(&mut draft)).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(draft.id));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Delete the draft -> falls back to m2.
        chat_a.set_draft(&t, None).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Trash an older message (INSERT OR REPLACE -> ChatId::TRASH); m2 stays last.
        m1.trash(&t, true).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Trash the CURRENT last message m2 (INSERT OR REPLACE -> ChatId::TRASH);
        // trigger must recompute and fall back to the previous visible message.
        m2.trash(&t, true).await?;
        assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m2));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Send two fresh messages and test timestamp move backwards, hide, and chat move.
        SystemTime::shift(Duration::from_secs(5));
        let m3 = send_text_msg(&t, chat_a, "third".to_string()).await?;
        SystemTime::shift(Duration::from_secs(5));
        let m4 = send_text_msg(&t, chat_a, "fourth".to_string()).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m4));

        // Move m4's timestamp backwards below m3 -> m3 becomes last!
        t.sql
            .execute("UPDATE msgs SET timestamp=1 WHERE id=?", (m4,))
            .await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m3));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Hide m3 -> falls back cleanly.
        t.sql
            .execute("UPDATE msgs SET hidden=1 WHERE id=?", (m3,))
            .await?;
        assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m3));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Move a newest message from chat_a to chat_b -> updates BOTH chats!
        SystemTime::shift(Duration::from_secs(5));
        let m5 = send_text_msg(&t, chat_a, "movable".to_string()).await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, Some(m5));
        t.sql
            .execute("UPDATE msgs SET chat_id=? WHERE id=?", (chat_b, m5))
            .await?;
        assert_ne!(get_last_message_for_chat(&t, chat_a).await?, Some(m5));
        assert_eq!(get_last_message_for_chat(&t, chat_b).await?, Some(m5));
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;
        assert_chat_last_msg_matches_ground_truth(&t, chat_b).await?;

        // Delete ALL messages from chat_a -> chat_last_msg row must be removed (returns None).
        t.sql
            .execute("DELETE FROM msgs WHERE chat_id=?", (chat_a,))
            .await?;
        assert_eq!(get_last_message_for_chat(&t, chat_a).await?, None);
        assert_chat_last_msg_matches_ground_truth(&t, chat_a).await?;

        // Delete chat_b -> chat_last_msg row must be removed cleanly.
        chat_b.delete(&t).await?;
        let leftover: Option<MsgId> = t
            .sql
            .query_get_value("SELECT msg_id FROM chat_last_msg WHERE chat_id=?", (chat_b,))
            .await?;
        assert_eq!(leftover, None);

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 2)]
    async fn test_chatlist_all_modes_ordering_and_filters() -> Result<()> {
        let mut tcm = TestContextManager::new();
        let alice = &tcm.alice().await;
        let bob = &tcm.bob().await;
        alice.update_device_chats().await?;

        let g1 = create_group(alice, "Alpha Group").await?;
        SystemTime::shift(Duration::from_secs(2));
        let g2 = create_group(alice, "Beta Group").await?;
        SystemTime::shift(Duration::from_secs(2));
        let g3 = create_group(alice, "Gamma Archived").await?;

        // Pin g1 and archive g3.
        g1.set_visibility(alice, ChatVisibility::Pinned).await?;
        g3.set_visibility(alice, ChatVisibility::Archived).await?;

        // Normal chatlist: ARCHIVED_LINK first, then pinned g1, then newer g2.
        let list = Chatlist::try_load(alice, 0, None, None).await?;
        assert_eq!(list.get_chat_id(0)?, ChatId::ARCHIVED_LINK);
        assert_eq!(list.get_chat_id(1)?, g1);
        assert!(list.get_index_for_id(g2).is_some());
        assert!(list.get_index_for_id(g3).is_none());

        // Summary of ARCHIVED_LINK returns default without error.
        let arch_summary = list.get_summary(alice, 0, None).await?;
        assert_eq!(arch_summary.text, "");
        assert!(arch_summary.prefix.is_none());

        // DC_GCL_NO_SPECIALS omits ARCHIVED_LINK.
        let no_spec = Chatlist::try_load(alice, DC_GCL_NO_SPECIALS, None, None).await?;
        assert_eq!(no_spec.get_chat_id(0)?, g1);
        assert!(no_spec.get_index_for_id(ChatId::ARCHIVED_LINK).is_none());

        // DC_GCL_ARCHIVED_ONLY returns only g3.
        let archived = Chatlist::try_load(alice, DC_GCL_ARCHIVED_ONLY, None, None).await?;
        assert_eq!(archived.len(), 1);
        assert_eq!(archived.get_chat_id(0)?, g3);

        // Contact filter returns shared chats with pinned first.
        let bob_id = alice.add_or_lookup_contact_id(bob).await;
        add_contact_to_chat(alice, g1, bob_id).await?;
        add_contact_to_chat(alice, g2, bob_id).await?;
        let shared = Chatlist::try_load(alice, 0, None, Some(bob_id)).await?;
        assert_eq!(shared.len(), 2);
        assert_eq!(shared.get_chat_id(0)?, g1);
        assert_eq!(shared.get_chat_id(1)?, g2);

        // Unread filter (both standalone `is:unread` and combined `is:unread <name>`).
        // Note: Device messages also has fresh welcome messages from `update_device_chats()`.
        tcm.send_recv(bob, alice, "hello from bob").await;
        let unread = Chatlist::try_load(alice, 0, Some("is:unread"), None).await?;
        assert_eq!(unread.len(), 2);
        let unread_match = Chatlist::try_load(alice, 0, Some("is:unread bob"), None).await?;
        assert_eq!(unread_match.len(), 1);
        let unread_nomatch = Chatlist::try_load(alice, 0, Some("is:unread alpha"), None).await?;
        assert_eq!(unread_nomatch.len(), 0);

        // Forwarding chatlist puts Saved Messages first, then pinned g1, and skips Device Messages.
        let fwd = Chatlist::try_load(alice, DC_GCL_FOR_FORWARDING | DC_GCL_NO_SPECIALS, None, None)
            .await?;
        assert!(Chat::load_from_db(alice, fwd.get_chat_id(0)?).await?.is_self_talk());
        assert_eq!(fwd.get_chat_id(1)?, g1);

        // If all non-archived chats are archived, DC_GCL_ADD_ALLDONE_HINT appends ALLDONE_HINT.
        let remaining = Chatlist::try_load(alice, DC_GCL_NO_SPECIALS, None, None).await?;
        for i in 0..remaining.len() {
            remaining
                .get_chat_id(i)?
                .set_visibility(alice, ChatVisibility::Archived)
                .await?;
        }
        let all_done = Chatlist::try_load(alice, DC_GCL_ADD_ALLDONE_HINT, None, None).await?;
        assert_eq!(all_done.len(), 2);
        assert_eq!(all_done.get_chat_id(0)?, ChatId::ARCHIVED_LINK);
        assert_eq!(all_done.get_chat_id(1)?, ChatId::ALLDONE_HINT);

        Ok(())
    }
}
