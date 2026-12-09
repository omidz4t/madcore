import { posts } from './blog.js';
import { docMetaForRoute } from './docPageMeta.js';
import { docMarkdown, getMarkdownDocRoutes, markdownUrlForRoute } from './markdownPages.js';
import { releases } from './releases.js';
import { repoUrl, siteOrigin } from './siteMeta.js';

/**
 * /llms.txt and /llms-full.txt, following https://llmstxt.org.
 * Links point at the Markdown copies of each page so agents can read them without HTML.
 */

const WIKI_HOME = 'wiki/Home';

/** Translated copies (`_fa`, `_ru`, …) duplicate the English page; keep only English here. */
/** @param {string} route */
function isTranslation(route) {
	return /_(?:fa|ru|es|de|fr|zh)$/i.test(route);
}

/**
 * @type {{ title: string, test: (route: string) => boolean, full: boolean, optional?: boolean }[]}
 */
const SECTIONS = [
	{
		title: 'Wiki guides',
		test: (route) => route.startsWith('wiki/') && route !== WIKI_HOME,
		full: true
	},
	{
		title: 'RFC reference',
		test: (route) => route.startsWith('rfc/'),
		full: true
	},
	{
		title: 'Archive',
		test: () => true,
		full: false,
		optional: true
	}
];

function groupedRoutes() {
	/** @type {Map<string, string[]>} */
	const groups = new Map(SECTIONS.map((section) => [section.title, []]));
	for (const route of getMarkdownDocRoutes()) {
		if (route === WIKI_HOME || isTranslation(route)) continue;
		const section = SECTIONS.find((candidate) => candidate.test(route));
		if (section) groups.get(section.title)?.push(route);
	}
	return groups;
}

/** @param {string} text */
function oneLine(text) {
	return text.replace(/\s+/g, ' ').trim();
}

/** @param {string} route */
async function docLink(route) {
	const meta = await docMetaForRoute(route);
	const name = meta.heading || meta.title;
	return `- [${name}](${siteOrigin}${markdownUrlForRoute(route)}): ${oneLine(meta.description)}`;
}

const englishPosts = () => posts.filter((post) => post.language === 'en');

const summary = `> Madcore is an experimental, open-source (MPL-2.0) Rust fork of chatmail/core to explore, optimize, and test Delta Chat core capabilities, SDKs (C, TypeScript, Python, Qt, JSON-RPC), WebXDC runtime, and protocols. Not intended for production use; changes are AI-assisted.`;

const facts = `Key facts:

- Madcore is an experimental fork of chatmail/core (https://github.com/chatmail/core), not intended for production use.
- Written in Rust, implementing async IMAP/SMTP, SQLite local state, OpenPGP/Autocrypt encryption, SecureJoin verification, and WebXDC mini-apps.
- Includes C FFI, JSON-RPC server, TypeScript, Python, and Qt SDKs plus the interactive \`deltachat-repl\` CLI client.
- Ships an offline RFC Reference Library with all 54 referenced IETF RFCs mapped directly to source files.
- Licence: MPL-2.0. Source code: ${repoUrl}. Website: ${siteOrigin}/. Latest release: ${releases[0]?.tag_name ?? 'see GitHub'}.
- The home page is published in English (${siteOrigin}/), Persian (${siteOrigin}/fa), Spanish (${siteOrigin}/es) and Russian (${siteOrigin}/ru); the documentation is in English.`;

export async function buildLlmsTxt() {
	const groups = groupedRoutes();
	const parts = [`# Madcore\n\n${summary}\n\n${facts}`];

	parts.push(
		`## Start here\n\n- [Performance: Madcore vs Delta Chat Core](${siteOrigin}/performance): Side-by-side comparison of chatlist loading, battery/radio, OpenPGP crypto, and SQLite optimizations.\n- [Documentation index](${siteOrigin}/docs.md): Overview of the Madcore wiki and guides.\n- [Building & Installation](${siteOrigin}${markdownUrlForRoute('wiki/Building-and-Installation')}): Building libdeltachat via CMake, Cargo features, and provider data.\n- [Core Specification](${siteOrigin}${markdownUrlForRoute('wiki/Core-Specification')}): Chat-over-Email protocol specification.\n- [Full documentation in one file](${siteOrigin}/llms-full.txt): The guides below concatenated as Markdown.\n- [Madcore in Persian](${siteOrigin}/fa), [in Spanish](${siteOrigin}/es), [in Russian](${siteOrigin}/ru): The home page, translated.`
	);

	for (const section of SECTIONS.filter((candidate) => !candidate.optional)) {
		const routes = groups.get(section.title) ?? [];
		if (!routes.length) continue;
		parts.push(`## ${section.title}\n\n${(await Promise.all(routes.map(docLink))).join('\n')}`);
	}

	const blog = englishPosts().map(
		(post) => `- [${post.title}](${siteOrigin}/blog/${post.slug}.md): ${oneLine(post.description || post.title)} (${post.date})`
	);
	if (blog.length) parts.push(`## Blog\n\n${blog.join('\n')}`);

	parts.push(
		`## Releases\n\n- [Release notes](${siteOrigin}/releases): Changelog and downloads.\n- [GitHub repository](${repoUrl}): Source code and issue tracker.`
	);

	const optional = SECTIONS.filter((section) => section.optional).flatMap((section) => groups.get(section.title) ?? []);
	if (optional.length) {
		parts.push(`## Optional\n\n${(await Promise.all(optional.map(docLink))).join('\n')}`);
	}

	return `${parts.join('\n\n')}\n`;
}

export async function buildLlmsFullTxt() {
	const groups = groupedRoutes();
	const routes = [
		WIKI_HOME,
		...SECTIONS.filter((section) => section.full).flatMap((section) => groups.get(section.title) ?? [])
	];

	const docs = await Promise.all(
		routes.map(async (route) => {
			const markdown = await docMarkdown(route);
			const url = route === WIKI_HOME ? `${siteOrigin}/docs` : `${siteOrigin}/docs/${route}`;
			return markdown ? `<!-- Source: ${url} -->\n\n${markdown.trim()}` : null;
		})
	);
	const blog = englishPosts().map(
		(post) => `<!-- Source: ${siteOrigin}/blog/${post.slug} -->\n\n# ${post.title}\n\n${post.date}\n\n${post.body.trim()}`
	);

	return `# Madcore\n\n${summary}\n\n${facts}\n\n${[...docs.filter(Boolean), ...blog].join('\n\n---\n\n')}\n`;
}
