/** @type {Record<string, () => Promise<{ default: import('svelte').Component }>>} */
export const docLoaders = import.meta.glob([
	'/src/lib/content/docs/wiki/Home.md',
	'/src/lib/content/docs/wiki/Building-and-Installation.md',
	'/src/lib/content/docs/wiki/CLI-Client-Guide.md',
	'/src/lib/content/docs/wiki/Coding-Style.md',
	'/src/lib/content/docs/wiki/Contributing.md',
	'/src/lib/content/docs/wiki/Development-and-Testing.md',
	'/src/lib/content/docs/wiki/Releasing.md',
	'/src/lib/content/docs/wiki/SDKs-and-Frontends.md',
	'/src/lib/content/docs/wiki/Standards.md',
	'/src/lib/content/docs/wiki/WebXDC.md',
	'/src/lib/content/docs/rfc/README.md'
]);

/** @param {string} key */
export function routeFromLoaderKey(key) {
	return key
		.replace(/^\/src\/lib\/content\/docs\//, '')
		.replace(/\.md$/, '');
}

/** @param {string} route */
export async function loadDocModule(route) {
	const suffix = `/${route}.md`;
	const entry = Object.entries(docLoaders).find(([key]) => key.endsWith(suffix));

	if (!entry) {
		return null;
	}

	return entry[1]();
}
