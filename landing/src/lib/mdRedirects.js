/** Short aliases and .md filenames mapped to canonical doc routes. */
/** @type {Record<string, string>} */
export const MD_REDIRECTS = {
	'Home.md': '/docs',
	'README.md': '/docs',
	'Building-and-Installation.md': '/docs/wiki/Building-and-Installation',
	'CLI-Client-Guide.md': '/docs/wiki/CLI-Client-Guide',
	'SDKs-and-Frontends.md': '/docs/wiki/SDKs-and-Frontends',
	'Core-Specification.md': '/docs/wiki/Core-Specification',
	'Development-and-Testing.md': '/docs/wiki/Development-and-Testing',
	'Standards.md': '/docs/wiki/Standards',
	'WebXDC.md': '/docs/wiki/WebXDC',
	'quick-setup': '/docs/quick-setup'
};

/** @param {string} filename */
export function mdRedirectTarget(filename) {
	if (MD_REDIRECTS[filename]) return MD_REDIRECTS[filename];

	const base = filename.split('/').pop() ?? filename;
	if (MD_REDIRECTS[base]) return MD_REDIRECTS[base];

	if (filename.endsWith('.md')) {
		return `/docs/${filename.replace(/\.md$/i, '')}`;
	}

	if (base.endsWith('.md')) {
		return `/docs/${base.replace(/\.md$/i, '')}`;
	}

	return null;
}
