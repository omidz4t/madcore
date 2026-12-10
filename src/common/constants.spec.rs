use num_traits::FromPrimitive;

use super::*;

#[test]
fn test_chattype_values() {
    // values may be written to disk and must not change
    assert_eq!(Chattype::Single, Chattype::from_i32(100).unwrap());
    assert_eq!(Chattype::Group, Chattype::from_i32(120).unwrap());
    assert_eq!(Chattype::Mailinglist, Chattype::from_i32(140).unwrap());
    assert_eq!(Chattype::OutBroadcast, Chattype::from_i32(160).unwrap());
}

#[test]
fn test_blocked_values() {
    // values may be written to disk and must not change
    assert_eq!(Blocked::Not, Blocked::default());
    assert_eq!(Blocked::Not, Blocked::from_i32(0).unwrap());
    assert_eq!(Blocked::Yes, Blocked::from_i32(1).unwrap());
    assert_eq!(Blocked::Request, Blocked::from_i32(2).unwrap());
}

#[test]
fn test_mediaquality_values() {
    // values may be written to disk and must not change
    assert_eq!(MediaQuality::Balanced, MediaQuality::default());
    assert_eq!(MediaQuality::Balanced, MediaQuality::from_i32(0).unwrap());
    assert_eq!(MediaQuality::Worse, MediaQuality::from_i32(1).unwrap());
}
