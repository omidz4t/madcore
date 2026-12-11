# IMF Receive Pipeline (`src/format/imf/receive/`)

## Philosophy

`format/imf/receive/` is the incoming message ingestion pipeline that turns a raw RFC 5322/MIME email into database rows, contact/group updates, and UI events.

It is decomposed into 6 single-responsibility pipeline stages — each under 1,000 lines with its own matching `.spec.rs` test file — so every step from contact resolution to chat assignment and part storage can be understood and tested independently.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | Pipeline entrypoints (`receive_imf`, `receive_imf_from_inbox`, `receive_imf_inner`) and `ReceivedMsg` |
| `contacts.rs` | Sender (`from_field_to_contact_id`), recipient, and OpenPGP key-contact resolution |
| `assign.rs` | `ChatAssignment`, chat routing decisions, reply-parent lookup, and ad-hoc group routing |
| `group.rs` | Group creation, `GroupChangesInfo`, and incoming member/name/avatar/description updates |
| `mailinglist.rs` | Mailing list and broadcast channel lookup and state updates |
| `parts.rs` | Inserting message parts (`add_parts`), edit/delete handling, post-messages, sort timestamps, and locations |
