import { error } from '@sveltejs/kit';
import api from '$lib/assets/jsonrpc-api.json';
import { typeByName } from '$lib/jsonrpc/api.js';

export const prerender = true;

export function entries() {
	return api.types.map((type) => ({ name: type.name }));
}

export function load({ params }) {
	const type = typeByName(api).get(params.name);
	if (!type) {
		error(404, `Unknown JSON-RPC type: ${params.name}`);
	}

	const summary = type.doc[0] || `Madcore JSON-RPC ${type.kind} ${type.name}.`;

	return {
		type,
		title: `${type.name} · JSON-RPC API · Madcore`,
		description: summary,
		canonical: `/jsonrpc/type/${encodeURIComponent(type.name)}`
	};
}
