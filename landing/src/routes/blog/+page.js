import { collectionJsonLd } from '$lib/structuredData.js';

const description = 'News, release write-ups, and engineering notes from the Madcore project.';

export function load() {
	return {
		title: 'Blog',
		description,
		jsonLd: collectionJsonLd({ title: 'Blog', href: '/blog', description })
	};
}
