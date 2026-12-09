/** Routes compiled with mdsvex (must match docModules glob). */
export const COMPILED_DOC_ROUTES = [
	'wiki/Building-and-Installation',
	'wiki/CLI-Client-Guide',
	'wiki/Coding-Style',
	'wiki/Contributing',
	'wiki/Development-and-Testing',
	'wiki/Home',
	'wiki/Releasing',
	'wiki/SDKs-and-Frontends',
	'wiki/Standards',
	'wiki/WebXDC',
	'rfc/README'
];

/** @param {string} route */
export function isCompiledDocRoute(route) {
	return COMPILED_DOC_ROUTES.includes(route);
}

/** @deprecated Use isCompiledDocRoute */
export function isPublishedDocRoute(route) {
	return isCompiledDocRoute(route);
}

/** @deprecated Use COMPILED_DOC_ROUTES */
export const PUBLISHED_DOC_ROUTES = COMPILED_DOC_ROUTES;
