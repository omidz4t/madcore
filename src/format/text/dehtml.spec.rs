use super::*;

#[test]
fn test_dehtml() {
    let cases = vec![
        (
            "<a href='https://example.com'> Foo </a>",
            "[ Foo ](https://example.com)",
        ),
        ("<b> bar </b>", "* bar *"),
        ("<i>foo</i>", "_foo_"),
        ("<b> bar <i> foo", "* bar _ foo"),
        ("&amp; bar", "& bar"),
        // Despite missing ', this should be shown:
        ("<a href='/foo.png>Hi</a> ", "Hi"),
        ("No link: <a href='https://get.delta.chat/'/>", "No link:"),
        (
            "No link: <a href='https://get.delta.chat/'></a>",
            "No link:",
        ),
        ("<!doctype html>\n<b>fat text</b>", "*fat text*"),
        // Invalid html (at least DC should show the text if the html is invalid):
        ("<!some invalid html code>\n<b>some text</b>", "some text"),
    ];
    for (input, output) in cases {
        assert_eq!(dehtml(input).unwrap().text, output);
    }
    let none_cases = vec!["<html> </html>", ""];
    for input in none_cases {
        assert_eq!(dehtml(input), None);
    }
}

#[test]
fn test_dehtml_parse_br() {
    let html = "line1<br>line2";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "line1\nline2");

    let html = "line1<br> line2";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "line1\nline2");

    let html = "line1  <br><br> line2";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "line1\n\nline2");

    let html = "\r\r\nline1<br>\r\n\r\n\r\rline2<br/>line3\n\r";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "line1\nline2\nline3");
}

#[test]
fn test_dehtml_parse_span() {
    assert_eq!(dehtml("<span>Foo</span>bar").unwrap().text, "Foobar");
    assert_eq!(dehtml("<span>Foo</span> bar").unwrap().text, "Foo bar");
    assert_eq!(dehtml("<span>Foo </span>bar").unwrap().text, "Foo bar");
    assert_eq!(dehtml("<span>Foo</span>\nbar").unwrap().text, "Foo bar");
    assert_eq!(dehtml("\n<span>Foo</span> bar").unwrap().text, "Foo bar");
    assert_eq!(dehtml("<span>Foo</span>\n\nbar").unwrap().text, "Foo bar");
    assert_eq!(dehtml("Foo\n<span>bar</span>").unwrap().text, "Foo bar");
    assert_eq!(dehtml("Foo<span>\nbar</span>").unwrap().text, "Foo bar");
}

#[test]
fn test_dehtml_parse_p() {
    let html = "<p>Foo</p><p>Bar</p>";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "Foo\n\nBar");

    let html = "<p>Foo<p>Bar";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "Foo\n\nBar");

    let html = "<p>Foo</p><p>Bar<p>Baz";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "Foo\n\nBar\n\nBaz");
}

#[test]
fn test_dehtml_parse_href() {
    let html = "<a href=url>text</a>";
    let plain = dehtml(html).unwrap().text;

    assert_eq!(plain, "[text](url)");
}

#[test]
fn test_dehtml_case_sensitive_link() {
    let html = "<html><A HrEf=\"https://foo.bar/Data\">case in URLs matter</A></html>";
    let plain = dehtml(html).unwrap().text;
    assert_eq!(plain, "[case in URLs matter](https://foo.bar/Data)");
}

#[test]
fn test_dehtml_bold_text() {
    let html = "<!DOCTYPE name [<!DOCTYPE ...>]><!-- comment -->text <b><?php echo ... ?>bold</b><![CDATA[<>]]>";
    let plain = dehtml(html).unwrap().text;

    assert_eq!(plain, "text *bold*<>");
}

#[test]
fn test_dehtml_html_encoded() {
    let html = "&lt;&gt;&quot;&apos;&amp; &auml;&Auml;&ouml;&Ouml;&uuml;&Uuml;&szlig; foo&AElig;&ccedil;&Ccedil; &diams;&lrm;&rlm;&zwnj;&noent;&zwj;";

    let plain = dehtml(html).unwrap().text;

    assert_eq!(
        plain,
        "<>\"\'& äÄöÖüÜß fooÆçÇ \u{2666}\u{200e}\u{200f}\u{200c}&noent;\u{200d}"
    );
}

#[test]
fn test_unclosed_tags() {
    let input = r##"
        <!DOCTYPE HTML PUBLIC '-//W3C//DTD HTML 4.01 Transitional//EN'
        'http://www.w3.org/TR/html4/loose.dtd'>
        <html>
        <head>
        <title>Hi</title>
        <meta http-equiv='Content-Type' content='text/html; charset=iso-8859-1'>						
        </head>
        <body>
        lots of text
        </body>
        </html>
        "##;
    let txt = dehtml(input).unwrap();
    assert_eq!(txt.text.trim(), "lots of text");
}

#[test]
fn test_pre_tag() {
    let input = "<html><pre>\ntwo\nlines\n</pre></html>";
    let txt = dehtml(input).unwrap();
    assert_eq!(txt.text.trim(), "two\nlines");
}

#[tokio::test(flavor = "multi_thread", worker_threads = 2)]
async fn test_quote_div() {
    let input = include_str!("../../../assets/test-data/message/gmx-quote-body.eml");
    let dehtml = dehtml(input).unwrap();
    let SimplifiedText {
        text,
        is_forwarded,
        is_cut,
        top_quote,
        footer,
    } = dehtml;
    assert_eq!(text, "Test");
    assert_eq!(is_forwarded, false);
    assert_eq!(is_cut, false);
    assert_eq!(top_quote.as_deref(), Some("test"));
    assert_eq!(footer, None);
}

#[test]
fn test_spaces() {
    let input = include_str!("../../../assets/test-data/spaces.html");
    let txt = dehtml(input).unwrap();
    assert_eq!(
        txt.text,
        "Welcome back to Strolling!\n\nHey there,\n\nWelcome back! Use this link to securely sign in to your Strolling account:\n\nSign in to Strolling\n\nFor your security, the link will expire in 24 hours time.\n\nSee you soon!\n\nYou can also copy & paste this URL into your browser:\n\nhttps://strolling.rosano.ca/members/?token=XXX&action=signin&r=https%3A%2F%2Fstrolling.rosano.ca%2F\n\nIf you did not make this request, you can safely ignore this email.\n\nThis message was sent from [strolling.rosano.ca](https://strolling.rosano.ca/) to [alice@example.org](mailto:alice@example.org)"
    );
}
