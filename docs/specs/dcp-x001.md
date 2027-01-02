---
id: DCP-X001
shortname: https-webmail
title: WebIMAP and WebSMTP Transport
category: wire-transport
type: Standards Track
status: Experimental
version: 0.2.0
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
  - src/transport/email/imap/client.rs
  - src/transport/email/smtp/send.rs
jsonrpc_methods:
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
> HTTPS API. WebSMTP submits the same encrypted mail envelopes through HTTPS
> with explicit envelope recipients.

> [!NOTE]
> **Status: Experimental (Standards Track) — Version 0.2.0**
> This experimental draft uses a provisional identifier outside the numbered
> DCP series.

| Field | Value |
| :--- | :--- |
| **Series / ID** | `DCP-X001` |
| **Short Name** | `https-webmail` |
| **Category** | `wire-transport` |
| **Type / Status** | Standards Track / Experimental |
| **Version / Updated** | `0.2.0` / `2027-01-02` |
| **Dependencies** | DCP-0001, DCP-0010, RFC 2119, RFC 8174, RFC 9110 |
| **Core Modules** | `src/transport/email/web/` |
| **JSON-RPC API** | [`add_or_update_transport`](/jsonrpc/method/add_or_update_transport), [`add_transport`](/jsonrpc/method/add_transport), [`list_transports`](/jsonrpc/method/list_transports), [`delete_transport`](/jsonrpc/method/delete_transport), [`Socket`](/jsonrpc/type/Socket), [`EnteredLoginParam`](/jsonrpc/type/EnteredLoginParam), [`EnteredCertificateChecks`](/jsonrpc/type/EnteredCertificateChecks) |

---

## 1. Introduction

This specification profiles the Madmail REST APIs as an optional transport
for the existing Chatmail message format and multi-relay model defined in
DCP-0010. A sending peer can use WebSMTP while the receiving peer uses native
IMAP, or vice versa. Relay-to-relay delivery is independent of the client
transport.

## 2. Requirements

- Clients MUST send authenticated requests only to the configured HTTPS origin.
- WebIMAP MUST deliver the full RFC 5322 message represented by the requested
  UID. WebSMTP MUST submit the complete message and explicit envelope recipients.
- Relays MUST authenticate the account before inbox access or delivery and
  apply the same sender and encryption policy as for native submission.

## 3. Terminology & Conformance

The key words MUST, MUST NOT, SHOULD, and MAY are used as specified in
BCP 14 (RFC 2119 and RFC 8174) when written in capitals.

A *summary* describes a message in a mailbox. A *UID* is a positive,
mailbox-local integer. The `since_uid` parameter is exclusive.
A *submission* combines the already encoded email with its SMTP envelope.

## 4. Protocol

### 4.1 Authentication and media types

The client sends the full account address in `X-Email` and the account
password in `X-Password`. Credentials MUST NOT appear in a URL. Requests with
JSON bodies use `Content-Type: application/json`. Responses carry UTF-8 JSON except for the optional notification stream. Diagnostic error bodies MAY include an `error` string.

### 4.2 WebIMAP

| Method and path | Request | Successful response |
| :--- | :--- | :--- |
| `GET /webimap/mailboxes` | Authentication headers | 200 and an array of objects with `name`, including `INBOX` |
| `GET /webimap/messages` | `mailbox=INBOX&since_uid=0&wait=0` | 200 and an array of summaries with `uid`, `seq_num`, `size`, and optional `flags` |
| `GET /webimap/message/{uid}` | `mailbox=INBOX` | 200 and an object containing `uid` and `body`, the full message as a JSON string |
| `POST /webimap/message/flags` | `{"mailbox":"INBOX","uid":42,"flags":["\\Seen"],"op":"add"}` | 200 with a flag acknowledgement |
| `DELETE /webimap/messages/INBOX/{uid}` | Authentication headers | 200 with a deletion acknowledgement |

A request with `wait` greater than zero can wait that many seconds for a
message with UID greater than `since_uid`. Madmail caps `wait` at 120 seconds.
A timeout returns the successful empty array. A client MUST handle concurrent
deletion between listing and fetching. Maildir implementations can acknowledge
flag changes without storing them durably.

#### Optional INBOX notification stream

A relay MAY serve `GET /webimap/stream?mailbox=INBOX&since_uid=42` with
the same authentication headers and exclusive cursor as message listing.
On success it returns HTTP 200, `Content-Type: text/plain; charset=utf-8`
and `Cache-Control: no-store, no-transform`. Intermediaries should disable
response buffering. HTTP/1.1 chunked transfer and HTTP/2 are both suitable.

Subscribe before checking for pending messages. If a newer UID exists, send
`1\n` immediately. Otherwise flush a blank line (`\n`) immediately and every
20 seconds. On delivery, subscription loss or expiry (five minutes), send
`1\n` and close. Each `\n` denotes a single LF byte. HTTP frame boundaries
have no significance. A hint MAY be spurious. Clients MUST re-list from
their last handled UID and MUST NOT advance the cursor from a hint alone.
A relay without this extension can return 404 or 405.

### 4.3 WebSMTP

The client sends `POST /websmtp/send`, with three JSON fields. For example:

```json
{
  "from": "alice@example.org",
  "to": ["bob@example.org"],
  "body": "<complete RFC 5322 message with its PGP/MIME payload>"
}
```

The relay authenticates the requester, enforces sender identity and its normal
Chatmail submission policy, and returns HTTP 200 with `{"status":"sent"}` once
it accepts the submission. Acceptance records relay submission or queueing.
The envelope recipient list is independent of the message's `To` header.
Authentication failures return 401, and disabled endpoints return 404.

## 5. Client behavior

The client MUST keep a UID cursor for each mailbox, deduplicate received mail
using the normal Chatmail Message-ID processing, and advance its receive state
only through handled messages. The client MUST account for the lack of an
explicit UID epoch on the REST API when performing destructive operations.

Clients SHOULD keep transient network, throttling, and server failures in their
normal retry queue. An explicitly rejected envelope or message, such as a
message exceeding the relay's size limit, SHOULD be reported as a failure.
A timeout after POST can have an ambiguous result. A retry MUST preserve the
message identity to let the receiving client deduplicate it.

## 6. Madcore profile

Each protocol is selected independently with `imapSecurity: "web"` or
`smtpSecurity: "web"` in JSON-RPC `add_or_update_transport`. The chosen server
field is a hostname or IP address and the optional port defaults to 443. An
omitted host defaults to the account domain. Native settings remain available
for the other half of the relay configuration. Madcore keeps HTTPS relay login
settings local so older devices on the profile can still process the existing
transport sync item. Configure HTTPS separately on each supporting device.

Madcore implements the INBOX REST profile. It uses authenticated mailbox
listing and an empty-recipient submission probe before persisting a relay.
The latter expects HTTP 400 with `{"error":"missing recipients"}` and never
submits an email. WebIMAP normally long polls for 25 seconds. On a network failure, HTTP
408/502/504 or a premature empty reply, it tries the optional stream at the
same HTTPS origin. It allows 12 seconds for the first line and 35 seconds
between heartbeats. If unsupported, interrupted or buffered beyond those
limits, it re-lists immediately and uses 10-second polling for five minutes
before retrying long polling. Authentication errors and throttling remain
subject to normal account error handling. These choices do not affect WebSMTP.
Madcore verifies the
message identity before deleting a message by UID. Quota, server metadata,
and relay push registration require capabilities outside this REST profile.

## 7. Security & privacy

HTTPS certificate verification follows the account's configured policy.
Authenticated requests MUST NOT follow HTTP redirects or fall back to
plaintext or a different protocol. Clients MUST preserve the encrypted
envelope when sending and use normal Chatmail verification when receiving.
Relays still observe envelope recipients and delivery timing.

## 8. Registry considerations

This profile uses Madmail's existing HTTP paths and authentication headers.
It allocates no new RFC 5322 headers, media types, URI schemes, or IMAP
METADATA keys.

## 9. Conformance

Start Madmail with WebIMAP and WebSMTP enabled and configure two Madcore
profiles to use HTTPS for both. SecureJoin, send encrypted messages both ways,
and restart one profile before fetching an offline message. Disabling either
service independently or configuring incorrect credentials must reject that
transport during setup. The repeatable integration test is
`tools/scripts/test-webmail-transport.py MADMAIL MADCORE_RPC`.

To simulate HTTP 504 on long polls, run the same test with `--network stream`
against a streaming relay, `--network buffered` to withhold the response,
`--network interrupted` to drop a partial hint, or `--network legacy` against
a relay without the endpoint.

---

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
| **Version** | `0.2.0` |
| **Created** | `2027-01-02` |
| **Last Updated** | `2027-01-02` |
| **Dependencies** | DCP-0001, DCP-0010, RFC 2119, RFC 8174, RFC 9110 |
| **Supersedes** | None |
| **Superseded By** | None |

### Appendix B: Author Information

- **madcore Contributors** — Protocol documentation audited against `madcore` Rust core.

### Appendix C: Legal Notices

This specification is part of the `madcore` repository and licensed under the same
open-source terms as the repository (MPL-2.0).

### Appendix D: References

**Normative References**
- **RFC 2119** — *Key words for use in RFCs to Indicate Requirement Levels*
- **RFC 8174** — *Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words*
- **RFC 9110** — *HTTP Semantics*

**Informative References**
- [Madmail WebIMAP and WebSMTP API](https://github.com/themadorg/madmail/blob/main/docs/TDD/10-webimap.md)

### Appendix E: Revision History

| Version | Date | Author | Summary |
| :--- | :--- | :--- | :--- |
| `0.1.0` | `2027-01-02` | madcore Contributors | Initial specification. |
| `0.2.0` | `2027-01-02` | madcore Contributors | Add optional streaming inbox notifications and fallback behavior. |
