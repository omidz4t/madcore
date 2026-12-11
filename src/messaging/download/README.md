# Download (`src/messaging/download/`)

## Philosophy

`messaging/download/` implements manual on-demand downloading of large attachments via Delta Chat's pre-message / post-message protocol, allowing clients to display message metadata immediately without consuming mobile bandwidth upfront.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | `DownloadState`, download scheduling (`download_msgs`), and post-message fetching |
| `post_msg_metadata.rs` | `PostMsgMetadata` encoding/decoding for deferred attachment metadata |
