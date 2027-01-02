import { Marked } from 'marked';
import { methodHref, typeHref } from './api.js';

const methodMarked = new Marked({ gfm: true });

const INLINE_METHOD_REF = /\[`((?:CommandApi::|Self::)?[\w]+)`\]/g;
const INLINE_TYPE_REF = /\[`([A-Z][\w]*(?:::[\w]+)?)`\]/g;
const BRACKET_TYPE_REF = /\[([A-Z][\w]*(?:::[\w]+)*)\]/g;
const RUSTDOC_LINK_DEF = /^\[`[^`]+`\]:\s*\S+\s*$/;

/** @param {string} text */
function escapeHtml(text) {
	return text
		.replace(/&/g, '&amp;')
		.replace(/</g, '&lt;')
		.replace(/>/g, '&gt;')
		.replace(/"/g, '&quot;');
}

/** @param {string} label */
function methodNameFromLabel(label) {
	const match = label.match(/^(?:CommandApi::|Self::)?(\w+)$/);
	return match?.[1] ?? null;
}

/** @param {string} label */
function typeNameFromLabel(label) {
	return label.split('::')[0];
}

/** @param {string} markdown */
function stripRustdocLinkDefs(markdown) {
	return markdown
		.split('\n')
		.filter((line) => !RUSTDOC_LINK_DEF.test(line.trim()))
		.join('\n');
}

/**
 * @param {string} markdown
 * @param {ReadonlySet<string>} methodNames
 * @param {ReadonlySet<string>} typeNames
 * @param {string} [basePath]
 */
export function prepareMethodDocMarkdown(markdown, methodNames, typeNames, basePath = '') {
	let result = stripRustdocLinkDefs(markdown);

	if (methodNames.size > 0) {
		result = result.replace(INLINE_METHOD_REF, (match, label) => {
			const methodName = methodNameFromLabel(label);
			if (!methodName || !methodNames.has(methodName)) return match;
			return `<a href="${escapeHtml(`${basePath}${methodHref(methodName)}`)}" class="method-ref"><code>${escapeHtml(label)}</code></a>`;
		});
	}

	if (typeNames.size > 0) {
		result = result.replace(INLINE_TYPE_REF, (match, label) => {
			const typeName = typeNameFromLabel(label);
			if (!typeNames.has(typeName)) return match;
			return `<a href="${escapeHtml(`${basePath}${typeHref(typeName)}`)}" class="type-ref"><code>${escapeHtml(label)}</code></a>`;
		});

		result = result.replace(BRACKET_TYPE_REF, (match, label) => {
			if (match.includes('href=')) return match;
			const typeName = typeNameFromLabel(label);
			if (!typeNames.has(typeName)) return match;
			return `<a href="${escapeHtml(`${basePath}${typeHref(typeName)}`)}" class="type-ref"><code>${escapeHtml(label)}</code></a>`;
		});
	}

	return result;
}

/**
 * @param {string[]} lines
 * @param {{ methodNames?: ReadonlySet<string>, typeNames?: ReadonlySet<string>, basePath?: string }} [options]
 */
export function renderMethodDoc(lines, options = {}) {
	const { methodNames = new Set(), typeNames = new Set(), basePath = '' } = options;
	const markdown = prepareMethodDocMarkdown(lines.join('\n'), methodNames, typeNames, basePath);
	return String(methodMarked.parse(markdown, { async: false }));
}
