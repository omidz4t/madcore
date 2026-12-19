import { Marked, Renderer } from 'marked';
import {
	findProtocolMatches,
	isCompactProtocolLabel,
	matchStandaloneProtocolCode,
	parseProtocolScheme,
	protocolRefFromHref,
	protocolRefTooltip
} from './protocolRefs.js';

function escape(value) {
	return value.replace(/[&<>"']/g, (character) => ({
		'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'
	})[character]);
}

function safeUrl(href, baseUrl, internalLinks, siteProtocolLinks) {
	const scheme = parseProtocolScheme(href);
	const rawHref = scheme ? scheme.href : href;
	if (siteProtocolLinks && rawHref.startsWith('/docs/')) {
		return rawHref;
	}
	try {
		const url = new URL(rawHref, baseUrl);
		if (!['https:', 'http:', 'mailto:'].includes(url.protocol)) return null;
		if (internalLinks && url.origin === new URL(baseUrl).origin) {
			return `${url.pathname}${url.search}${url.hash}`;
		}
		return url.href;
	} catch {
		return null;
	}
}

const EXTERNAL_ICON =
	'<svg class="external-link-icon" xmlns="http://www.w3.org/2000/svg" fill="none" viewBox="0 0 24 24" stroke-width="1.5" stroke="currentColor" aria-hidden="true"><path stroke-linecap="round" stroke-linejoin="round" d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" /></svg>';

function createMarkdown(baseUrl, internalLinks, wrapTables, siteProtocolLinks) {
	return new Marked({
		renderer: {
			table(token) {
				const table = Renderer.prototype.table.call(this, token);
				return wrapTables
					? `<div class="table-scroll" tabindex="0" role="region" aria-label="Table">${table}</div>`
					: table;
			},
			html({ text }) {
				return escape(text);
			},
			link({ href, title, tokens }) {
				const text = this.parser.parseInline(tokens);
				const url = safeUrl(href, baseUrl, internalLinks, siteProtocolLinks);
				if (!url) return text;
				const external = /^https?:/.test(url);
				const protocolRef = protocolRefFromHref(href) ?? protocolRefFromHref(url);
				const attrs = [`href="${escape(url)}"`];
				if (protocolRef) {
					const badge = isCompactProtocolLabel(text) ? ' protocol-ref--badge' : '';
					attrs.push(`class="protocol-ref protocol-ref--${protocolRef.kind}${badge}"`);
					attrs.push(`data-protocol-ref="${escape(protocolRef.id)}"`);
					attrs.push(`title="${escape(title || protocolRefTooltip(protocolRef))}"`);
				} else if (title) {
					attrs.push(`title="${escape(title)}"`);
				} else if (external) {
					attrs.push('title="Opens in a new tab"');
				}
				if (external) {
					attrs.push('target="_blank"', 'rel="noopener noreferrer"');
				}
				const icon = external ? EXTERNAL_ICON : '';
				return `<a ${attrs.join(' ')}>${text}${icon}</a>`;
			},
			image({ href, text }) {
				const url = safeUrl(href, baseUrl, internalLinks, false);
				return url && !url.startsWith('mailto:')
					? `<img src="${escape(url)}" alt="${escape(text)}" loading="lazy">`
					: escape(text);
			}
		}
	});
}

/**
 * Split a leaf text string into text + inline link tokens for GitHub mentions/issues
 * and DCP/RFC protocol references, without overlaps.
 * @param {string} text
 */
function tokenizeInlineRefs(text) {
	/** @type {{ start: number, end: number, raw: string, href: string }[]} */
	const candidates = [];

	const ghPattern = /(?<![\w/@&#])(@[a-z\d](?:[a-z\d-]{0,38})(?![\w-])|#[1-9]\d*\b)/gi;
	for (const match of text.matchAll(ghPattern)) {
		const raw = match[0];
		const start = match.index ?? 0;
		candidates.push({
			start,
			end: start + raw.length,
			raw,
			href: raw.startsWith('@')
				? `https://github.com/${raw.slice(1)}`
				: `https://github.com/omidz4t/madcore/issues/${raw.slice(1)}`
		});
	}

	for (const match of findProtocolMatches(text)) {
		candidates.push({
			start: match.start,
			end: match.end,
			raw: match.raw,
			href: match.ref.href
		});
	}

	if (!candidates.length) return null;

	candidates.sort((a, b) => a.start - b.start || b.end - a.end);
	/** @type {typeof candidates} */
	const chosen = [];
	let cursor = 0;
	for (const item of candidates) {
		if (item.start < cursor) continue;
		chosen.push(item);
		cursor = item.end;
	}

	const inline = [];
	let offset = 0;
	for (const item of chosen) {
		if (item.start > offset) {
			const chunk = text.slice(offset, item.start);
			inline.push({ type: 'text', raw: chunk, text: chunk });
		}
		inline.push({
			type: 'link',
			raw: item.raw,
			title: null,
			href: item.href,
			tokens: [{ type: 'text', raw: item.raw, text: item.raw }]
		});
		offset = item.end;
	}
	if (offset < text.length) {
		const tail = text.slice(offset);
		inline.push({ type: 'text', raw: tail, text: tail });
	}
	return inline;
}

export function renderReleaseMarkdown(
	body,
	{
		baseUrl = 'https://github.com/omidz4t/madcore/',
		internalLinks = false,
		siteProtocolLinks = internalLinks,
		wrapTables = false
	} = {}
) {
	const markdown = createMarkdown(baseUrl, internalLinks, wrapTables, siteProtocolLinks);
	const tokens = markdown.lexer(body);

	function linkReferences(value) {
		if (Array.isArray(value)) {
			for (let i = 0; i < value.length; i += 1) {
				const token = value[i];
				if (!token || typeof token !== 'object') continue;
				if (token.type === 'codespan') {
					const matched = matchStandaloneProtocolCode(token.text);
					if (matched) {
						value[i] = {
							type: 'link',
							raw: token.raw,
							title: null,
							href: matched.ref.href,
							tokens: [{ type: 'codespan', raw: token.raw, text: token.text }]
						};
					}
					continue;
				}
				linkReferences(token);
			}
			return;
		}
		if (!value || typeof value !== 'object') return;
		// Keep headings, existing links, images, raw HTML, and fenced code blocks untouched.
		if (['heading', 'link', 'image', 'html', 'code', 'codespan'].includes(value.type)) return;
		if (value.type === 'text' && !value.tokens) {
			const inline = tokenizeInlineRefs(value.text);
			if (inline) value.tokens = inline;
			return;
		}
		for (const child of Object.values(value)) linkReferences(child);
	}

	linkReferences(tokens);
	return markdown.parser(tokens);
}
