//! # List of email headers.
//!
//! Every wire header defined here is registered in `DCP-0002` (`docs/specs/registry.yml`)
//! and verified against the DCP specification suite by `tools/scripts/specs/spec-tool.py verify`.

use mailparse::{MailHeader, MailHeaderMap};

/// Email and Delta Chat wire headers (`DCP-0002`).
#[derive(Debug, Display, Clone, PartialEq, Eq, IntoStaticStr)]
#[strum(serialize_all = "kebab_case")]
pub enum HeaderDef {
    /// RFC 5322 `Message-ID` header (`DCP-0009 §4.1`).
    MessageId,
    /// RFC 5322 `Subject` header (`DCP-0009 §4.1`).
    Subject,
    /// RFC 5322 `Date` header (`DCP-0009 §5.1`).
    Date,
    /// RFC 5322 `From` header (`DCP-0005 §4.1`).
    From_,
    /// RFC 5322 `To` header (`DCP-0005 §4.1`).
    To,
    /// RFC 3834 `Auto-Submitted` header (`DCP-0009 §4.1`).
    AutoSubmitted,

    /// Carbon copy (`RFC 5322`).
    Cc,
    /// MDN `Disposition` body part header (`RFC 8098`, `DCP-0017 §4.2`).
    Disposition,

    /// Used in the "Body Part Header" of MDNs as of RFC 8098 (`DCP-0017 §4.2`).
    /// Indicates the Message-ID of the message for which the MDN is being issued.
    OriginalMessageId,

    /// Delta Chat extension for message IDs in combined MDNs (`DCP-0017 §4.2`).
    AdditionalMessageIds,

    /// Outlook-SMTP-server replace the `Message-ID:`-header
    /// and write the original ID to `X-Microsoft-Original-Message-ID` (`DCP-0009 §4.1`).
    /// To sort things correctly and to not show outgoing messages twice,
    /// we need to check that header as well.
    XMicrosoftOriginalMessageId,

    /// Thunderbird header used to store Draft information (`DCP-0009 §4.1`).
    ///
    /// Thunderbird 78.11.0 does not set \Draft flag on messages saved as "Template", but sets this
    /// header, so it can be used to ignore such messages.
    XMozillaDraftInfo,

    /// Mailing list ID defined in [RFC 2919](https://tools.ietf.org/html/rfc2919) (`DCP-0014 §4.4`).
    ListId,
    /// Mailing list posting address (`RFC 2369`, `DCP-0014 §4.4`).
    ListPost,
    /// Mailing list id, belonging to a broadcast channel created by Delta Chat (`DCP-0014 §4.1`).
    ChatListId,

    /// List-Help header defined in [RFC 2369](https://datatracker.ietf.org/doc/html/rfc2369) (`DCP-0014 §4.4`).
    ListHelp,
    /// RFC 5322 `References` threading header (`DCP-0009 §4.1`).
    References,

    /// In-Reply-To header containing Message-ID of the parent message (`RFC 5322`, `DCP-0009 §4.1`).
    InReplyTo,

    /// Used to detect mailing lists if contains "list" value
    /// as described in [RFC 3834](https://tools.ietf.org/html/rfc3834) (`DCP-0014 §4.4`).
    Precedence,

    /// RFC 2045 `Content-Type` header (`DCP-0009`).
    ContentType,
    /// RFC 2045 `Content-ID` header (`DCP-0009 §4.3`).
    ContentId,
    /// Delta Chat protocol marker (`Chat-Version: 1.0`, `DCP-0009 §4.1`).
    ChatVersion,
    /// Group chat identifier (`DCP-0013 §4.1`).
    ChatGroupId,
    /// Group or broadcast channel name (`DCP-0013 §4.2`, `DCP-0014 §4.2`).
    ChatGroupName,
    /// Explicit group rename action carrying previous name (`DCP-0013 §4.2`).
    ChatGroupNameChanged,
    /// Group name LWW timestamp (`DCP-0013 §4.2`).
    ChatGroupNameTimestamp,
    /// RFC 2047 B-encoded group description (`DCP-0013 §4.2`).
    ChatGroupDescription,
    /// Explicit group description change marker (`DCP-0013 §4.2`).
    ChatGroupDescriptionChanged,
    /// Group description LWW timestamp (`DCP-0013 §4.2`).
    ChatGroupDescriptionTimestamp,
    /// Group avatar update or deletion (`DCP-0013 §4.3`).
    ChatGroupAvatar,
    /// Sender profile avatar update or deletion (`DCP-0013 §4.3`).
    ChatUserAvatar,
    /// Voice message indicator (`DCP-0020 §4.1`).
    ChatVoiceMessage,
    /// Removed group/broadcast member address (`DCP-0013 §4.4`).
    ChatGroupMemberRemoved,
    /// Removed group/broadcast member OpenPGP fingerprint (`DCP-0013 §4.4`).
    ChatGroupMemberRemovedFpr,
    /// Added group/broadcast member address (`DCP-0013 §4.4`).
    ChatGroupMemberAdded,
    /// Added group/broadcast member OpenPGP fingerprint (`DCP-0013 §4.4`).
    ChatGroupMemberAddedFpr,
    /// Delta Chat content/system-action discriminator (`DCP-0002 §4.2`, `DCP-0009`).
    ChatContent,

    /// Past members of the group (`DCP-0013 §4.4`).
    ChatGroupPastMembers,

    /// Space-separated timestamps of member addition
    /// for members listed in the `To` field
    /// followed by timestamps of member removal
    /// for members listed in the `Chat-Group-Past-Members` field (`DCP-0013 §4.4`).
    ChatGroupMemberTimestamps,

    /// Space-separated PGP key fingerprints
    /// of group members listed in the `To` field
    /// followed by fingerprints
    /// of past members listed in the `Chat-Group-Past-Members` field (`DCP-0013 §4.4`).
    ChatGroupMemberFpr,

    /// Duration of the attached media file in milliseconds (`DCP-0020 §4.1`).
    ChatDuration,

    /// Delta Chat read-receipt request header (`DCP-0017 §4.1`).
    ChatDispositionNotificationTo,
    /// RFC 2047 B-encoded WebRTC call offer/room info (`DCP-0027 §4.2`).
    ChatWebrtcRoom,
    /// RFC 2047 B-encoded WebRTC call answer info (`DCP-0027 §4.2`).
    ChatWebrtcAccepted,
    /// RFC 2047 B-encoded initial video flag (`DCP-0027 §4.2`).
    ChatWebrtcHasVideoInitially,

    /// This message deletes the messages listed in the value by rfc724_mid (`DCP-0015 §4.2`).
    ChatDelete,

    /// This message obsoletes the text of the message defined here by rfc724_mid (`DCP-0015 §4.1`).
    ChatEdit,

    /// The secret shared amongst all recipients of this broadcast channel,
    /// used to encrypt and decrypt messages (`DCP-0014 §4.1`).
    /// This secret is sent to a new member in the member-addition message.
    ChatBroadcastSecret,
    /// A message with a large attachment is split into two messages (`DCP-0019 §4.2`):
    /// A pre-message, which contains everything but the attachment,
    /// and a Post-Message.
    /// The Pre-Message gets a `Chat-Post-Message-Id` header
    /// referencing the Post-Message's rfc724_mid.
    ChatPostMessageId,

    /// Announces Post-Message metadata in a Pre-Message (`DCP-0019 §4.2`).
    /// Contains a serialized `PostMsgMetadata` struct.
    ChatPostMessageMetadata,

    /// This message is preceded by a Pre-Message
    /// and thus this message can be skipped while fetching messages (`DCP-0019 §4.3`, `DCP-0005 §4.1`).
    /// This is an unprotected header.
    ChatIsPostMessage,

    /// Broadcasted reactions and pin states for this or other chat messages (`DCP-0016 §4.2`, `DCP-0021 §4.3`).
    /// See `broadcast_reactions.rs` for the wire format.
    ChatBroadcastStates,

    /// [Autocrypt](https://autocrypt.org/) header (`DCP-0003 §4.1`).
    Autocrypt,
    /// Autocrypt key gossip header (`DCP-0004 §4.1`).
    AutocryptGossip,
    /// SecureJoin handshake step identifier (`DCP-0006 §4.4`).
    SecureJoin,

    /// Deprecated header containing Group-ID in `vg-request-with-auth` message (`DCP-0006 §6`).
    ///
    /// It is not used by Alice as Alice knows the group corresponding to the AUTH token.
    /// Bob still sends it for backwards compatibility.
    SecureJoinGroup,
    /// Joiner's OpenPGP fingerprint in SecureJoin handshake (`DCP-0006 §4.4`).
    SecureJoinFingerprint,
    /// Legacy v2 SecureJoin invite token (`DCP-0006 §4.3`).
    SecureJoinInvitenumber,
    /// SecureJoin authorization token (`DCP-0006 §4.4`).
    SecureJoinAuth,
    /// RFC 5322 `Sender` header (`DCP-0014 §4.4`).
    Sender,

    /// Ephemeral message timer in seconds (`DCP-0018 §4.1`).
    EphemeralTimer,
    /// RFC 5322 `Received` hop trace header (`DCP-0009 §4.1`).
    Received,

    /// A header that includes the results of the DKIM, SPF and DMARC checks (`DCP-0009 §4.1`).
    /// See <https://datatracker.ietf.org/doc/html/rfc8601>
    AuthenticationResults,

    /// Node address from iroh where direct addresses have been removed (`DCP-0026 §4.2`).
    ///
    /// The node address sent in this header must have
    /// a non-null relay URL as contacting home relay
    /// is the only way to reach the node without
    /// direct addresses and global discovery.
    IrohNodeAddr,

    /// Advertised gossip topic for one webxdc (`DCP-0026 §4.1`).
    IrohGossipTopic,

    /// See <https://www.rfc-editor.org/rfc/rfc9788.html#name-hp-outer-header-field> (`DCP-0005 §4.2`).
    HpOuter,

    /// Synthetic header used only in unit tests.
    #[cfg(test)]
    TestHeader,
}

impl HeaderDef {
    /// Returns the corresponding header string.
    ///
    /// Format is lower-kebab-case for easy comparisons.
    /// This method is used in message receiving and testing.
    pub fn get_headername(&self) -> &'static str {
        self.into()
    }
}

#[allow(missing_docs)]
pub trait HeaderDefMap {
    /// Returns requested header value if it exists.
    fn get_header_value(&self, headerdef: HeaderDef) -> Option<String>;

    /// Returns requested header if it exists.
    fn get_header(&self, headerdef: HeaderDef) -> Option<&MailHeader<'_>>;
}

impl HeaderDefMap for [MailHeader<'_>] {
    fn get_header_value(&self, headerdef: HeaderDef) -> Option<String> {
        self.get_first_value(headerdef.get_headername())
    }
    fn get_header(&self, headerdef: HeaderDef) -> Option<&MailHeader<'_>> {
        self.get_first_header(headerdef.get_headername())
    }
}

#[cfg(test)]
#[path = "headerdef.spec.rs"]
mod tests;
