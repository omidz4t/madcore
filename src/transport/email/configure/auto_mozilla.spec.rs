use super::*;

#[test]
fn test_parse_outlook_autoconfig() {
    let xml_raw = include_str!("../../../../assets/test-data/autoconfig/outlook.com.xml");
    let res = parse_serverparams("example@outlook.com", xml_raw).expect("XML parsing failed");
    assert_eq!(res[0].protocol, Protocol::Imap);
    assert_eq!(res[0].hostname, "outlook.office365.com");
    assert_eq!(res[0].port, 993);
    assert_eq!(res[1].protocol, Protocol::Smtp);
    assert_eq!(res[1].hostname, "smtp.office365.com");
    assert_eq!(res[1].port, 587);
}

#[test]
fn test_parse_lakenet_autoconfig() {
    let xml_raw = include_str!("../../../../assets/test-data/autoconfig/lakenet.ch.xml");
    let res = parse_xml_with_address("example@lakenet.ch", xml_raw).expect("XML parsing failed");

    assert_eq!(res.incoming_servers.len(), 4);

    assert_eq!(res.incoming_servers[0].typ, "imap");
    assert_eq!(res.incoming_servers[0].hostname, "mail.lakenet.ch");
    assert_eq!(res.incoming_servers[0].port, 993);
    assert_eq!(res.incoming_servers[0].sockettype, Socket::Ssl);
    assert_eq!(res.incoming_servers[0].username, "example@lakenet.ch");

    assert_eq!(res.incoming_servers[1].typ, "imap");
    assert_eq!(res.incoming_servers[1].hostname, "mail.lakenet.ch");
    assert_eq!(res.incoming_servers[1].port, 143);
    assert_eq!(res.incoming_servers[1].sockettype, Socket::Starttls);
    assert_eq!(res.incoming_servers[1].username, "example@lakenet.ch");

    assert_eq!(res.incoming_servers[2].typ, "pop3");
    assert_eq!(res.incoming_servers[2].hostname, "mail.lakenet.ch");
    assert_eq!(res.incoming_servers[2].port, 995);
    assert_eq!(res.incoming_servers[2].sockettype, Socket::Ssl);
    assert_eq!(res.incoming_servers[2].username, "example@lakenet.ch");

    assert_eq!(res.incoming_servers[3].typ, "pop3");
    assert_eq!(res.incoming_servers[3].hostname, "mail.lakenet.ch");
    assert_eq!(res.incoming_servers[3].port, 110);
    assert_eq!(res.incoming_servers[3].sockettype, Socket::Starttls);
    assert_eq!(res.incoming_servers[3].username, "example@lakenet.ch");

    assert_eq!(res.outgoing_servers.len(), 1);

    assert_eq!(res.outgoing_servers[0].typ, "smtp");
    assert_eq!(res.outgoing_servers[0].hostname, "mail.lakenet.ch");
    assert_eq!(res.outgoing_servers[0].port, 587);
    assert_eq!(res.outgoing_servers[0].sockettype, Socket::Starttls);
    assert_eq!(res.outgoing_servers[0].username, "example@lakenet.ch");
}
