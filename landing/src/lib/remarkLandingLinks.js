import { visit } from 'unist-util-visit';
import { resolveHref, sourcePathFromFile } from './docLinks.js';
import {
	currentRefIdFromRoute,
	findProtocolMatches,
	matchStandaloneProtocolCode
} from './protocolRefs.js';

/** Prism's powershell lexer treats `\` as an escape, which deletes Windows paths. */
const PLAIN_CODE_LANGS = new Set(['powershell', 'ps1', 'pwsh', 'cmd']);

/** @returns {import('unified').Plugin} */
export function remarkPlainPowershell() {
	return (tree) => {
		visit(tree, 'code', (node) => {
			const lang = node.lang?.toLowerCase();
			if (!lang || !PLAIN_CODE_LANGS.has(lang)) return;
			node.lang = 'text';
		});
	};
}

/** @returns {import('unified').Plugin} */
export function remarkLandingLinks() {
	return (tree, file) => {
		const sourcePath = sourcePathFromFile(file);

		visit(tree, 'link', (node) => {
			let url = node.url;
			if (!url || url.startsWith('http') || url.startsWith('mailto:') || url.startsWith('#')) {
				return;
			}

			if (/^\/\d{2}-/.test(url)) {
				url = `/docs/project/user-guide${url}`;
			}

			const resolved = resolveHref(url, sourcePath);
			if (resolved) {
				node.url = resolved;
			}
		});
	};
}

const SKIP_PARENTS = new Set(['heading', 'link', 'linkReference', 'definition', 'code', 'html']);

/**
 * Auto-link DCP-NNNN and RFC NNNN mentions in mdsvex-compiled documentation pages.
 * @returns {import('unified').Plugin}
 */
export function remarkProtocolRefs() {
	return (tree, file) => {
		const currentRefId = currentRefIdFromRoute(sourcePathFromFile(file));

		/** @param {any} node */
		function walk(node) {
			if (!node || !Array.isArray(node.children)) return;
			if (SKIP_PARENTS.has(node.type)) return;

			/** @type {any[]} */
			const nextChildren = [];
			let mutated = false;

			for (const child of node.children) {
				if (child.type === 'inlineCode') {
					const matched = matchStandaloneProtocolCode(child.value, { currentRefId });
					if (matched) {
						mutated = true;
						nextChildren.push({
							type: 'link',
							url: matched.ref.href,
							title: null,
							children: [child]
						});
						continue;
					}
					nextChildren.push(child);
					continue;
				}

				if (child.type === 'text' && typeof child.value === 'string') {
					const matches = findProtocolMatches(child.value, { currentRefId });
					if (matches.length) {
						mutated = true;
						let offset = 0;
						for (const item of matches) {
							if (item.start > offset) {
								nextChildren.push({ type: 'text', value: child.value.slice(offset, item.start) });
							}
							nextChildren.push({
								type: 'link',
								url: item.ref.href,
								title: null,
								children: [{ type: 'text', value: item.raw }]
							});
							offset = item.end;
						}
						if (offset < child.value.length) {
							nextChildren.push({ type: 'text', value: child.value.slice(offset) });
						}
						continue;
					}
					nextChildren.push(child);
					continue;
				}

				walk(child);
				nextChildren.push(child);
			}

			if (mutated) node.children = nextChildren;
		}

		walk(tree);
	};
}
