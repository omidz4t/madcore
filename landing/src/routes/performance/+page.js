import { collectionJsonLd } from '$lib/structuredData.js';

export const prerender = true;

const description =
	'Performance comparison of Madcore vs upstream Delta Chat Core (chatmail/core): 2.8x–20.3x faster chatlist loading, battery and radio wakeup reductions, OpenPGP crypto speedups, and SQLite schema optimizations.';

export function load() {
	return {
		title: 'Performance · Madcore vs Delta Chat Core',
		description,
		canonical: '/performance',
		jsonLd: collectionJsonLd({
			title: 'Performance: Madcore vs Delta Chat Core',
			href: '/performance',
			description
		})
	};
}
