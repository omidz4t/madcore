use super::*;
use crate::chat::create_broadcast;
use crate::chatlist::Chatlist;
use crate::reaction::send_reaction;
use crate::securejoin::get_securejoin_qr;
use crate::test_utils::{TestContextManager, sync};
use crate::tools::SystemTime;
use std::time::Duration;

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_reaction_wire_format() {
    let payload = WirePayload {
        messages: vec![
            WireMessage {
                id: "12345678@foo".to_string(),
                reactions: vec![
                    WireEntry {
                        emoji: "😎".to_string(),
                        count: 4,
                    },
                    WireEntry {
                        emoji: "🕺".to_string(),
                        count: 2,
                    },
                ],
                pinned: false,
            },
            WireMessage {
                id: "23456789@bar".to_string(),
                reactions: vec![],
                pinned: true,
            },
        ],
    };

    let json = serde_json::to_string(&payload).unwrap();
    assert_eq!(
        json,
        r#"{"messages":[{"id":"12345678@foo","reactions":[{"emoji":"😎","count":4},{"emoji":"🕺","count":2}],"pinned":false},{"id":"23456789@bar","reactions":[],"pinned":true}]}"#
    );

    let payload: WirePayload = serde_json::from_str(&json).unwrap();
    assert_eq!(payload.messages.len(), 2);
    assert_eq!(payload.messages[0].id, "12345678@foo");
    assert_eq!(payload.messages[0].reactions.len(), 2);
    assert_eq!(payload.messages[0].reactions[0].emoji, "😎");
    assert_eq!(payload.messages[0].reactions[0].count, 4);
    assert_eq!(payload.messages[0].reactions[1].emoji, "🕺");
    assert_eq!(payload.messages[0].reactions[1].count, 2);
    assert_eq!(payload.messages[1].id, "23456789@bar");
    assert!(payload.messages[1].reactions.is_empty());
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_modify_frequencies() {
    // Helper to create a ReactionFrequency entry
    let freq = |emoji: &str, count: u32, is_from_self: bool| -> ReactionFrequency {
        ReactionFrequency {
            reaction: Reaction::new(emoji),
            count,
            is_from_self,
        }
    };

    // Add entry
    let mut frequencies = vec![freq("👍", 2, false)];
    let old: Option<&Reaction> = None;
    let new = Reaction::new("❤️");
    modify_frequencies(&mut frequencies, old, &new);
    assert_eq!(frequencies.len(), 2);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 2);
    assert_eq!(frequencies[1].reaction.as_str(), "❤️");
    assert_eq!(frequencies[1].count, 1);

    // Increase existing entry
    let mut frequencies = vec![freq("👍", 2, false)];
    let old: Option<&Reaction> = None;
    let new = Reaction::new("👍");
    modify_frequencies(&mut frequencies, old, &new);
    assert_eq!(frequencies.len(), 1);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 3);

    // Decreased existing entry
    let mut frequencies = vec![freq("👍", 2, false)];
    let old = Some(Reaction::new("👍"));
    let new = Reaction::new("");
    modify_frequencies(&mut frequencies, old.as_ref(), &new);
    assert_eq!(frequencies.len(), 1);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 1);

    // Remove existing entry
    let mut frequencies = vec![freq("👍", 1, false)];
    let old = Some(Reaction::new("👍"));
    let new = Reaction::new("");
    modify_frequencies(&mut frequencies, old.as_ref(), &new);
    assert_eq!(frequencies.len(), 0);

    // Reaction changed: old reaction removed (count was 1), new reaction added
    let mut frequencies = vec![freq("👍", 1, false), freq("❤️", 3, false)];
    let old = Some(Reaction::new("👍"));
    let new = Reaction::new("🎉");
    modify_frequencies(&mut frequencies, old.as_ref(), &new);
    assert_eq!(frequencies.len(), 2);
    assert_eq!(frequencies[0].reaction.as_str(), "❤️");
    assert_eq!(frequencies[0].count, 3);
    assert_eq!(frequencies[1].reaction.as_str(), "🎉");
    assert_eq!(frequencies[1].count, 1);

    // Reaction changed: old reaction decreased (count was 2), new reaction added
    let mut frequencies = vec![freq("👍", 2, false)];
    let old = Some(Reaction::new("👍"));
    let new = Reaction::new("🎉");
    modify_frequencies(&mut frequencies, old.as_ref(), &new);
    assert_eq!(frequencies.len(), 2);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 1);
    assert_eq!(frequencies[1].reaction.as_str(), "🎉");
    assert_eq!(frequencies[1].count, 1);

    // Old and new reaction are the same
    let mut frequencies = vec![freq("👍", 2, false)];
    let old = Some(Reaction::new("👍"));
    let new = Reaction::new("👍");
    modify_frequencies(&mut frequencies, old.as_ref(), &new);
    assert_eq!(frequencies.len(), 1);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 2);

    // Empty frequencies array, adding a new reaction
    let mut frequencies = vec![];
    let old: Option<&Reaction> = None;
    let new = Reaction::new("👍");
    modify_frequencies(&mut frequencies, old, &new);
    assert_eq!(frequencies.len(), 1);
    assert_eq!(frequencies[0].reaction.as_str(), "👍");
    assert_eq!(frequencies[0].count, 1);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_refine_frequencies() {
    // Test for empty inputs
    let broadcasted = vec![];
    let by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    let result = refine_frequencies(broadcasted, &by_contact);
    assert!(result.is_empty());

    // Test broadcasted reactions only, no by_contact reactions
    let broadcasted = vec![ReactionFrequency {
        reaction: Reaction::new("👍"),
        count: 2,
        is_from_self: false,
    }];
    let by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    let result = refine_frequencies(broadcasted, &by_contact);
    assert_eq!(result.len(), 1);
    assert_eq!(result[0].reaction.as_str(), "👍");
    assert_eq!(result[0].count, 2);
    assert_eq!(result[0].is_from_self, false);

    // Test `by_contact` adding a completely new reaction not yet in `broadcasted`
    let broadcasted = vec![ReactionFrequency {
        reaction: Reaction::new("👍"),
        count: 2,
        is_from_self: false,
    }];
    let mut by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    by_contact.insert(ContactId::new(10), Reaction::new("❤️"));
    let result = refine_frequencies(broadcasted, &by_contact);
    assert_eq!(result.len(), 2);
    assert_eq!(result[0].reaction.as_str(), "👍");
    assert_eq!(result[0].count, 2);
    assert_eq!(result[1].reaction.as_str(), "❤️");
    assert_eq!(result[1].count, 1);
    assert_eq!(result[1].is_from_self, false);

    // Test `by_contact` contains SELF reaction, ensuring it is marked correctly
    let broadcasted = vec![
        ReactionFrequency {
            reaction: Reaction::new("❤️"),
            count: 1,
            is_from_self: false,
        },
        ReactionFrequency {
            reaction: Reaction::new("👍"),
            count: 2,
            is_from_self: false,
        },
    ];
    let mut by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    by_contact.insert(ContactId::SELF, Reaction::new("❤️"));
    let result = refine_frequencies(broadcasted, &by_contact);
    assert_eq!(result.len(), 2);
    assert_eq!(result[0].reaction.as_str(), "👍");
    assert_eq!(result[0].is_from_self, false);
    assert_eq!(result[1].reaction.as_str(), "❤️");
    assert_eq!(result[1].is_from_self, true);

    // Test `by_contact` contains a reaction already in broadcasted; count must NOT increase
    let broadcasted = vec![ReactionFrequency {
        reaction: Reaction::new("👍"),
        count: 2,
        is_from_self: false,
    }];
    let mut by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    by_contact.insert(ContactId::new(10), Reaction::new("👍"));
    let result = refine_frequencies(broadcasted, &by_contact);
    assert_eq!(result.len(), 1);
    assert_eq!(result[0].reaction.as_str(), "👍");
    assert_eq!(result[0].count, 2);

    // Test scenario with multiple contacts, overlapping reactions, and SELF
    let broadcasted = vec![ReactionFrequency {
        reaction: Reaction::new("👍"),
        count: 3,
        is_from_self: false,
    }];
    let mut by_contact: BTreeMap<ContactId, Reaction> = BTreeMap::new();
    by_contact.insert(ContactId::new(11), Reaction::new("👍"));
    by_contact.insert(ContactId::SELF, Reaction::new("❤️"));
    let result = refine_frequencies(broadcasted, &by_contact);

    assert_eq!(result.len(), 2);
    assert_eq!(result[0].reaction.as_str(), "👍");
    assert_eq!(result[0].count, 3);
    assert_eq!(result[0].is_from_self, false);

    assert_eq!(result[1].reaction.as_str(), "❤️");
    assert_eq!(result[1].count, 1);
    assert_eq!(result[1].is_from_self, true);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_reactions_not_in_chatlist_summary() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    let alice_chat_id = create_broadcast(alice, "Channel".to_string()).await?;
    let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await?;
    let bob_chat_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
    bob_chat_id.accept(bob).await?;

    let sent_msg = alice.send_text(alice_chat_id, "hi channel!").await;
    let bob_msg = bob.recv_msg(&sent_msg).await;

    // reactions show up in the summary only if newer than the message; make sure that is the case.
    SystemTime::shift(Duration::from_secs(10));

    send_reaction(bob, bob_msg.id, "❤️").await?;
    alice.recv_msg_hidden(&bob.pop_sent_msg().await).await;

    for t in [alice, bob] {
        let chatlist = Chatlist::try_load(t, 0, None, None).await?;
        let summary = chatlist.get_summary(t, 0, None).await?;
        assert_eq!(summary.text, "hi channel!");
    }
    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_channel_reaction() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;
    let claire = &tcm.charlie().await;

    // Alice creates a channel
    let alice_chat_id = create_broadcast(alice, "Channel".to_string()).await?;
    let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await?;

    // Bob and claire join the channel via QR code
    let bob_chat_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
    bob_chat_id.accept(bob).await?;
    let claire_chat_id = tcm.exec_securejoin_qr(claire, alice, &qr).await;
    claire_chat_id.accept(claire).await?;

    // Alice sends a message to the channel
    let sent_msg = alice.send_text(alice_chat_id, "hi channel!").await;
    let alice_msg_id = sent_msg.load_from_db().await.id;

    // Bob and Claire receive the message
    let bob_msg = bob.recv_msg(&sent_msg).await;
    let claire_msg = claire.recv_msg(&sent_msg).await;
    assert_eq!(bob_msg.get_text(), "hi channel!");
    assert_eq!(claire_msg.get_text(), "hi channel!");

    // Bob reacts to the message
    send_reaction(bob, bob_msg.id, "❤️").await?;
    let sent_msg = bob.pop_sent_msg().await;
    let reactions = get_msg_reactions(bob, bob_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️1");

    // Alice receives Bob's reaction
    alice.recv_msg_hidden(&sent_msg).await;
    let reactions = get_msg_reactions(alice, alice_msg_id).await?;
    assert_eq!(reactions.to_string(), "❤️1");

    // Alice broadcasts recent reaction changes to Bob and Claire.
    // On the wire, the hidden message has a header like
    // `Chat-Broadcast-States: {"messages":[{"id":"123@adc","reactions":[{"emoji":"❤️","count":1}]}]}`
    maybe_broadcast_reactions(alice).await?;
    let sent_msg = alice.pop_sent_msg().await;
    bob.recv_msg_hidden(&sent_msg).await;
    claire.recv_msg_hidden(&sent_msg).await;

    // Check that there is nothing left for Alice to broadcast
    maybe_broadcast_reactions(alice).await?;
    broadcast_reactions_for_all_chats(alice).await?;
    assert!(alice.pop_sent_msg_opt().await.is_none());

    // Claire got the broadcasted reaction, and then reacts herself.
    // This means, her local view on reactions are a mix `broadcasted_reactions`and `reactions`.
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️1");
    assert_eq!(reactions.frequencies.len(), 1);
    assert_eq!(reactions.by_contact.len(), 0);

    send_reaction(claire, claire_msg.id, "👍").await?;
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️1 👍1");
    assert_eq!(reactions.frequencies.len(), 2);
    assert_eq!(reactions.frequencies[0].is_from_self, false);
    assert_eq!(reactions.frequencies[1].is_from_self, true);

    // Claire's reaction is sent to Alice who in turn broadcast it again to Bob and Claire.
    // This must not modify Claire's get_reactions() even tho the reaction is present now in `broadcasted_reactions` and `reactions`.
    let sent_msg = claire.pop_sent_msg().await;
    alice.recv_msg_hidden(&sent_msg).await;
    let reactions = get_msg_reactions(alice, alice_msg_id).await?;
    assert_eq!(reactions.to_string(), "❤️1 👍1");

    broadcast_reactions_for_all_chats(alice).await?; // bypass timer in maybe_broadcast_reactions()
    let sent_msg = alice.pop_sent_msg().await;
    bob.recv_msg_hidden(&sent_msg).await;

    claire.recv_msg_hidden(&sent_msg).await;
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️1 👍1");
    assert_eq!(reactions.frequencies.len(), 2);
    assert_eq!(reactions.frequencies[0].is_from_self, false);
    assert_eq!(reactions.frequencies[1].is_from_self, true);

    // Claire removes her 👍 reaction, and also reactios with ❤️;
    // SELF-changes are immediate even tho not broadcasted yet, the bring broadcasted reactions table to a "dirty state" ...
    send_reaction(claire, claire_msg.id, "").await?;
    let sent_msg = claire.pop_sent_msg().await;
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️1");

    send_reaction(claire, claire_msg.id, "❤️").await?;
    let sent_msg2 = claire.pop_sent_msg().await;
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️2");

    // ... "dirty state" is fixed after next broadcast then, counters should stay the same
    alice.recv_msg_hidden(&sent_msg).await;
    alice.recv_msg_hidden(&sent_msg2).await;
    broadcast_reactions_for_all_chats(alice).await?; // bypass timer in maybe_broadcast_reactions()
    let sent_msg = alice.pop_sent_msg().await;
    claire.recv_msg_hidden(&sent_msg).await;
    let reactions = get_msg_reactions(claire, claire_msg.id).await?;
    assert_eq!(reactions.to_string(), "❤️2");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_reaction_resent_to_new_member() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // Alice creates a broadcast channel, sends a message and reacts to her own message
    let alice_chat_id = create_broadcast(alice, "Channel".to_string()).await?;
    let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await.unwrap();
    let alice_msg_id = alice
        .send_text(alice_chat_id, "hi channel!")
        .await
        .sender_msg_id;
    send_reaction(alice, alice_msg_id, "👍").await?;
    alice.pop_sent_msg().await;
    let reactions = get_msg_reactions(alice, alice_msg_id).await?;
    assert_eq!(reactions.to_string(), "👍1");

    // Bob joins the channel via QR code, receives the resent message, together with the reaction.
    let bob_chat_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
    let sent_msg = alice.pop_sent_msg().await;
    let bob_msg = bob.recv_msg(&sent_msg).await;
    let reactions = get_msg_reactions(bob, bob_msg.id).await?;
    assert_eq!(bob_msg.chat_id, bob_chat_id);
    assert_eq!(bob_msg.get_text(), "hi channel!");
    assert_eq!(reactions.to_string(), "👍1");
    assert_eq!(reactions.frequencies.len(), 1);

    Ok(())
}

/// The channel owner has two devices.
/// A reaction summary sent by one device must not make the other device
/// broadcast the summary again, otherwise the devices send summaries to each other
/// (and to all subscribers) every `REACTION_BROADCAST_PERIOD` forever.
#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_reactions_multidevice_no_loop() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice1 = &tcm.alice().await;
    let alice2 = &tcm.alice().await;
    let bob = &tcm.bob().await;
    for a in [alice1, alice2] {
        a.set_config_bool(Config::SyncMsgs, true).await?;
    }

    let alice1_chat_id = create_broadcast(alice1, "Channel".to_string()).await?;
    sync(alice1, alice2).await;
    let qr = get_securejoin_qr(alice1, Some(alice1_chat_id)).await?;
    let bob_chat_id = tcm.exec_securejoin_qr(bob, alice1, &qr).await;
    bob_chat_id.accept(bob).await?;

    tcm.section("Alice1 posts, Alice2 and Bob receive the post");
    let sent_msg = alice1.send_text(alice1_chat_id, "hi channel!").await;
    let alice1_msg_id = sent_msg.load_from_db().await.id;
    let alice2_msg = alice2.recv_msg(&sent_msg).await;
    let bob_msg = bob.recv_msg(&sent_msg).await;

    tcm.section("Alice2 reacts to her own post, Alice1 learns about it");
    send_reaction(alice2, alice2_msg.id, "👍").await?;
    alice1.recv_msg_hidden(&alice2.pop_sent_msg().await).await;
    assert_eq!(
        get_msg_reactions(alice1, alice1_msg_id).await?.to_string(),
        "👍1"
    );
    broadcast_reactions_for_all_chats(alice2).await?; // bypass timer
    let summary = alice2.pop_sent_msg().await;
    alice1.recv_msg_hidden(&summary).await;
    bob.recv_msg_hidden(&summary).await;

    tcm.section("Bob reacts, Alice1 broadcasts the summary");
    send_reaction(bob, bob_msg.id, "❤️").await?;
    alice1.recv_msg_hidden(&bob.pop_sent_msg().await).await;
    broadcast_reactions_for_all_chats(alice1).await?; // bypass timer
    let summary = alice1.pop_sent_msg().await;
    bob.recv_msg_hidden(&summary).await;
    assert_eq!(
        get_msg_reactions(bob, bob_msg.id).await?.to_string(),
        "❤️1 👍1"
    );

    tcm.section("Alice2 receives Alice1's summary and must not broadcast it again");
    alice2.recv_msg_hidden(&summary).await;
    broadcast_reactions_for_all_chats(alice2).await?;
    assert!(alice2.pop_sent_msg_opt().await.is_none());

    tcm.section("The summary must not remove Alice's own reaction on Alice2");
    let reactions = get_msg_reactions(alice2, alice2_msg.id).await?;
    assert_eq!(reactions.to_string(), "👍1");

    Ok(())
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_broadcast_subscriber_sends_unallowed_reaction() -> Result<()> {
    let mut tcm = TestContextManager::new();
    let alice = &tcm.alice().await;
    let bob = &tcm.bob().await;

    // Alice creates a channel, Bob joins
    let alice_chat_id = create_broadcast(alice, "Channel".to_string()).await?;
    let qr = get_securejoin_qr(alice, Some(alice_chat_id)).await?;
    let bob_chat_id = tcm.exec_securejoin_qr(bob, alice, &qr).await;
    bob_chat_id.accept(bob).await?;

    // Alice sends a message to the channel, Alice cannot react to her own message with unallowed emoji
    let sent_msg = alice.send_text(alice_chat_id, "hi channel!").await;
    let alice_msg_id = sent_msg.load_from_db().await.id;
    let res = send_reaction(alice, alice_msg_id, "💩").await;
    assert!(res.is_err());
    assert!(alice.pop_sent_msg_opt().await.is_none());

    // Bob receives the message and reacts unallowed
    let bob_msg = bob.recv_msg(&sent_msg).await;
    let res = send_reaction(bob, bob_msg.id, "🤮").await;
    assert!(res.is_err());
    assert!(bob.pop_sent_msg_opt().await.is_none());

    Ok(())
}
