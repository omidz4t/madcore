---
id: DCP-X003
shortname: lottie-tgs-stickers
title: Lottie Animated Stickers
category: extensions
type: Standards Track
status: Experimental
version: 0.1.0
depends_on:
  - DCP-0020
jsonrpc_methods:
  - send_msg
  - send_sticker
  - get_message
  - get_messages
  - save_msg_file
jsonrpc_types:
  - MessageViewtype
  - MessageData
  - MessageObject
---

# DCP-X003: Lottie Animated Stickers

**Status:** Provisional implementation draft. This document describes how
Deltagram sends and displays Lottie animations in Telegram's `.tgs` container
through Delta Chat messages.

## Payload

A TGS attachment carries gzip-compressed UTF-8 Lottie JSON. Its MIME type is
`application/x-tgsticker` and its filename normally ends in `.tgs`. The
attachment uses the existing message MIME and encryption handling. A sender
preserves the file's bytes instead of converting the animation to a still image.

Deltagram sends the animation through the Core `send_msg` API with a file and
the `Sticker` view type. Core uses the existing sticker marker and attachment
MIME type. These are the relevant decrypted MIME fields.

```text
Chat-Content: sticker
Content-Type: application/x-tgsticker
Content-Disposition: attachment; filename="animation.tgs"
```

The example shows the message-level sticker marker and the attachment part's
MIME fields. Local sticker packs, pack identifiers, and preview images play no
part in this attachment profile.

## Receiving and rendering

Deltagram checks `fileMime` and the attachment or local filename for the TGS MIME
type or a case-insensitive `.tgs` extension. This allows its renderer to play a
valid animation even when Core presents the attachment as `File`. Deltagram
uses its local Lottie renderer for sticker playback. If dimensions are
unavailable, it uses 512×512 as a layout fallback.

The marker and filename guide classification and cannot validate the payload.
Receivers should limit compressed and decompressed data, validate the Lottie
document, and avoid resolving external resources from an attachment.
Deltagram's Lottie reader includes a 2 MiB file and JSON size limit. Clients
without a TGS renderer can retain the original file and offer it as a
downloadable attachment. This profile introduces no new header or capability
negotiation.

## Interoperability checks

1. Send a valid `.tgs` through Deltagram's sticker picker. Verify that the
   received attachment preserves its bytes and animates in Deltagram.
2. Receive the same MIME type on a client that exposes it as `File`. Verify
   the recipient can save the attachment.
3. Corrupt the gzip or JSON in a test attachment and verify that it does not
   animate or trigger external requests.

## Implementation references

- [Deltagram Core bridge and TGS MIME detection](https://github.com/omidz4t/deltagram/blob/db13c734/tdesktop/Telegram/SourceFiles/delta/delta_bridge.cpp)
- [Deltagram sticker picker and animation playback](https://github.com/omidz4t/deltagram/blob/db13c734/tdesktop/Telegram/SourceFiles/delta/delta_stickers.cpp)

## JSON-RPC API

[`send_msg`](/jsonrpc/method/send_msg), [`send_sticker`](/jsonrpc/method/send_sticker), [`get_message`](/jsonrpc/method/get_message), [`get_messages`](/jsonrpc/method/get_messages), [`save_msg_file`](/jsonrpc/method/save_msg_file), [`MessageViewtype`](/jsonrpc/type/MessageViewtype), [`MessageData`](/jsonrpc/type/MessageData), [`MessageObject`](/jsonrpc/type/MessageObject)
