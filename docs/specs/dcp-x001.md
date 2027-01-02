---
id: DCP-X001
shortname: https-webmail
title: WebIMAP and WebSMTP Transport
category: wire-transport
type: Standards Track
status: Experimental
version: 0.3.0
created: 2027-01-02
updated: 2027-01-02
authors:
  - madcore Contributors
depends_on:
  - DCP-0001
  - DCP-0010
  - RFC 9110
  - RFC 2119
  - RFC 8174
supersedes: []
superseded_by: []
external_specs:
  - https://github.com/themadorg/madmail/blob/main/docs/TDD/10-webimap.md
headers: []
media_types: []
uri_schemes: []
imap_metadata: []
core_modules:
  - src/transport/email/web/mod.rs
  - src/transport/email/web/imap.rs
  - src/net/http.rs
  - src/transport/email/configure/server_params.rs
  - src/transport/email/imap/client.rs
  - src/transport/email/smtp/mod.rs
  - src/transport/email/smtp/send.rs
jsonrpc_methods:
  - start_io
  - add_or_update_transport
  - add_transport
  - list_transports
  - delete_transport
jsonrpc_types:
  - Socket
  - EnteredLoginParam
  - EnteredCertificateChecks
---

# DCP-X001: WebIMAP and WebSMTP Transport

> **Abstract:** WebIMAP retrieves Chatmail inbox messages through an authenticated
> HTTPS API. WebSMTP submits complete mail with explicit envelope recipients.
> This document defines the interoperable INBOX profile, an optional HTTP
> notification stream and the behavior of Madmail’s separate WebSocket API.

> [!NOTE]
> **Status: Experimental (Standards Track) — Version 0.3.0**
> This experimental draft uses a provisional identifier outside the numbered
> DCP series.

| Field | Value |
| :--- | :--- |
| **Series / ID** | `DCP-X001` |
| **Short Name** | `https-webmail` |
| **Category** | `wire-transport` |
| **Type / Status** | Standards Track / Experimental |
| **Version / Updated** | `0.3.0` / `2027-01-02` |
| **Dependencies** | DCP-0001, DCP-0010, RFC 2119, RFC 8174, RFC 9110 |
| **Core Modules** | `src/transport/email/web/` |
| **JSON-RPC API** | [`start_io`](/jsonrpc/method/start_io), [`add_or_update_transport`](/jsonrpc/method/add_or_update_transport), [`add_transport`](/jsonrpc/method/add_transport), [`list_transports`](/jsonrpc/method/list_transports), [`delete_transport`](/jsonrpc/method/delete_transport), [`Socket`](/jsonrpc/type/Socket), [`EnteredLoginParam`](/jsonrpc/type/EnteredLoginParam), [`EnteredCertificateChecks`](/jsonrpc/type/EnteredCertificateChecks) |

---

## 1. Introduction

WebIMAP and WebSMTP carry Chatmail messages over HTTPS. They expose mailbox
operations and mail submission as HTTP resources. Clients do not send IMAP
commands or SMTP dialogue on these endpoints. DCP-0010 defines the mail
transport model. The remote peer can use native IMAP even when the sender
uses WebSMTP.

```text
Sender                  Submission relay       Receiving relay        Reader
  | POST /websmtp/send        |                       |                   |
  |-------------------------->| validate and queue    |                   |
  |<---- 200 "sent" ----------|                       |                   |
  |                           |---- mail delivery --->| store             |
  |                           |                       |<--- wait/list ----|
  |                           |                       |---- summaries --->|
  |                           |                       |<--- fetch UID ----|
  |                           |                       |---- full mail --->|
  |                           |                       |     verify, store |
```

Local delivery can use a single relay. The diagram shows one possible
ordering. Submission success says nothing about when the reader receives,
decrypts or reads the message.

### 1.1 Compatibility and scope

The table describes the [Madcore client at 69c5b71](https://github.com/omidz4t/madcore/tree/69c5b71060a64b9f17b02543268f4b52df2f194b/src/transport/email/web),
[Madmail 2.52.0 at ffa97ad](https://github.com/themadorg/madmail/tree/ffa97ad38a3ea57ab9cd547542fff366c15a4cc4/crates/chatmail-www/src)
and the [optional relay patch at 073d192](https://github.com/themadorg/madmail/commit/073d192b4135089929a0b69e1d6cb1116a9c0323).
Support depends on the services enabled by the operator.

| Capability | Madcore client | Madmail 2.52.0 | With relay patch |
| :--- | :--- | :--- | :--- |
| INBOX listing, fetch, flag acknowledgement, delete | Yes | Yes | Yes |
| WebSMTP submission | Yes | Yes | Yes |
| Immediate listing and long polling | Yes | Two-second storage checks | Delivery events and final recheck |
| HTTP notification stream | Fallback | Absent | Optional |
| WebSocket commands and push | No | Yes | Yes |
| User folders | INBOX only | REST access and WebSocket management | Same |
| HTTP connection strategy | HTTP/1.1 per request | HTTPS endpoint | No HTTP/2 requirement |

For a new relay, implement sections 2–5 first. Section 6 is optional.
Section 7 records an existing compatibility interface outside the required
profile. Sections 8–12 cover client behavior, configuration and deployment.
Section 15 provides tests. No other relay implementation is assumed to
support these interfaces.

## 2. Requirements

A relay MAY offer WebIMAP, WebSMTP or both. A client MAY choose native mail
access for either direction independently. For each enabled HTTPS service:

- Clients MUST use the configured HTTPS origin, authenticate each request
  and keep credentials out of URLs. They MUST NOT follow authenticated
  redirects, downgrade to plaintext or silently switch protocols.
- Relays MUST authenticate the account before mailbox access or submission.
  Mailbox operations MUST be scoped to that account.
- WebIMAP relays MUST support the INBOX operations in section 4, including
  immediate listing and bounded waiting. Clients MUST accept a relay
  without streaming.
- WebSMTP relays MUST use the authenticated sender identity, the explicit
  envelope recipients and the same submission policy as native mail.
- Clients MUST preserve message identity across retries. A notification
  MUST NOT advance receive state or authorize a deletion.

## 3. Terminology & Conformance

Capitalized requirements follow RFC 2119 and RFC 8174. Requirements apply
to the selected service. Statements naming Madcore or Madmail describe
the pinned implementations. Recommendations for new implementations are
identified separately.

| Term | Meaning |
| :--- | :--- |
| Origin | Configured HTTPS scheme, host and port for one service |
| UID | Positive mailbox-local unsigned 32-bit integer, independent of array position |
| Cursor | Last handled UID for one relay, account and mailbox. Zero starts a full listing |
| Summary | Metadata for one message. It does not contain the message body |
| Detail | Summary fields plus the full wire message in `body` |
| Hint | Request to re-list. It contains no UID or receipt |
| Submission | Complete encoded message and its separate delivery envelope |

### 3.1 Authentication and representation

The examples use a fictional account. Replace placeholders locally.
Every REST call below, including stream setup, uses both X- headers.
The Accept header is optional. For example, to list mailboxes:

```http
GET /webimap/mailboxes HTTP/1.1
Host: relay.example.org
X-Email: alice@example.org
X-Password: <account-password>
Accept: application/json
```

Use the full login address. Send JSON as UTF-8 with
`Content-Type: application/json`. The two POST operations require this
header. GET and DELETE have no request body. Percent-encode query values
and individual path segments. Use decimal integers for query parameters.
Keys are case-sensitive. Relay examples omit HTTP framing and common
headers after the first request. Successful REST responses use HTTP 200
and JSON except for the text stream. Clients SHOULD ignore unknown fields.

Madmail checks each service switch independently. A disabled handler returns
404 with `{"error":"not found"}`. Request decoding can fail before the handler
runs. Browser preflight uses OPTIONS on the REST routes and returns 204
when allowed or 403 when denied. CORS permission does not authenticate a user.

### 3.2 Discovery and versioning

There is no version header, capability endpoint or negotiation handshake.
`0.3.0` identifies this document. It is never sent as a protocol parameter.
For Madcore compatibility, implement these probes exactly:

1. **Receive** — GET `/webimap/mailboxes`. Require 200 and a JSON array
   containing a mailbox named INBOX, compared case-insensitively.
2. **Submit** — POST `/websmtp/send` with
   `{"from":"alice@example.org","to":[],"body":""}`. Authenticate first,
   then return 400 with `{"error":"missing recipients"}`. Madcore checks
   that exact error string. This probe MUST NOT enqueue or deliver mail.
3. **Stream** — Try the authenticated GET in section 6 only when needed.
   A missing optional route does not disable the other operations.
   There is no automatic WebSocket discovery.

A successful probe establishes compatibility with that operation only.
It cannot establish that a future message will pass policy or quota checks.

## 4. WebIMAP REST API

### 4.1 Data model

In the following table, optional means the property may be absent.
All numbers in successful mailbox responses are unsigned 32-bit integers.
The **Madcore minimum** is the set of fields the client deserializes for
the operation. Madmail sends the richer shape shown here.

| Object | Properties |
| :--- | :--- |
| Mailbox | `name` string, `messages` and `unseen` counts, optional `attributes` array of strings |
| Address | `mailbox` local part and `host` domain as strings, optional display `name` string |
| Envelope | `date` and `subject` strings, optional `from`, `to`, `cc` arrays of Address, optional `message_id` and `in_reply_to` strings |
| Summary | `uid`, `seq_num`, `size` in bytes, `flags` array of strings, `date` string, `envelope` object |
| Detail | All Summary fields at the top level and `body` string |

Madcore needs `name` for listing mailboxes, `uid`, `seq_num` and `size` for
a summary (missing `flags` defaults to an empty array), and `uid` and `body`
for a detail. It checks the returned UID against the request.

Madmail sets `seq_num` to the UID, reports `unseen` equal to the message
count and supplies `["\\Seen"]` in summaries. These values cannot establish
a contiguous sequence or reliable read state. Parsed dates include the
time zone, for example `2027-01-02T00:00:00+00:00`. For missing dates, the envelope date is empty and the
outer date can be a decimal Unix timestamp string generated at read time.
An absent subject becomes an empty string. Empty address lists are omitted.

### 4.2 List mailboxes

`GET /webimap/mailboxes` returns an array. Madmail includes INBOX and
available user folders. Select by name, never by position.

```json
[{"name":"INBOX","messages":1,"unseen":1}]
```

### 4.3 List messages and long poll

`GET /webimap/messages?mailbox=INBOX&since_uid=41&wait=25`

| Parameter | Default | Meaning |
| :--- | :--- | :--- |
| `mailbox` | `INBOX` | Existing mailbox name |
| `since_uid` | `0` | Exclusive lower bound. Return only UIDs greater than this value |
| `wait` | `0` | Seconds to wait when no matching messages exist. Madmail caps this at 120 |

```json
[
  {
    "uid":42, "seq_num":42, "size":53, "flags":["\\Seen"],
    "date":"1798848000",
    "envelope":{"date":"","subject":"Test","message_id":"m@example.org"}
  }
]
```

Return available matches immediately. An empty result after waiting is
200 with `[]`. The endpoint has no page token or limit parameter. Sort by
UID before processing. Gaps are valid. Madmail 2.52.0 rechecks storage
every two seconds, so responses can arrive after the requested interval.
The patch subscribes before listing and rechecks on events, lag and timeout.
Copies or moves without a delivery event can remain invisible until recheck.

### 4.4 Fetch one message

`GET /webimap/message/42?mailbox=INBOX` returns a Detail. The mailbox
defaults to INBOX. This storage fixture illustrates JSON escaping and
length calculation. It is not a valid encrypted submission.

```json
{
  "uid":42, "seq_num":42, "size":53, "flags":["\\Seen"],
  "date":"1798848000",
  "envelope":{"date":"","subject":"Test","message_id":"m@example.org"},
  "body":"Message-ID: <m@example.org>\r\nSubject: Test\r\n\r\nHello\r\n"
}
```

Decode JSON once. The result is the complete RFC 5322 message including
headers, blank line and MIME content. Preserve line endings and transfer
encodings. Madmail uses lossy UTF-8 conversion when reading stored bytes.
Madcore requires UTF-8 on submission. Encode arbitrary binary attachments
inside MIME before submission. A raw non-UTF-8 message has no guaranteed
byte-for-byte round trip through this API.

### 4.5 Update flags

`POST /webimap/message/flags` requires all four fields below. The mailbox
is a string, UID is an integer, flags are strings and `op` is one of
`add`, `remove` or `set`.

```json
{"mailbox":"INBOX","uid":42,"flags":["\\Seen"],"op":"add"}
```

Success is `{"status":"ok"}`. Madmail validates the mailbox and operation
but does not verify that UID exists or persist flags in this handler.
Madcore uses `add` for Seen and accepts HTTP 200.

### 4.6 Delete a message

Madcore sends `DELETE /webimap/messages/INBOX/42`. Madmail also accepts
`DELETE /webimap/message/42?mailbox=INBOX` with INBOX as the default.
The first form takes the mailbox and UID as separate path segments.
Both return `{"status":"deleted"}`. Madmail deletes the INBOX blob and
uses a deleted flag in other folders. A missing message returns 404 with
`{"error":"message not found"}`. See section 9 before retrying deletion.

## 5. WebSMTP submission

`POST /websmtp/send` and Madmail’s alias `POST /webimap/send` use the
WebSMTP switch. Madcore uses the first path. The following example is a
template. Replace the placeholder with a real encoded message.

```json
{
  "from":"alice@example.org",
  "to":["bob@example.org","carol@example.org"],
  "body":"<complete UTF-8 Chatmail message including headers and MIME body>"
}
```

All three fields are required. `from` is a string. Madmail overwrites it
with the authenticated user and validates the message headers separately.
`to` is a nonempty array of envelope recipient strings, independent of
the visible To header. `body` is a string containing the entire message.
Do not SMTP dot-stuff it or append an SMTP terminator.

Madmail checks message size, validates submission headers, enforces its
encryption and SecureJoin policy and uses the authenticated delivery path
for local storage or federation. A successful response is
`200 {"status":"sent"}`. Madcore requires both the status code and the
JSON acknowledgement. No per-recipient receipt or idempotency key is
returned. A connection failure after POST leaves the result ambiguous.

## 6. Optional HTTP notification stream

`GET /webimap/stream?mailbox=INBOX&since_uid=41` uses the authentication
headers from section 3. Clients may send `Accept: text/plain`. The only supported mailbox is
`INBOX` (default). The exclusive cursor defaults to zero. Omit `wait`.
The patched relay sends these headers:

```http
HTTP/1.1 200 OK
Content-Type: text/plain; charset=utf-8
Cache-Control: no-store, no-transform
X-Accel-Buffering: no
```

Read response bytes incrementally. Each blank line is a single LF
(hex `0a`). A change hint is ASCII digit one followed by LF (hex `31 0a`).
There is no CR, JSON envelope, event ID or Server-Sent Events prefix.

```text
Client                                  Patched relay
  | GET stream, since_uid=41 ----------------> subscribe, then list
  |<---- LF ---------------------------------- idle, flush immediately
  |<---- LF ---------------------------------- idle for 20 seconds
  |<---- 1 LF -------------------------------- change or resync needed
  |<---- end of response
  | GET messages, since_uid=41, wait=0 ------> authoritative listing
  |<---- summaries
```

If newer mail already exists, the first line is the hint. Otherwise flush
a heartbeat every 20 seconds. Delivery, subscription loss, lag or expiry
can cause a hint. The patch checks a five-minute deadline before each
wait, so the final hint may follow the deadline by a heartbeat interval.
A hint can be spurious. Close after one hint and re-list from the last
handled cursor. HTTP chunks may split or combine lines. Disable proxy
buffering and set idle timeouts above the heartbeat interval.

## 7. Madmail WebSocket compatibility interface

This section documents existing Madmail behavior for interoperability.
Madcore does not use this interface. WebSocket support is optional and
cannot substitute for the HTTP endpoints when connecting Madcore.

### 7.1 Connection and authentication

Madmail upgrades `GET /webimap/ws` over WSS. Its query decoder requires
`email` and `password` strings and accepts `mailbox` (default `INBOX`,
only that exact name is accepted for watching) and `since_uid` (unsigned
32-bit integer, default zero). WebIMAP must be enabled. An Origin check
can reject the upgrade with 403. The server validates the account after
upgrade and closes on invalid credentials or an unsupported watch mailbox.
A successful upgrade alone does not establish authentication.

**Compatibility limitation:** the existing query parameters expose
credentials to URL logs and conflict with section 2. This handshake is
outside the conforming HTTPS profile. Do not copy it into a new deployment,
log the request target or automatically retry REST credentials over this
interface. No alternative WebSocket authentication scheme is standardized
here. Use the HTTPS profile where URL credentials are prohibited.

### 7.2 Messages and correlation

Send UTF-8 JSON text messages. A request requires an `action` string.
`req_id` is an optional string. Use a distinct nonempty value per outstanding
request. Missing or null `data` defaults to an empty object. Binary data
frames are ignored by the command loop.

```json
{"req_id":"r7","action":"list_messages","data":{"mailbox":"INBOX","since_uid":42}}
```

```json
{"req_id":"r7","action":"result","data":[]}
```

A command error uses `action: "error"` and a diagnostic string in `data`.
Missing or empty IDs are omitted from responses. Malformed commands can
return `{"action":"error","data":"invalid JSON"}` without an ID. Unknown
actions return an error. Never assume the next frame is a reply.

```json
{"req_id":"r8","action":"error","data":"message not found"}
```

### 7.3 Command reference

The middle column gives example `data` objects. For commands accepting
`mailbox`, omission selects INBOX. A status in the last column represents
a JSON object such as `{"status":"deleted"}` inside the result's `data`.
Use the same field types as REST. Folder names and queries are strings.

| Action | Request data | Result data |
| :--- | :--- | :--- |
| `list_mailboxes` | `{}` | Array of Mailbox |
| `list_messages` | `{"since_uid":0,"mailbox":"INBOX"}` | Array of Summary. Cursor required |
| `fetch` | `{"uid":42,"mailbox":"INBOX"}` | Detail |
| `delete` | `{"uid":42,"mailbox":"INBOX"}` | Status `deleted` |
| `flags` | `{"op":"add"}` | Status `ok`. Only the operation is checked |
| `search` | `{"query":"invoice"}` | Array of Summary from INBOX |
| `create_mailbox` | `{"name":"Archive"}` | Status `created` |
| `rename_mailbox` | `{"old_name":"Archive","new_name":"Saved"}` | Status `renamed` |
| `copy` | `{"mailbox":"INBOX","uid":42,"dest_mailbox":"Saved"}` | Status `copied` |
| `move` | `{"mailbox":"INBOX","uid":42,"dest_mailbox":"Saved"}` | Status `moved` |
| `delete_mailbox` | `{"name":"Saved"}` | Status `deleted`. Removes the folder and contents |
| `send` | `{"to":["bob@example.org"],"body":"<complete message>"}` | Status `sent`. Also requires WebSMTP |

Rename accepts `oldName` and `newName` aliases. Copy and move accept
`destination` for `dest_mailbox` and require a nonempty destination.
INBOX cannot be created, renamed or deleted. Search trims the query,
rejects an empty string and performs a case-insensitive substring match
against subject, sender addresses, raw message text and message ID.
It cannot decrypt encrypted content. Flags accepts `add`, `remove` and
`set` without changing storage. Send takes its sender from the session
and uses the WebSMTP delivery path.

### 7.4 Push, keepalive and reconnect

The server subscribes to delivery events and also checks every two seconds.
It starts at the supplied cursor and emits one unsolicited frame per newer
INBOX summary. The payload is a Summary, with no request ID.

```json
{"action":"new_message","data":{"uid":42,"seq_num":42,"flags":["\\Seen"],"size":53,"date":"1798848000","envelope":{"date":"","subject":"Test","message_id":"m@example.org"}}}
```

Madmail recognizes the application text `{"type":"ping"}` and returns
`{"action":"pong","data":{}}`. Use that literal spelling. The implementation
matches the text before decoding commands. This is separate from WebSocket
control frames. On reconnect, use the last locally handled UID and re-list.
The server's in-memory push cursor cannot prove client processing. A lost
`send` result has the ambiguity described in section 5.

## 8. Madcore receive state machine

The following timings describe the current adapter. They are implementation
choices, not protocol version negotiation or performance guarantees.
Each new inbox adapter starts in long-poll mode.

```text
Long poll (wait=25) ---- successful list or normal timeout ---> process, repeat
       |
       | request failure, 408/502/504, or early empty list
       v
Stream ----------------- complete hint ---> list now, remain in stream mode
       |
       | unavailable, invalid framing, silence, or interrupted body
       v
List immediately ------> short poll (wait=0 after 10 s)
                                |
                                +---- after 300 s ----> long poll
```

| State | Exact behavior |
| :--- | :--- |
| Long poll | A valid nonempty 200 list always succeeds. An empty 200 list succeeds after at least 20 seconds. Earlier empty lists, request errors and HTTP 408, 502 or 504 select streaming |
| Stream open | Allow 12 seconds total for connection, headers and first complete line. Require 200 and media type `text/plain` before any semicolon |
| Stream read | Each LF heartbeat renews a 35-second deadline. A complete `1\n` causes an immediate `wait=0` listing. The next idle wait uses a fresh stream |
| Stream unavailable | HTTP 404, 405, 408, 501, 502 or 504, failed open, wrong media type, timeout, invalid data or EOF before a hint select short polling |
| Short poll | Re-list immediately, then sleep 10 seconds before each immediate listing. At the next wait after the five-minute cooldown, retry long polling |
| Other failures | Other non-200 statuses, malformed long-poll JSON or failed resynchronization propagate to the inbox engine. They do not select a different origin |

The reader allows up to 40 body frames and at most 64 bytes per frame.
It accepts split hints and coalesced lines within those limits. Exhaustion
or a non-data frame before the hint triggers resynchronization. Ordinary
HTTPS operations have a 40-second request timeout and a 128 MiB response
body cap. These are client bounds, not advertised server upload limits.

A local idle interruption cancels the outstanding wait. The adapter can
wake the inbox loop even after an empty result to refresh its view.
A working stream stays selected for the session until it fails. WebSMTP
submission runs independently of all three receive modes.

## 9. Synchronization and recovery

### 9.1 Reference receive loop

This pseudocode describes a portable client. Madcore delegates persistence
and normal message verification to its existing inbox engine.

```text
cursor = load_cursor(relay, account, mailbox, default=0)
repeat:
    summaries = list_after(cursor, wait=0)
    for summary in ascending_uid_order(summaries):
        if summary.uid <= cursor: continue
        detail = fetch(summary.uid)
        if confirmed_gone(detail): continue
        if detail.uid != summary.uid: stop_and_resync()
        verify_and_process_once(detail.body)
        persist_handled_message_before_cursor(summary.uid)
        cursor = summary.uid
    wait_for_change_or_timeout(cursor)
```

Do not skip past a transient fetch, parsing or storage failure. Persist
handled state before advancing the cursor and use normal Message-ID
deduplication when replaying. A summary, a Seen flag or an unverified
envelope does not establish that the message has been processed.

### 9.2 Deletions and UID reuse

Madcore rechecks mailbox access on a fetch 404. If INBOX is still
accessible it treats the item as gone. Before deleting, it reads the
expected Message-ID from the local transport, folder, UID and validity
record, fetches the message again and compares its parsed identity.
A missing or mismatched identity skips deletion. A DELETE 404 counts as
success only for the exact JSON error `message not found`.

There is no REST UIDVALIDITY, atomic compare-and-delete, deletion feed or
server cursor acknowledgement. Madcore uses a synthetic local validity
value of 4294967295. It cannot detect every mailbox reset. A message can
also change between verification and deletion. New clients SHOULD suspend
destructive jobs on suspected replacement, re-list from zero, reconcile
identities and rebuild the cursor before resuming. This recovery policy
is guidance, not a server guarantee or an automatic Madcore reset feature.

## 10. Errors and retry rules

Handler errors normally carry `{"error":"diagnostic text"}`. Framework
and proxy errors may have other bodies. Match status first. Only the
submission probe and missing-message deletion described above depend on
specific error strings. WebSocket errors use section 7 instead.

| HTTP result | Meaning or example | Client handling |
| :--- | :--- | :--- |
| 200 | Success | Validate expected shape, UID or submission acknowledgement |
| 204 | Allowed browser preflight | No message was submitted |
| 3xx | Redirect | Do not forward credentials or follow the redirect |
| 400 | Bad query, unknown mailbox, invalid operation, empty recipients, policy or header rejection | Correct input. Empty recipients have special meaning only for the setup probe |
| 401 | Missing or invalid login | Setup fails. Check account credentials |
| 403 | Blocked account, unauthorized sender or denied browser origin | Resolve access or sender policy |
| 404 | Disabled service, missing route or missing UID | Distinguish the operation and error body before treating it as success |
| 405, 501 | Unsupported operation | Use section 8 only for the optional stream |
| 408, 502, 504 | Timeout or gateway failure | Switch receive modes as specified in section 8 |
| 413 | Request too large, mail size limit or quota exceeded | Examine size and quota before resubmission |
| 415, 422 | Unsupported JSON media type or incompatible payload | Correct the request encoding or schema |
| 429 | Throttling | Back off. Do not treat this as missing stream support |
| 500, 503 | Server or service failure | Allow the normal retry policy to handle transient errors |

**Actual WebSMTP queue behavior.** Madcore treats 400, 403, 413 and 422
as permanent submission rejections. Other non-200 responses, including
401 and 404 after setup, transport errors, invalid JSON and missing or
incorrect `status: "sent"` produce a retry result. A local UTF-8 conversion
failure is terminal. This classification differs from configuration probes.
A retry MUST preserve the original message identity. Applications SHOULD
use bounded backoff and avoid parallel resubmission after an ambiguous POST.

## 11. JSON-RPC configuration

Call the local Madcore RPC server, not the relay, with an existing account
ID. Replace the sample address, host and password. The method performs
network checks. Use JSON camelCase and lower-case `"web"`, even if a type
reference shows the Rust variant `Web`.

```json
{
  "jsonrpc":"2.0",
  "id":1,
  "method":"add_or_update_transport",
  "params":[1,{
    "addr":"alice@example.org",
    "password":"<account-password>",
    "imapServer":"relay.example.org",
    "imapPort":443,
    "imapSecurity":"web",
    "imapFolder":"INBOX",
    "smtpServer":"relay.example.org",
    "smtpPort":443,
    "smtpSecurity":"web",
    "certificateChecks":"strict"
  }]
}
```

| Input | Behavior |
| :--- | :--- |
| `addr`, `password` | Required address and receive password |
| `imapSecurity`, `smtpSecurity` | Independent selectors. Use `"web"` only on the desired side. For native TLS submission, for example, use `"smtpSecurity":"ssl"` with the native host and port |
| `imapServer`, `smtpServer` | Hostname or IP without scheme, path or embedded port. An omitted web host defaults to the account domain |
| `imapPort`, `smtpPort` | Numeric ports. Web default is 443 |
| `imapUser`, `smtpUser` | Default to the full account address |
| `smtpPassword` | Defaults to the receive password |
| `imapFolder` | Omit or select INBOX for WebIMAP |
| `certificateChecks` | `strict` validates the server certificate. The default `automatic` permits legacy exceptions. Reserve `acceptInvalidCertificates` for isolated test fixtures |

A successful update returns a null result. Start account I/O when needed,
then inspect the selected relay. These are separate RPC requests:

```json
{"jsonrpc":"2.0","id":2,"method":"start_io","params":[1]}
```

```json
{"jsonrpc":"2.0","id":3,"method":"list_transports","params":[1]}
```

The list contains entered login parameters and can contain passwords.
Keep it private. To remove an additional transport, use its address:

```json
{"jsonrpc":"2.0","id":4,"method":"delete_transport","params":[1,"alice@example.org"]}
```

The last transport cannot be removed. `add_transport` is a deprecated
alias of `add_or_update_transport`. Madcore excludes transports containing
web candidates from its compatibility sync item. Configure each device
separately. Quota, server metadata and relay push registration are outside
this HTTP profile.

## 12. Implementation guide

### 12.1 Relay checklist

For Madmail, enable the services you intend to offer against the running
instance's configuration and state directory. Both gates default to disabled
when their settings are absent.

```sh
madmail webimap enable
madmail websmtp enable
madmail webimap status
madmail websmtp status
```

For another relay, including a prospective cmrelay implementation:

1. Map the paths in sections 4 and 5 to authenticated mailbox and submission
   operations. Keep the two service gates independent, including the
   `/webimap/send` alias. Use one canonical account key throughout.
2. Allocate stable positive UIDs per mailbox. Index listings by UID.
   Preserve the full encoded message. Reuse the native sender checks,
   encryption policy, queue and delivery accounting.
3. Authenticate the empty-recipient probe before validating its recipient
   count. Return without running delivery. Test that the queue stays empty.
4. For waiting, subscribe before reading the mailbox, check storage again
   on wakeup, and release subscriptions on disconnect. Bound waiting even
   if a notification is lost. For the stream, flush each short line and
   allow a fresh authenticated listing while a watch is active.
5. Check browser preflight, proxy timeouts and buffering on the deployed
   path. Ensure the proxy forwards both authentication headers. Never
   cache authenticated mailbox responses in a shared cache.

### 12.2 Read-only reference client

This Python 3 example checks INBOX access, performs one immediate list and
prints only the count and highest observed UID. It does not change flags,
persist a cursor, submit mail or delete anything. Replace the host and
address. The default HTTPS context validates the server certificate.
The client rejects redirects and limits each response to 8 MiB for this
example. The limit is a local choice.

```python
import getpass
import http.client
import json

host = "relay.example.org"
headers = {
    "X-Email": "alice@example.org",
    "X-Password": getpass.getpass("Account password: "),
    "Accept": "application/json",
}

def read_array(path):
    conn = http.client.HTTPSConnection(host, timeout=40)
    try:
        conn.request("GET", path, headers=headers)
        response = conn.getresponse()
        if response.status != 200:
            raise RuntimeError(f"WebIMAP HTTP {response.status}")
        limit = 8 * 1024 * 1024
        raw = response.read(limit + 1)
        if len(raw) > limit:
            raise ValueError("Response exceeds local limit")
        rows = json.loads(raw)
        if not isinstance(rows, list):
            raise ValueError("Expected an array")
        return rows
    finally:
        conn.close()

boxes = read_array("/webimap/mailboxes")
if not any(box["name"].upper() == "INBOX" for box in boxes):
    raise ValueError("INBOX missing")
rows = read_array("/webimap/messages?mailbox=INBOX&since_uid=0&wait=0")
print(len(rows), max((row["uid"] for row in rows), default=0))
```

## 13. Security & privacy

- Use strict certificate validation in production. Keep authentication
  headers, RPC credentials, raw messages and test account data
  out of logs. Do not copy credentials into diagnostic URLs.
- A relay can observe account identity, envelope recipients, message sizes,
  access times and traffic patterns. HTTPS protects the connection.
  End-to-end verification still belongs to the normal Chatmail processing
  path. A summary or successful HTTPS response cannot authenticate a peer.
- Bound request bodies, response buffers, wait durations and concurrent
  watches. Apply per-account limits and backoff. These are deployment
  recommendations. No universal server quota or retry interval is negotiated.
- Recheck account authorization on new requests. A watch can outlive a
  settings change. Close it when switching accounts or removing a relay.
  Treat a disconnected POST as ambiguous even if the client never saw a reply.

## 14. Registry considerations

This profile uses existing HTTP methods, paths, JSON, plain text and
Madmail's `X-Email` and `X-Password` HTTP headers. It allocates no new mail
headers, media types, URI schemes or IMAP METADATA keys. The stream and
WebSocket interfaces have no registered version or discovery tokens.

## 15. Conformance and test vectors

### 15.1 Deterministic cases

Run against disposable accounts. Use a valid authorized request unless a
case specifies otherwise. The table gives expected outcomes, including
implementation-specific cases for compatibility testing.

| Case | Input or condition | Expected outcome |
| :--- | :--- | :--- |
| Authentication | Wrong password on a valid enabled mailbox request | 401 and no mailbox data |
| Service switches | Disable one service, then probe that service | 404 for the disabled handler. The other switch remains independent |
| Submission probe | Valid login, empty recipients and empty body | 400, exact `missing recipients` error, no delivery |
| Exclusive cursor | Stored UIDs 40, 42, 47. List since 42 with wait zero | Only 47. Since 47 returns `[]` |
| Detail | Fetch the section 4 fixture | UID 42 and 53 decoded UTF-8 bytes including CRLF |
| Concurrent deletion | Delete after listing, then fetch the same UID | 404, recheck INBOX access and continue if accessible |
| Stale job | Replace the stored message identity at the queued UID | Madcore skips DELETE |
| Flags | Madmail, known mailbox, absent UID, valid `add` | 200 with status `ok`. Invalid operation gives 400 |
| Stream pending | Existing newer UID at subscription | First bytes `31 0a`, then EOF and immediate re-list |
| Stream split | Receive `0a 31` then `0a` | One heartbeat and one complete hint |
| Stream incomplete | Receive `0a 31` then EOF | No complete hint. Re-list and enter short polling |
| Buffered stream | No first line by the 12-second deadline | Re-list and enter short polling |
| Throttling | HTTP 429 on a long poll | Propagate the error without selecting streaming |
| Ambiguous submission | Disconnect after upload before acknowledgement | Preserve Message-ID on retry and deduplicate on receipt |
| WebSocket compatibility | Send a known request ID while delivery occurs | Correlate result by ID and handle unsolicited summary separately |
| Restart | Stop the whole client after persisting the cursor, deliver offline, reopen the same account | Recover the pending message without duplicating handled messages |

### 15.2 Repeatable integration tests

Run these commands from Madcore with Python 3, OpenSSL and compiled binaries.
Set `MADMAIL` to a relay built with the stream patch, `LEGACY_MADMAIL` to
a relay without it and `MADCORE_RPC` to the Madcore RPC server. Run cases
sequentially so local scheduling delays do not consume their timeouts.

```sh
python3 tools/scripts/test-webmail-transport.py "$MADMAIL" "$MADCORE_RPC"
for mode in stream buffered interrupted; do
    python3 tools/scripts/test-webmail-transport.py "$MADMAIL" "$MADCORE_RPC" --network "$mode"
done
python3 tools/scripts/test-webmail-transport.py "$LEGACY_MADMAIL" "$MADCORE_RPC" --network legacy
```

The harness starts a temporary local relay and checks invalid credentials,
strict TLS rejection of a test certificate, disabled services, configuration
round trips, SecureJoin, encrypted delivery, offline binary attachment
integrity and relay deletion. The network modes return 504 for long polls,
then exercise a functioning stream, withheld response, partial line or
absent route. The offline case restarts account I/O in one process. Run
the full process restart vector separately.

In Madmail, run `cargo test --locked -p chatmail-www webimap` to exercise
HTTP handlers and WebSocket commands, including socket authentication,
push and error cases. The patched checkout adds the stream test for
pending and newly arriving mail. These suites cover a subset of the
vectors above. A passing run does not establish support on another relay.

## Appendices

### Appendix A: Document Information

| Property | Value |
| :--- | :--- |
| **Series** | Delta Chat Protocol (DCP) |
| **Number** | `DCP-X001` |
| **Short Name** | `https-webmail` |
| **Publisher** | `madcore` Specification Library |
| **Type** | Standards Track |
| **Status** | Experimental |
| **Version** | `0.3.0` |
| **Created** | `2027-01-02` |
| **Last Updated** | `2027-01-02` |
| **Dependencies** | DCP-0001, DCP-0010, RFC 2119, RFC 8174, RFC 9110 |
| **Supersedes** | None |
| **Superseded By** | None |

### Appendix B: Author Information

- **madcore Contributors** — Protocol documentation checked against the revisions listed in section 1.1.

### Appendix C: Legal Notices

This specification is part of the `madcore` repository and licensed under the same
open-source terms as the repository (MPL-2.0).

### Appendix D: References

**Normative References**
- **RFC 2119** — *Key words for use in RFCs to Indicate Requirement Levels*
- **RFC 8174** — *Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words*
- **RFC 9110** — *HTTP Semantics*

**Implementation references**

- [Madcore HTTPS requests and response bounds](https://github.com/omidz4t/madcore/blob/69c5b71060a64b9f17b02543268f4b52df2f194b/src/net/http.rs)
- [Madcore WebIMAP adapter and fallback](https://github.com/omidz4t/madcore/blob/69c5b71060a64b9f17b02543268f4b52df2f194b/src/transport/email/web/imap.rs)
- [Madcore probes, acknowledgements and retry classification](https://github.com/omidz4t/madcore/blob/69c5b71060a64b9f17b02543268f4b52df2f194b/src/transport/email/web/mod.rs)
- [Madcore JSON-RPC login parameters](https://github.com/omidz4t/madcore/blob/69c5b71060a64b9f17b02543268f4b52df2f194b/crates/deltachat-jsonrpc/src/api/types/login_param.rs)
- [Madcore interoperability harness](https://github.com/omidz4t/madcore/blob/69c5b71060a64b9f17b02543268f4b52df2f194b/tools/scripts/test-webmail-transport.py)
- [Madmail HTTP routing](https://github.com/themadorg/madmail/blob/ffa97ad38a3ea57ab9cd547542fff366c15a4cc4/crates/chatmail-www/src/router.rs)
- [Madmail mailbox schemas and handlers](https://github.com/themadorg/madmail/blob/ffa97ad38a3ea57ab9cd547542fff366c15a4cc4/crates/chatmail-www/src/webimap.rs)
- [Madmail submission and authentication](https://github.com/themadorg/madmail/blob/ffa97ad38a3ea57ab9cd547542fff366c15a4cc4/crates/chatmail-www/src/handlers.rs)
- [Madmail WebSocket dispatcher](https://github.com/themadorg/madmail/blob/ffa97ad38a3ea57ab9cd547542fff366c15a4cc4/crates/chatmail-www/src/webimap_ws.rs)
- [Optional stream handler and test](https://github.com/themadorg/madmail/blob/073d192b4135089929a0b69e1d6cb1116a9c0323/crates/chatmail-www/src/webimap.rs)

**Informative References**
- [Madmail WebIMAP and WebSMTP API](https://github.com/themadorg/madmail/blob/main/docs/TDD/10-webimap.md)

### Appendix E: Revision History

| Version | Date | Author | Summary |
| :--- | :--- | :--- | :--- |
| `0.1.0` | `2027-01-02` | madcore Contributors | Initial specification. |
| `0.2.0` | `2027-01-02` | madcore Contributors | Add optional streaming inbox notifications and fallback behavior. |
| `0.3.0` | `2027-01-02` | madcore Contributors | Specify REST schemas, compatibility interfaces, recovery, configuration and test vectors. |
