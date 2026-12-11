//! # Reactions (`DCP-0016 §4.1`).
//!
//! Reactions are short messages representing an emoji sent in reply to
//! messages. Unlike normal messages which are added to the end of the chat,
//! reactions are supposed to be displayed near the original messages.
//!
//! RFC 9078 specifies how reactions are transmitted in MIME messages.
//!
//! Reaction update semantics is not well-defined in RFC 9078, so
//! Delta Chat uses the same semantics as in
//! [XEP-0444](https://xmpp.org/extensions/xep-0444.html) section
//! "3.2 Updating reactions to a message". Received reactions override
//! all previously received reactions from the same user and it is
//! possible to remove the reaction by sending an empty string as a reaction,
//! even though RFC 9078 requires at least one emoji to be sent.

pub(crate) mod broadcast_reactions;

use std::cmp::Ordering;
use std::collections::BTreeMap;
use std::fmt;

use anyhow::{Result, bail};
use serde::{Deserialize, Serialize};

use crate::chat::{Chat, ChatId, send_msg};
use crate::chatlist_events;
use crate::constants::Chattype;
use crate::contact::ContactId;
use crate::context::Context;
use crate::events::EventType;
use crate::message::{Message, MsgId, rfc724_mid_exists};
use crate::param::Param;
use crate::reaction::broadcast_reactions::{
    is_allowed_reaction, load_broadcast_reactions, modify_frequencies, refine_frequencies,
    save_broadcast_reactions,
};

/// A single reaction.
#[derive(Debug, Default, Clone, Deserialize, Eq, PartialEq, Serialize)]
pub struct Reaction {
    /// Canonical representation of reaction as a string of space-separated emojis.
    reaction: String,
}

impl Reaction {
    /// Convert a `&str` into a `Reaction`.
    /// Everything after the first whitespace is ignored.
    ///
    /// Any short enough string is accepted as a reaction to avoid the
    /// complexity of validating emoji sequences as required by RFC
    /// 9078. On the sender side UI is responsible to provide only
    /// valid emoji sequences via reaction picker. On the receiver
    /// side, abuse of the possibility to use arbitrary strings as
    /// reactions is not different from other kinds of spam attacks
    /// such as sending large numbers of large messages, and should be
    /// dealt with the same way, e.g. by blocking the user.
    pub fn new(reaction: &str) -> Self {
        let reaction: &str = reaction
            .split_ascii_whitespace()
            .next()
            .filter(|&emoji| emoji.len() < 30)
            .unwrap_or("");
        Self {
            reaction: reaction.to_string(),
        }
    }

    /// Returns true if reaction contains no emoji.
    pub fn is_empty(&self) -> bool {
        self.reaction.is_empty()
    }

    /// Returns a string representing the emoji.
    pub fn as_str(&self) -> &str {
        &self.reaction
    }
}

/// A single reaction with frequency and sender flag.
#[derive(Debug, Clone, PartialEq)]
pub struct ReactionFrequency {
    /// The reaction emoji.
    pub reaction: Reaction,

    /// Number of contacts that reacted with this emoji.
    pub count: u32,

    /// True if `ContactId::SELF` is among the contacts that reacted with this emoji.
    pub is_from_self: bool,
}

/// Structure representing all reactions to a particular message.
#[derive(Debug)]
pub struct Reactions {
    /// Unique reactions and their frequencies.
    pub frequencies: Vec<ReactionFrequency>,

    /// Map from a contact to its reaction to message.
    /// For channels subscribers, this map is empty or contains `ContactId::SELF` only.
    pub by_contact: BTreeMap<ContactId, Reaction>,
}

impl Reactions {
    /// Returns true if the message has no reactions.
    pub fn is_empty(&self) -> bool {
        self.frequencies.is_empty()
    }
}

impl fmt::Display for Reactions {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let mut first = true;
        for entry in &self.frequencies {
            if !first {
                write!(f, " ")?;
            }
            first = false;
            write!(f, "{}{}", entry.reaction.as_str(), entry.count)?;
        }
        Ok(())
    }
}

async fn set_msg_id_reaction(
    context: &Context,
    msg_id: MsgId,
    chat_id: ChatId,
    contact_id: ContactId,
    timestamp: i64,
    reaction: &Reaction,
) -> Result<()> {
    let mut chat = Chat::load_from_db(context, chat_id).await?;
    let old_reactions = get_msg_reactions(context, msg_id).await?;
    let old_self_reaction = old_reactions.by_contact.get(&ContactId::SELF);

    if matches!(chat.typ, Chattype::OutBroadcast | Chattype::InBroadcast)
        && !is_allowed_reaction(reaction)
    {
        info!(context, "Reaction {} filtered.", reaction.as_str());
        return Ok(());
    }

    if reaction.is_empty() {
        // Simply remove the record instead of setting it to empty string.
        context
            .sql
            .execute(
                "DELETE FROM reactions
                 WHERE msg_id = ?1
                 AND contact_id = ?2",
                (msg_id, contact_id),
            )
            .await?;
    } else {
        context
            .sql
            .execute(
                "INSERT INTO reactions (msg_id, contact_id, reaction)
                 VALUES (?1, ?2, ?3)
                 ON CONFLICT(msg_id, contact_id)
                 DO UPDATE SET reaction=excluded.reaction",
                (msg_id, contact_id, reaction.as_str()),
            )
            .await?;
        if chat
            .param
            .update_timestamp(Param::LastReactionTimestamp, timestamp)
        {
            chat.param
                .set_i64(Param::LastReactionMsgId, i64::from(msg_id.to_u32()));
            chat.param
                .set_i64(Param::LastReactionContactId, i64::from(contact_id.to_u32()));
            chat.update_param(context).await?;
        }
    }

    if chat.typ == Chattype::OutBroadcast {
        context
            .sql
            .execute(
                "INSERT INTO reactions_need_broadcast (chat_id, msg_id)
                 VALUES (?1, ?2)
                 ON CONFLICT(chat_id, msg_id) DO NOTHING;",
                (chat_id, msg_id),
            )
            .await?;
    } else if chat.typ == Chattype::InBroadcast && contact_id == ContactId::SELF {
        // for immediate feedback, alter `broadcasted_reactions` directly.
        // this "dirty state" will overwritten on next broadcast,
        // however, means that `broadcasted_reactions` counts can be assumemd to include SELF-reaction eventually.
        let mut frequencies = load_broadcast_reactions(context, msg_id).await?;
        modify_frequencies(&mut frequencies, old_self_reaction, reaction);
        save_broadcast_reactions(context, msg_id, &frequencies).await?;
    }

    context.emit_event(EventType::ReactionsChanged {
        chat_id,
        msg_id,
        contact_id,
    });
    chatlist_events::emit_chatlist_item_changed(context, chat_id);
    Ok(())
}

/// Adds or updates a pending reaction to `pending_reactions` table.
async fn set_pending_reaction(
    context: &Context,
    rfc724_mid: &str,
    contact_id: ContactId,
    timestamp: i64,
    reaction: &Reaction,
) -> Result<()> {
    if reaction.is_empty() {
        context
            .sql
            .execute(
                "DELETE FROM pending_reactions
                 WHERE rfc724_mid = ?1
                 AND contact_id = ?2",
                (rfc724_mid, contact_id),
            )
            .await?;
    } else {
        context
            .sql
            .execute(
                "INSERT INTO pending_reactions (rfc724_mid, contact_id, reaction, timestamp)
                 VALUES (?1, ?2, ?3, ?4)
                 ON CONFLICT(rfc724_mid, contact_id)
                 DO UPDATE SET reaction=excluded.reaction, timestamp=excluded.timestamp",
                (rfc724_mid, contact_id, reaction.as_str(), timestamp),
            )
            .await?;
    }
    Ok(())
}

/// Sends a reaction to message `msg_id`, overriding previously sent reactions.
///
/// `reaction` is a string consisting of a single emoji. Use
/// empty string to retract a reaction.
pub async fn send_reaction(context: &Context, msg_id: MsgId, reaction: &str) -> Result<MsgId> {
    let reaction = Reaction::new(reaction);
    let msg = Message::load_from_db(context, msg_id).await?;
    let chat_id = msg.chat_id;
    let chat = Chat::load_from_db(context, chat_id).await?;

    if matches!(chat.typ, Chattype::OutBroadcast | Chattype::InBroadcast)
        && !is_allowed_reaction(&reaction)
    {
        bail!("Reaction not allowed: {}", reaction.as_str());
    }

    let mut reaction_msg = Message::new_text(reaction.as_str().to_string());
    reaction_msg.set_reaction();
    reaction_msg.in_reply_to = Some(msg.rfc724_mid);
    reaction_msg.hidden = true;

    // Send message first.
    let reaction_msg_id = send_msg(context, chat_id, &mut reaction_msg).await?;

    // Only set reaction if we successfully sent the message.
    set_msg_id_reaction(
        context,
        msg_id,
        msg.chat_id,
        ContactId::SELF,
        reaction_msg.timestamp_sort,
        &reaction,
    )
    .await?;
    Ok(reaction_msg_id)
}

/// Updates reaction of `contact_id` on the message with `in_reply_to`
/// Message-ID. If no such message is found in the database, reaction
/// is ignored.
///
/// `reaction` is string representing the emoji. It can be empty
/// if contact wants to remove the reaction.
///
/// Delegates to [`set_msg_reaction_if_present`],
/// and if message is not present, fallbacks to [`set_pending_reaction`].
pub(crate) async fn set_msg_reaction(
    context: &Context,
    in_reply_to: &str,
    chat_id: ChatId,
    contact_id: ContactId,
    timestamp: i64,
    reaction: Reaction,
    is_incoming_fresh: bool,
) -> Result<()> {
    if !set_msg_reaction_if_present(
        context,
        in_reply_to,
        chat_id,
        contact_id,
        timestamp,
        &reaction,
        is_incoming_fresh,
    )
    .await?
    {
        info!(
            context,
            "Can't assign reaction to unknown message with Message-ID {}; inserting into pending table.",
            in_reply_to
        );
        let rfc724_mid = in_reply_to.trim_start_matches('<').trim_end_matches('>');
        set_pending_reaction(context, rfc724_mid, contact_id, timestamp, &reaction).await?
    }
    Ok(())
}

/// Similar to [`set_msg_reaction`],
/// but does not create a row in `pending_messages` if message is not present.
///
/// Returns `Ok(true)` if message was present and `Ok(false)` if not.
pub(crate) async fn set_msg_reaction_if_present(
    context: &Context,
    in_reply_to: &str,
    chat_id: ChatId,
    contact_id: ContactId,
    timestamp: i64,
    reaction: &Reaction,
    is_incoming_fresh: bool,
) -> Result<bool> {
    if let Some(msg_id) = rfc724_mid_exists(context, in_reply_to).await? {
        set_msg_id_reaction(context, msg_id, chat_id, contact_id, timestamp, reaction).await?;

        if is_incoming_fresh
            && !reaction.is_empty()
            && msg_id.get_state(context).await?.is_outgoing()
        {
            context.emit_event(EventType::IncomingReaction {
                chat_id,
                contact_id,
                msg_id,
                reaction: reaction.clone(),
            });
        }
        return Ok(true);
    }
    Ok(false)
}

/// Applies pending reactions to message `rfc724_mid`, assuming `chat_id`.
///
/// Does not check if the `chat_id` is correct for this message.
pub(crate) async fn apply_pending_reactions(
    context: &Context,
    rfc724_mid: &str,
    chat_id: ChatId,
) -> Result<()> {
    let pending_reactions: BTreeMap<ContactId, (Reaction, i64)> = context
        .sql
        .query_map_collect(
            "SELECT contact_id, reaction, timestamp
            FROM pending_reactions
            WHERE rfc724_mid=?",
            (rfc724_mid,),
            |row| {
                let contact_id: ContactId = row.get(0)?;
                let reaction: Reaction = Reaction::new(row.get::<_, String>(1)?.as_str());
                let timestamp: i64 = row.get(2)?;
                Ok((contact_id, (reaction, timestamp)))
            },
        )
        .await?;

    if pending_reactions.is_empty() {
        return Ok(());
    }

    info!(
        context,
        "Applying {} pending reactions to {}.",
        pending_reactions.len(),
        rfc724_mid
    );

    for (contact_id, (reaction, timestamp)) in pending_reactions {
        // We know whether the reaction message is incoming,
        // but it is unclear whether it's still fresh (i.e. unnoticed by the user).
        // To be safe, always count it as fresh, to notify the user rather once too often than once too few.
        // This is only relevant in edge cases, anyway.
        let is_incoming_fresh = contact_id != ContactId::SELF;
        if !set_msg_reaction_if_present(
            context,
            rfc724_mid,
            chat_id,
            contact_id,
            timestamp,
            &reaction,
            is_incoming_fresh,
        )
        .await?
        {
            bail!("Message {rfc724_mid} is not present, can't apply pending reactions");
        }
    }

    // Note: race condition can't happen here,
    // as at this point the message is already added to the DB,
    // so no new pending reactions with this rfc724_mid will be added in meantime.
    // (Assuming this function is used after receiving the message.)
    context
        .sql
        .execute(
            "DELETE FROM pending_reactions WHERE rfc724_mid=?",
            (rfc724_mid,),
        )
        .await?;

    Ok(())
}

/// Returns unique reactions with their frequency and whether self reacted,
/// sorted in descending order of frequency.
fn calc_frequencies(by_contact: &BTreeMap<ContactId, Reaction>) -> Vec<ReactionFrequency> {
    let mut self_reaction = Reaction::new("");
    let mut counts: BTreeMap<&str, u32> = BTreeMap::new();
    for (contact_id, reaction) in by_contact {
        let count = counts.entry(reaction.as_str()).or_insert(0);
        *count = count.saturating_add(1);
        if *contact_id == ContactId::SELF {
            self_reaction = reaction.clone();
        }
    }

    let mut frequencies: Vec<ReactionFrequency> = counts
        .into_iter()
        .map(|(emoji, count)| ReactionFrequency {
            reaction: Reaction::new(emoji),
            count,
            is_from_self: !self_reaction.is_empty() && self_reaction.as_str() == emoji,
        })
        .collect();

    sort_frequencies(&mut frequencies);
    frequencies
}

/// Sorts reaction frequencies by descending count. when equal, order by emoji string.
///
/// This is the order UIs shall use to display reactions in the message bubble.
pub(crate) fn sort_frequencies(frequencies: &mut [ReactionFrequency]) {
    frequencies.sort_by(|a, b| match b.count.cmp(&a.count) {
        Ordering::Equal => a.reaction.as_str().cmp(b.reaction.as_str()),
        other => other,
    });
}

/// Returns a structure containing all reactions to the message.
///
/// For displaying, UI shall use the `frequencies` field, which is already sorted accordingly.
/// `frequencies` should also be used to check for SELF-reaction.
/// For detailed reaction information outside broadcast channel subscribers, UI can use the `by_contact` table.
pub async fn get_msg_reactions(context: &Context, msg_id: MsgId) -> Result<Reactions> {
    let mut by_contact: BTreeMap<ContactId, Reaction> = context
        .sql
        .query_map_collect(
            "SELECT contact_id, reaction FROM reactions WHERE msg_id=?",
            (msg_id,),
            |row| {
                let contact_id: ContactId = row.get(0)?;
                let reaction: String = row.get(1)?;
                Ok((contact_id, Reaction::new(reaction.as_str())))
            },
        )
        .await?;
    by_contact.retain(|_contact, reaction| !reaction.is_empty());

    let broadcasted_reactions = load_broadcast_reactions(context, msg_id).await?;
    let frequencies = if !broadcasted_reactions.is_empty() {
        refine_frequencies(broadcasted_reactions, &by_contact)
    } else {
        calc_frequencies(&by_contact)
    };

    Ok(Reactions {
        frequencies,
        by_contact,
    })
}

impl Chat {
    /// Check if there is a reaction newer than the given timestamp.
    ///
    /// If so, reaction details are returned and can be used to create a summary string.
    pub async fn get_last_reaction_if_newer_than(
        &self,
        context: &Context,
        timestamp: i64,
    ) -> Result<Option<(Message, ContactId, String)>> {
        if self
            .param
            .get_i64(Param::LastReactionTimestamp)
            .is_none_or(|reaction_timestamp| reaction_timestamp <= timestamp)
        {
            return Ok(None);
        };
        let reaction_msg_id = MsgId::new(
            self.param
                .get_int(Param::LastReactionMsgId)
                .unwrap_or_default() as u32,
        );
        let Some(reaction_msg) = Message::load_from_db_optional(context, reaction_msg_id).await?
        else {
            // The message reacted to may be deleted.
            // These are no errors as `Param::LastReaction*` are just weak pointers.
            // Instead, just return `Ok(None)` and let the caller create another summary.
            return Ok(None);
        };
        let reaction_contact_id = ContactId::new(
            self.param
                .get_int(Param::LastReactionContactId)
                .unwrap_or_default() as u32,
        );
        if let Some(reaction) = context
            .sql
            .query_get_value(
                "SELECT reaction FROM reactions WHERE msg_id=? AND contact_id=?",
                (reaction_msg.id, reaction_contact_id),
            )
            .await?
        {
            Ok(Some((reaction_msg, reaction_contact_id, reaction)))
        } else {
            Ok(None)
        }
    }
}

#[cfg(test)]
#[path = "mod.spec.rs"]
mod tests;
