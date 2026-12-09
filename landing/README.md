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
