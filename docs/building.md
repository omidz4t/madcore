# Building & Installation

## Installing libdeltachat system-wide

```sh
git clone https://github.com/omidz4t/madcore.git
cd madcore
cmake -B build sdk/c-ffi -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```

## Features

- `vendored`: When using OpenSSL for TLS, this bundles a vendored version (enabled by default).

## Update Provider Data

To add updates from the [provider-db](https://github.com/chatmail/provider-db) to the core, check the line `REV=` inside [tools/scripts/update-provider-database.sh](../tools/scripts/update-provider-database.sh) and run the script.
