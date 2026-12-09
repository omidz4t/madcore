#![recursion_limit = "256"]
use std::hint::black_box;
use std::path::Path;

use criterion::{Criterion, criterion_group, criterion_main};
use deltachat::Events;
use deltachat::chat::ChatId;
use deltachat::chatlist::{Chatlist, get_last_message_for_chat};
use deltachat::constants::{
    Chattype, DC_GCL_ARCHIVED_ONLY, DC_GCL_FOR_FORWARDING,
};
use deltachat::contact::ContactId;
use deltachat::context::Context;
use deltachat::message::MessageState;
use deltachat::stock_str::StockStrings;
use rusqlite::{Connection, params};
use tempfile::{TempDir, tempdir};

const SYNTHETIC_CHATS: u32 = 500;
const MSGS_PER_CHAT: u32 = 100;

async fn get_chat_list_benchmark(context: &Context) -> Chatlist {
    Chatlist::try_load(context, 0, None, None).await.unwrap()
}

async fn get_chat_list_archived_benchmark(context: &Context) -> Chatlist {
    Chatlist::try_load(context, DC_GCL_ARCHIVED_ONLY, None, None)
        .await
        .unwrap()
}

async fn get_chat_list_forwarding_benchmark(context: &Context) -> Chatlist {
    Chatlist::try_load(context, DC_GCL_FOR_FORWARDING, None, None)
        .await
        .unwrap()
}

async fn get_chat_list_search_benchmark(context: &Context) -> Chatlist {
    Chatlist::try_load(context, 0, Some("group 4"), None)
        .await
        .unwrap()
}

async fn get_chat_list_unread_benchmark(context: &Context) -> Chatlist {
    Chatlist::try_load(context, 0, Some("is:unread"), None)
        .await
        .unwrap()
}

async fn get_chat_list_contact_benchmark(
    context: &Context,
    contact_id: ContactId,
) -> Chatlist {
    Chatlist::try_load(context, 0, None, Some(contact_id))
        .await
        .unwrap()
}

async fn get_chat_list_summaries_benchmark(context: &Context, chatlist: &Chatlist) {
    let n = chatlist.len().min(20);
    for i in 0..n {
        black_box(chatlist.get_summary(context, i, None).await.unwrap());
    }
}

async fn get_last_messages_benchmark(context: &Context, chat_ids: &[ChatId]) {
    for &chat_id in chat_ids {
        black_box(get_last_message_for_chat(context, chat_id).await.unwrap());
    }
}

/// Builds a realistic synthetic database with hundreds of chats and tens of thousands of messages
/// when `DELTACHAT_BENCHMARK_DATABASE` is not set.
fn create_synthetic_database(rt: &tokio::runtime::Runtime) -> (TempDir, Context, ContactId) {
    let dir = tempdir().unwrap();
    let dbfile = dir.path().join("db.sqlite");

    // Initialize the schema and run all migrations through Context::new first.
    rt.block_on(async {
        let ctx = Context::new(&dbfile, 100, Events::new(), StockStrings::new())
            .await
            .unwrap();
        drop(ctx);
    });

    let mut conn = Connection::open(&dbfile).unwrap();
    conn.execute_batch("PRAGMA journal_mode=WAL; PRAGMA synchronous=OFF;")
        .unwrap();

    let tx = conn.transaction().unwrap();
    let base_ts: i64 = 1_700_000_000;
    let body_padding = "Lorem ipsum dolor sit amet, consectetur adipiscing elit. ".repeat(6);
    let mime_padding = vec![b'X'; 768];

    {
        let mut insert_contact = tx
            .prepare(
                "INSERT INTO contacts (id, name, name_normalized, addr, origin, fingerprint, last_seen)
                 VALUES (?1, ?2, ?3, ?4, 16384, ?5, ?6)",
            )
            .unwrap();
        for i in 0..SYNTHETIC_CHATS {
            let contact_id = 10 + i;
            let name = format!("Contact {i}");
            let name_norm = name.to_lowercase();
            let addr = format!("contact{i}@example.org");
            let fp = if i % 5 == 0 {
                String::new()
            } else {
                format!("{contact_id:040X}")
            };
            insert_contact
                .execute(params![
                    contact_id,
                    name,
                    name_norm,
                    addr,
                    fp,
                    base_ts + i64::from(i) * 10
                ])
                .unwrap();
        }
    }

    {
        let mut insert_chat = tx
            .prepare(
                "INSERT INTO chats (id, type, name, name_normalized, blocked, grpid, param, archived, created_timestamp)
                 VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)",
            )
            .unwrap();
        let mut insert_member = tx
            .prepare(
                "INSERT OR IGNORE INTO chats_contacts (chat_id, contact_id, add_timestamp, remove_timestamp)
                 VALUES (?1, ?2, ?3, 0)",
            )
            .unwrap();

        for i in 0..SYNTHETIC_CHATS {
            let chat_id = 10 + i;
            let created_ts = base_ts + i64::from(i) * 100;
            let archived = if i < 10 {
                2 // Pinned
            } else if i >= 400 {
                1 // Archived
            } else {
                0 // Normal
            };
            let blocked = if (380..400).contains(&i) {
                1 // Blocked
            } else if (360..380).contains(&i) {
                2 // Contact request
            } else {
                0
            };

            let (chat_type, name, grpid, param) = if i == 0 {
                (
                    Chattype::Single as i32,
                    "Saved Messages".to_string(),
                    String::new(),
                    "K=1".to_string(),
                )
            } else if i == 1 {
                (
                    Chattype::Single as i32,
                    "Device Messages".to_string(),
                    String::new(),
                    "D=1".to_string(),
                )
            } else if i % 25 == 0 {
                (
                    Chattype::InBroadcast as i32,
                    format!("Channel {i}"),
                    format!("bc-{i}"),
                    String::new(),
                )
            } else if i % 25 == 1 {
                (
                    Chattype::OutBroadcast as i32,
                    format!("My Broadcast {i}"),
                    format!("obc-{i}"),
                    String::new(),
                )
            } else if i % 25 == 2 {
                (
                    Chattype::Mailinglist as i32,
                    format!("Mailinglist {i}"),
                    format!("ml-{i}"),
                    "p=list@example.org".to_string(),
                )
            } else if i % 2 == 0 {
                (
                    Chattype::Group as i32,
                    format!("Group {i}"),
                    format!("grp-{i}"),
                    String::new(),
                )
            } else {
                (
                    Chattype::Single as i32,
                    format!("Contact {i}"),
                    String::new(),
                    String::new(),
                )
            };

            let name_norm = name.to_lowercase();
            insert_chat
                .execute(params![
                    chat_id,
                    chat_type,
                    name,
                    name_norm,
                    blocked,
                    grpid,
                    param,
                    archived,
                    created_ts
                ])
                .unwrap();

            if i == 0 {
                insert_member
                    .execute(params![chat_id, ContactId::SELF.to_u32(), created_ts])
                    .unwrap();
            } else if i == 1 {
                insert_member
                    .execute(params![chat_id, ContactId::DEVICE.to_u32(), created_ts])
                    .unwrap();
            } else if chat_type == Chattype::Group as i32 {
                insert_member
                    .execute(params![chat_id, ContactId::SELF.to_u32(), created_ts])
                    .unwrap();
                insert_member
                    .execute(params![chat_id, 10 + i, created_ts])
                    .unwrap();
                // Add contact 15 to 40 groups so contact-filtered chatlist has plenty of matches.
                if i % 10 == 0 {
                    insert_member
                        .execute(params![chat_id, 15u32, created_ts])
                        .unwrap();
                }
            } else {
                insert_member
                    .execute(params![chat_id, 10 + i, created_ts])
                    .unwrap();
            }
        }
    }

    {
        let mut insert_msg = tx
            .prepare(
                "INSERT INTO msgs
                    (rfc724_mid, chat_id, from_id, to_id, timestamp, timestamp_sent, timestamp_rcvd,
                     type, state, txt, txt_normalized, param, hidden, mime_headers)
                 VALUES (?1, ?2, ?3, ?4, ?5, ?5, ?5, 10, ?6, ?7, ?8, '', ?9, ?10)",
            )
            .unwrap();

        for i in 0..SYNTHETIC_CHATS {
            let chat_id = 10 + i;
            let peer_id = 10 + i;
            let chat_base_ts = base_ts + i64::from(i) * 1000;

            for m in 0..MSGS_PER_CHAT {
                let ts = chat_base_ts + i64::from(m) * 5;
                let from_id = if m % 2 == 0 { 1 } else { peer_id };
                let to_id = if m % 2 == 0 { peer_id } else { 1 };
                let is_last = m + 1 == MSGS_PER_CHAT;
                let state = if is_last && i % 15 == 0 {
                    MessageState::InFresh as i32
                } else if m % 2 == 0 {
                    MessageState::OutDelivered as i32
                } else {
                    MessageState::InSeen as i32
                };
                let hidden = if m % 20 == 19 && !is_last { 1 } else { 0 };
                let mid = format!("mid-{chat_id}-{m}@example.org");
                let txt = format!("Message {m} in chat {chat_id}: {body_padding}");
                let txt_norm = txt.to_lowercase();
                insert_msg
                    .execute(params![
                        mid,
                        chat_id,
                        from_id,
                        to_id,
                        ts,
                        state,
                        txt,
                        txt_norm,
                        hidden,
                        mime_padding
                    ])
                    .unwrap();
            }

            // Add drafts to 10 chats.
            if i < 10 {
                let draft_ts = chat_base_ts + i64::from(MSGS_PER_CHAT) * 5 + 60;
                let mid = format!("draft-{chat_id}@example.org");
                let txt = format!("Draft message for chat {chat_id}");
                insert_msg
                    .execute(params![
                        mid,
                        chat_id,
                        1u32,
                        peer_id,
                        draft_ts,
                        MessageState::OutDraft as i32,
                        txt,
                        txt.to_lowercase(),
                        1i32,
                        Vec::<u8>::new()
                    ])
                    .unwrap();
            }
        }
    }

    tx.commit().unwrap();
    conn.execute_batch("ANALYZE; PRAGMA wal_checkpoint(TRUNCATE);")
        .unwrap();
    drop(conn);

    let context = rt.block_on(async {
        Context::new(&dbfile, 100, Events::new(), StockStrings::new())
            .await
            .unwrap()
    });
    (dir, context, ContactId::new(15))
}

fn criterion_benchmark(c: &mut Criterion) {
    let rt = tokio::runtime::Runtime::new().unwrap();

    // To benchmark against a real account database, set `DELTACHAT_BENCHMARK_DATABASE`.
    // Otherwise, a deterministic synthetic database with 500 chats and 50,000 messages is used.
    let (_tempdir, context, sample_contact_id) =
        if let Ok(path) = std::env::var("DELTACHAT_BENCHMARK_DATABASE") {
            let context = rt.block_on(async {
                Context::new(Path::new(&path), 100, Events::new(), StockStrings::new())
                    .await
                    .unwrap()
            });
            (None, context, ContactId::SELF)
        } else {
            println!(
                "DELTACHAT_BENCHMARK_DATABASE not set; using synthetic database ({SYNTHETIC_CHATS} chats, {} msgs)",
                SYNTHETIC_CHATS * MSGS_PER_CHAT
            );
            let (dir, context, contact_id) = create_synthetic_database(&rt);
            (Some(dir), context, contact_id)
        };

    let sample_chatlist = rt.block_on(get_chat_list_benchmark(&context));
    let top_chat_ids: Vec<ChatId> = (0..sample_chatlist.len().min(20))
        .map(|i| sample_chatlist.get_chat_id(i).unwrap())
        .filter(|id| !id.is_special())
        .collect();

    c.bench_function("chatlist:try_load (Get Chatlist)", |b| {
        b.to_async(&rt)
            .iter(|| get_chat_list_benchmark(black_box(&context)))
    });

    c.bench_function("chatlist:try_load (Archived)", |b| {
        b.to_async(&rt)
            .iter(|| get_chat_list_archived_benchmark(black_box(&context)))
    });

    c.bench_function("chatlist:try_load (For Forwarding)", |b| {
        b.to_async(&rt)
            .iter(|| get_chat_list_forwarding_benchmark(black_box(&context)))
    });

    c.bench_function("chatlist:try_load (Search Query)", |b| {
        b.to_async(&rt)
            .iter(|| get_chat_list_search_benchmark(black_box(&context)))
    });

    c.bench_function("chatlist:try_load (is:unread)", |b| {
        b.to_async(&rt)
            .iter(|| get_chat_list_unread_benchmark(black_box(&context)))
    });

    c.bench_function("chatlist:try_load (Contact Filter)", |b| {
        b.to_async(&rt).iter(|| {
            get_chat_list_contact_benchmark(black_box(&context), black_box(sample_contact_id))
        })
    });

    c.bench_function("chatlist:get_summary (Top 20 Chats)", |b| {
        b.to_async(&rt).iter(|| {
            get_chat_list_summaries_benchmark(black_box(&context), black_box(&sample_chatlist))
        })
    });

    c.bench_function("chatlist:get_last_message_for_chat (Top 20 Chats)", |b| {
        b.to_async(&rt)
            .iter(|| get_last_messages_benchmark(black_box(&context), black_box(&top_chat_ids)))
    });
}

criterion_group!(benches, criterion_benchmark);
criterion_main!(benches);
