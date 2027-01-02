import { error } from '@sveltejs/kit';
import api from '$lib/assets/jsonrpc-api.json';
import { methodByName } from '$lib/jsonrpc/api.js';

export const prerender = true;

export function entries() {
	return api.functions.map((fn) => ({ name: fn.name }));
}

export function load({ params }) {
	const method = methodByName(api).get(params.name);
	if (!method) {
		error(404, `Unknown JSON-RPC method: ${params.name}`);
	}

	const summary = method.doc[0] || `Madcore JSON-RPC method ${method.name}.`;

	return {
		method,
		methodNames: api.functions.map((fn) => fn.name),
		typeNames: api.types.map((t) => t.name),
		title: `${method.name} · JSON-RPC API · Madcore`,
		description: summary,
		canonical: `/jsonrpc/method/${encodeURIComponent(method.name)}`
	};
}
