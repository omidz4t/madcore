---
id: DCP-X002
shortname: call-screen-sharing
title: Screen Sharing in WebRTC Calls
category: extensions
type: Standards Track
status: Experimental
version: 0.1.0
depends_on:
  - DCP-0027
---

# DCP-X002: Screen Sharing in WebRTC Calls

**Status:** Provisional implementation draft. This document describes the Deltagram
profile for screen and window sharing during one-to-one Delta Chat calls.

## Negotiation

The initial SDP offer negotiates a video media section even for a voice-only
call with both cameras off. A sender can share its screen when the negotiated
direction permits it to send video and the answer accepts that media section.
The screen frames use the existing WebRTC video sender and negotiated codecs.
If the peer declines video, this profile cannot add it mid-call.

The invitation's initial-video flag retains its meaning at call setup. Starting
and stopping screen sharing uses the established media session and introduces
no new mail signaling, SDP attributes, or protected mail headers.

## Deltagram media state

| Local action | Outgoing media |
| :--- | :--- |
| Start sharing after capture permission is granted | Stop the camera if active, feed screen frames into the existing video track, and enable the track. |
| Stop sharing or lose capture permission | Release the capture source and disable outgoing video. The camera stays off until explicitly enabled. |
| Turn the camera on while sharing | Stop sharing and switch the outgoing track back to camera video. |
| End the call | Release the source and close the call media session. |

Deltagram uses the existing negotiated `mutedState` data channel (ID 3). The
existing JSON booleans indicate whether audio and video are enabled. For
example, a sender with an active microphone sends the following state while
sharing.

```json
{"audioEnabled":true,"videoEnabled":true}
```

With the same microphone state, stopping sharing changes `videoEnabled` to
`false`. A receiver renders the screen as ordinary incoming call video. The
state has no source identifier, so a receiver cannot infer whether active video
is a camera or a screen from this message alone. Microphone and incoming media
continue independently of source changes.

## Capture and consent

Android uses the system MediaProjection consent dialog and a foreground
capture service. Linux uses the desktop source chooser or the compositor's
screen-sharing portal when the capture backend supports it. Capture needs
explicit user selection. Denial or cancellation leaves screen sharing off, and
revocation ends the capture. The screen video uses the call's existing encrypted
media session. This Deltagram profile shares screen video without system audio.

## Interoperability checks

1. Establish a voice call that negotiated a sendable video track. Start screen
   sharing and verify the peer sees the selected screen or window without a
   second call invitation.
2. Stop sharing and verify that terminal screen frames cease while microphone
   audio continues. Explicitly enable the camera and verify that it starts
   sending camera frames.
3. Deny or revoke capture permission and verify the receiver gets no new
   screen frames. With an answer that rejects video, verify the client does
   not attempt to open another video stream.

The local Madmail test exercised screen frames and the stop-sharing state in a
standalone WebRTC harness. Deltagram's Android and Linux call UIs still require
a complete end-to-end peer test.
