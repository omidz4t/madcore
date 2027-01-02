/** @param {string} query */
export function queryTokens(query) {
	return query.trim().toLowerCase().split(/\s+/).filter(Boolean);
}

/**
 * @param {string} text
 * @param {string[]} tokens
 * @returns {Array<{ text: string, match: boolean }>}
 */
export function highlightMatchSegments(text, tokens) {
	if (!tokens.length) return [{ text, match: false }];

	const lower = text.toLowerCase();
	/** @type {Array<[number, number]>} */
	const ranges = [];

	for (const token of tokens) {
		let start = 0;
		while (start < lower.length) {
			const index = lower.indexOf(token, start);
			if (index === -1) break;
			ranges.push([index, index + token.length]);
			start = index + token.length;
		}
	}

	if (!ranges.length) return [{ text, match: false }];

	ranges.sort((a, b) => a[0] - b[0]);
	/** @type {Array<[number, number]>} */
	const merged = [];

	for (const range of ranges) {
		const last = merged[merged.length - 1];
		if (last && range[0] <= last[1]) {
			last[1] = Math.max(last[1], range[1]);
		} else {
			merged.push([range[0], range[1]]);
		}
	}

	/** @type {Array<{ text: string, match: boolean }>} */
	const segments = [];
	let pos = 0;

	for (const [start, end] of merged) {
		if (start > pos) segments.push({ text: text.slice(pos, start), match: false });
		segments.push({ text: text.slice(start, end), match: true });
		pos = end;
	}

	if (pos < text.length) segments.push({ text: text.slice(pos), match: false });

	return segments;
}

/** @param {import('./api.js').SearchItem} item @param {string} token */
function tokenMatches(item, token) {
	const haystack = [item.label, item.group, item.href, item.text].join(' ').toLowerCase();
	return haystack.includes(token);
}

/** @param {import('./api.js').SearchItem} item @param {string} token */
function scoreToken(item, token) {
	const label = item.label.toLowerCase();
	let score = 0;

	if (label === token) score += 120;
	else if (label.startsWith(token)) score += 80;
	else if (label.includes(token)) score += 40;

	if (item.group.toLowerCase().includes(token)) score += 15;
	if (item.text.toLowerCase().includes(token)) score += 8;

	return score;
}

/** @param {import('./api.js').SearchItem[]} items @param {string} query */
export function searchItems(items, query) {
	const trimmed = query.trim().toLowerCase();
	if (!trimmed) return items.slice(0, 50);

	const tokens = trimmed.split(/\s+/).filter(Boolean);
	if (!tokens.length) return items.slice(0, 50);

	return items
		.filter((item) => tokens.every((token) => tokenMatches(item, token)))
		.map((item) => ({
			item,
			score: tokens.reduce((total, token) => total + scoreToken(item, token), 0)
		}))
		.sort((a, b) => b.score - a.score || a.item.label.localeCompare(b.item.label))
		.slice(0, 40)
		.map((entry) => entry.item);
}
