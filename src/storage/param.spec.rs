use std::str::FromStr;

use super::*;

#[test]
fn test_dc_param() {
    let mut p1: Params = "a=1\nw=2\nc=3".parse().unwrap();

    assert_eq!(p1.get_int(Param::Forwarded), Some(1));
    assert_eq!(p1.get_int(Param::Width), Some(2));
    assert_eq!(p1.get_int(Param::Height), None);
    assert!(!p1.exists(Param::Height));

    p1.set_int(Param::Duration, 4);

    assert_eq!(p1.get_int(Param::Duration), Some(4));

    let mut p1 = Params::new();

    p1.set(Param::Forwarded, "foo")
        .set_int(Param::Width, 2)
        .remove(Param::GuaranteeE2ee)
        .set_int(Param::Duration, 4);

    assert_eq!(p1.to_string(), "a=foo\nd=4\nw=2");

    p1.remove(Param::Width);

    assert_eq!(p1.to_string(), "a=foo\nd=4",);
    assert_eq!(p1.len(), 2);

    p1.remove(Param::Forwarded);
    p1.remove(Param::Duration);

    assert_eq!(p1.to_string(), "",);

    assert!(p1.is_empty());
    assert_eq!(p1.len(), 0)
}

#[test]
fn test_roundtrip() {
    let mut params = Params::new();
    params.set(Param::Height, "foo\nbar=baz\nquux");
    params.set(Param::Width, "\n\n\na=\n=");
    params.set(Param::WebrtcRoom, "foo\r\nbar\r\n\r\nbaz\r\n");
    assert_eq!(params.to_string().parse::<Params>().unwrap(), params);
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_params_unknown_key() -> Result<()> {
    // 'Z' is used as a key that is known to be unused; these keys should be ignored silently by definition.
    let p = Params::from_str("w=12\nZ=13\nh=14")?;
    assert_eq!(p.len(), 2);
    assert_eq!(p.get(Param::Width), Some("12"));
    assert_eq!(p.get(Param::Height), Some("14"));
    Ok(())
}

#[test]
fn test_merge() -> Result<()> {
    let mut p = Params::from_str("w=12\na=5\nh=14")?;
    let p2 = Params::from_str("L=1\nh=17")?;
    assert_eq!(p.len(), 3);
    p.merge_in_params(p2);
    assert_eq!(p.len(), 4);
    assert_eq!(p.get(Param::Width), Some("12"));
    assert_eq!(p.get(Param::Height), Some("17"));
    assert_eq!(p.get(Param::Forwarded), Some("5"));
    assert_eq!(p.get(Param::IsEdited), Some("1"));
    Ok(())
}
