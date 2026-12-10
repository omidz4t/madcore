//! Local persistence: SQLite database, migrations, blobs, parameters, and disk usage.

#[cfg(feature = "internals")]
#[macro_use]
pub mod sql;
#[cfg(not(feature = "internals"))]
#[macro_use]
pub(crate) mod sql;

pub mod blob;
pub(crate) mod param;
pub mod storage_usage;
pub(crate) mod update_helper;
