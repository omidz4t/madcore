# Net (`src/net/`)

## Philosophy

`net/` holds **protocol-agnostic, low-level networking libraries only**: TCP sockets, TLS wrapping, DNS resolution with caching, HTTP client requests, SOCKS5/HTTP/Shadowsocks proxies, and the unified `SessionStream` trait.

`net/` must **never** depend on `transport/`, `format/`, or `messaging/`. Any transport (Email, Iroh, HTTP/WebSocket relay, JMAP) and any feature can safely build on `net/` without circular dependencies.

## Contents

| Entry | Role |
| :--- | :--- |
| `mod.rs` | TCP/TLS connection helpers, `TIMEOUT`, `CACHE_TTL`, connection history pruning, and public HTTP re-exports |
| `dns.rs` | DNS lookup and persistent DNS cache |
| `http.rs` | HTTP(S) client (`read_url`, `read_url_blob`, `post_empty`) and response cache |
| `proxy.rs` | SOCKS5, HTTP CONNECT, and Shadowsocks proxy parsing and dialing |
| `session.rs` | Async `SessionStream` trait abstracting over plain TCP, TLS, and proxied streams |
| `tls/` | TLS configuration, session resumption store, SPKI pinning, and custom certificate verification |
