# Madcore Landing

Static landing page and documentation portal for **Madcore**, built with SvelteKit (`@sveltejs/adapter-static`) and `mdsvex`.

## Developing

```sh
bun install
bun run dev
```

## Testing

```sh
bun run test
```

## Building

```sh
# Local root build
bun run build

# GitHub Pages subpath build (https://omidz4t.github.io/madcore/)
BASE_PATH=/madcore bun run build
```

Preview the production build locally with `bun run preview`.

## Mentioning DCP Specs & RFCs in Markdown

Blog posts, documentation pages, and release notes automatically turn protocol mentions into clickable chips with interactive hover preview cards (populated from `docs/specs/specs.yml` and `docs/rfc/rfcs.yml`):

- **Auto-linked mentions (zero boilerplate):** Write `DCP-0006`, `` `DCP-0006` ``, `` `DCP-0003 §4.5` ``, `RFC 9580`, or `` `RFC 9580` `` in prose or tables. Local offline RFCs link to `/docs/rfc/drafts/rfcNNNN`; external RFCs link to IETF Datatracker.
- **Custom link labels:** Use the `dcp:` or `rfc:` shorthand schemes, e.g. `[SecureJoin handshake](dcp:0006#section)` or `[OpenPGP spec](rfc:9580)`.
- **Standard relative links:** Existing links like `[DCP-0001](dcp-0001.md)` or `[RFC 2119](../rfc/drafts/rfc2119.txt)` also receive the hover preview card automatically.
