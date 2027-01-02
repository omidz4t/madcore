export const docPages = [
	{ label: 'Quick Setup', href: '/docs/quick-setup' },
	{ label: 'Core Specification', href: '/docs/wiki/Core-Specification' },
	{ label: 'SDKs & Frontends', href: '/docs/wiki/SDKs-and-Frontends' },
	{ label: 'Documentation', href: '/docs' }
];

export const heroNav = [
	...docPages,
	{ label: 'JSON-RPC API', href: '/jsonrpc' },
	{ label: 'Blog', href: '/blog' },
	{ label: 'RFC Library', href: '/docs/rfc/README' },
	{ label: 'Releases', href: '/releases' }
];

export const docNav = docPages;

/** @param {string} href */
export function getDocNeighbors(href) {
	const index = docPages.findIndex((page) => page.href === href);
	return {
		prev: index > 0 ? docPages[index - 1] : null,
		next: index >= 0 && index < docPages.length - 1 ? docPages[index + 1] : null
	};
}

export const repo = 'https://github.com/omidz4t/madcore';
