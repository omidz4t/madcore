use proptest::prelude::*;

use super::*;

proptest! {
    #[test]
    // proptest does not support [[:graphical:][:space:]] regex.
    fn test_simplify_plain_text_fuzzy(input in "[!-~\t \n]+") {
        let SimplifiedText {
            text,
            ..
        } = simplify(input, true);
        assert!(text.split('\n').all(|s| s != "-- "));
    }
}

#[test]
fn test_dont_remove_whole_message() {
    let input =
        "\n------\nFailed\n------\n\nUh-oh, this workflow did not succeed!\n\nlots of other text"
            .to_string();
    let SimplifiedText {
        text,
        is_forwarded,
        is_cut,
        ..
    } = simplify(input, false);
    assert_eq!(
        text,
        "------\nFailed\n------\n\nUh-oh, this workflow did not succeed!\n\nlots of other text"
    );
    assert!(!is_forwarded);
    assert!(!is_cut);
}

#[test]
fn test_chat_message() {
    let input = "Hi! How are you?\n\n---\n\nI am good.\n-- \nSent with my Delta Chat Messenger: https://delta.chat".to_string();
    let SimplifiedText {
        text,
        is_forwarded,
        is_cut,
        footer,
        ..
    } = simplify(input, true);
    assert_eq!(text, "Hi! How are you?\n\n---\n\nI am good.");
    assert!(!is_forwarded);
    assert!(!is_cut);
    assert_eq!(
        footer.unwrap(),
        "Sent with my Delta Chat Messenger: https://delta.chat"
    );
}

#[test]
fn test_simplify_trim() {
    let input = "line1\n\r\r\rline2".to_string();
    let SimplifiedText {
        text,
        is_forwarded,
        is_cut,
        ..
    } = simplify(input, false);

    assert_eq!(text, "line1\nline2");
    assert!(!is_forwarded);
    assert!(!is_cut);
}

#[test]
fn test_simplify_forwarded_message() {
    let input = "---------- Forwarded message ----------\r\nFrom: test@example.com\r\n\r\nForwarded message\r\n-- \r\nSignature goes here".to_string();
    let SimplifiedText {
        text,
        is_forwarded,
        is_cut,
        footer,
        ..
    } = simplify(input, false);

    assert_eq!(text, "Forwarded message");
    assert!(is_forwarded);
    assert!(!is_cut);
    assert_eq!(footer.unwrap(), "Signature goes here");
}

#[test]
fn test_simplify_utilities() {
    assert!(is_empty_line(" \t"));
    assert!(is_empty_line(""));
    assert!(is_empty_line(" \r"));
    assert!(!is_empty_line(" x"));
    assert!(is_plain_quote("> hello world"));
    assert!(is_plain_quote(">>"));
    assert!(!is_plain_quote("Life is pain"));
    assert!(!is_plain_quote(""));
}

#[test]
fn test_is_quoted_headline() {
    assert!(is_quoted_headline("On 2024-08-28, Bob wrote:"));
    assert!(is_quoted_headline("Am 11. November 2024 schrieb Alice:"));
    assert!(is_quoted_headline("Anonymous Longer Name a écrit:"));
    assert!(is_quoted_headline("There is not really a pattern wrote:"));
    assert!(is_quoted_headline(
        "On Mon, 3 Jan, 2022 at 8:34 PM \"Anonymous Longer Name\" <anonymous-longer-name@example.com> wrote:"
    ));
    assert!(!is_quoted_headline(
        "How are you? I just want to say that this line does not belong to the quote!"
    ));
    assert!(!is_quoted_headline(
        "No quote headline as not ending with a colon"
    ));
    assert!(!is_quoted_headline(
        "Even though this ends with a colon, \
            this is no quote-headline as just too long for most cases of date+name+address. \
            it's all heuristics only, it is expected to go wrong sometimes. there is always the 'Show full message' button:"
    ));
}

#[test]
fn test_remove_top_quote() {
    let (lines, top_quote) = remove_top_quote(&["> first", "> second"], true);
    assert!(lines.is_empty());
    assert_eq!(top_quote.unwrap(), "first\nsecond");

    let (lines, top_quote) = remove_top_quote(&["> first", "> second", "not a quote"], true);
    assert_eq!(lines, &["not a quote"]);
    assert_eq!(top_quote.unwrap(), "first\nsecond");

    let (lines, top_quote) = remove_top_quote(&["not a quote", "> first", "> second"], true);
    assert_eq!(lines, &["not a quote", "> first", "> second"]);
    assert!(top_quote.is_none());

    let (lines, top_quote) = remove_top_quote(
        &["On 2024-08-28, Bob wrote:", "> quote", "not a quote"],
        false,
    );
    assert_eq!(lines, &["not a quote"]);
    assert_eq!(top_quote.unwrap(), "quote");

    let (lines, top_quote) = remove_top_quote(
        &["On 2024-08-28, Bob wrote:", "> quote", "not a quote"],
        true,
    );
    assert_eq!(
        lines,
        &["On 2024-08-28, Bob wrote:", "> quote", "not a quote"]
    );
    assert!(top_quote.is_none());
}

#[test]
fn test_escape_unescape_message_footer_marks() {
    let original = "-- \n-- text -- in line";
    let esc = escape_message_footer_marks(original);
    assert_eq!(esc, "-\u{200B}- \n-\u{200B}- text -- in line");
    let unesc = unescape_message_footer_marks(&esc);
    assert_eq!(unesc, original);
}

#[test]
fn test_escape_unescape_message_footer_marks_crlf() {
    let original = "-- \r\n-- text";
    let esc = escape_message_footer_marks(original);
    assert_eq!(esc, "-\u{200B}- \r\n-\u{200B}- text");
    let unesc = unescape_message_footer_marks(&esc);
    assert_eq!(unesc, original);
}

#[test]
fn test_remove_message_footer() {
    let input = "text\n--\nno footer".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input, true);
    assert_eq!(text, "text\n--\nno footer");
    assert_eq!(footer, None);
    assert!(!is_cut);

    let input = "text\n\n--\n\nno footer".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input, true);
    assert_eq!(text, "text\n\n--\n\nno footer");
    assert_eq!(footer, None);
    assert!(!is_cut);

    let input = "text\n\n-- no footer\n\n".to_string();
    let SimplifiedText { text, footer, .. } = simplify(input, true);
    assert_eq!(text, "text\n\n-- no footer");
    assert_eq!(footer, None);

    let input = "text\n\n--\nno footer\n-- \nfooter".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input, true);
    assert_eq!(text, "text\n\n--\nno footer");
    assert!(!is_cut);
    assert_eq!(footer.unwrap(), "footer");

    let input = "text\n\n-- \ntreated as footer when unescaped".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input.clone(), true);
    assert_eq!(text, "text"); // see remove_message_footer() for some explanations
    assert!(!is_cut);
    assert_eq!(footer.unwrap(), "treated as footer when unescaped");
    let escaped = escape_message_footer_marks(&input);
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(escaped, true);
    assert_eq!(text, "text\n\n-- \ntreated as footer when unescaped");
    assert!(!is_cut);
    assert_eq!(footer, None);

    // Nonstandard footer sent by <https://siju.es/>
    let input = "Message text here\n---Desde mi teléfono con SIJÚ\n\nQuote here".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input.clone(), false);
    assert_eq!(text, "Message text here [...]");
    assert!(is_cut);
    assert_eq!(footer, None);
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input.clone(), true);
    assert_eq!(text, input);
    assert!(!is_cut);
    assert_eq!(footer, None);

    let input = "-- \ntreated as footer when unescaped".to_string();
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(input.clone(), true);
    assert_eq!(text, ""); // see remove_message_footer() for some explanations
    assert!(!is_cut);
    assert_eq!(footer.unwrap(), "treated as footer when unescaped");

    let escaped = escape_message_footer_marks(&input);
    let SimplifiedText {
        text,
        is_cut,
        footer,
        ..
    } = simplify(escaped, true);
    assert_eq!(text, "-- \ntreated as footer when unescaped");
    assert!(!is_cut);
    assert_eq!(footer, None);
}
