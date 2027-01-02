import { collectionJsonLd } from '$lib/structuredData.js';

export const prerender = true;

const description =
	'Interactive JSON-RPC 2.0 API reference generated directly from Madcore crates/deltachat-jsonrpc, with live parameter playground and Rust type definitions.';

export function load() {
	return {
		title: 'JSON-RPC API · Madcore',
		description,
		canonical: '/jsonrpc',
		jsonLd: collectionJsonLd({
			title: 'Madcore JSON-RPC API',
			href: '/jsonrpc',
			description
		})
	};
}
