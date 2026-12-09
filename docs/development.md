# Development & Testing

## Running Tests and Building C FFI

```sh
# run tests
cargo test --all

# build c-ffi
cargo build -p deltachat_ffi --release
```

## Debugging Environment Variables

- `DCC_MIME_DEBUG`: if set, outgoing and incoming messages will be printed.
- `RUST_LOG=async_imap=trace,async_smtp=trace`: enable IMAP and SMTP tracing in addition to info messages.

## Expensive Tests

Some tests are expensive and marked with `#[ignore]`. To run these, pass `--ignored` to the test binary (not to Cargo itself):

```sh
cargo test -- --ignored
```

## Fuzzing

Install [`cargo-bolero`](https://github.com/camshaft/bolero) with:

```sh
cargo install --locked cargo-bolero
```

Run fuzzing tests with:

```sh
cd tools/fuzz
cargo bolero test fuzz_mailparse -s NONE
```

Corpus is created at `tools/fuzz/fuzz_targets/corpus`; you can add initial inputs there.
For the `fuzz_mailparse` target, the corpus can be populated with `../../assets/test-data/message/*.eml`.

See also [CONTRIBUTING.md](CONTRIBUTING.md) and [STYLE.md](STYLE.md).
