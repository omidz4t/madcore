import { collectionJsonLd } from '$lib/structuredData.js';

const description = 'Madcore release notes, changelogs, and downloads.';

export function load() {
	return {
		title: 'Releases',
		description,
		jsonLd: collectionJsonLd({ title: 'Releases', href: '/releases', description })
	};
}
