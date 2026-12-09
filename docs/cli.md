# CLI Client Guide

## Installing Rust and Cargo

To download and install the official compiler for the Rust programming language and the Cargo package manager, run:

```sh
curl https://sh.rustup.rs -sSf | sh
```

> On Windows, you may need to also install **Perl** to be able to compile `deltachat-core`.

## Using the CLI client

Compile and run the command line utility using `cargo`:

```sh
cargo run --locked -p deltachat-repl -- ~/profile-db
```

where `~/profile-db` is the database file. The utility will create it if it does not exist.

Optionally, install the `deltachat-repl` binary with:

```sh
cargo install --locked --path crates/deltachat-repl/
```

and run as:

```sh
deltachat-repl ~/profile-db
```

Set display name for the profile and add transports:

```
Chatmail is awaiting your commands.
> set displayname Alice
> init
```

Connect:

```
> connect
```

Export your public key to a vCard file:

```
> make-vcard my.vcard 1
```

Create contacts by address or vCard file:

```
> addcontact yourfriends@email.org
> import-vcard key-contact.vcard
```

List contacts:

```
> listcontacts
Contact#Contact#11: key-contact@email.org <key-contact@email.org>
Contact#Contact#Self: Me √ <your@email.org>
2 key contacts.
Contact#Contact#10: yourfriends@email.org <yourfriends@email.org>
1 address contacts.
```

Create a chat with your friend and send a message:

```
> createchat 10
Single#Chat#12 created successfully.
> chat 12
Selecting chat Chat#12
Single#Chat#12: yourfriends@email.org [yourfriends@email.org] Icon: profile-db-blobs/4138c52e5bc1c576cda7dd44d088c07.png
0 messages.
81.252µs to create this list, 123.625µs to mark all messages as noticed.
> send hi
```

List messages when inside a chat:

```
> chat
```

For more commands type:

```
> help
```
