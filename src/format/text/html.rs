//! # Get message as HTML.
//!
//! Use `Message.has_html()` to check if the UI shall render a
//! corresponding button and `MsgId.get_html()` to get the full message.
//!
//! Even when the original mime-message is not HTML,
//! `MsgId.get_html()` will return HTML -
//! this allows nice quoting, handling linebreaks properly etc.

use std::mem;

use anyhow::{Context as _, Result, ensure};
use base64::Engine as _;
use mailparse::ParsedContentType;
use mime::Mime;

use crate::context::Context;
use crate::headerdef::{HeaderDef, HeaderDefMap};
use crate::log::warn;
use crate::message::{Message, MsgId};
use crate::mimeparser::parse_message_id;
use crate::param::{Param::SendHtml, Params};
use crate::plaintext::PlainText;
use crate::simplify::unescape_message_footer_marks;
use crate::sql;
use crate::tools::{buf_compress, buf_decompress};

impl Message {
    /// Check if the message can be retrieved as HTML.
    /// Typically, this is the case, when the mime structure of a Message is modified,
    /// meaning that some text is cut or the original message
    /// is in HTML and `simplify()` may hide some maybe important information.
    /// The corresponding ffi-function is `dc_msg_has_html()`.
    /// To get the HTML-code of the message, use `MsgId.get_html()`.
    pub fn has_html(&self) -> bool {
        self.mime_modified || self.truncated_text.is_some()
    }

    /// Set HTML part of a message that is about to be sent.
    /// The HTML-part is written to the database before sending and
    /// used as the `text/html` part in the MIME-structure.
    ///
    /// Received HTML parts are handled differently,
    /// they are saved together with the whole MIME-structure
    /// in `mime_headers` and the HTML-part is extracted using `MsgId::get_html()`.
    /// (To underline this asynchronicity, we are using the wording "SendHtml")
    pub fn set_html(&mut self, html: Option<String>) {
        if let Some(html) = html {
            self.param.set(SendHtml, html);
            self.mime_modified = true;
        } else {
            self.param.remove(SendHtml);
            self.mime_modified = false;
        }
    }
}

/// Type defining a rough mime-type.
/// This is mainly useful on iterating
/// to decide whether a mime-part has subtypes.
enum MimeMultipartType {
    Multiple,
    Single,
    Message,
}

/// Function takes a content type from a ParsedMail structure
/// and checks and returns the rough mime-type.
fn get_mime_multipart_type(ctype: &ParsedContentType) -> MimeMultipartType {
    let mimetype = ctype.mimetype.to_lowercase();
    if mimetype.starts_with("multipart") && ctype.params.contains_key("boundary") {
        MimeMultipartType::Multiple
    } else if mimetype == "message/rfc822" {
        MimeMultipartType::Message
    } else {
        MimeMultipartType::Single
    }
}

/// HtmlMsgParser converts a mime-message to HTML.
#[derive(Debug)]
struct HtmlMsgParser {
    pub html: String,
    pub plain: Option<PlainText>,
    pub(crate) msg_html: String,
}

impl HtmlMsgParser {
    /// Function takes a raw mime-message string,
    /// searches for the main-text part
    /// and returns that as parser.html
    pub fn from_bytes<'a>(
        context: &Context,
        rawmime: &'a [u8],
    ) -> Result<(Self, mailparse::ParsedMail<'a>)> {
        let mut parser = HtmlMsgParser {
            html: "".to_string(),
            plain: None,
            msg_html: "".to_string(),
        };

        let parsedmail = mailparse::parse_mail(rawmime).context("Failed to parse mail")?;

        parser.collect_texts_recursive(context, &parsedmail)?;

        if parser.html.is_empty() {
            if let Some(plain) = &parser.plain {
                parser.html = plain.to_html();
            }
        } else {
            parser.cid_to_data_recursive(context, &parsedmail)?;
        }
        parser.html += &mem::take(&mut parser.msg_html);
        Ok((parser, parsedmail))
    }

    /// Function iterates over all mime-parts
    /// and searches for text/plain and text/html parts and saves the
    /// first one found.
    /// in the corresponding structure fields.
    ///
    /// Usually, there is at most one plain-text and one HTML-text part,
    /// multiple plain-text parts might be used for mailinglist-footers,
    /// therefore we use the first one.
    fn collect_texts_recursive<'a>(
        &'a mut self,
        context: &'a Context,
        mail: &'a mailparse::ParsedMail<'a>,
    ) -> Result<()> {
        match get_mime_multipart_type(&mail.ctype) {
            MimeMultipartType::Multiple => {
                for cur_data in &mail.subparts {
                    self.collect_texts_recursive(context, cur_data)?
                }
                Ok(())
            }
            MimeMultipartType::Message => {
                let raw = mail.get_body_raw()?;
                if raw.is_empty() {
                    return Ok(());
                }
                let (parser, mail) = HtmlMsgParser::from_bytes(context, &raw)?;
                if !parser.html.is_empty() {
                    let mut text = "\r\n\r\n".to_string();
                    for h in mail.headers {
                        let key = h.get_key();
                        if matches!(
                            key.to_lowercase().as_str(),
                            "date"
                                | "from"
                                | "sender"
                                | "reply-to"
                                | "to"
                                | "cc"
                                | "bcc"
                                | "subject"
                        ) {
                            text += &format!("{key}: {}\r\n", h.get_value());
                        }
                    }
                    text += "\r\n";
                    self.msg_html += &PlainText {
                        text,
                        flowed: false,
                        delsp: false,
                    }
                    .to_html();
                    self.msg_html += &parser.html;
                }
                Ok(())
            }
            MimeMultipartType::Single => {
                let mimetype = mail.ctype.mimetype.parse::<Mime>()?;
                if mimetype == mime::TEXT_HTML {
                    if self.html.is_empty()
                        && let Ok(decoded_data) = mail.get_body()
                    {
                        self.html = unescape_message_footer_marks(&decoded_data);
                    }
                } else if mimetype == mime::TEXT_PLAIN
                    && self.plain.is_none()
                    && let Ok(decoded_data) = mail.get_body()
                {
                    self.plain = Some(PlainText {
                        text: unescape_message_footer_marks(&decoded_data),
                        flowed: if let Some(format) = mail.ctype.params.get("format") {
                            format.as_str().eq_ignore_ascii_case("flowed")
                        } else {
                            false
                        },
                        delsp: if let Some(delsp) = mail.ctype.params.get("delsp") {
                            delsp.as_str().eq_ignore_ascii_case("yes")
                        } else {
                            false
                        },
                    });
                }
                Ok(())
            }
        }
    }

    /// Replace cid:-protocol by the data:-protocol where appropriate.
    /// This allows the final html-file to be self-contained.
    fn cid_to_data_recursive<'a>(
        &'a mut self,
        _context: &'a Context,
        mail: &'a mailparse::ParsedMail<'a>,
    ) -> Result<()> {
        if !self.html.contains("cid:") {
            return Ok(());
        }

        fn collect_cid_images<'m>(
            mail: &'m mailparse::ParsedMail<'m>,
            out: &mut std::collections::HashMap<String, &'m mailparse::ParsedMail<'m>>,
        ) -> Result<()> {
            match get_mime_multipart_type(&mail.ctype) {
                MimeMultipartType::Multiple => {
                    for cur_data in &mail.subparts {
                        collect_cid_images(cur_data, out)?;
                    }
                    Ok(())
                }
                MimeMultipartType::Message => Ok(()),
                MimeMultipartType::Single => {
                    let mimetype = mail.ctype.mimetype.parse::<Mime>()?;
                    if mimetype.type_() == mime::IMAGE
                        && let Some(cid) = mail.headers.get_header_value(HeaderDef::ContentId)
                        && let Ok(cid) = parse_message_id(&cid)
                    {
                        out.insert(cid, mail);
                    }
                    Ok(())
                }
            }
        }

        let mut cid_parts = std::collections::HashMap::new();
        collect_cid_images(mail, &mut cid_parts)?;
        if cid_parts.is_empty() {
            return Ok(());
        }

        // Single-pass static regex replacement avoids dynamic Regex compilation per image
        // and O(K^2 * S) repeated copying of previously-inlined base64 payloads.
        static IMG_CID_RE: std::sync::LazyLock<regex::Regex> = std::sync::LazyLock::new(|| {
            regex::Regex::new(r#"(<img[^>]*src[^>]*=[^>]*)(cid:([^\s"'<>]+))([^>]*>)"#).unwrap()
        });

        let mut encoded_cache: std::collections::HashMap<String, Option<String>> =
            std::collections::HashMap::new();
        let mut out = String::with_capacity(self.html.len());
        let mut last = 0usize;
        let mut replaced_any = false;

        for caps in IMG_CID_RE.captures_iter(&self.html) {
            let (Some(full), Some(prefix), Some(cid_match), Some(suffix)) =
                (caps.get(0), caps.get(1), caps.get(3), caps.get(4))
            else {
                continue;
            };
            let cid = cid_match.as_str();
            let Some(&part) = cid_parts.get(cid) else {
                continue;
            };
            let data_url = encoded_cache
                .entry(cid.to_string())
                .or_insert_with(|| mimepart_to_data_url(part).ok());
            if let Some(replacement) = data_url {
                if let Some(before) = self.html.get(last..full.start()) {
                    out.push_str(before);
                }
                out.push_str(prefix.as_str());
                out.push_str(replacement);
                out.push_str(suffix.as_str());
                last = full.end();
                replaced_any = true;
            }
        }

        if replaced_any {
            if let Some(tail) = self.html.get(last..) {
                out.push_str(tail);
            }
            self.html = out;
        }

        Ok(())
    }
}

/// Convert a mime part to a data: url as defined in [RFC 2397](https://tools.ietf.org/html/rfc2397).
fn mimepart_to_data_url(mail: &mailparse::ParsedMail<'_>) -> Result<String> {
    let data = mail.get_body_raw()?;
    let data = base64::engine::general_purpose::STANDARD.encode(data);
    Ok(format!("data:{};base64,{}", mail.ctype.mimetype, data))
}

impl MsgId {
    /// Get HTML by database message id.
    /// Returns `Some` at least if `Message.has_html()` is true.
    /// NB: we do not save raw mime unconditionally in the database to save space.
    /// The corresponding ffi-function is `dc_get_msg_html()`.
    pub async fn get_html(self, context: &Context) -> Result<Option<String>> {
        let (param, headers, compressed) = context
            .sql
            .query_row(
                "SELECT param, mime_headers, mime_compressed FROM msgs WHERE id=?",
                (self,),
                |row| {
                    let param: String = row.get(0)?;
                    let param: Params = param.parse().unwrap_or_default();
                    let headers = sql::row_get_vec(row, 1)?;
                    let compressed: bool = row.get(2)?;
                    Ok((param, headers, compressed))
                },
            )
            .await?;
        if let Some(html) = param.get(SendHtml) {
            return Ok(Some(html.to_string()));
        }
        let from_rawmime = async |rawmime: Vec<u8>| {
            if !rawmime.is_empty() {
                match HtmlMsgParser::from_bytes(context, &rawmime) {
                    Err(err) => {
                        warn!(context, "get_html: parser error: {:#}", err);
                        Ok(None)
                    }
                    Ok((parser, _)) => Ok(Some(parser.html)),
                }
            } else {
                let msg = Message::load_from_db(context, self).await?;
                if msg.truncated_text.is_some() {
                    let html = PlainText {
                        text: msg.text.clone(),
                        flowed: false,
                        delsp: false,
                    }
                    .to_html();
                    Ok(Some(html))
                } else {
                    warn!(context, "get_html: no mime for {}", self);
                    Ok(None)
                }
            }
        };

        if compressed {
            return from_rawmime(buf_decompress(&headers)?).await;
        }
        let headers2 = headers.clone();
        let compressed = match tokio::task::block_in_place(move || buf_compress(&headers2)) {
            Err(e) => {
                warn!(context, "get_mime_headers: buf_compress() failed: {}", e);
                return from_rawmime(headers).await;
            }
            Ok(o) => o,
        };
        let update = |conn: &mut rusqlite::Connection| {
            match conn.execute(
                "
UPDATE msgs SET mime_headers=?, mime_compressed=1
WHERE id=? AND mime_headers!='' AND mime_compressed=0",
                (compressed, self),
            ) {
                Ok(rows_updated) => ensure!(rows_updated <= 1),
                Err(e) => {
                    warn!(context, "get_mime_headers: UPDATE failed: {}", e);
                    return Err(e.into());
                }
            }
            Ok(())
        };
        if let Err(e) = context.sql.call_write(update).await {
            warn!(
                context,
                "get_mime_headers: failed to update mime_headers: {}", e
            );
        }
        from_rawmime(headers).await
    }
}

#[cfg(test)]
#[path = "html.spec.rs"]
mod tests;
