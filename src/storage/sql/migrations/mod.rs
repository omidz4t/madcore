//! Sequential SQLite schema migrations.

mod key_contacts;

use anyhow::{Context as _, Result, ensure};
use rusqlite::OptionalExtension;

use crate::config::Config;
use crate::configure::EnteredLoginParam;
use crate::context::Context;

use crate::sql::Sql;
use crate::tools::{self, inc_and_check};
use crate::transport::ConfiguredLoginParam;

pub(crate) use key_contacts::msgs_to_key_contacts;

const DBVERSION: i32 = 68;
const VERSION_CFG: &str = "dbversion";

/// Raw config key set by the unencrypted-chats migration
/// if the device message about the removal of unencrypted messages should be shown.
pub(crate) const SHOW_UNENCRYPTED_DEVICE_MSG: &str = "show_unencrypted_device_msg";
const TABLES: &str = include_str!("../tables.sql");

#[cfg(test)]
tokio::task_local! {
    static STOP_MIGRATIONS_AT: i32;
}

impl Sql {
    async fn set_db_version(&self, version: i32) -> Result<()> {
        self.set_raw_config_int(VERSION_CFG, version).await?;
        Ok(())
    }

    // Sets db `version` in the `transaction`.
    fn set_db_version_trans(transaction: &mut rusqlite::Transaction, version: i32) -> Result<()> {
        transaction.execute(
            "UPDATE config SET value=? WHERE keyname=?;",
            (format!("{version}"), VERSION_CFG),
        )?;
        Ok(())
    }

    async fn execute_migration(&self, query: &str, version: i32) -> Result<()> {
        self.execute_migration_transaction(
            |transaction| {
                transaction.execute_batch(query)?;
                Ok(())
            },
            version,
        )
        .await
    }

    async fn execute_migration_transaction(
        &self,
        migration: impl Send + FnOnce(&mut rusqlite::Transaction) -> Result<()>,
        version: i32,
    ) -> Result<()> {
        #[cfg(test)]
        if STOP_MIGRATIONS_AT.try_with(|stop_migrations_at| version > *stop_migrations_at)
            == Ok(true)
        {
            println!("Not running migration {version}, because STOP_MIGRATIONS_AT is set");
            return Ok(());
        }

        self.transaction(move |transaction| {
            let curr_version: String = transaction.query_row(
                "SELECT IFNULL(value, ?) FROM config WHERE keyname=?;",
                ("0", VERSION_CFG),
                |row| row.get(0),
            )?;
            let curr_version: i32 = curr_version.parse()?;
            ensure!(curr_version < version, "Db version must be increased");
            Self::set_db_version_trans(transaction, version)?;
            migration(transaction)?;

            Ok(())
        })
        .await
        .with_context(|| format!("execute_migration failed for version {version}"))?;

        self.config_cache.write().await.clear();
        self.invalidate_all_caches();

        Ok(())
    }
}

#[expect(clippy::arithmetic_side_effects)]
pub async fn run(context: &Context, sql: &Sql) -> Result<bool> {
    let mut exists_before_update = false;
    let mut dbversion_before_update = DBVERSION;

    if !sql
        .table_exists("config")
        .await
        .context("failed to check if config table exists")?
    {
        sql.transaction(move |transaction| {
            transaction.execute_batch(TABLES)?;

            // set raw config inside the transaction
            transaction.execute(
                "INSERT INTO config (keyname, value) VALUES (?, ?);",
                (VERSION_CFG, format!("{dbversion_before_update}")),
            )?;
            Ok(())
        })
        .await
        .context("Creating tables failed")?;

        let mut lock = context.sql.config_cache.write().await;
        lock.insert(
            VERSION_CFG.to_string(),
            Some(format!("{dbversion_before_update}")),
        );
        drop(lock);
    } else {
        exists_before_update = true;
        dbversion_before_update = sql
            .get_raw_config_int(VERSION_CFG)
            .await?
            .unwrap_or_default();
    }

    let dbversion = dbversion_before_update;
    let mut recode_avatar = false;

    if dbversion < 1 {
        sql.execute_migration(
            r#"
CREATE TABLE leftgrps ( id INTEGER PRIMARY KEY, grpid TEXT DEFAULT '');
CREATE INDEX leftgrps_index1 ON leftgrps (grpid);"#,
            1,
        )
        .await?;
    }
    if dbversion < 2 {
        sql.execute_migration(
            "ALTER TABLE contacts ADD COLUMN authname TEXT DEFAULT '';",
            2,
        )
        .await?;
    }
    if dbversion < 7 {
        sql.execute_migration(
            "CREATE TABLE keypairs (\
                 id INTEGER PRIMARY KEY, \
                 addr TEXT DEFAULT '' COLLATE NOCASE, \
                 is_default INTEGER DEFAULT 0, \
                 private_key, \
                 public_key, \
                 created INTEGER DEFAULT 0);",
            7,
        )
        .await?;
    }
    if dbversion < 10 {
        sql.execute_migration(
            "CREATE TABLE acpeerstates (\
                 id INTEGER PRIMARY KEY, \
                 addr TEXT DEFAULT '' COLLATE NOCASE, \
                 last_seen INTEGER DEFAULT 0, \
                 last_seen_autocrypt INTEGER DEFAULT 0, \
                 public_key, \
                 prefer_encrypted INTEGER DEFAULT 0); \
              CREATE INDEX acpeerstates_index1 ON acpeerstates (addr);",
            10,
        )
        .await?;
    }
    if dbversion < 12 {
        sql.execute_migration(
            r#"
CREATE TABLE msgs_mdns ( msg_id INTEGER,  contact_id INTEGER);
CREATE INDEX msgs_mdns_index1 ON msgs_mdns (msg_id);"#,
            12,
        )
        .await?;
    }
    if dbversion < 17 {
        sql.execute_migration(
            r#"
ALTER TABLE chats ADD COLUMN archived INTEGER DEFAULT 0;
CREATE INDEX chats_index2 ON chats (archived);
ALTER TABLE msgs ADD COLUMN starred INTEGER DEFAULT 0;
CREATE INDEX msgs_index5 ON msgs (starred);"#,
            17,
        )
        .await?;
    }
    if dbversion < 18 {
        sql.execute_migration(
            r#"
ALTER TABLE acpeerstates ADD COLUMN gossip_timestamp INTEGER DEFAULT 0;
ALTER TABLE acpeerstates ADD COLUMN gossip_key;"#,
            18,
        )
        .await?;
    }
    if dbversion < 27 {
        // chat.id=1 and chat.id=2 are the old deaddrops,
        // the current ones are defined by chats.blocked=2
        sql.execute_migration(
            r#"
DELETE FROM msgs WHERE chat_id=1 OR chat_id=2;
CREATE INDEX chats_contacts_index2 ON chats_contacts (contact_id);
ALTER TABLE msgs ADD COLUMN timestamp_sent INTEGER DEFAULT 0;
ALTER TABLE msgs ADD COLUMN timestamp_rcvd INTEGER DEFAULT 0;"#,
            27,
        )
        .await?;
    }
    if dbversion < 34 {
        sql.execute_migration(
            r#"
ALTER TABLE msgs ADD COLUMN hidden INTEGER DEFAULT 0;
ALTER TABLE msgs_mdns ADD COLUMN timestamp_sent INTEGER DEFAULT 0;
ALTER TABLE acpeerstates ADD COLUMN public_key_fingerprint TEXT DEFAULT '';
ALTER TABLE acpeerstates ADD COLUMN gossip_key_fingerprint TEXT DEFAULT '';
CREATE INDEX acpeerstates_index3 ON acpeerstates (public_key_fingerprint);
CREATE INDEX acpeerstates_index4 ON acpeerstates (gossip_key_fingerprint);"#,
            34,
        )
        .await?;
    }
    if dbversion < 39 {
        sql.execute_migration(
            r#"
CREATE TABLE tokens ( 
  id INTEGER PRIMARY KEY, 
  namespc INTEGER DEFAULT 0, 
  foreign_id INTEGER DEFAULT 0, 
  token TEXT DEFAULT '', 
  timestamp INTEGER DEFAULT 0
);
ALTER TABLE acpeerstates ADD COLUMN verified_key;
ALTER TABLE acpeerstates ADD COLUMN verified_key_fingerprint TEXT DEFAULT '';
CREATE INDEX acpeerstates_index5 ON acpeerstates (verified_key_fingerprint);"#,
            39,
        )
        .await?;
    }
    if dbversion < 40 {
        sql.execute_migration("ALTER TABLE jobs ADD COLUMN thread INTEGER DEFAULT 0;", 40)
            .await?;
    }
    if dbversion < 44 {
        sql.execute_migration("ALTER TABLE msgs ADD COLUMN mime_headers TEXT;", 44)
            .await?;
    }
    if dbversion < 46 {
        sql.execute_migration(
            r#"
ALTER TABLE msgs ADD COLUMN mime_in_reply_to TEXT;
ALTER TABLE msgs ADD COLUMN mime_references TEXT;"#,
            46,
        )
        .await?;
    }
    if dbversion < 47 {
        sql.execute_migration("ALTER TABLE jobs ADD COLUMN tries INTEGER DEFAULT 0;", 47)
            .await?;
    }
    if dbversion < 48 {
        // NOTE: move_state is not used anymore
        sql.execute_migration(
            "ALTER TABLE msgs ADD COLUMN move_state INTEGER DEFAULT 1;",
            48,
        )
        .await?;
    }
    if dbversion < 49 {
        sql.execute_migration(
            "ALTER TABLE chats ADD COLUMN gossiped_timestamp INTEGER DEFAULT 0;",
            49,
        )
        .await?;
    }
    if dbversion < 50 {
        // installations <= 0.100.1 used DC_SHOW_EMAILS_ALL implicitly;
        // keep this default and use DC_SHOW_EMAILS_NO
        // only for new installations
        if exists_before_update {
            sql.set_raw_config_int("show_emails", 2).await?;
        }
        sql.set_db_version(50).await?;
    }
    if dbversion < 53 {
        // the messages containing _only_ locations
        // are also added to the database as _hidden_.
        sql.execute_migration(
            r#"
CREATE TABLE locations ( 
  id INTEGER PRIMARY KEY AUTOINCREMENT, 
  latitude REAL DEFAULT 0.0, 
  longitude REAL DEFAULT 0.0, 
  accuracy REAL DEFAULT 0.0, 
  timestamp INTEGER DEFAULT 0, 
  chat_id INTEGER DEFAULT 0, 
  from_id INTEGER DEFAULT 0
);"
CREATE INDEX locations_index1 ON locations (from_id);
CREATE INDEX locations_index2 ON locations (timestamp);
ALTER TABLE chats ADD COLUMN locations_send_begin INTEGER DEFAULT 0;
ALTER TABLE chats ADD COLUMN locations_send_until INTEGER DEFAULT 0;
ALTER TABLE chats ADD COLUMN locations_last_sent INTEGER DEFAULT 0;
CREATE INDEX chats_index3 ON chats (locations_send_until);"#,
            53,
        )
        .await?;
    }
    if dbversion < 54 {
        sql.execute_migration(
            r#"
ALTER TABLE msgs ADD COLUMN location_id INTEGER DEFAULT 0;
CREATE INDEX msgs_index6 ON msgs (location_id);"#,
            54,
        )
        .await?;
    }
    if dbversion < 55 {
        sql.execute_migration(
            "ALTER TABLE locations ADD COLUMN independent INTEGER DEFAULT 0;",
            55,
        )
        .await?;
    }
    if dbversion < 59 {
        // records in the devmsglabels are kept when the message is deleted.
        // so, msg_id may or may not exist.
        sql.execute_migration(
            r#"
CREATE TABLE devmsglabels (id INTEGER PRIMARY KEY AUTOINCREMENT, label TEXT, msg_id INTEGER DEFAULT 0);
CREATE INDEX devmsglabels_index1 ON devmsglabels (label);"#, 59)
            .await?;
        if exists_before_update && sql.get_raw_config_int("bcc_self").await?.is_none() {
            sql.set_raw_config_int("bcc_self", 1).await?;
        }
    }

    if dbversion < 60 {
        sql.execute_migration(
            "ALTER TABLE chats ADD COLUMN created_timestamp INTEGER DEFAULT 0;",
            60,
        )
        .await?;
    }
    if dbversion < 61 {
        sql.execute_migration(
            "ALTER TABLE contacts ADD COLUMN selfavatar_sent INTEGER DEFAULT 0;",
            61,
        )
        .await?;
    }
    if dbversion < 62 {
        sql.execute_migration(
            "ALTER TABLE chats ADD COLUMN muted_until INTEGER DEFAULT 0;",
            62,
        )
        .await?;
    }
    if dbversion < 63 {
        sql.execute_migration("UPDATE chats SET grpid='' WHERE type=100", 63)
            .await?;
    }
    if dbversion < 64 {
        sql.execute_migration("ALTER TABLE msgs ADD COLUMN error TEXT DEFAULT '';", 64)
            .await?;
    }
    if dbversion < 65 {
        sql.execute_migration(
            r#"
ALTER TABLE chats ADD COLUMN ephemeral_timer INTEGER;
ALTER TABLE msgs ADD COLUMN ephemeral_timer INTEGER DEFAULT 0;
ALTER TABLE msgs ADD COLUMN ephemeral_timestamp INTEGER DEFAULT 0;"#,
            65,
        )
        .await?;
    }
    if dbversion < 66 {
        sql.set_db_version(66).await?;
    }
    if dbversion < 67 {
        for prefix in &["", "configured_"] {
            if let Some(server_flags) = sql
                .get_raw_config_int(&format!("{prefix}server_flags"))
                .await?
            {
                let imap_socket_flags = server_flags & 0x700;
                let key = &format!("{prefix}mail_security");
                match imap_socket_flags {
                    0x100 => sql.set_raw_config_int(key, 2).await?, // STARTTLS
                    0x200 => sql.set_raw_config_int(key, 1).await?, // SSL/TLS
                    0x400 => sql.set_raw_config_int(key, 3).await?, // Plain
                    _ => sql.set_raw_config_int(key, 0).await?,
                }
                let smtp_socket_flags = server_flags & 0x70000;
                let key = &format!("{prefix}send_security");
                match smtp_socket_flags {
                    0x10000 => sql.set_raw_config_int(key, 2).await?, // STARTTLS
                    0x20000 => sql.set_raw_config_int(key, 1).await?, // SSL/TLS
                    0x40000 => sql.set_raw_config_int(key, 3).await?, // Plain
                    _ => sql.set_raw_config_int(key, 0).await?,
                }
            }
        }
        sql.set_db_version(67).await?;
    }
    if dbversion < 68 {
        // the index is used to speed up get_fresh_msg_cnt() (see comment there for more details) and marknoticed_chat()
        sql.execute_migration(
            "CREATE INDEX IF NOT EXISTS msgs_index7 ON msgs (state, hidden, chat_id);",
            68,
        )
        .await?;
    }
    if dbversion < 69 {
        sql.execute_migration(
            r#"
ALTER TABLE chats ADD COLUMN protected INTEGER DEFAULT 0;
-- 120=group, 130=old verified group
UPDATE chats SET protected=1, type=120 WHERE type=130;"#,
            69,
        )
        .await?;
    }

    // Migration 71 was removed together with the provider database it read from.
    if dbversion < 72 && !sql.col_exists("msgs", "mime_modified").await? {
        sql.execute_migration(
            r#"
    ALTER TABLE msgs ADD COLUMN mime_modified INTEGER DEFAULT 0;"#,
            72,
        )
        .await?;
    }
    if dbversion < 73 {
        sql.execute(
            r#"
CREATE TABLE imap_sync (folder TEXT PRIMARY KEY, uidvalidity INTEGER DEFAULT 0, uid_next INTEGER DEFAULT 0);"#,
()
        )
            .await?;
        for c in [
            "configured_inbox_folder",
            "configured_sentbox_folder",
            "configured_mvbox_folder",
        ] {
            if let Some(folder) = context.sql.get_raw_config(c).await? {
                let key = format!("imap.mailbox.{folder}");

                let (uid_validity, last_seen_uid) =
                    if let Some(entry) = context.sql.get_raw_config(&key).await? {
                        // the entry has the format `imap.mailbox.<folder>=<uidvalidity>:<lastseenuid>`
                        let mut parts = entry.split(':');
                        (
                            parts.next().unwrap_or_default().parse().unwrap_or(0),
                            parts.next().unwrap_or_default().parse().unwrap_or(0),
                        )
                    } else {
                        (0, 0)
                    };
                if last_seen_uid > 0 {
                    context
                        .sql
                        .execute(
                            "INSERT INTO imap_sync (folder, uid_next) VALUES (?,?)
                             ON CONFLICT(folder) DO UPDATE SET uid_next=excluded.uid_next",
                            (&folder, last_seen_uid + 1),
                        )
                        .await?;
                    context
                        .sql
                        .execute(
                            "INSERT INTO imap_sync (folder, uidvalidity) VALUES (?,?)
                             ON CONFLICT(folder) DO UPDATE SET uidvalidity=excluded.uidvalidity",
                            (&folder, uid_validity),
                        )
                        .await?;
                }
            }
        }
        sql.set_db_version(73).await?;
    }
    if dbversion < 74 {
        sql.execute_migration("UPDATE contacts SET name='' WHERE name=authname", 74)
            .await?;
    }
    if dbversion < 75 {
        sql.execute_migration(
            "ALTER TABLE contacts ADD COLUMN status TEXT DEFAULT '';",
            75,
        )
        .await?;
    }
    if dbversion < 76 {
        sql.execute_migration("ALTER TABLE msgs ADD COLUMN subject TEXT DEFAULT '';", 76)
            .await?;
    }
    if dbversion < 77 {
        recode_avatar = true;
        sql.set_db_version(77).await?;
    }
    if dbversion < 78 {
        // move requests to "Archived Chats",
        // this way, the app looks familiar after the contact request upgrade.
        sql.execute_migration("UPDATE chats SET archived=1 WHERE blocked=2;", 78)
            .await?;
    }
    if dbversion < 79 {
        sql.execute_migration(
            r#"
        ALTER TABLE msgs ADD COLUMN download_state INTEGER DEFAULT 0;
        "#,
            79,
        )
        .await?;
    }
    if dbversion < 80 {
        sql.execute_migration(
            r#"CREATE TABLE multi_device_sync (
id INTEGER PRIMARY KEY AUTOINCREMENT,
item TEXT DEFAULT '');"#,
            80,
        )
        .await?;
    }
    if dbversion < 81 {
        sql.execute_migration("ALTER TABLE msgs ADD COLUMN hop_info TEXT;", 81)
            .await?;
    }
    if dbversion < 82 {
        sql.execute_migration(
            r#"CREATE TABLE imap (
id INTEGER PRIMARY KEY AUTOINCREMENT,
rfc724_mid TEXT DEFAULT '', -- Message-ID header
folder TEXT DEFAULT '', -- IMAP folder
target TEXT DEFAULT '', -- Destination folder, empty to delete.
uid INTEGER DEFAULT 0, -- UID
uidvalidity INTEGER DEFAULT 0,
UNIQUE (folder, uid, uidvalidity)
);
CREATE INDEX imap_folder ON imap(folder);
CREATE INDEX imap_messageid ON imap(rfc724_mid);

INSERT INTO imap
(rfc724_mid, folder, target, uid, uidvalidity)
SELECT
rfc724_mid,
server_folder AS folder,
server_folder AS target,
server_uid AS uid,
(SELECT uidvalidity FROM imap_sync WHERE folder=server_folder) AS uidvalidity
FROM msgs
WHERE server_uid>0
ON CONFLICT (folder, uid, uidvalidity)
DO UPDATE SET rfc724_mid=excluded.rfc724_mid,
              target=excluded.target;
"#,
            82,
        )
        .await?;
    }
    if dbversion < 83 {
        sql.execute_migration(
            "ALTER TABLE imap_sync
             ADD COLUMN modseq -- Highest modification sequence
             INTEGER DEFAULT 0",
            83,
        )
        .await?;
    }
    if dbversion < 84 {
        sql.execute_migration(
            r#"CREATE TABLE msgs_status_updates (
id INTEGER PRIMARY KEY AUTOINCREMENT,
msg_id INTEGER,
update_item TEXT DEFAULT '',
update_item_read INTEGER DEFAULT 0 -- XXX unused
);
CREATE INDEX msgs_status_updates_index1 ON msgs_status_updates (msg_id);"#,
            84,
        )
        .await?;
    }
    if dbversion < 85 {
        sql.execute_migration(
            r#"CREATE TABLE smtp (
id INTEGER PRIMARY KEY,
rfc724_mid TEXT NOT NULL,          -- Message-ID
mime TEXT NOT NULL,                -- SMTP payload
msg_id INTEGER NOT NULL,           -- ID of the message in `msgs` table
recipients TEXT NOT NULL,          -- List of recipients separated by space
retries INTEGER NOT NULL DEFAULT 0 -- Number of failed attempts to send the message
);
CREATE INDEX smtp_messageid ON imap(rfc724_mid);
"#,
            85,
        )
        .await?;
    }
    if dbversion < 86 {
        sql.execute_migration(
            r#"CREATE TABLE bobstate (
                   id INTEGER PRIMARY KEY AUTOINCREMENT,
                   invite TEXT NOT NULL,
                   next_step INTEGER NOT NULL,
                   chat_id INTEGER NOT NULL
            );"#,
            86,
        )
        .await?;
    }
    if dbversion < 87 {
        // the index is used to speed up delete_expired_messages()
        sql.execute_migration(
            "CREATE INDEX IF NOT EXISTS msgs_index8 ON msgs (ephemeral_timestamp);",
            87,
        )
        .await?;
    }
    if dbversion < 88 {
        sql.execute_migration("DROP TABLE IF EXISTS backup_blobs;", 88)
            .await?;
    }
    if dbversion < 89 {
        sql.execute_migration(
            r#"CREATE TABLE imap_markseen (
              id INTEGER,
              FOREIGN KEY(id) REFERENCES imap(id) ON DELETE CASCADE
            );"#,
            89,
        )
        .await?;
    }
    if dbversion < 90 {
        sql.execute_migration(
            r#"CREATE TABLE smtp_mdns (
              msg_id INTEGER NOT NULL, -- id of the message in msgs table which requested MDN (DEPRECATED 2024-06-21)
              from_id INTEGER NOT NULL, -- id of the contact that sent the message, MDN destination
              rfc724_mid TEXT NOT NULL, -- Message-ID header
              retries INTEGER NOT NULL DEFAULT 0 -- Number of failed attempts to send MDN
            );"#,
            90,
        )
        .await?;
    }
    if dbversion < 91 {
        sql.execute_migration(
            r#"CREATE TABLE smtp_status_updates (
              msg_id INTEGER NOT NULL UNIQUE, -- msg_id of the webxdc instance with pending updates
              first_serial INTEGER NOT NULL, -- id in msgs_status_updates
              last_serial INTEGER NOT NULL, -- id in msgs_status_updates
              descr TEXT NOT NULL -- text to send along with the updates
            );"#,
            91,
        )
        .await?;
    }
    if dbversion < 92 {
        sql.execute_migration(
            r#"CREATE TABLE reactions (
              msg_id INTEGER NOT NULL, -- id of the message reacted to
              contact_id INTEGER NOT NULL, -- id of the contact reacting to the message
              reaction TEXT DEFAULT '' NOT NULL, -- a sequence of emojis separated by spaces
              PRIMARY KEY(msg_id, contact_id),
              FOREIGN KEY(msg_id) REFERENCES msgs(id) ON DELETE CASCADE -- delete reactions when message is deleted
              FOREIGN KEY(contact_id) REFERENCES contacts(id) ON DELETE CASCADE -- delete reactions when contact is deleted
            )"#,
            92
        ).await?;
    }
    if dbversion < 93 {
        // `sending_domains` is now unused, but was not removed for backwards compatibility.
        sql.execute_migration(
            "CREATE TABLE sending_domains(domain TEXT PRIMARY KEY, dkim_works INTEGER DEFAULT 0);",
            93,
        )
        .await?;
    }
    if dbversion < 94 {
        sql.execute_migration(
            // Create new `acpeerstates` table, same as before but with unique constraint.
            //
            // This allows to use `UPSERT` to update existing or insert a new peerstate
            // depending on whether one exists already.
            "CREATE TABLE new_acpeerstates (
             id INTEGER PRIMARY KEY,
             addr TEXT DEFAULT '' COLLATE NOCASE,
             last_seen INTEGER DEFAULT 0,
             last_seen_autocrypt INTEGER DEFAULT 0,
             public_key,
             prefer_encrypted INTEGER DEFAULT 0,
             gossip_timestamp INTEGER DEFAULT 0,
             gossip_key,
             public_key_fingerprint TEXT DEFAULT '',
             gossip_key_fingerprint TEXT DEFAULT '',
             verified_key,
             verified_key_fingerprint TEXT DEFAULT '',
             UNIQUE (addr) -- Only one peerstate per address
             );
            INSERT OR IGNORE INTO new_acpeerstates SELECT
                id, addr, last_seen, last_seen_autocrypt, public_key, prefer_encrypted,
                gossip_timestamp, gossip_key, public_key_fingerprint,
                gossip_key_fingerprint, verified_key, verified_key_fingerprint
            FROM acpeerstates;
            DROP TABLE acpeerstates;
            ALTER TABLE new_acpeerstates RENAME TO acpeerstates;
            CREATE INDEX acpeerstates_index1 ON acpeerstates (addr);
            CREATE INDEX acpeerstates_index3 ON acpeerstates (public_key_fingerprint);
            CREATE INDEX acpeerstates_index4 ON acpeerstates (gossip_key_fingerprint);
            CREATE INDEX acpeerstates_index5 ON acpeerstates (verified_key_fingerprint);
            ",
            94,
        )
        .await?;
    }
    if dbversion < 95 {
        sql.execute_migration(
            "CREATE TABLE new_chats_contacts (chat_id INTEGER, contact_id INTEGER, UNIQUE(chat_id, contact_id));\
            INSERT OR IGNORE INTO new_chats_contacts SELECT chat_id, contact_id FROM chats_contacts;\
            DROP TABLE chats_contacts;\
            ALTER TABLE new_chats_contacts RENAME TO chats_contacts;\
            CREATE INDEX chats_contacts_index1 ON chats_contacts (chat_id);\
            CREATE INDEX chats_contacts_index2 ON chats_contacts (contact_id);",
            95
        ).await?;
    }
    if dbversion < 96 {
        sql.execute_migration(
            "ALTER TABLE acpeerstates ADD COLUMN verifier TEXT DEFAULT '';",
            96,
        )
        .await?;
    }
    if dbversion < 97 {
        sql.execute_migration(
            "CREATE TABLE dns_cache (
               hostname TEXT NOT NULL,
               address TEXT NOT NULL, -- IPv4 or IPv6 address
               timestamp INTEGER NOT NULL,
               UNIQUE (hostname, address)
             )",
            97,
        )
        .await?;
    }
    if dbversion < 98 {
        if exists_before_update && sql.get_raw_config_int("show_emails").await?.is_none() {
            sql.set_raw_config_int("show_emails", 0).await?;
        }
        sql.set_db_version(98).await?;
    }
    if dbversion < 99 {
        // Reverted dropping legacy columns here because it requires loading the whole DB into memory.
        sql.set_db_version(99).await?;
    }
    if dbversion < 100 {
        sql.execute_migration(
            "ALTER TABLE msgs ADD COLUMN mime_compressed INTEGER NOT NULL DEFAULT 0",
            100,
        )
        .await?;
    }
    if dbversion < 101 {
        // Recreate `smtp` table with autoincrement.
        // rfc724_mid index is not recreated, because it is not used.
        sql.execute_migration(
            "DROP TABLE smtp;
             CREATE TABLE smtp (
             id INTEGER PRIMARY KEY AUTOINCREMENT,
             rfc724_mid TEXT NOT NULL,          -- Message-ID
             mime TEXT NOT NULL,                -- SMTP payload
             msg_id INTEGER NOT NULL,           -- ID of the message in `msgs` table
             recipients TEXT NOT NULL,          -- List of recipients separated by space
             retries INTEGER NOT NULL DEFAULT 0 -- Number of failed attempts to send the message
            );
            ",
            101,
        )
        .await?;
    }

    if dbversion < 102 {
        sql.execute_migration(
            "CREATE TABLE download (
            msg_id INTEGER NOT NULL -- id of the message stub in msgs table
            )",
            102,
        )
        .await?;
    }

    // Add is_bot column to contacts table with default false.
    if dbversion < 103 {
        sql.execute_migration(
            "ALTER TABLE contacts ADD COLUMN is_bot INTEGER NOT NULL DEFAULT 0",
            103,
        )
        .await?;
    }

    if dbversion < 104 {
        sql.execute_migration(
            "ALTER TABLE acpeerstates
             ADD COLUMN secondary_verified_key;
             ALTER TABLE acpeerstates
             ADD COLUMN secondary_verified_key_fingerprint TEXT DEFAULT '';
             ALTER TABLE acpeerstates
             ADD COLUMN secondary_verifier TEXT DEFAULT ''",
            104,
        )
        .await?;
    }

    if dbversion < 105 {
        // Create UNIQUE uid column and drop unused update_item_read column.
        sql.execute_migration(
            r#"CREATE TABLE new_msgs_status_updates (
id INTEGER PRIMARY KEY AUTOINCREMENT,
msg_id INTEGER,
update_item TEXT DEFAULT '',
uid TEXT UNIQUE
);
INSERT OR IGNORE INTO new_msgs_status_updates SELECT
  id, msg_id, update_item, NULL
FROM msgs_status_updates;
DROP TABLE msgs_status_updates;
ALTER TABLE new_msgs_status_updates RENAME TO msgs_status_updates;
CREATE INDEX msgs_status_updates_index1 ON msgs_status_updates (msg_id);
CREATE INDEX msgs_status_updates_index2 ON msgs_status_updates (uid);
"#,
            105,
        )
        .await?;
    }

    if dbversion < 106 {
        // Recreate `config` table with UNIQUE constraint on `keyname`.
        sql.execute_migration(
            "CREATE TABLE new_config (
               id INTEGER PRIMARY KEY,
               keyname TEXT UNIQUE,
               value TEXT NOT NULL
             );
             INSERT OR IGNORE INTO new_config SELECT
               id, keyname, value
             FROM config;
             DROP TABLE config;
             ALTER TABLE new_config RENAME TO config;
             CREATE INDEX config_index1 ON config (keyname);",
            106,
        )
        .await?;
    }

    if dbversion < 107 {
        sql.execute_migration(
            "CREATE TABLE new_keypairs (
               id INTEGER PRIMARY KEY AUTOINCREMENT,
               private_key UNIQUE NOT NULL,
               public_key UNIQUE NOT NULL
             );
             INSERT OR IGNORE INTO new_keypairs SELECT id, private_key, public_key FROM keypairs;

             INSERT OR IGNORE
             INTO config (keyname, value)
             VALUES
             ('key_id', (SELECT id FROM new_keypairs
                         WHERE private_key=
                           (SELECT private_key FROM keypairs
                            WHERE addr=(SELECT value FROM config WHERE keyname='configured_addr')
                            AND is_default=1)));

             -- We do not drop the old `keypairs` table for now,
             -- but move it to `old_keypairs`. We can remove it later
             -- in next migrations. This may be needed for recovery
             -- in case something is wrong with the migration.
             ALTER TABLE keypairs RENAME TO old_keypairs;
             ALTER TABLE new_keypairs RENAME TO keypairs;
             ",
            107,
        )
        .await?;
    }

    // Migration 108 is removed, it was using high level code
    // to split SMTP queue messages into chunks with smaller number of recipients
    // and started to fail later as high level code started
    // expecting `transports` table that is only added in future migrations.
    // Migration 108 was not changing the database schema.

    if dbversion < 109 {
        sql.execute_migration(
            r#"ALTER TABLE acpeerstates
               ADD COLUMN backward_verified_key_id -- What we think the contact has as our verified key
               INTEGER;
               UPDATE acpeerstates
               SET backward_verified_key_id=(SELECT value FROM config WHERE keyname='key_id')
               WHERE verified_key IS NOT NULL
               "#,
            109,
        )
        .await?;
    }

    if dbversion < 110 {
        sql.execute_migration(
            "ALTER TABLE keypairs ADD COLUMN addr TEXT DEFAULT '' COLLATE NOCASE;
            ALTER TABLE keypairs ADD COLUMN is_default INTEGER DEFAULT 0;
            ALTER TABLE keypairs ADD COLUMN created INTEGER DEFAULT 0;
            UPDATE keypairs SET addr=(SELECT value FROM config WHERE keyname='configured_addr'), is_default=1;",
            110,
        )
        .await?;
    }

    if dbversion < 111 {
        sql.execute_migration(
            "CREATE TABLE iroh_gossip_peers (msg_id TEXT not NULL, topic TEXT NOT NULL, public_key TEXT NOT NULL)",
            111,
        )
        .await?;
    }

    if dbversion < 112 {
        sql.execute_migration(
            "DROP TABLE iroh_gossip_peers; CREATE TABLE iroh_gossip_peers (msg_id INTEGER not NULL, topic BLOB NOT NULL, public_key BLOB NOT NULL, relay_server TEXT, UNIQUE (public_key, topic)) STRICT",
            112,
        )
        .await?;
    }

    if dbversion < 113 {
        sql.execute_migration(
            "DROP TABLE iroh_gossip_peers; CREATE TABLE iroh_gossip_peers (msg_id INTEGER not NULL, topic BLOB NOT NULL, public_key BLOB NOT NULL, relay_server TEXT, UNIQUE (topic, public_key), PRIMARY KEY(topic, public_key)) STRICT",
            113,
        )
        .await?;
    }

    if dbversion < 114 {
        sql.execute_migration("CREATE INDEX reactions_index1 ON reactions (msg_id)", 114)
            .await?;
    }

    if dbversion < 115 {
        sql.execute_migration("ALTER TABLE msgs ADD COLUMN txt_normalized TEXT", 115)
            .await?;
    }
    let mut migration_version: i32 = 115;

    inc_and_check(&mut migration_version, 116)?;
    if dbversion < migration_version {
        // Whether the message part doesn't need to be stored on the server. If all parts are marked
        // deleted, a server-side deletion is issued.
        sql.execute_migration(
            "ALTER TABLE msgs ADD COLUMN deleted INTEGER NOT NULL DEFAULT 0",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 117)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE connection_history (
                host TEXT NOT NULL, -- server hostname
                port INTEGER NOT NULL, -- server port
                alpn TEXT NOT NULL, -- ALPN such as smtp or imap
                addr TEXT NOT NULL, -- IP address
                timestamp INTEGER NOT NULL, -- timestamp of the most recent successful connection
                UNIQUE (host, port, alpn, addr)
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 118)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE tokens_new (
                id INTEGER PRIMARY KEY,
                namespc INTEGER DEFAULT 0,
                foreign_key TEXT DEFAULT '',
                token TEXT DEFAULT '',
                timestamp INTEGER DEFAULT 0
            ) STRICT;
            INSERT INTO tokens_new
                SELECT t.id, t.namespc, IFNULL(c.grpid, ''), t.token, t.timestamp
                FROM tokens t LEFT JOIN chats c ON t.foreign_id=c.id;
            DROP TABLE tokens;
            ALTER TABLE tokens_new RENAME TO tokens;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 119)?;
    if dbversion < migration_version {
        // This table is deprecated sinc 2025-12-25.
        // Sync messages are again sent over SMTP.
        sql.execute_migration(
            "CREATE TABLE imap_send (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                mime TEXT NOT NULL, -- Message content
                msg_id INTEGER NOT NULL, -- ID of the message in the `msgs` table
                attempts INTEGER NOT NULL DEFAULT 0 -- Number of failed attempts to send the message
            )",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 120)?;
    if dbversion < migration_version {
        // Core 1.143.0 changed the default for `delete_server_after`
        // to delete immediately (`1`) for chatmail accounts that don't have multidevice
        // and updating to `0` when backup is exported.
        //
        // Since we don't know if existing configurations
        // are multidevice, we set `delete_server_after` for them
        // to the old default of `0`, so only new configurations are
        // affected by the default change.
        //
        // `INSERT OR IGNORE` works
        // because `keyname` was made UNIQUE in migration 106.
        sql.execute_migration(
            "INSERT OR IGNORE INTO config (keyname, value)
             SELECT 'delete_server_after', '0'
             FROM config WHERE keyname='configured'
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 121)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE INDEX chats_index4 ON chats (name)",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 122)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "ALTER TABLE tokens ADD COLUMN foreign_id INTEGER NOT NULL DEFAULT 0",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 123)?;
    if dbversion < migration_version {
        // Add FOREIGN KEY(msg_id).
        sql.execute_migration(
            "CREATE TABLE new_msgs_status_updates (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                msg_id INTEGER,
                update_item TEXT DEFAULT '',
                uid TEXT UNIQUE,
                FOREIGN KEY(msg_id) REFERENCES msgs(id) ON DELETE CASCADE
            );
            INSERT OR IGNORE INTO new_msgs_status_updates SELECT
                id, msg_id, update_item, uid
            FROM msgs_status_updates;
            DROP TABLE msgs_status_updates;
            ALTER TABLE new_msgs_status_updates RENAME TO msgs_status_updates;
            CREATE INDEX msgs_status_updates_index1 ON msgs_status_updates (msg_id);
            CREATE INDEX msgs_status_updates_index2 ON msgs_status_updates (uid);
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 124)?;
    if dbversion < migration_version {
        // Mark Saved Messages chat as protected if it already exists.
        sql.execute_migration(
            "UPDATE chats
             SET protected=1 -- ProtectionStatus::Protected
             WHERE type==100 -- Chattype::Single
             AND EXISTS (
                 SELECT 1 FROM chats_contacts cc
                 WHERE cc.chat_id==chats.id
                 AND cc.contact_id=1
             )
             ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 125)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE http_cache (
                url TEXT PRIMARY KEY,
                expires INTEGER NOT NULL, -- When the cache entry is considered expired, timestamp in seconds.
                blobname TEXT NOT NULL,
                mimetype TEXT NOT NULL DEFAULT '', -- MIME type extracted from Content-Type header.
                encoding TEXT NOT NULL DEFAULT '' -- Encoding from Content-Type header.
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 126)?;
    if dbversion < migration_version {
        // Recreate http_cache table with new `stale` column.
        sql.execute_migration(
            "DROP TABLE http_cache;
             CREATE TABLE http_cache (
                url TEXT PRIMARY KEY,
                expires INTEGER NOT NULL, -- When the cache entry is considered expired, timestamp in seconds.
                stale INTEGER NOT NULL, -- When the cache entry is considered stale, timestamp in seconds.
                blobname TEXT NOT NULL,
                mimetype TEXT NOT NULL DEFAULT '', -- MIME type extracted from Content-Type header.
                encoding TEXT NOT NULL DEFAULT '' -- Encoding from Content-Type header.
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 127)?;
    if dbversion < migration_version {
        // This is buggy: `delete_server_after` > 1 isn't handled. Migration #129 fixes this.
        sql.execute_migration(
            "INSERT OR IGNORE INTO config (keyname, value)
             SELECT 'bcc_self', '1'
             FROM config WHERE keyname='delete_server_after' AND value='0'
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 128)?;
    if dbversion < migration_version {
        // Add the timestamps of addition and removal.
        //
        // If `add_timestamp >= remove_timestamp`,
        // then the member is currently a member of the chat.
        // Otherwise the member is a past member.
        sql.execute_migration(
            "ALTER TABLE chats_contacts
             ADD COLUMN add_timestamp NOT NULL DEFAULT 0;
             ALTER TABLE chats_contacts
             ADD COLUMN remove_timestamp NOT NULL DEFAULT 0;
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 129)?;
    if dbversion < migration_version {
        // Existing chatmail configurations having `delete_server_after` != "delete at once" should
        // get `bcc_self` enabled, they may be multidevice configurations:
        // - Before migration #127, `delete_server_after` was set to 0 upon a backup export, but
        //   then `bcc_self` is enabled instead (whose default is changed to 0 for chatmail).
        // - The user might set `delete_server_after` to a value other than 0 or 1 when that was
        //   possible in UIs.
        // We don't check `is_chatmail` for simplicity.
        sql.execute_migration(
            "INSERT OR IGNORE INTO config (keyname, value)
             SELECT 'bcc_self', '1'
             FROM config WHERE keyname='delete_server_after' AND value!='1'
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 130)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
CREATE TABLE gossip_timestamp (
  chat_id INTEGER NOT NULL, 
  fingerprint TEXT NOT NULL, -- Upper-case fingerprint of the key.
  timestamp INTEGER NOT NULL,
  UNIQUE (chat_id, fingerprint)
) STRICT;
CREATE INDEX gossip_timestamp_index ON gossip_timestamp (chat_id, fingerprint);
",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 131)?;
    if dbversion < migration_version {
        let entered_param = EnteredLoginParam::load_legacy(context).await?;
        let configured_param = ConfiguredLoginParam::load_legacy(context).await?;

        sql.execute_migration_transaction(
            |transaction| {
                transaction.execute(
                    "CREATE TABLE transports (
                        id INTEGER PRIMARY KEY AUTOINCREMENT,
                        addr TEXT NOT NULL,
                        entered_param TEXT NOT NULL,
                        configured_param TEXT NOT NULL,
                        UNIQUE(addr)
                        )",
                    (),
                )?;
                if let Some(configured_param) = configured_param {
                    transaction.execute(
                        "INSERT INTO transports (addr, entered_param, configured_param)
                         VALUES (?, ?, ?)",
                        (
                            configured_param.addr.clone(),
                            serde_json::to_string(&entered_param)?,
                            configured_param.into_json()?,
                        ),
                    )?;
                }

                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 132)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |t| key_contacts::migrate_key_contacts(context, t),
            migration_version,
        )
        .await?;

        // Schedule `msgs_to_key_contacts()`.
        context
            .set_config_internal(Config::LastHousekeeping, None)
            .await?;
    }

    inc_and_check(&mut migration_version, 133)?;
    if dbversion < migration_version {
        // Make `ProtectionBroken` chats `Unprotected`. Chats can't break anymore.
        sql.execute_migration(
            "UPDATE chats SET protected=0 WHERE protected!=1",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 134)?; // Migration 134 was removed

    inc_and_check(&mut migration_version, 135)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE stats_securejoin_sources(
                source INTEGER PRIMARY KEY,
                count INTEGER NOT NULL DEFAULT 0
            ) STRICT;
            CREATE TABLE stats_securejoin_uipaths(
                uipath INTEGER PRIMARY KEY,
                count INTEGER NOT NULL DEFAULT 0
            ) STRICT;
            CREATE TABLE stats_securejoin_invites(
                already_existed INTEGER NOT NULL,
                already_verified INTEGER NOT NULL,
                type TEXT NOT NULL
            ) STRICT;
            CREATE TABLE stats_msgs(
                chattype INTEGER PRIMARY KEY,
                verified INTEGER NOT NULL DEFAULT 0,
                unverified_encrypted INTEGER NOT NULL DEFAULT 0,
                unencrypted INTEGER NOT NULL DEFAULT 0,
                only_to_self INTEGER NOT NULL DEFAULT 0,
                last_counted_msg_id INTEGER NOT NULL DEFAULT 0
            ) STRICT;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 136)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE stats_sending_enabled_events(timestamp INTEGER NOT NULL) STRICT;
            CREATE TABLE stats_sending_disabled_events(timestamp INTEGER NOT NULL) STRICT;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 137)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "DELETE FROM config WHERE keyname IN (
                'configured',
                'configured_imap_certificate_checks',
                'configured_imap_servers',
                'configured_mail_port',
                'configured_mail_pw',
                'configured_mail_security',
                'configured_mail_server',
                'configured_mail_user',
                'configured_send_port',
                'configured_send_pw',
                'configured_send_security',
                'configured_send_server',
                'configured_send_user',
                'configured_server_flags',
                'configured_smtp_certificate_checks',
                'configured_smtp_servers'
            )",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 138)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE broadcast_secrets(
                chat_id INTEGER PRIMARY KEY NOT NULL,
                secret TEXT NOT NULL
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 139)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                if exists_before_update {
                    let is_chatmail = transaction
                        .query_row(
                            "SELECT value FROM config WHERE keyname='is_chatmail'",
                            (),
                            |row| {
                                let value: String = row.get(0)?;
                                Ok(value)
                            },
                        )
                        .optional()?
                        .as_deref()
                        == Some("1");

                    // For non-chatmail accounts
                    // default "bcc_self" was "1".
                    // If it is not in the database,
                    // save the old default explicitly
                    // as the new default is "0"
                    // for all accounts.
                    if !is_chatmail {
                        transaction.execute(
                            "INSERT OR IGNORE
                             INTO config (keyname, value)
                             VALUES (?, ?)",
                            ("bcc_self", "1"),
                        )?;
                    }
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 140)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
CREATE TABLE new_imap (
id INTEGER PRIMARY KEY AUTOINCREMENT,
transport_id INTEGER NOT NULL, -- ID of the transport in the `transports` table.
rfc724_mid TEXT NOT NULL, -- Message-ID header
folder TEXT NOT NULL, -- IMAP folder
target TEXT NOT NULL, -- Destination folder. Empty string means that the message shall be deleted.
uid INTEGER NOT NULL, -- UID
uidvalidity INTEGER NOT NULL,
UNIQUE (transport_id, folder, uid, uidvalidity)
) STRICT;

INSERT OR IGNORE INTO new_imap SELECT
  id, 1, rfc724_mid, folder, target, uid, uidvalidity
FROM imap;
DROP TABLE imap;
ALTER TABLE new_imap RENAME TO imap;
CREATE INDEX imap_folder ON imap(transport_id, folder);
CREATE INDEX imap_rfc724_mid ON imap(transport_id, rfc724_mid);

CREATE TABLE new_imap_sync (
    transport_id INTEGER NOT NULL, -- ID of the transport in the `transports` table.
    folder TEXT NOT NULL,
    uidvalidity INTEGER NOT NULL DEFAULT 0,
    uid_next INTEGER NOT NULL DEFAULT 0,
    modseq INTEGER NOT NULL DEFAULT 0,
    UNIQUE (transport_id, folder)
) STRICT;
INSERT OR IGNORE INTO new_imap_sync SELECT
    1, folder, uidvalidity, uid_next, modseq
FROM imap_sync;
DROP TABLE imap_sync;
ALTER TABLE new_imap_sync RENAME TO imap_sync;
CREATE INDEX imap_sync_index ON imap_sync(transport_id, folder);
",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 141)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE INDEX imap_only_rfc724_mid ON imap(rfc724_mid)",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 142)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "ALTER TABLE transports
             ADD COLUMN add_timestamp INTEGER NOT NULL DEFAULT 0;
             CREATE TABLE removed_transports (
                 addr TEXT NOT NULL,
                 remove_timestamp INTEGER NOT NULL,
                 UNIQUE(addr)
             ) STRICT;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 143)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
ALTER TABLE chats ADD COLUMN name_normalized TEXT;
ALTER TABLE contacts ADD COLUMN name_normalized TEXT;
                ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 144)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                let is_chatmail = transaction
                    .query_row(
                        "SELECT value FROM config WHERE keyname='is_chatmail'",
                        (),
                        |row| {
                            let value: String = row.get(0)?;
                            Ok(value)
                        },
                    )
                    .optional()?
                    .as_deref()
                    == Some("1");

                if is_chatmail {
                    transaction.execute_batch(
                        "DELETE FROM config WHERE keyname='only_fetch_mvbox';
                         DELETE FROM config WHERE keyname='show_emails';
                         UPDATE config SET value='0' WHERE keyname='mvbox_move'",
                    )?;
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 145)?;
    if dbversion < migration_version {
        // `msg_id` in `download` table is not needed anymore,
        // but we still keep it so that it's possible to import a backup into an older DC version,
        // because we don't always release at the same time on all platforms.
        sql.execute_migration(
            "CREATE TABLE download_new (
                rfc724_mid TEXT PRIMARY KEY,
                msg_id INTEGER NOT NULL DEFAULT 0
            ) STRICT;
            INSERT OR IGNORE INTO download_new (rfc724_mid, msg_id)
                SELECT m.rfc724_mid, d.msg_id FROM download d
                LEFT JOIN msgs m ON d.msg_id = m.id
                WHERE m.rfc724_mid IS NOT NULL AND m.rfc724_mid != '';
            DROP TABLE download;
            ALTER TABLE download_new RENAME TO download;
            CREATE TABLE available_post_msgs (
                rfc724_mid TEXT PRIMARY KEY
            ) STRICT;
            ALTER TABLE msgs ADD COLUMN pre_rfc724_mid TEXT DEFAULT '';
            CREATE INDEX msgs_index9 ON msgs (pre_rfc724_mid);",
            migration_version,
        )
        .await?;
    }

    // Copy of migration 144, but inserts a value for `mvbox_move`
    // if it does not exist, because no value is treated as `1`.
    inc_and_check(&mut migration_version, 146)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                let is_chatmail = transaction
                    .query_row(
                        "SELECT value FROM config WHERE keyname='is_chatmail'",
                        (),
                        |row| {
                            let value: String = row.get(0)?;
                            Ok(value)
                        },
                    )
                    .optional()?
                    .as_deref()
                    == Some("1");

                if is_chatmail {
                    transaction.execute_batch(
                        "DELETE FROM config WHERE keyname='only_fetch_mvbox';
                         DELETE FROM config WHERE keyname='show_emails';
                         INSERT OR REPLACE INTO config (keyname, value) VALUES ('mvbox_move', '0')",
                    )?;
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 147)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE chats_descriptions (chat_id INTEGER PRIMARY KEY AUTOINCREMENT, description TEXT NOT NULL DEFAULT '') STRICT;",
            migration_version,
        )
        .await?;
    }

    // Add UNIQUE bound to token, in order to avoid saving the same token multiple times
    inc_and_check(&mut migration_version, 148)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE tokens_new (
                id INTEGER PRIMARY KEY,
                namespc INTEGER NOT NULL,
                foreign_key TEXT DEFAULT '' NOT NULL,
                token TEXT NOT NULL UNIQUE,
                timestamp INTEGER DEFAULT 0 NOT NULL
            ) STRICT;
            INSERT OR IGNORE INTO tokens_new
                SELECT id, namespc, foreign_key, token, timestamp FROM tokens;
            DROP TABLE tokens;
            ALTER TABLE tokens_new RENAME TO tokens;",
            migration_version,
        )
        .await?;
    }

    // Add an `is_published` flag to transports.
    // Unpublished transports are not advertised to contacts,
    // and self-sent messages are not sent there,
    // so that we don't cause extra messages to the corresponding inbox,
    // but can still receive messages from contacts who don't know our new transport addresses yet.
    // The default is true, but when the user updates the app,
    // existing secondary transports are set to unpublished,
    // so that an existing transport address doesn't suddenly get spammed with a lot of messages.
    inc_and_check(&mut migration_version, 149)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "ALTER TABLE transports ADD COLUMN is_published INTEGER DEFAULT 1 NOT NULL;
            UPDATE transports SET is_published=0 WHERE addr!=(
                SELECT value FROM config WHERE keyname='configured_addr'
            )",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 150)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                let only_fetch_mvbox = transaction
                    .query_row(
                        "SELECT value FROM config WHERE keyname='only_fetch_mvbox'",
                        (),
                        |row| {
                            let value: String = row.get(0)?;
                            Ok(value)
                        },
                    )
                    .optional()?
                    .as_deref()
                    == Some("1");

                if only_fetch_mvbox {
                    let mvbox_folder = transaction
                        .query_row(
                            "SELECT value FROM config WHERE keyname='configured_mvbox_folder'",
                            (),
                            |row| {
                                let value: String = row.get(0)?;
                                Ok(value)
                            },
                        )
                        .optional()?
                        .unwrap_or_else(|| "DeltaChat".to_string());

                    transaction.execute(
                        "UPDATE transports
                         SET entered_param=json_set(entered_param, '$.imap.folder', ?1),
                             configured_param=json_set(configured_param, '$.imap_folder', ?1)",
                        (mvbox_folder,),
                    )?;
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 151)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "CREATE TABLE tls_spki (
               host TEXT NOT NULL UNIQUE,
               spki_hash TEXT NOT NULL, -- base64 of SPKI SHA-256 hash
               timestamp INTEGER NOT NULL -- timestamp of the last time we have seen this key
             ) STRICT;
             -- Index on host column is created implicitly because of UNIQUE constraint.
             CREATE INDEX tls_spki_index_timestamp ON tls_spki (timestamp);
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 152)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
UPDATE msgs SET state=26 WHERE state=28; -- Change OutMdnRcvd to OutDelivered.
UPDATE msgs SET state=24 WHERE state=18; -- Change OutPreparing to OutFailed.
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 153)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                // Newest timestamp of message sent to unencrypted chat with contacts.
                // This is for single chats and ad hoc groups.
                //
                // Corner case of ad hoc groups with only self as a member is ignored.
                let max_unencrypted_timestamp: i64 = transaction.query_row(
                    "SELECT IFNULL(MAX(msgs.timestamp), 0)
                     FROM msgs
                     INNER JOIN chats_contacts
                             ON chats_contacts.chat_id = msgs.chat_id
                     INNER JOIN contacts
                             ON chats_contacts.contact_id = contacts.id
                     WHERE contacts.id > 9
                       AND contacts.fingerprint = ''
                    ", (),
                    |row| row.get(0)
                 ).context("Failed to select largest unencrypted message timestamp")?;

                // Find the newest unencrypted mailing list message.
                // Mailing lists have only self-contact as a member,
                // so we look for them separately.
                let max_mailing_list_timestamp: i64 =
                transaction.query_row(
                    "SELECT IFNULL(MAX(msgs.timestamp), 0)
                     FROM msgs
                     INNER JOIN chats ON chats.id = msgs.chat_id
                     WHERE chats.type = 140",
                     (), |row| row.get(0)).context("Failed to select largest mailing list timestamp")?;

                let now = tools::time();
                let max_unencrypted_timestamp = std::cmp::max(max_unencrypted_timestamp, max_mailing_list_timestamp);
                if max_unencrypted_timestamp.saturating_add(3600 * 24 * 90) > now {
                    // There are recent active unencrypted chats, don't enforce encryption.
                    // Otherwise `force_encryption` is enabled by default.
                    transaction
                        .execute(
                            "INSERT OR REPLACE INTO config (keyname, value) VALUES ('force_encryption', '0')", ()
                        )?;
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 154)?;
    if dbversion < migration_version {
        // Recreate imap_markseen with PRIMARY KEY and NOT NULL constraints.
        // PRIMARY KEY is needed to turn
        // "DELETE FROM imap_markseen_new WHERE id = ?"
        // query from SCAN into SEARCH.
        sql.execute_migration(
            "
            CREATE TABLE new_imap_markseen (
                id INTEGER PRIMARY KEY NOT NULL,
                FOREIGN KEY(id) REFERENCES imap(id) ON DELETE CASCADE
            );
            INSERT OR IGNORE INTO new_imap_markseen (id)
            SELECT id FROM imap_markseen;
            DROP TABLE imap_markseen;
            ALTER TABLE new_imap_markseen RENAME TO imap_markseen;
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 155)?;
    if dbversion < migration_version {
        // last_rcvd_timestamp tracks timestamp of the last received message
        // on the transport. This is used to automatically remove hidden transports
        // that were not used to receive messages for some time.
        //
        // NOTE: ideally we would use `DEFAULT (unixepoch())`,
        // but sqlite forbids non-constant default in ALTER TABLE.
        // Instead, we need to remember to also check `add_timestamp`
        // before removing transport
        // (so it won't be immediately deleted if last_rcvd_timestamp=0).
        sql.execute_migration(
            "
            ALTER TABLE transports
            ADD last_rcvd_timestamp INTEGER NOT NULL DEFAULT 0
            ",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 156)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "DROP INDEX IF EXISTS msgs_index7;
            CREATE INDEX msgs_index7 ON msgs (state, hidden, chat_id, timestamp);",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 157)?;
    if dbversion < migration_version {
        // Ensure that existing transports
        // don't start out with last_rcvd_timestamp=0,
        // so that they are not immediately deleted
        sql.execute_migration_transaction(
            |transaction| {
                transaction.execute(
                    "UPDATE transports SET last_rcvd_timestamp=?1 WHERE last_rcvd_timestamp=0",
                    (tools::time(),),
                )?;
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 158)?;
    if dbversion < migration_version {
        // Stores reactions to not-yet-received messages.
        sql.execute_migration(
            "CREATE TABLE pending_reactions (
                rfc724_mid TEXT NOT NULL,
                contact_id INTEGER NOT NULL,
                reaction TEXT NOT NULL,
                timestamp INTEGER NOT NULL,
                PRIMARY KEY(rfc724_mid, contact_id),
                FOREIGN KEY(contact_id) REFERENCES contacts(id) ON DELETE CASCADE
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 159)?;
    if dbversion < migration_version {
        // Core 2.56.0 stored login parameters without the `oauth2` field,
        // but older cores require it when deserializing.
        // Set it to false as OAuth2 is not supported anymore.
        sql.execute_migration(
            "UPDATE transports
             SET entered_param=json_set(entered_param, '$.oauth2', json('false')),
                 configured_param=json_set(configured_param, '$.oauth2', json('false'))",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 160)?;
    if dbversion < migration_version {
        // Tracks when own key was last attached to an MDN
        // so it is not attached to every MDN.
        sql.execute_migration(
            "CREATE TABLE mdn_autocrypt_timestamp (
                fingerprint TEXT PRIMARY KEY NOT NULL, -- Upper-case fingerprint of the recipient key.
                attached_timestamp INTEGER NOT NULL
            ) STRICT",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 161)?;
    if dbversion < migration_version {
        // TODO put a better list here
        const DEFAULT_RELAY_CANDIDATES: &[&str] = &[
            "mehl.cloud",
            "mailchat.pl",
            "chatmail.woodpeckersnest.space",
            "chatmail.culturanerd.it",
            "tarpit.fun",
            "d.gaufr.es",
        ];

        sql.execute_migration_transaction(
            |transaction| {
                transaction.execute(
                    "CREATE TABLE relay_candidates(
                        host TEXT PRIMARY KEY NOT NULL,
                        last_tried INTEGER NOT NULL DEFAULT 0
                    ) STRICT",
                    (),
                )?;
                let mut statement =
                    transaction.prepare("INSERT INTO relay_candidates(host) VALUES (?)")?;
                for host in DEFAULT_RELAY_CANDIDATES {
                    statement.execute((host,))?;
                }
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 162)?;
    if dbversion < migration_version {
        // `broadcasted_reactions` stores accumulated reactions for broadcast channel subscribers (Chattype::InBroadcast).
        // `broadcasted_reactions` is unused for broadcast channel owners (Chattype::OutBroadcast),
        // there `reactions_need_broadcast` is used to find out new reactions to be sent to subscribers.
        sql.execute_migration(
            "CREATE TABLE broadcasted_reactions (
                msg_id INTEGER NOT NULL DEFAULT 0,
                reaction TEXT NOT NULL DEFAULT '',
                count INTEGER NOT NULL DEFAULT 0,
                FOREIGN KEY(msg_id) REFERENCES msgs(id) ON DELETE CASCADE -- delete reactions when message is deleted
            ) STRICT;
            CREATE INDEX broadcasted_reactions_index1 ON broadcasted_reactions (msg_id);
            CREATE TABLE reactions_need_broadcast (
                chat_id INTEGER NOT NULL DEFAULT 0,
                msg_id INTEGER NOT NULL DEFAULT 0,
                UNIQUE (chat_id, msg_id),
                FOREIGN KEY(msg_id) REFERENCES msgs(id) ON DELETE CASCADE -- delete reactions when message is deleted
            ) STRICT;
            CREATE INDEX reactions_need_broadcast_index1 ON reactions_need_broadcast (chat_id);",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 163)?;
    if dbversion < migration_version {
        // store pinned state as a column rather than in a separate table,
        // because pinned state must be read together with mostly every message (to show the "pin needle"),
        // so a LEFT JOIN would add per-row overhead on every message load -
        // even though pinned messages themselves are rare.
        // this mirrors how "starred" and "hidden" are handled.
        //
        // the partial index `WHERE pinned=1` keeps the index small and useful,
        // since the vast majority of rows are `pinned=0`.
        sql.execute_migration(
            "ALTER TABLE msgs ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0;
            CREATE INDEX msgs_index10 ON msgs (pinned) WHERE pinned=1;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 164)?;
    if dbversion < migration_version {
        // Seed the keyupdate baseline so that upgrading alone sends nothing,
        // see `keyupdate.rs`.
        sql.execute_migration(
            "INSERT OR REPLACE INTO config (keyname, value)
             SELECT 'keyupdate_baseline', IFNULL(group_concat(addr, ' ' ORDER BY addr), '')
             FROM transports WHERE is_published=1",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 165)?;
    if dbversion < migration_version {
        // Remove any unpublished relays and cause keyupdates.
        sql.execute_migration(
            "INSERT INTO removed_transports (addr, remove_timestamp)
                 SELECT addr, MAX(add_timestamp, unixepoch()) FROM transports
                 WHERE is_published=0
                     AND addr!=(SELECT value FROM config WHERE keyname='configured_addr')
                 ON CONFLICT (addr) DO UPDATE SET
                     remove_timestamp=MAX(excluded.remove_timestamp, remove_timestamp);
             DELETE FROM transports
                 WHERE is_published=0
                     AND addr!=(SELECT value FROM config WHERE keyname='configured_addr');
             DELETE FROM config WHERE keyname='keyupdate_baseline' AND changes()>0",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 166)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
UPDATE msgs
   SET state=24, -- OutFailed
       error='Message sending canceled by upgrade'
   WHERE state=20 AND id IN (SELECT msg_id FROM smtp); -- OutPending
DELETE FROM smtp;
CREATE TABLE smtp2 (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    display_name TEXT NOT NULL,
    rfc724_mid TEXT NOT NULL,
    mime BLOB NOT NULL,
    should_attach_pubkey INTEGER NOT NULL,
    should_compress INTEGER NOT NULL,
    should_sign INTEGER NOT NULL,
    msg_id INTEGER NOT NULL,
    recipients TEXT NOT NULL,
    sent_to TEXT NOT NULL DEFAULT '',
    bcc_self INTEGER NOT NULL,
    is_encrypted INTEGER NOT NULL,
    shared_secret TEXT NOT NULL DEFAULT '',
    encryption_fingerprints TEXT NOT NULL DEFAULT '',
    retries INTEGER NOT NULL DEFAULT 0
) STRICT;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 167)?;
    if dbversion < migration_version {
        // The default relay candidates are no longer seeded into the table.
        sql.execute_migration("DELETE FROM relay_candidates", migration_version)
            .await?;
    }

    inc_and_check(&mut migration_version, 168)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
CREATE TABLE smtp_success (
    id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,
    transport_id INTEGER UNIQUE NOT NULL,
    FOREIGN KEY(transport_id) REFERENCES transports(id) ON DELETE CASCADE
) STRICT;
",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 169)?;
    if dbversion < migration_version {
        sql.execute_migration(
            "
CREATE TABLE smtp_failure (
    id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,
    transport_id INTEGER UNIQUE NOT NULL,
    FOREIGN KEY(transport_id) REFERENCES transports(id) ON DELETE CASCADE
) STRICT;
",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 170)?;
    if dbversion < migration_version {
        // Lets `delete_messages()` find rows marked for deletion without reading the folder's rows.
        sql.execute_migration(
            "CREATE INDEX IF NOT EXISTS imap_pending_deletions
             ON imap(transport_id, folder) WHERE target != folder",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 171)?;
    if dbversion < migration_version {
        // Covering index for chat message lists, last-message queries, and parent lookup;
        // partial index for ephemeral timer activation; index for auth token decryption;
        // drop redundant/duplicate indexes that waste write CPU/IO and mislead the query planner.
        sql.execute_migration(
            "CREATE INDEX IF NOT EXISTS msgs_chat_hidden_ts
                 ON msgs (chat_id, hidden, timestamp, id, state);
             CREATE INDEX IF NOT EXISTS msgs_ephemeral_timer
                 ON msgs (chat_id) WHERE ephemeral_timer > 0;
             CREATE INDEX IF NOT EXISTS tokens_namespc_id
                 ON tokens (namespc, id DESC);
             DROP INDEX IF EXISTS msgs_index4;
             DROP INDEX IF EXISTS public_key_index;
             DROP INDEX IF EXISTS gossip_timestamp_index;
             DROP INDEX IF EXISTS imap_folder;
             DROP INDEX IF EXISTS imap_sync_index;
             DROP INDEX IF EXISTS chats_contacts_index1;
             DROP INDEX IF EXISTS reactions_index1;
             DROP INDEX IF EXISTS config_index1;",
            migration_version,
        )
        .await?;
    }

    inc_and_check(&mut migration_version, 172)?;
    if dbversion < migration_version {
        // Materialized per-chat latest visible message `(chat_id, msg_id, timestamp)` kept in
        // sync by SQLite triggers so `Chatlist::try_load()` and `get_last_message_for_chat()`
        // avoid per-chat correlated subqueries and `msgs` table lookups.
        sql.execute_migration(
            "CREATE TABLE IF NOT EXISTS chat_last_msg (
                 chat_id INTEGER PRIMARY KEY,
                 msg_id INTEGER,
                 timestamp INTEGER
             ) STRICT;
             CREATE UNIQUE INDEX IF NOT EXISTS chat_last_msg_msg_id
                 ON chat_last_msg (msg_id);

             INSERT OR REPLACE INTO chat_last_msg (chat_id, msg_id, timestamp)
             SELECT c.id, m.id, m.timestamp
             FROM chats c
             INNER JOIN msgs m
                 ON m.id = (
                     SELECT id FROM msgs WHERE id IN (
                         (SELECT id FROM msgs
                          WHERE state = 19 AND hidden = 1 AND chat_id = c.id
                          ORDER BY timestamp DESC, id DESC LIMIT 1),
                         (SELECT id FROM msgs
                          WHERE chat_id = c.id AND hidden = 0 AND state IN (10, 13, 16, 20, 24, 26)
                          ORDER BY timestamp DESC, id DESC LIMIT 1)
                     ) ORDER BY timestamp DESC, id DESC LIMIT 1
                 )
             WHERE c.id > 9;

             CREATE TRIGGER IF NOT EXISTS chat_last_msg_after_insert
             AFTER INSERT ON msgs
             BEGIN
                 UPDATE chat_last_msg
                 SET (msg_id, timestamp) = (
                     SELECT id, timestamp FROM msgs
                     WHERE id IN (
                         (SELECT id FROM msgs
                          WHERE chat_id = chat_last_msg.chat_id AND hidden = 0 AND state IN (10, 13, 16, 20, 24, 26)
                          ORDER BY timestamp DESC, id DESC LIMIT 1),
                         (SELECT id FROM msgs
                          WHERE state = 19 AND hidden = 1 AND chat_id = chat_last_msg.chat_id
                          ORDER BY timestamp DESC, id DESC LIMIT 1)
                     )
                     ORDER BY timestamp DESC, id DESC LIMIT 1
                 )
                 WHERE msg_id = NEW.id;
                 DELETE FROM chat_last_msg WHERE msg_id IS NULL;

                 INSERT INTO chat_last_msg (chat_id, msg_id, timestamp)
                 SELECT NEW.chat_id, NEW.id, NEW.timestamp
                 WHERE NEW.chat_id > 9
                   AND ((NEW.hidden = 0 AND NEW.state IN (10, 13, 16, 20, 24, 26))
                        OR (NEW.hidden = 1 AND NEW.state = 19))
                 ON CONFLICT (chat_id) DO UPDATE SET
                     msg_id = excluded.msg_id,
                     timestamp = excluded.timestamp
                 WHERE excluded.timestamp > chat_last_msg.timestamp
                    OR (excluded.timestamp = chat_last_msg.timestamp AND excluded.msg_id > chat_last_msg.msg_id);
             END;

             CREATE TRIGGER IF NOT EXISTS chat_last_msg_after_update
             AFTER UPDATE OF id, chat_id, hidden, state, timestamp ON msgs
             WHEN OLD.id != NEW.id
               OR OLD.chat_id != NEW.chat_id
               OR OLD.timestamp != NEW.timestamp
               OR ((OLD.hidden = 0 AND OLD.state IN (10, 13, 16, 20, 24, 26)) OR (OLD.hidden = 1 AND OLD.state = 19))
                  != ((NEW.hidden = 0 AND NEW.state IN (10, 13, 16, 20, 24, 26)) OR (NEW.hidden = 1 AND NEW.state = 19))
             BEGIN
                 UPDATE chat_last_msg
                 SET (msg_id, timestamp) = (
                     SELECT id, timestamp FROM msgs
                     WHERE id IN (
                         (SELECT id FROM msgs
                          WHERE chat_id = chat_last_msg.chat_id AND hidden = 0 AND state IN (10, 13, 16, 20, 24, 26)
                          ORDER BY timestamp DESC, id DESC LIMIT 1),
                         (SELECT id FROM msgs
                          WHERE state = 19 AND hidden = 1 AND chat_id = chat_last_msg.chat_id
                          ORDER BY timestamp DESC, id DESC LIMIT 1)
                     )
                     ORDER BY timestamp DESC, id DESC LIMIT 1
                 )
                 WHERE chat_id = OLD.chat_id AND msg_id = OLD.id;
                 DELETE FROM chat_last_msg WHERE chat_id = OLD.chat_id AND msg_id IS NULL;

                 INSERT INTO chat_last_msg (chat_id, msg_id, timestamp)
                 SELECT NEW.chat_id, NEW.id, NEW.timestamp
                 WHERE NEW.chat_id > 9
                   AND ((NEW.hidden = 0 AND NEW.state IN (10, 13, 16, 20, 24, 26))
                        OR (NEW.hidden = 1 AND NEW.state = 19))
                 ON CONFLICT (chat_id) DO UPDATE SET
                     msg_id = excluded.msg_id,
                     timestamp = excluded.timestamp
                 WHERE excluded.timestamp > chat_last_msg.timestamp
                    OR (excluded.timestamp = chat_last_msg.timestamp AND excluded.msg_id > chat_last_msg.msg_id);
             END;

             CREATE TRIGGER IF NOT EXISTS chat_last_msg_after_delete
             AFTER DELETE ON msgs
             WHEN OLD.chat_id > 9
               AND ((OLD.hidden = 0 AND OLD.state IN (10, 13, 16, 20, 24, 26))
                    OR (OLD.hidden = 1 AND OLD.state = 19))
             BEGIN
                 UPDATE chat_last_msg
                 SET (msg_id, timestamp) = (
                     SELECT id, timestamp FROM msgs
                     WHERE id IN (
                         (SELECT id FROM msgs
                          WHERE chat_id = chat_last_msg.chat_id AND hidden = 0 AND state IN (10, 13, 16, 20, 24, 26)
                          ORDER BY timestamp DESC, id DESC LIMIT 1),
                         (SELECT id FROM msgs
                          WHERE state = 19 AND hidden = 1 AND chat_id = chat_last_msg.chat_id
                          ORDER BY timestamp DESC, id DESC LIMIT 1)
                     )
                     ORDER BY timestamp DESC, id DESC LIMIT 1
                 )
                 WHERE chat_id = OLD.chat_id AND msg_id = OLD.id;
                 DELETE FROM chat_last_msg WHERE chat_id = OLD.chat_id AND msg_id IS NULL;
             END;

             CREATE TRIGGER IF NOT EXISTS chat_last_msg_after_chat_delete
             AFTER DELETE ON chats
             BEGIN
                 DELETE FROM chat_last_msg WHERE chat_id = OLD.id;
             END;",
            migration_version,
        )
        .await?;
    }


    // NOTE: Ported from upstream chatmail/core migration v171 (Madcore uses v171/v172 for
    // covering indexes and the chat_last_msg trigger table).
    inc_and_check(&mut migration_version, 173)?;
    if dbversion < migration_version {
        sql.execute_migration_transaction(
            |transaction| {
                key_contacts::unencrypted_chats_migration(context, transaction)?;
                Ok(())
            },
            migration_version,
        )
        .await?;
    }

    let new_version = sql
        .get_raw_config_int(VERSION_CFG)
        .await?
        .unwrap_or_default();
    if new_version != dbversion || !exists_before_update {
        let created_db = if exists_before_update {
            ""
        } else {
            "Created new database. "
        };
        info!(context, "{}Migration done from v{}.", created_db, dbversion);
    }
    info!(context, "Database version: v{new_version}.");

    Ok(recode_avatar)
}

#[cfg(test)]
#[path = "mod.spec.rs"]
mod tests;
