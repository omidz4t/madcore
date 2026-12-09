use deltachat_jsonrpc::api::write_qt_bindings;
use std::path::Path;

fn main() {
    write_qt_bindings(Path::new("generated"), "deltachat");
}
