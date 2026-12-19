/**
 * One blog post is `landing/src/content/blog/<slug>.md`.
 * The slug is the filename. Frontmatter needs `title` and `date` (`YYYY-MM-DD`).
 * `description` is optional and is used on the index, in the sitemap, and in RSS.
 */

/**
 * @param {string} filename
 * @param {string} source
 */
export function parseBlogSource(filename, source) {
	const slug = filename.replaceAll('\\', '/').split('/').pop().replace(/\.md$/, '');
	if (!/^[a-z0-9]+(?:-[a-z0-9]+)*$/.test(slug)) {
		throw new Error(`blog slug must be lowercase words separated by hyphens: ${filename}`);
	}
	const match = source.match(/^---\r?\n([\s\S]*?)\r?\n---\r?\n?([\s\S]*)$/);
	if (!match) {
		throw new Error(`blog post is missing frontmatter: ${filename}`);
	}
	/** @type {Record<string, string>} */
	const meta = {};
	for (const line of match[1].split(/\r?\n/)) {
		if (!line.trim()) continue;
		const sep = line.indexOf(':');
		if (sep === -1) {
			throw new Error(`blog frontmatter line is missing a colon: ${filename}`);
		}
		const key = line.slice(0, sep).trim();
		let value = line.slice(sep + 1).trim();
		if (
			(value.startsWith('"') && value.endsWith('"')) ||
			(value.startsWith("'") && value.endsWith("'"))
		) {
			value = value.slice(1, -1);
		}
		meta[key] = value;
	}
	if (!meta.title) {
		throw new Error(`blog post is missing a title: ${filename}`);
	}
	if (!/^\d{4}-\d{2}-\d{2}$/.test(meta.date ?? '')) {
		throw new Error(`blog post date must be YYYY-MM-DD: ${filename}`);
	}
	return {
		slug,
		title: meta.title,
		date: meta.date,
		author: meta.author ?? '',
		language: meta.language ?? 'en',
		translation: meta.translation ?? slug,
		description: meta.description ?? '',
		body: match[2].trim()
	};
}

/** @param {{ date: string, slug: string }[]} posts */
export function sortPosts(posts) {
	return [...posts].sort((a, b) => b.date.localeCompare(a.date) || a.slug.localeCompare(b.slug));
}

/**
 * Estimate reading time in whole minutes from a Markdown post body.
 * @param {string} body
 */
export function estimateReadingMinutes(body) {
	if (!body) return 1;
	const plain = body
		.replace(/```[^\n]*\n([\s\S]*?)```/g, ' $1 ')
		.replace(/!\[[^\]]*\]\([^)]*\)/g, ' ')
		.replace(/\[([^\]]+)\]\([^)]*\)/g, '$1')
		.replace(/[`*_~>#|]/g, ' ');
	const words = plain.trim().split(/\s+/).filter(Boolean).length;
	return Math.max(1, Math.ceil(words / 220));
}

/**
 * Deduplicate translation variants, preferring the active language, then English.
 * Preserves the incoming order of posts (newest-first when fed `sortPosts`).
 * @template {{ slug: string, language?: string, translation?: string }} T
 * @param {T[]} posts
 * @param {string} language
 * @returns {(T & { variants: T[] })[]}
 */
export function selectPostsForLanguage(posts, language = 'en') {
	/** @type {Map<string, T[]>} */
	const groups = new Map();
	for (const post of posts) {
		const key = post.translation ?? post.slug;
		const list = groups.get(key);
		if (list) list.push(post);
		else groups.set(key, [post]);
	}
	/** @type {(T & { variants: T[] })[]} */
	const result = [];
	for (const variants of groups.values()) {
		const chosen =
			variants.find((post) => post.language === language) ??
			variants.find((post) => post.language === 'en') ??
			variants[0];
		if (chosen) result.push({ ...chosen, variants });
	}
	return result;
}

const dateLocales = {
	en: 'en-US',
	fa: 'fa-IR',
	es: 'es-ES',
	ru: 'ru-RU'
};

/**
 * Format a `YYYY-MM-DD` post date deterministically in UTC.
 * @param {string} isoDate
 * @param {string} [language]
 */
export function formatPostDate(isoDate, language = 'en') {
	const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(isoDate ?? '');
	if (!match) return isoDate ?? '';
	const date = new Date(Date.UTC(Number(match[1]), Number(match[2]) - 1, Number(match[3])));
	const locale = dateLocales[/** @type {keyof typeof dateLocales} */ (language)] ?? 'en-US';
	try {
		return new Intl.DateTimeFormat(locale, {
			year: 'numeric',
			month: 'short',
			day: 'numeric',
			timeZone: 'UTC'
		}).format(date);
	} catch {
		return isoDate;
	}
}
