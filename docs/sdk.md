# Language Bindings (SDKs) & Frontend Projects

## Language Bindings

Language bindings in this repository live under [`sdk/`](../sdk):

- **C (FFI)** \[[📂 source](../sdk/c-ffi) | [📚 docs](https://c.delta.chat)\]
  - `libdeltachat` is going to be deprecated and only exists because Android, iOS, and Ubuntu Touch still use it. For new projects, prefer the JSON-RPC API.
- **JS / TypeScript** \[[📂 source](../sdk/typescript) | [📦 npm](https://www.npmjs.com/package/@deltachat/jsonrpc-client) | [📚 docs](https://js.jsonrpc.delta.chat/)\]
- **Qt (C++)** \[[📂 source](../sdk/qt)\]
- **Python (RPC)** \[[📂 source](../sdk/python-rpc)\]
- **Python (CFFI)** \[[📂 source](../sdk/python-cffi) | [📦 pypi](https://pypi.org/project/deltachat) | [📚 docs](https://py.delta.chat)\]

External language bindings:

- **Go** \[[📂 source](https://github.com/deltachat/deltachat-rpc-client-go/)\]
- **Java** and **Swift** (contained in the Android/iOS repos)

## Frontend Projects

The following frontend projects make use of the Rust library or its language bindings:

- [Android](https://github.com/deltachat/deltachat-android)
- [iOS](https://github.com/deltachat/deltachat-ios)
- [Desktop](https://github.com/deltachat/deltachat-desktop)
- [Pidgin](https://code.ur.gs/lupine/purple-plugin-delta/)
- [Telepathy](https://code.ur.gs/lupine/telepathy-padfoot/)
- [Ubuntu Touch](https://codeberg.org/lk108/deltatouch)
- Several **Bots**
