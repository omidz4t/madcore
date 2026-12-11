//! # Broadcasting Reactions (`DCP-0016 §4.2`, `DCP-0021 §4.3`).
//!
//! For broadcast channels, reactions are sent from the subscriber to the broadcast channel owner as usual.
//! The owner then remembers these changes by adding a record to `reactions_need_broadcast`,
//! and every some minutes sends an update to all subscribers.

use anyhow::Result;
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

use crate::chat::{Chat, ChatId, send_msg};
use crate::config::Config;
use crate::constants::Chattype;
use crate::contact::ContactId;
use crate::context::Context;
use crate::log::warn;
use crate::message::{Message, MsgId, rfc724_mid_exists};
use crate::param::Param;
use crate::pinned_messages::handle_pinned_state_from_wire;
use crate::reaction::{Reaction, ReactionFrequency, get_msg_reactions, sort_frequencies};
use crate::tools::time;
use crate::{EventType, chatlist_events};

/// Wire format for accumulated broadcast states
/// (sent as JSON from broadcast channel owner to subscriber in `Chat-Broadcast-States:` header)
#[derive(Debug, Serialize, Deserialize)]
struct WirePayload {
    messages: Vec<WireMessage>,
}
#[derive(Debug, Serialize, Deserialize)]
struct WireMessage {
    /// RFC 724 Message-ID.
    id: String,

    /// Array of reaction entries.
    reactions: Vec<WireEntry>,

    /// Pinned state.
    #[serde(default)]
    pinned: bool,
}
#[derive(Debug, Serialize, Deserialize)]
struct WireEntry {
    emoji: String,
    count: u32,
}

/// Renders one or more message's states as a JSON string, ready to be sent in `Chat-Broadcast-States:` header.
///
/// The returned reaction array for a message may be empty,
/// allowing to broadcast reaction removal.
pub(crate) async fn render_json(context: &Context, msg_ids: &[MsgId]) -> Result<Option<String>> {
    let mut messages: Vec<WireMessage> = Vec::new();
    for msg_id in msg_ids {
        let Some(msg) = Message::load_from_db_optional(context, *msg_id).await? else {
            continue;
        };
        let reactions = get_msg_reactions(context, *msg_id).await?;
        let entries: Vec<WireEntry> = reactions
            .frequencies
            .into_iter()
            .map(|entry| WireEntry {
                emoji: entry.reaction.as_str().to_string(),
                count: entry.count,
            })
            .collect();
        messages.push(WireMessage {
            id: msg.rfc724_mid,
            reactions: entries, // can be empty if all reactions were removed
            pinned: msg.pinned,
        });
    }
    if messages.is_empty() {
        return Ok(None);
    }

    let payload = WirePayload { messages };
    let json = serde_json::to_string(&payload)?;
    Ok(Some(json))
}

/// Emojis allowed as reactions in broadcast channels.
const ALLOWED_REACTIONS: [&str; 5] = ["👍", "👎", "❤️", "😂", "🙁"];

/// Check if a reaction is an allowed reaction in a broadcast channel.
pub(crate) fn is_allowed_reaction(reaction: &Reaction) -> bool {
    reaction.is_empty() || ALLOWED_REACTIONS.contains(&reaction.as_str())
}

/// Seconds between sending out accumulated reaction updates for broadcast channels from `reactions_need_broadcast` table
const REACTION_BROADCAST_PERIOD: i64 = 10 * 60;

/// Starts broadcasting if last broadcasting is more than `REACTION_BROADCAST_PERIOD` seconds in the past.
///
/// Moreover, also broadcast if `lst_broadcast_time` is in the future:
/// That way we're not stuck e.g. if the clock was accidentally set to one year in the future and then rewound back.
pub(crate) async fn maybe_broadcast_reactions(context: &Context) -> Result<()> {
    let now = time();
    let last_broadcast_time = context
        .get_config_i64(Config::LastReactionsBroadcast)
        .await?;
    let next_broadcast_time = last_broadcast_time.saturating_add(REACTION_BROADCAST_PERIOD);
    if next_broadcast_time <= now || last_broadcast_time > now {
        context
            .set_config_internal(Config::LastReactionsBroadcast, Some(&now.to_string()))
            .await?;
        broadcast_reactions_for_all_chats(context).await?;
    }
    Ok(())
}

/// Sends out accumulated reactions
/// for all broadcast channels with reactions in `reactions_need_broadcast`.
///
/// For every affected `chat_id`,
/// a single hidden message is sent to all subscribers containing the full, current reaction state (not a diff)
/// for every message that received a reaction change since the last broadcast.
async fn broadcast_reactions_for_all_chats(context: &Context) -> Result<()> {
    let chat_ids: Vec<ChatId> = context
        .sql
        .query_map_collect(
            "SELECT DISTINCT chat_id FROM reactions_need_broadcast",
            (),
            |row| {
                let chat_id: ChatId = row.get(0)?;
                Ok(chat_id)
            },
        )
        .await?;

    for chat_id in chat_ids {
        if let Err(err) = broadcast_reactions_for_one_chat(context, chat_id).await {
            warn!(
                context,
                "Failed to broadcast reactions for chat {chat_id}: {err:#}."
            );
        }
    }
    Ok(())
}

/// Sends out accumulated reactions for a single broadcast channel
async fn broadcast_reactions_for_one_chat(context: &Context, chat_id: ChatId) -> Result<()> {
    let msg_ids: Vec<MsgId> = context
        .sql
        .query_map_collect(
            "SELECT DISTINCT msg_id FROM reactions_need_broadcast WHERE chat_id=?",
            (chat_id,),
            |row| {
                let msg_id: MsgId = row.get(0)?;
                Ok(msg_id)
            },
        )
        .await?;

    if let Some(json) = render_json(context, &msg_ids).await? {
        let mut reaction_msg = Message::new_text("".to_string());
        reaction_msg.set_reaction();
        reaction_msg.param.set(Param::BroadcastReactions, json);
        reaction_msg.hidden = true;
        send_msg(context, chat_id, &mut reaction_msg).await?;
    }

    context
        .sql
        .execute(
            "DELETE FROM reactions_need_broadcast WHERE chat_id=?",
            (chat_id,),
        )
        .await?;

    Ok(())
}

/// Applies incoming, accumulated reactions received via the `Chat-Broadcast-States:` header
/// to the `broadcasted_reactions` table.
/// We do not check against allowed reactions here; reactions may be done in the past when different filters were active.
pub(crate) async fn receive_broadcast_reactions(context: &Context, json: &str) -> Result<()> {
    let payload: WirePayload = serde_json::from_str(json)?;

    for message in payload.messages {
        let Some(msg_id) = rfc724_mid_exists(context, &message.id).await? else {
            continue; // no need for a pending reaction, the next periodic update has the state again
        };
        let Some(msg) = Message::load_from_db_optional(context, msg_id).await? else {
            continue; // there may have been a deletion race, ignore error
        };
        let chat = match Chat::load_from_db(context, msg.chat_id).await {
            Ok(chat) => chat,
            Err(err) => {
                warn!(context, "Cannot load chat for broadcast reaction: {err}");
                continue;
            }
        };
        if chat.typ != Chattype::InBroadcast {
            continue;
        }

        let frequencies: Vec<ReactionFrequency> = message
            .reactions
            .into_iter()
            .map(|entry| ReactionFrequency {
                reaction: Reaction::new(&entry.emoji),
                count: entry.count,
                is_from_self: false, // set in refine_frequencies()
            })
            .collect();
        save_broadcast_reactions(context, msg_id, &frequencies).await?;
        handle_pinned_state_from_wire(context, &msg, message.pinned).await?;

        context.emit_event(EventType::ReactionsChanged {
            // the event is for the subscriber, ReactionsIncoming is not needed
            chat_id: msg.chat_id,
            msg_id,
            contact_id: ContactId::UNDEFINED,
        });
        chatlist_events::emit_chatlist_item_changed(context, msg.chat_id);
    }

    Ok(())
}

/// Load broadcasted reactions from `broadcasted_reactions`.
/// This table is filled only for the broadcast channel subscribers (`Chattype::InBroadcast`),
/// by received reactions from the owner or by or temporarily add SELF-reactions.
/// In there are no broadcasted reactions, an empty array is returned.
pub(crate) async fn load_broadcast_reactions(
    context: &Context,
    msg_id: MsgId,
) -> Result<Vec<ReactionFrequency>> {
    let mut frequencies: Vec<ReactionFrequency> = context
        .sql
        .query_map_collect(
            "SELECT reaction, count FROM broadcasted_reactions WHERE msg_id=?",
            (msg_id,),
            |row| {
                let reaction: String = row.get(0)?;
                let count: u32 = row.get(1)?;
                Ok(ReactionFrequency {
                    reaction: Reaction::new(&reaction),
                    count,
                    is_from_self: false,
                })
            },
        )
        .await?;

    sort_frequencies(&mut frequencies);
    Ok(frequencies)
}

/// Save an array of frequencies to the `broadcasted_reactions` table.
pub(crate) async fn save_broadcast_reactions(
    context: &Context,
    msg_id: MsgId,
    frequencies: &[ReactionFrequency],
) -> Result<()> {
    context
        .sql
        .transaction(move |transaction| {
            transaction.execute(
                "DELETE FROM broadcasted_reactions WHERE msg_id=?",
                (msg_id,),
            )?;
            for entry in frequencies {
                transaction.execute(
                    "INSERT INTO broadcasted_reactions (msg_id, reaction, count)
                         VALUES (?1, ?2, ?3)",
                    (msg_id, &entry.reaction.as_str(), entry.count),
                )?;
            }
            Ok(())
        })
        .await?;
    Ok(())
}

/// Modifies frequencies in-place to reflect a change in the SELF user's reaction.
///
/// This is used for immediate local feedback in `Chattype::InBroadcast` before the
/// next periodic broadcast overwrites this "dirty state".
pub(crate) fn modify_frequencies(
    frequencies: &mut Vec<ReactionFrequency>,
    old_self_reaction: Option<&Reaction>,
    new_self_reaction: &Reaction,
) {
    if let Some(old_reaction) = old_self_reaction {
        let mut remove_idx = None;
        for (idx, entry) in frequencies.iter_mut().enumerate() {
            if entry.reaction == *old_reaction {
                entry.count = entry.count.saturating_sub(1);
                if entry.count == 0 {
                    remove_idx = Some(idx);
                }
                break;
            }
        }
        if let Some(idx) = remove_idx {
            frequencies.remove(idx);
        }
    }

    if new_self_reaction.is_empty() {
        return;
    }

    if let Some(entry) = frequencies
        .iter_mut()
        .find(|e| e.reaction == *new_self_reaction)
    {
        entry.count = entry.count.saturating_add(1);
    } else {
        frequencies.push(ReactionFrequency {
            reaction: new_self_reaction.clone(),
            count: 1,
            is_from_self: false, // Will be correctly set to `true` by `refine_frequencies`
        });
    }
}

/// Merge `by_contact` status to broadcasted reaction frequencies.
pub(crate) fn refine_frequencies(
    mut broadcasted_reactions: Vec<ReactionFrequency>,
    by_contact: &BTreeMap<ContactId, Reaction>,
) -> Vec<ReactionFrequency> {
    // Add missing reactions.
    // This can happen e.g. for SELF-reactions done during offline when state of owner does not have ones yet.
    // It will repair on the next reaction broadcast, until then, the following is good enough.
    for reaction in by_contact.values() {
        if !broadcasted_reactions
            .iter()
            .any(|entry| entry.reaction == *reaction)
        {
            broadcasted_reactions.push(ReactionFrequency {
                reaction: reaction.clone(),
                count: 1,
                is_from_self: false,
            });
        }
    }

    // Mark SELF-reaction as such
    if let Some(self_reaction) = by_contact.get(&ContactId::SELF) {
        for entry in &mut broadcasted_reactions {
            entry.is_from_self = entry.reaction == *self_reaction;
        }
    }

    sort_frequencies(&mut broadcasted_reactions);
    broadcasted_reactions
}

#[cfg(test)]
#[path = "broadcast_reactions.spec.rs"]
mod tests;
