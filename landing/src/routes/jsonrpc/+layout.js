import api from '$lib/assets/jsonrpc-api.json';
import { buildMethodSearchIndex, buildTypeSearchIndex } from '$lib/jsonrpc/api.js';

export const prerender = true;

export function load() {
	return {
		api,
		methodSearchIndex: buildMethodSearchIndex(api),
		typeSearchIndex: buildTypeSearchIndex(api)
	};
}
