use super::*;

#[test]
/// Test that kebab_case serialization works as expected
fn kebab_test() {
    assert_eq!(HeaderDef::From_.get_headername(), "from");

    assert_eq!(HeaderDef::TestHeader.get_headername(), "test-header");
}

#[test]
/// Test that headers are parsed case-insensitively
fn test_get_header_value_case() {
    let (headers, _) = mailparse::parse_headers(b"fRoM: Bob\naUtoCryPt-GoSsIp: fooBaR").unwrap();
    assert_eq!(
        headers.get_header_value(HeaderDef::AutocryptGossip),
        Some("fooBaR".to_string())
    );
    assert_eq!(
        headers.get_header_value(HeaderDef::From_),
        Some("Bob".to_string())
    );
    assert_eq!(headers.get_header_value(HeaderDef::Autocrypt), None);
}
