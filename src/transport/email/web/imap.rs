//! Adapts the inbox engine's IMAP operations to WebIMAP over a private duplex stream.

use std::io;
use std::net::SocketAddr;
use std::pin::Pin;
use std::task::{Context as TaskContext, Poll};
use std::time::Duration;

use anyhow::{Context as _, Result, bail, ensure};
use tokio::io::{
    AsyncBufReadExt, AsyncRead, AsyncWrite, AsyncWriteExt, BufStream, DuplexStream, ReadBuf,
};
use tokio::task::JoinHandle;
use tokio_io_timeout::TimeoutStream;

use super::{Summary, WebMail};
use crate::log::warn;
use crate::net::TIMEOUT;
use crate::net::session::SessionStream;
use http_body_util::BodyExt;
use hyper::{Method, StatusCode};
use tokio::time::Instant;

// WebIMAP does not expose a server UIDVALIDITY. Use a distinct local namespace
// so switching between WebIMAP and native IMAP normally forces a resync.
const UID_VALIDITY: u32 = u32::MAX;
const CAPABILITIES: &str = "IMAP4rev1 IDLE";

struct InboxStream {
    stream: Pin<Box<TimeoutStream<DuplexStream>>>,
    task: JoinHandle<()>,
}

impl std::fmt::Debug for InboxStream {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        formatter
            .debug_struct("WebImapStream")
            .finish_non_exhaustive()
    }
}

impl Drop for InboxStream {
    fn drop(&mut self) {
        self.task.abort();
    }
}

impl AsyncRead for InboxStream {
    fn poll_read(
        mut self: Pin<&mut Self>,
        cx: &mut TaskContext<'_>,
        buf: &mut ReadBuf<'_>,
    ) -> Poll<io::Result<()>> {
        self.stream.as_mut().poll_read(cx, buf)
    }
}

impl AsyncWrite for InboxStream {
    fn poll_write(
        mut self: Pin<&mut Self>,
        cx: &mut TaskContext<'_>,
        data: &[u8],
    ) -> Poll<io::Result<usize>> {
        self.stream.as_mut().poll_write(cx, data)
    }

    fn poll_flush(mut self: Pin<&mut Self>, cx: &mut TaskContext<'_>) -> Poll<io::Result<()>> {
        self.stream.as_mut().poll_flush(cx)
    }

    fn poll_shutdown(mut self: Pin<&mut Self>, cx: &mut TaskContext<'_>) -> Poll<io::Result<()>> {
        self.stream.as_mut().poll_shutdown(cx)
    }
}

impl SessionStream for InboxStream {
    fn set_read_timeout(&mut self, timeout: Option<Duration>) {
        self.stream.as_mut().set_read_timeout_pinned(timeout);
    }

    fn peer_addr(&self) -> Result<SocketAddr> {
        bail!("WebIMAP uses per-request HTTPS connections")
    }
}

pub(crate) async fn connect(api: WebMail, transport_id: u32) -> Result<Box<dyn SessionStream>> {
    api.check_inbox().await?;
    let (client, server) = tokio::io::duplex(64 * 1024);
    let task = tokio::spawn(async move {
        if let Err(err) = serve(BufStream::new(server), &api, transport_id).await {
            warn!(api.context, "WebIMAP adapter stopped: {err:#}.");
        }
    });
    let mut stream = TimeoutStream::new(client);
    stream.set_read_timeout(Some(TIMEOUT));
    stream.set_write_timeout(Some(TIMEOUT));
    Ok(Box::new(InboxStream {
        stream: Box::pin(stream),
        task,
    }))
}

type Stream = BufStream<DuplexStream>;

#[derive(Default)]
struct Inbox {
    selected: bool,
    last_uid: u32,
    count: usize,
}

async fn reply(io: &mut Stream, response: &str) -> Result<()> {
    io.write_all(response.as_bytes()).await?;
    io.flush().await?;
    Ok(())
}

async fn serve(mut io: Stream, api: &WebMail, transport_id: u32) -> Result<()> {
    reply(
        &mut io,
        &format!("* OK [CAPABILITY {CAPABILITIES}] WebIMAP ready\r\n"),
    )
    .await?;
    let mut inbox = Inbox::default();
    let mut watch = Watch::LongPoll;
    let mut input = String::new();
    loop {
        input.clear();
        if io.read_line(&mut input).await? == 0 {
            return Ok(());
        }
        let mut parts = input.trim_end_matches(['\r', '\n']).splitn(3, ' ');
        let tag = parts.next().context("Missing command tag")?;
        let command = parts.next().context("Missing command")?;
        let args = parts.next().unwrap_or_default();
        let response = match command {
            "LOGIN" => "OK Authenticated by HTTPS",
            "CAPABILITY" => {
                reply(&mut io, &format!("* CAPABILITY {CAPABILITIES}\r\n")).await?;
                "OK Completed"
            }
            "SELECT" | "EXAMINE" | "STATUS"
                if args.split(' ').next().is_some_and(|folder| {
                    folder.trim_matches('"').eq_ignore_ascii_case("INBOX")
                }) =>
            {
                let messages = api.messages(0, 0).await?;
                let count = messages.len();
                let last_uid = messages.last().map_or(0, |message| message.uid);
                let next_uid = last_uid.saturating_add(1);
                if command == "STATUS" {
                    reply(&mut io, &format!("* STATUS INBOX (UIDNEXT {next_uid} UIDVALIDITY {UID_VALIDITY} MESSAGES {count})\r\n")).await?;
                    "OK Completed"
                } else {
                    inbox = Inbox {
                        selected: true,
                        last_uid,
                        count,
                    };
                    reply(&mut io, &format!("* FLAGS (\\Seen \\Deleted)\r\n* {count} EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY {UID_VALIDITY}] WebIMAP UID namespace\r\n* OK [UIDNEXT {next_uid}] Next UID\r\n")).await?;
                    if command == "EXAMINE" {
                        "OK [READ-ONLY] Selected"
                    } else {
                        "OK [READ-WRITE] Selected"
                    }
                }
            }
            "UID" if inbox.selected => uid_command(&mut io, api, transport_id, args).await?,
            "IDLE" if inbox.selected => {
                idle(&mut io, api, &inbox, &mut watch).await?;
                "OK Completed"
            }
            "CLOSE" | "UNSELECT" => {
                inbox.selected = false;
                "OK Completed"
            }
            "EXPUNGE" | "NOOP" | "CHECK" => "OK Completed",
            "LIST" | "LSUB" => {
                reply(&mut io, "* LIST (\\HasNoChildren) \"/\" \"INBOX\"\r\n").await?;
                "OK Completed"
            }
            "LOGOUT" => {
                reply(&mut io, "* BYE Logout\r\n").await?;
                reply(&mut io, &format!("{tag} OK Completed\r\n")).await?;
                return Ok(());
            }
            _ => "NO Unsupported command or mailbox",
        };
        reply(&mut io, &format!("{tag} {response}\r\n")).await?;
    }
}

// Keep failed transports out of the hot path until the next network/session change
// or a bounded cooldown. Only authoritative listings can advance the receive cursor.
enum Watch {
    LongPoll,
    Stream,
    ShortPoll(Instant),
}

fn watch_deadline(seconds: u64) -> Result<Instant> {
    Instant::now()
        .checked_add(Duration::from_secs(seconds))
        .context("WebIMAP timer overflow")
}

impl Watch {
    async fn wait(&mut self, api: &WebMail, since: u32) -> Result<Vec<Summary>> {
        if let Self::ShortPoll(until) = self {
            if Instant::now() < *until {
                tokio::time::sleep(Duration::from_secs(10)).await;
                return api.messages(since, 0).await;
            }
            *self = Self::LongPoll;
        }
        if matches!(self, Self::LongPoll) {
            let start = Instant::now();
            let cursor = since.to_string();
            let result = api
                .request(
                    Method::GET,
                    "/webimap/messages",
                    &[("mailbox", "INBOX"), ("since_uid", &cursor), ("wait", "25")],
                    None,
                )
                .await;
            match result {
                Ok((StatusCode::OK, body)) => {
                    let mut messages: Vec<Summary> = serde_json::from_slice(&body)?;
                    if !messages.is_empty() || start.elapsed() >= Duration::from_secs(20) {
                        messages.sort_unstable_by_key(|message| message.uid);
                        return Ok(messages);
                    }
                }
                Ok((status, _)) if !matches!(status.as_u16(), 408 | 502 | 504) => {
                    bail!("WebIMAP long poll returned HTTP {status}");
                }
                _ => {}
            }
            *self = Self::Stream;
        }
        if !stream_changed(api, since).await? {
            *self = Self::ShortPoll(watch_deadline(300)?);
        }
        api.messages(since, 0).await
    }
}

/// Read blank heartbeat lines and a single change hint. A proxy may split or
/// coalesce lines, withhold the response entirely, or close it mid-line.
async fn stream_changed(api: &WebMail, since: u32) -> Result<bool> {
    let mut url = api.origin.clone();
    url.set_path("/webimap/stream");
    url.query_pairs_mut()
        .append_pair("mailbox", "INBOX")
        .append_pair("since_uid", &since.to_string());
    let open = crate::net::http::open_https(
        &api.context,
        &url,
        Method::GET,
        api.headers.clone(),
        bytes::Bytes::new(),
        api.strict_tls,
    );
    let deadline = watch_deadline(12)?;
    let Ok(Ok(response)) = tokio::time::timeout_at(deadline, open).await else {
        return Ok(false);
    };
    match response.status().as_u16() {
        200 => {}
        404 | 405 | 408 | 501 | 502 | 504 => return Ok(false),
        status => bail!("WebIMAP stream returned HTTP {status}"),
    }
    if response
        .headers()
        .get("content-type")
        .and_then(|v| v.to_str().ok())
        .and_then(|v| v.split(';').next())
        != Some("text/plain")
    {
        return Ok(false);
    }
    let mut body = response.into_body();
    let mut hint = false;
    let mut next = deadline;
    // Bound even a peer that continuously sends heartbeats without making progress.
    for _ in 0..40 {
        let Ok(Some(Ok(frame))) = tokio::time::timeout_at(next, body.frame()).await else {
            return Ok(false);
        };
        let Ok(data) = frame.into_data() else {
            return Ok(false);
        };
        if data.len() > 64 {
            return Ok(false);
        }
        for byte in data {
            match byte {
                b'1' if !hint => hint = true,
                b'\n' if hint => return Ok(true),
                b'\n' => next = watch_deadline(35)?,
                _ => return Ok(false),
            }
        }
    }
    Ok(false)
}

async fn idle(io: &mut Stream, api: &WebMail, inbox: &Inbox, watch: &mut Watch) -> Result<()> {
    reply(io, "+ idling\r\n").await?;
    let mut done = Vec::new();
    tokio::select! {
        result = io.read_until(b'\n', &mut done) => {
            result?;
        }
        result = watch.wait(api, inbox.last_uid) => {
            let messages = result?;
            let count = messages.last().map_or(inbox.count, |message| message.seq_num as usize);
            // Wake the inbox loop even on a timeout so it refreshes the UID snapshot.
            reply(io, &format!("* {count} EXISTS\r\n")).await?;
            io.read_until(b'\n', &mut done).await?;
        }
    }
    ensure!(
        done.eq_ignore_ascii_case(b"DONE\r\n"),
        "Invalid end of WebIMAP idle"
    );
    Ok(())
}

fn uid_ranges(set: &str) -> Result<Vec<(u32, u32)>> {
    let parse_uid = |uid: &str| -> Result<u32> {
        if uid == "*" {
            Ok(u32::MAX)
        } else {
            Ok(uid.parse()?)
        }
    };
    set.split(',')
        .map(|range| {
            if let Some((start, end)) = range.split_once(':') {
                Ok((parse_uid(start)?, parse_uid(end)?))
            } else {
                let uid = parse_uid(range)?;
                Ok((uid, uid))
            }
        })
        .collect()
}

async fn uid_command(
    io: &mut Stream,
    api: &WebMail,
    transport_id: u32,
    args: &str,
) -> Result<&'static str> {
    let mut fields = args.splitn(3, ' ');
    let command = fields.next().context("Missing UID command")?;
    let ranges = uid_ranges(fields.next().context("Missing UID set")?)?;
    let attributes = fields.next().context("Missing UID attributes")?;
    let section = attributes
        .split_once("BODY.PEEK[")
        .and_then(|(_, tail)| tail.split_once(']'))
        .map(|(section, _)| section);
    let since = ranges
        .iter()
        .map(|(start, _)| *start)
        .min()
        .unwrap_or(1)
        .saturating_sub(1);
    for message in api.messages(since, 0).await?.into_iter().filter(|message| {
        ranges
            .iter()
            .any(|(start, end)| (*start..=*end).contains(&message.uid))
    }) {
        let uid = message.uid;
        match command {
            "FETCH" => {
                // Only known flag atoms can be reflected into the IMAP parser.
                let flags = message
                    .flags
                    .iter()
                    .filter(|flag| {
                        matches!(
                            flag.as_str(),
                            "\\Seen" | "\\Answered" | "\\Flagged" | "\\Draft" | "\\Deleted"
                        )
                    })
                    .map(String::as_str)
                    .collect::<Vec<_>>()
                    .join(" ");
                let prefix = format!(
                    "* {} FETCH (UID {uid} RFC822.SIZE {} FLAGS ({flags})",
                    message.seq_num, message.size
                );
                if let Some(section) = section {
                    let Some(body) = api.fetch(uid).await? else {
                        continue;
                    };
                    let data = if section.is_empty() {
                        body.as_str()
                    } else {
                        body.split_once("\r\n\r\n")
                            .and_then(|(header, _)| body.get(..header.len().saturating_add(4)))
                            .or_else(|| {
                                body.split_once("\n\n").and_then(|(header, _)| {
                                    body.get(..header.len().saturating_add(2))
                                })
                            })
                            .unwrap_or(&body)
                    };
                    io.write_all(
                        format!("{prefix} BODY[{section}] {{{}}}\r\n", data.len()).as_bytes(),
                    )
                    .await?;
                    io.write_all(data.as_bytes()).await?;
                    reply(io, ")\r\n").await?;
                } else {
                    reply(io, &format!("{prefix})\r\n")).await?;
                }
            }
            "STORE" if attributes.starts_with("+FLAGS") && attributes.contains("\\Deleted") => {
                delete_verified(api, transport_id, uid).await?;
            }
            "STORE" if attributes.starts_with("+FLAGS") && attributes.contains("\\Seen") => {
                api.store_seen(uid).await?;
            }
            _ => return Ok("NO Unsupported UID command"),
        }
    }
    Ok("OK Completed")
}

async fn delete_verified(api: &WebMail, transport_id: u32, uid: u32) -> Result<()> {
    // The REST API does not expose a UID epoch. Check the original Message-ID
    // before deleting so stale jobs cannot delete a different message at a reused UID.
    let expected: Option<String> = api
        .context
        .sql
        .query_get_value(
            "SELECT rfc724_mid FROM imap
          WHERE transport_id=? AND folder='INBOX' AND uid=? AND uidvalidity=? AND target=''",
            (transport_id, uid, UID_VALIDITY),
        )
        .await?;
    let Some(body) = api.fetch(uid).await? else {
        return Ok(());
    };
    let (headers, _) = mailparse::parse_headers(body.as_bytes())?;
    let actual = crate::imap::prefetch_get_message_id(&headers);
    if expected.is_some() && expected == actual {
        api.delete(uid).await?;
    } else {
        warn!(
            api.context,
            "Skipped WebIMAP deletion for UID {uid} because its Message-ID could not be verified."
        );
    }
    Ok(())
}
