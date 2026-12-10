use super::*;

#[test]
fn test_parse_redirect() {
    let res = parse_xml("
<?xml version=\"1.0\" encoding=\"utf-8\"?>
  <Autodiscover xmlns=\"http://schemas.microsoft.com/exchange/autodiscover/responseschema/2006\">
    <Response xmlns=\"http://schemas.microsoft.com/exchange/autodiscover/outlook/responseschema/2006a\">
      <Account>
        <AccountType>email</AccountType>
        <Action>redirectUrl</Action>
        <RedirectUrl>https://mail.example.com/autodiscover/autodiscover.xml</RedirectUrl>
      </Account>
    </Response>
  </Autodiscover>
 ").expect("XML is not parsed successfully");
    if let ParsingResult::RedirectUrl(url) = res {
        assert_eq!(
            url,
            "https://mail.example.com/autodiscover/autodiscover.xml"
        );
    } else {
        panic!("redirecturl is not found");
    }
}

#[test]
fn test_parse_loginparam() {
    let res = parse_xml(
            "\
<?xml version=\"1.0\" encoding=\"utf-8\"?>
<Autodiscover xmlns=\"http://schemas.microsoft.com/exchange/autodiscover/responseschema/2006\">
  <Response xmlns=\"http://schemas.microsoft.com/exchange/autodiscover/outlook/responseschema/2006a\">
    <Account>
      <AccountType>email</AccountType>
      <Action>settings</Action>
      <Protocol>
        <Type>IMAP</Type>
        <Server>example.com</Server>
        <Port>993</Port>
        <SSL>on</SSL>
        <AuthRequired>on</AuthRequired>
      </Protocol>
      <Protocol>
        <Type>SMTP</Type>
        <Server>smtp.example.com</Server>
        <Port>25</Port>
        <SSL>off</SSL>
        <AuthRequired>on</AuthRequired>
      </Protocol>
    </Account>
  </Response>
</Autodiscover>",
        )
        .expect("XML is not parsed successfully");

    match res {
        ParsingResult::Protocols(protocols) => {
            assert_eq!(protocols[0].typ, "IMAP");
            assert_eq!(protocols[0].server, "example.com");
            assert_eq!(protocols[0].port, 993);
            assert_eq!(protocols[0].ssl, true);

            assert_eq!(protocols[1].typ, "SMTP");
            assert_eq!(protocols[1].server, "smtp.example.com");
            assert_eq!(protocols[1].port, 25);
            assert_eq!(protocols[1].ssl, false);
        }
        ParsingResult::RedirectUrl(_) => {
            panic!("RedirectUrl is not expected");
        }
    }
}
