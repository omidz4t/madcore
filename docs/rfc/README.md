# RFC Reference Library (madcore)

Plain-text copies of all IETF RFCs referenced across the `madcore` codebase (`src/`, `crates/`, `docs/`, `sdk/`).
Use these for offline reference and implementation work; canonical specs remain on the IETF site.
For `madcore`'s own XEP-style protocol specifications profiling these RFCs, see [Delta Chat Protocol Specifications (`docs/specs/`)](../specs/README.md).

**Regenerate / update:** `./tools/scripts/rfc/download-rfcs.sh` (downloads RFCs and refreshes [rfcs.yml](rfcs.yml)).

**File mapping:** [rfcs.yml](rfcs.yml) lists every file and line number in `madcore` referencing each RFC.

**Canonical index:** [IETF Datatracker](https://datatracker.ietf.org/)

## Inventory

| RFC | Title | Local File |
|-----|-------|------------|
| [724](https://datatracker.ietf.org/doc/html/rfc724) | Proposed Official Standard for the Format of ARPA Network Messages | [rfc724.txt](drafts/rfc724.txt) |
| [822](https://datatracker.ietf.org/doc/html/rfc822) | Standard for the Format of ARPA Internet Text Messages | [rfc822.txt](drafts/rfc822.txt) |
| [1341](https://datatracker.ietf.org/doc/html/rfc1341) | MIME (Multipurpose Internet Mail Extensions): Mechanisms for Specifying and Describing the Format of Internet Message Bodies | [rfc1341.txt](drafts/rfc1341.txt) |
| [1847](https://datatracker.ietf.org/doc/html/rfc1847) | Security Multiparts for MIME: Multipart/Signed and Multipart/Encrypted | [rfc1847.txt](drafts/rfc1847.txt) |
| [1928](https://datatracker.ietf.org/doc/html/rfc1928) | SOCKS Protocol Version 5 | [rfc1928.txt](drafts/rfc1928.txt) |
| [2045](https://datatracker.ietf.org/doc/html/rfc2045) | Multipurpose Internet Mail Extensions (MIME) Part One: Format of Internet Message Bodies | [rfc2045.txt](drafts/rfc2045.txt) |
| [2046](https://datatracker.ietf.org/doc/html/rfc2046) | Multipurpose Internet Mail Extensions (MIME) Part Two: Media Types | [rfc2046.txt](drafts/rfc2046.txt) |
| [2047](https://datatracker.ietf.org/doc/html/rfc2047) | MIME (Multipurpose Internet Mail Extensions) Part Three: Message Header Extensions for Non-ASCII Text | [rfc2047.txt](drafts/rfc2047.txt) |
| [2087](https://datatracker.ietf.org/doc/html/rfc2087) | IMAP4 QUOTA extension | [rfc2087.txt](drafts/rfc2087.txt) |
| [2119](https://datatracker.ietf.org/doc/html/rfc2119) | Key words for use in RFCs to Indicate Requirement Levels | [rfc2119.txt](drafts/rfc2119.txt) |
| [2177](https://datatracker.ietf.org/doc/html/rfc2177) | IMAP4 IDLE command | [rfc2177.txt](drafts/rfc2177.txt) |
| [2183](https://datatracker.ietf.org/doc/html/rfc2183) | Communicating Presentation Information in Internet Messages: The Content-Disposition Header Field | [rfc2183.txt](drafts/rfc2183.txt) |
| [2231](https://datatracker.ietf.org/doc/html/rfc2231) | MIME Parameter Value and Encoded Word Extensions: Character Sets, Languages, and Continuations | [rfc2231.txt](drafts/rfc2231.txt) |
| [2369](https://datatracker.ietf.org/doc/html/rfc2369) | The Use of URLs as Meta-Syntax for Core Mail List Commands and their Transport through Message Header Fields | [rfc2369.txt](drafts/rfc2369.txt) |
| [2387](https://datatracker.ietf.org/doc/html/rfc2387) | The MIME Multipart/Related Content-type | [rfc2387.txt](drafts/rfc2387.txt) |
| [2397](https://datatracker.ietf.org/doc/html/rfc2397) | The "data" URL scheme | [rfc2397.txt](drafts/rfc2397.txt) |
| [2646](https://datatracker.ietf.org/doc/html/rfc2646) | The Text/Plain Format Parameter | [rfc2646.txt](drafts/rfc2646.txt) |
| [2683](https://datatracker.ietf.org/doc/html/rfc2683) | IMAP4 Implementation Recommendations | [rfc2683.txt](drafts/rfc2683.txt) |
| [2821](https://datatracker.ietf.org/doc/html/rfc2821) | Simple Mail Transfer Protocol | [rfc2821.txt](drafts/rfc2821.txt) |
| [2822](https://datatracker.ietf.org/doc/html/rfc2822) | Internet Message Format | [rfc2822.txt](drafts/rfc2822.txt) |
| [2919](https://datatracker.ietf.org/doc/html/rfc2919) | List-Id: A Structured Field and Namespace for the Identification of Mailing Lists | [rfc2919.txt](drafts/rfc2919.txt) |
| [2971](https://datatracker.ietf.org/doc/html/rfc2971) | IMAP4 ID extension | [rfc2971.txt](drafts/rfc2971.txt) |
| [3156](https://datatracker.ietf.org/doc/html/rfc3156) | MIME Security with OpenPGP | [rfc3156.txt](drafts/rfc3156.txt) |
| [3264](https://datatracker.ietf.org/doc/html/rfc3264) | An Offer/Answer Model with the Session Description Protocol (SDP) | [rfc3264.txt](drafts/rfc3264.txt) |
| [3461](https://datatracker.ietf.org/doc/html/rfc3461) | Simple Mail Transfer Protocol (SMTP) Service Extension for Delivery Status Notifications (DSNs) | [rfc3461.txt](drafts/rfc3461.txt) |
| [3463](https://datatracker.ietf.org/doc/html/rfc3463) | Enhanced Mail System Status Codes | [rfc3463.txt](drafts/rfc3463.txt) |
| [3464](https://datatracker.ietf.org/doc/html/rfc3464) | An Extensible Message Format for Delivery Status Notifications | [rfc3464.txt](drafts/rfc3464.txt) |
| [3501](https://datatracker.ietf.org/doc/html/rfc3501) | INTERNET MESSAGE ACCESS PROTOCOL - VERSION 4rev1 | [rfc3501.txt](drafts/rfc3501.txt) |
| [3503](https://datatracker.ietf.org/doc/html/rfc3503) | Message Disposition Notification (MDN) profile for Internet Message Access Protocol (IMAP) | [rfc3503.txt](drafts/rfc3503.txt) |
| [3676](https://datatracker.ietf.org/doc/html/rfc3676) | The Text/Plain Format and DelSp Parameters | [rfc3676.txt](drafts/rfc3676.txt) |
| [3834](https://datatracker.ietf.org/doc/html/rfc3834) | Recommendations for Automatic Responses to Electronic Mail | [rfc3834.txt](drafts/rfc3834.txt) |
| [4648](https://datatracker.ietf.org/doc/html/rfc4648) | The Base16, Base32, and Base64 Data Encodings | [rfc4648.txt](drafts/rfc4648.txt) |
| [4880](https://datatracker.ietf.org/doc/html/rfc4880) | OpenPGP Message Format | [rfc4880.txt](drafts/rfc4880.txt) |
| [4978](https://datatracker.ietf.org/doc/html/rfc4978) | The IMAP COMPRESS Extension | [rfc4978.txt](drafts/rfc4978.txt) |
| [5077](https://datatracker.ietf.org/doc/html/rfc5077) | Transport Layer Security (TLS) Session Resumption without Server-Side State | [rfc5077.txt](drafts/rfc5077.txt) |
| [5092](https://datatracker.ietf.org/doc/html/rfc5092) | IMAP URL Scheme | [rfc5092.txt](drafts/rfc5092.txt) |
| [5234](https://datatracker.ietf.org/doc/html/rfc5234) | Augmented BNF for Syntax Specifications: ABNF | [rfc5234.txt](drafts/rfc5234.txt) |
| [5246](https://datatracker.ietf.org/doc/html/rfc5246) | The Transport Layer Security (TLS) Protocol Version 1.2 | [rfc5246.txt](drafts/rfc5246.txt) |
| [5321](https://datatracker.ietf.org/doc/html/rfc5321) | Simple Mail Transfer Protocol | [rfc5321.txt](drafts/rfc5321.txt) |
| [5322](https://datatracker.ietf.org/doc/html/rfc5322) | Internet Message Format | [rfc5322.txt](drafts/rfc5322.txt) |
| [5464](https://datatracker.ietf.org/doc/html/rfc5464) | The IMAP METADATA Extension | [rfc5464.txt](drafts/rfc5464.txt) |
| [5891](https://datatracker.ietf.org/doc/html/rfc5891) | Internationalized Domain Names in Applications (IDNA): Protocol | [rfc5891.txt](drafts/rfc5891.txt) |
| [6047](https://datatracker.ietf.org/doc/html/rfc6047) | iCalendar Message-Based Interoperability Protocol (iMIP) | [rfc6047.txt](drafts/rfc6047.txt) |
| [6154](https://datatracker.ietf.org/doc/html/rfc6154) | IMAP LIST Extension for Special-Use Mailboxes | [rfc6154.txt](drafts/rfc6154.txt) |
| [6350](https://datatracker.ietf.org/doc/html/rfc6350) | vCard Format Specification | [rfc6350.txt](drafts/rfc6350.txt) |
| [6522](https://datatracker.ietf.org/doc/html/rfc6522) | The Multipart/Report Media Type for the Reporting of Mail System Administrative Messages | [rfc6522.txt](drafts/rfc6522.txt) |
| [6533](https://datatracker.ietf.org/doc/html/rfc6533) | Internationalized Delivery Status and Disposition Notifications | [rfc6533.txt](drafts/rfc6533.txt) |
| [6749](https://datatracker.ietf.org/doc/html/rfc6749) | The OAuth 2.0 Authorization Framework | [rfc6749.txt](drafts/rfc6749.txt) |
| [7162](https://datatracker.ietf.org/doc/html/rfc7162) | IMAP Extensions: Quick Flag Changes Resynchronization (CONDSTORE) and Quick Mailbox Resynchronization (QRESYNC) | [rfc7162.txt](drafts/rfc7162.txt) |
| [7230](https://datatracker.ietf.org/doc/html/rfc7230) | Hypertext Transfer Protocol (HTTP/1.1): Message Syntax and Routing | [rfc7230.txt](drafts/rfc7230.txt) |
| [7231](https://datatracker.ietf.org/doc/html/rfc7231) | Hypertext Transfer Protocol (HTTP/1.1): Semantics and Content | [rfc7231.txt](drafts/rfc7231.txt) |
| [7469](https://datatracker.ietf.org/doc/html/rfc7469) | Public Key Pinning Extension for HTTP | [rfc7469.txt](drafts/rfc7469.txt) |
| [8098](https://datatracker.ietf.org/doc/html/rfc8098) | Message Disposition Notification | [rfc8098.txt](drafts/rfc8098.txt) |
| [8174](https://datatracker.ietf.org/doc/html/rfc8174) | Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words | [rfc8174.txt](drafts/rfc8174.txt) |
| [8446](https://datatracker.ietf.org/doc/html/rfc8446) | The Transport Layer Security (TLS) Protocol Version 1.3 | [rfc8446.txt](drafts/rfc8446.txt) |
| [8601](https://datatracker.ietf.org/doc/html/rfc8601) | Message Header Field for Indicating Message Authentication Status | [rfc8601.txt](drafts/rfc8601.txt) |
| [8879](https://datatracker.ietf.org/doc/html/rfc8879) | TLS Certificate Compression | [rfc8879.txt](drafts/rfc8879.txt) |
| [9078](https://datatracker.ietf.org/doc/html/rfc9078) | Internet Engineering Task Force (IETF) D. Crocker Request for Comments: 9078 Brandenburg InternetWorking Category: Experimental R. Signes ISSN: 2070-1721 Fastmail N. Freed Oracle August 2021 | [rfc9078.txt](drafts/rfc9078.txt) |
| [9143](https://datatracker.ietf.org/doc/html/rfc9143) | Internet Engineering Task Force (IETF) C. Holmberg Request for Comments: 9143 Ericsson Obsoletes: 8843 H. Alvestrand Updates: 3264, 5888, 7941 Google Category: Standards Track C. Jennings ISSN: 2070-1721 Cisco February 2022 | [rfc9143.txt](drafts/rfc9143.txt) |
| [9580](https://datatracker.ietf.org/doc/html/rfc9580) | Internet Engineering Task Force (IETF) P. Wouters, Ed. Request for Comments: 9580 Aiven Obsoletes: 4880, 5581, 6637 D. Huigens Category: Standards Track Proton AG ISSN: 2070-1721 J. Winter Sequoia PGP Y. Niibe FSIJ July 2024 | [rfc9580.txt](drafts/rfc9580.txt) |
| [9787](https://datatracker.ietf.org/doc/html/rfc9787) | Internet Engineering Task Force (IETF) D. K. Gillmor, Ed. Request for Comments: 9787 ACLU Category: Informational A. Melnikov, Ed. ISSN: 2070-1721 Isode Ltd B. Hoeneisen, Ed. pEp Project August 2025 | [rfc9787.txt](drafts/rfc9787.txt) |
| [9788](https://datatracker.ietf.org/doc/html/rfc9788) | Internet Engineering Task Force (IETF) D. K. Gillmor Request for Comments: 9788 American Civil Liberties Union Updates: 8551 B. Hoeneisen Category: Standards Track pEp Project ISSN: 2070-1721 A. Melnikov Isode Ltd August 2025 | [rfc9788.txt](drafts/rfc9788.txt) |
