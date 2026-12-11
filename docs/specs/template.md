---
id: DCP-XXXX
shortname: example-protocol
title: Example Protocol Specification
category: messaging
type: Standards Track
status: Experimental
version: 0.1.0
created: YYYY-MM-DD
updated: YYYY-MM-DD
authors:
  - madcore Contributors
depends_on:
  - DCP-0001
  - DCP-0009
  - RFC 2119
  - RFC 8174
supersedes: []
superseded_by: []
external_specs: []
headers: []
media_types: []
uri_schemes: []
imap_metadata: []
core_modules: []
---

# DCP-XXXX: Example Protocol Specification

> **Abstract:** One-to-three sentence technical summary of the protocol, wire format,
> or profile defined by this specification.

> [!NOTE]
> **Status: Experimental (Standards Track) — Version 0.1.0**
> This specification is experimental and subject to change prior to advancing
> to Draft or Stable.

| Field | Value |
| :--- | :--- |
| **Series / ID** | `DCP-XXXX` |
| **Short Name** | `example-protocol` |
| **Category** | `messaging` |
| **Type / Status** | Standards Track / Experimental |
| **Version / Updated** | `0.1.0` / `YYYY-MM-DD` |
| **Dependencies** | DCP-0001, DCP-0009, RFC 2119, RFC 8174 |
| **Core Modules** | *(list implementing `src/` modules)* |

---

## 1. Introduction

Explain the problem solved, protocol context within Delta Chat / `madcore`, and
relationship to base IETF RFCs and other DCP specifications.

## 2. Requirements

- **R1:** Primary functional requirement.
- **R2:** Security or interoperability requirement.
- **Non-Goal:** Explicitly state what is out of scope.

## 3. Terminology & Conformance

The key words `MUST`, `MUST NOT`, `REQUIRED`, `SHALL`, `SHALL NOT`, `SHOULD`,
`SHOULD NOT`, `RECOMMENDED`, `NOT RECOMMENDED`, `MAY`, and `OPTIONAL` in this
document are to be interpreted as described in BCP 14 ([RFC 2119](../rfc/drafts/rfc2119.txt),
[RFC 8174](../rfc/drafts/rfc8174.txt)) when, and only when, they appear in all
capitals, as shown here.

- **Term:** Concise definition used throughout this specification.

## 4. Protocol Specification & Use Cases

### 4.1 Overview & Actors

Describe the participating actors (e.g., Alice, Bob, Relay) and high-level message flow.

### 4.2 Wire Format & Examples

**Example 1: Canonical wire message**

```text
From: alice@example.org
To: bob@example.org
Chat-Version: 1.0
```

## 5. Grammar & State Machine

Formal ABNF (RFC 5234), JSON/XML schemas, and state transition rules.

## 6. Business Rules & Edge Cases

Concrete rules for malformed inputs, replays, ordering/effective-date conflicts,
missing fields, and multi-device interactions.

## 7. Madcore Profile & Divergences

Document any intentional `madcore`-specific constraints or divergences from
upstream `chatmail/core` or external standards.

## 8. Security & Privacy Considerations

Threat model, confidentiality, authenticity/spoofing prevention, downgrade and
replay resistance, metadata leakage, and resource/DoS bounds.

## 9. Interoperability & Backwards Compatibility

Behavior when interacting with older Delta Chat clients or standard MUAs.

## 10. Registry Considerations

Enumerate every wire header, media type, URI scheme, or IMAP METADATA key
allocated or profiled by this specification (cross-referenced in `DCP-0002`).

## 11. Conformance & Test Vectors

| Requirement | Level | Verification / Core Test |
| :--- | :--- | :--- |
| Requirement description | `MUST` | `src/.../*.spec.rs` |

---

## Appendices

### Appendix A: Document Information

| Property | Value |
| :--- | :--- |
| **Series** | Delta Chat Protocol (DCP) |
| **Number** | `DCP-XXXX` |
| **Short Name** | `example-protocol` |
| **Publisher** | `madcore` Specification Library |
| **Type** | Standards Track |
| **Status** | Experimental |
| **Version** | `0.1.0` |
| **Created** | `YYYY-MM-DD` |
| **Last Updated** | `YYYY-MM-DD` |
| **Dependencies** | DCP-0001, DCP-0009, RFC 2119, RFC 8174 |
| **Supersedes** | None |
| **Superseded By** | None |

### Appendix B: Author Information

- **madcore Contributors** — Protocol documentation audited against `madcore` Rust core.

### Appendix C: Legal Notices

This specification is part of the `madcore` repository and licensed under the same
open-source terms as the repository (MPL-2.0).

### Appendix D: References

**Normative References**
- **RFC 2119** — *Key words for use in RFCs to Indicate Requirement Levels*
- **RFC 8174** — *Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words*

**Informative References**
- None.

### Appendix E: Revision History

| Version | Date | Author | Summary |
| :--- | :--- | :--- | :--- |
| `0.1.0` | `YYYY-MM-DD` | madcore Contributors | Initial specification. |
