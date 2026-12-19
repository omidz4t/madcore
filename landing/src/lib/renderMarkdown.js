import { Marked } from 'marked';
import { resolveHref } from './docLinks.js';
import { hrefFromRoute, sourcePathForRoute } from './docs.js';
import { wrapTableOfContentsHtml } from './enhanceDocHtml.js';
import {
	currentRefIdFromRoute,
	findProtocolMatches,
	isCompactProtocolLabel,
	matchStandaloneProtocolCode,
	protocolRefFromHref,
	protocolRefTooltip
} from './protocolRefs.js';
import { uniqueSlug } from './slugify.js';

/** @param {string} markdown */
function stripFrontmatter(markdown) {
	return markdown.replace(/^\uFEFF?---\r?\n[\s\S]*?\r?\n---\r?\n?/, '');
}

/** @param {string} value */
function escapeAttr(value) {
	return String(value).replace(/[&<>"']/g, (ch) => ({
		'&': '&amp;',
		'<': '&lt;',
		'>': '&gt;',
		'"': '&quot;',
		"'": '&#39;'
	})[ch]);
}

const EXTERNAL_ICON =
	'<svg class="external-link-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.5" aria-hidden="true"><path stroke-linecap="round" stroke-linejoin="round" d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" /></svg>';

/**
 * Auto-link DCP-NNNN and RFC NNNN mentions in plain text and standalone inline code spans.
 * @param {unknown} value
 * @param {string | null} currentRefId
 */
function linkProtocolTokens(value, currentRefId) {
	if (Array.isArray(value)) {
		for (let i = 0; i < value.length; i += 1) {
			const token = value[i];
			if (!token || typeof token !== 'object') continue;
			if (token.type === 'codespan') {
				const matched = matchStandaloneProtocolCode(token.text, { currentRefId });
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
			linkProtocolTokens(token, currentRefId);
		}
		return;
	}
	if (!value || typeof value !== 'object') return;
	const node = /** @type {Record<string, any>} */ (value);
	if (['heading', 'link', 'image', 'html', 'code', 'codespan'].includes(node.type)) return;
	if (node.type === 'text' && !node.tokens) {
		const matches = findProtocolMatches(node.text, { currentRefId });
		if (!matches.length) return;
		const inline = [];
		let offset = 0;
		for (const item of matches) {
			if (item.start > offset) {
				const chunk = node.text.slice(offset, item.start);
				inline.push({ type: 'text', raw: chunk, text: chunk });
			}
			inline.push({
				type: 'link',
				raw: item.raw,
				title: null,
				href: item.ref.href,
				tokens: [{ type: 'text', raw: item.raw, text: item.raw }]
			});
			offset = item.end;
		}
		if (offset < node.text.length) {
			const tail = node.text.slice(offset);
			inline.push({ type: 'text', raw: tail, text: tail });
		}
		node.tokens = inline;
		return;
	}
	for (const child of Object.values(node)) {
		linkProtocolTokens(child, currentRefId);
	}
}

/** @param {string} markdown @param {string} route */
export function renderMarkdown(markdown, route) {
	const body = stripFrontmatter(markdown);
	const sourcePath = sourcePathForRoute(route);
	const sourceHref = hrefFromRoute(route);
	const currentRefId = currentRefIdFromRoute(route);
	const languageSuffix = /[-_](en|fa|ru|es)$/;
	const sourceFamily = sourceHref.replace(languageSuffix, '');
	const usedSlugs = new Set();

	const instance = new Marked({
		renderer: {
			heading({ text, depth }) {
				const id = uniqueSlug(text, usedSlugs);
				return `<h${depth} id="${id}">${text}</h${depth}>\n`;
			},
			link({ href, title, tokens }) {
				const text = this.parser.parseInline(tokens);
				const resolved = resolveHref(href, sourcePath) ?? href;
				const target = resolved.split(/[?#]/, 1)[0];
				const isTranslation = target !== sourceHref && target.replace(languageSuffix, '') === sourceFamily;
				const lang = isTranslation ? target.match(languageSuffix)?.[1] ?? 'en' : null;
				const destination = lang === 'fa' ? `/fa${resolved}` : resolved;
				const protocolRef = protocolRefFromHref(href) ?? protocolRefFromHref(destination);
				const external = /^https?:\/\//i.test(resolved);
				const attrs = [`href="${escapeAttr(destination)}"`];
				if (lang) attrs.push(`hreflang="${escapeAttr(lang)}"`);
				if (protocolRef) {
					const badge = isCompactProtocolLabel(text) ? ' protocol-ref--badge' : '';
					attrs.push(`class="protocol-ref protocol-ref--${protocolRef.kind}${badge}"`);
					attrs.push(`data-protocol-ref="${escapeAttr(protocolRef.id)}"`);
					attrs.push(`title="${escapeAttr(title || protocolRefTooltip(protocolRef))}"`);
				} else if (title) {
					attrs.push(`title="${escapeAttr(title)}"`);
				}
				if (external) {
					attrs.push('target="_blank"', 'rel="noopener noreferrer"');
				}
				const icon = external ? EXTERNAL_ICON : '';
				return `<a ${attrs.join(' ')}>${text}${icon}</a>`;
			}
		}
	});

	const tokens = instance.lexer(body);
	linkProtocolTokens(tokens, currentRefId);
	return wrapTableOfContentsHtml(instance.parser(tokens));
}
