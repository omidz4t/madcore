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
    let mut stmt =
        conn.prepare_cached("SELECT 1 FROM chats WHERE blocked!=? AND archived=? LIMIT 1;")?;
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
            let only_unread = trimmed.contains("is:unread") && IS_UNREAD_FILTER.is_match(trimmed);
            let query_text = if only_unread {
                IS_UNREAD_FILTER.replace(trimmed, "").trim().to_string()
            } else {
                trimmed.to_string()
            };

            let str_like_cmd =
                (!query_text.is_empty()).then(|| format!("%{}%", query_text.to_lowercase()));
            let check_names = (!query_text.is_empty()).then(|| {
                (
                    stock_str::device_messages(context),
                    stock_str::saved_messages(context),
                )
            });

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
                run_chatlist_search(
                    context,
                    flag_for_forwarding,
                    only_unread,
                    str_like_cmd,
                    None,
                )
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
                    let lastcontact =
                        load_summary_contact_conn(conn, lastmsg.as_ref(), chat_typ, is_self_talk)?;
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
#[path = "chatlist.spec.rs"]
mod tests;
