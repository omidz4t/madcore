#![recursion_limit = "256"]
#![cfg_attr(not(test), forbid(clippy::indexing_slicing))]
#![cfg_attr(not(test), forbid(clippy::string_slice))]
pub mod api;
pub use yerpc;

#[cfg(test)]
mod tests {
    use async_channel::unbounded;
    use futures::StreamExt;
    use tempfile::TempDir;
    use yerpc::{RpcClient, RpcSession};

    use super::api::{Accounts, CommandApi};

    #[tokio::test(flavor = "multi_thread")]
    async fn basic_json_rpc_functionality() -> anyhow::Result<()> {
        let tmp_dir = TempDir::new().unwrap().path().into();
        let writable = true;
        let accounts = Accounts::new(tmp_dir, writable).await?;
        let api = CommandApi::new(accounts);

        let (sender, receiver) = unbounded::<String>();

        let (client, mut rx) = RpcClient::new();
        let session = RpcSession::new(client, api);
        tokio::spawn({
            async move {
                while let Some(message) = rx.next().await {
                    let message = serde_json::to_string(&message)?;
                    sender.send(message).await?;
                }
                let res: Result<(), anyhow::Error> = Ok(());
                res
            }
        });

        {
            let request = r#"{"jsonrpc":"2.0","method":"add_account","params":[],"id":1}"#;
            let response = r#"{"jsonrpc":"2.0","id":1,"result":1}"#;
            session.handle_incoming(request).await;
            let result = receiver.recv().await?;
            println!("{result:?}");
            assert_eq!(result, response.to_owned());
        }
        {
            let request = r#"{"jsonrpc":"2.0","method":"get_all_account_ids","params":[],"id":2}"#;
            let response = r#"{"jsonrpc":"2.0","id":2,"result":[1]}"#;
            session.handle_incoming(request).await;
            let result = receiver.recv().await?;
            println!("{result:?}");
            assert_eq!(result, response.to_owned());
        }

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread")]
    async fn test_batch_set_config() -> anyhow::Result<()> {
        let tmp_dir = TempDir::new().unwrap().path().into();
        let writable = true;
        let accounts = Accounts::new(tmp_dir, writable).await?;
        let api = CommandApi::new(accounts);

        let (sender, receiver) = unbounded::<String>();

        let (client, mut rx) = RpcClient::new();
        let session = RpcSession::new(client, api);
        tokio::spawn({
            async move {
                while let Some(message) = rx.next().await {
                    let message = serde_json::to_string(&message)?;
                    sender.send(message).await?;
                }
                let res: Result<(), anyhow::Error> = Ok(());
                res
            }
        });

        {
            let request = r#"{"jsonrpc":"2.0","method":"add_account","params":[],"id":1}"#;
            let response = r#"{"jsonrpc":"2.0","id":1,"result":1}"#;
            session.handle_incoming(request).await;
            let result = receiver.recv().await?;
            assert_eq!(result, response.to_owned());
        }
        {
            let request = r#"{"jsonrpc":"2.0","method":"batch_set_config","id":2,"params":[1,{"addr":"","mail_user":"","mail_pw":"","mail_server":"","mail_port":"","mail_security":"","imap_certificate_checks":"","send_user":"","send_pw":"","send_server":"","send_port":"","send_security":""}]}"#;
            let response = r#"{"jsonrpc":"2.0","id":2,"result":null}"#;
            session.handle_incoming(request).await;
            let result = receiver.recv().await?;
            assert_eq!(result, response.to_owned());
        }

        Ok(())
    }

    #[tokio::test(flavor = "multi_thread")]
    async fn test_get_chatlist_entries_and_items() -> anyhow::Result<()> {
        let tmp_dir = TempDir::new().unwrap().path().into();
        let accounts = Accounts::new(tmp_dir, true).await?;
        let api = CommandApi::new(accounts);

        let (sender, receiver) = unbounded::<String>();
        let (client, mut rx) = RpcClient::new();
        let session = RpcSession::new(client, api);
        tokio::spawn(async move {
            while let Some(message) = rx.next().await {
                let message = serde_json::to_string(&message)?;
                sender.send(message).await?;
            }
            let res: Result<(), anyhow::Error> = Ok(());
            res
        });

        let call = |id: u32, method: &str, params: serde_json::Value| {
            serde_json::json!({
                "jsonrpc": "2.0",
                "method": method,
                "params": params,
                "id": id
            })
            .to_string()
        };

        // Add account, create a group chat, a single chat (unencrypted contact), and an archived chat.
        session.handle_incoming(&call(1, "add_account", serde_json::json!([]))).await;
        let _ = receiver.recv().await?;

        session
            .handle_incoming(&call(2, "create_group_chat", serde_json::json!([1, "Test Group", false])))
            .await;
        let grp_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let grp_id = grp_resp["result"].as_u64().unwrap() as u32;

        session
            .handle_incoming(&call(3, "create_contact", serde_json::json!([1, "bob@example.org", "Bob"])))
            .await;
        let contact_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let contact_id = contact_resp["result"].as_u64().unwrap() as u32;

        session
            .handle_incoming(&call(4, "create_chat_by_contact_id", serde_json::json!([1, contact_id])))
            .await;
        let dm_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let dm_id = dm_resp["result"].as_u64().unwrap() as u32;

        session
            .handle_incoming(&call(5, "misc_set_draft", serde_json::json!([1, dm_id, "hello draft", null, null, null, null])))
            .await;
        let _ = receiver.recv().await?;

        session
            .handle_incoming(&call(6, "create_group_chat", serde_json::json!([1, "Archived Group", false])))
            .await;
        let arch_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let arch_id = arch_resp["result"].as_u64().unwrap() as u32;

        session
            .handle_incoming(&call(7, "set_chat_visibility", serde_json::json!([1, arch_id, "Archived"])))
            .await;
        let _ = receiver.recv().await?;

        // Load chatlist entries and fetch items.
        session
            .handle_incoming(&call(8, "get_chatlist_entries", serde_json::json!([1, null, null, null])))
            .await;
        let entries_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let entries: Vec<u32> = serde_json::from_value(entries_resp["result"].clone())?;
        assert_eq!(entries, vec![6, dm_id, grp_id]);

        session
            .handle_incoming(&call(9, "get_chatlist_items_by_entries", serde_json::json!([1, entries])))
            .await;
        let items_resp: serde_json::Value = serde_json::from_str(&receiver.recv().await?)?;
        let items = items_resp["result"].as_object().unwrap();

        assert_eq!(items["6"]["kind"], "ArchiveLink");
        let dm_item = &items[&dm_id.to_string()];
        assert_eq!(dm_item["kind"], "ChatListItem");
        assert_eq!(dm_item["name"], "Bob");
        assert_eq!(dm_item["summaryText1"], "Draft");
        assert_eq!(dm_item["summaryText2"], "hello draft");
        assert_eq!(dm_item["dmChatContact"], contact_id);
        assert_eq!(dm_item["isEncrypted"], false);
        assert!(dm_item["lastUpdated"].as_i64().is_some());
        assert!(dm_item["lastMessageId"].as_u64().is_some());

        let grp_item = &items[&grp_id.to_string()];
        assert_eq!(grp_item["kind"], "ChatListItem");
        assert_eq!(grp_item["name"], "Test Group");
        assert_eq!(grp_item["isGroup"], true);
        assert_eq!(grp_item["isEncrypted"], true);
        assert!(grp_item["dmChatContact"].is_null());

        Ok(())
    }
}
