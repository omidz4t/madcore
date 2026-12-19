import { mkdir, readdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { hrefFromRoute, labelFromSlug } from '../src/lib/docs.js';
import { isCompiledDocRoute } from '../src/lib/publishedDocs.js';

const __dirname = dirname(fileURLToPath(import.meta.url));
const DOCS_ROOT = join(__dirname, '../../docs');
const OUT_FILE = join(__dirname, '../src/lib/assets/documentation.json');
const SEARCH_OUT_FILE = join(__dirname, '../src/lib/assets/search-index.json');
const PROTOCOL_REFS_OUT_FILE = join(__dirname, '../src/lib/assets/protocolRefs.generated.js');

/** @type {Record<string, string>} */
const DIR_LABELS = {
	wiki: 'Wiki',
	specs: 'Protocol Specs (DCP)',
	guides: 'Guides',
	rfc: 'RFC Reference',
	drafts: 'IETF RFCs',
	references: 'External References',
	archive: 'Archive',
	draft: 'Drafts'
};

/** @param {string} name */
function dirLabel(name) {
	if (DIR_LABELS[name]) return DIR_LABELS[name];
	return name
		.split('-')
		.map((part) => part.charAt(0).toUpperCase() + part.slice(1))
		.join(' ');
}

/** @param {string} route */
function fileLabel(route) {
	if (route === 'wiki/Home') return 'Documentation';
	if (route.endsWith('/README')) {
		const parent = route.split('/').at(-2) ?? 'Docs';
		return `${dirLabel(parent)} Overview`;
	}
	return labelFromSlug(route.split('/').pop() ?? route);
}

/** @param {string} name */
function isDocFile(name) {
	if (name.startsWith('_')) return false;
	return name.endsWith('.md') || name.endsWith('.txt');
}

/** @param {string} name */
function routeFromFile(name) {
	return name.replace(/\.(md|txt)$/, '');
}

/** @param {string} text */
function extractRfcHeadings(text) {
	/** @type {string[]} */
	const headings = [];

	for (const line of text.split('\n').slice(0, 250)) {
		const trimmed = line.trim();
		if (!trimmed || trimmed.length > 72) continue;

		if (/^\d+(?:\.\d+)*\.?\s+[A-Z]/.test(trimmed)) {
			headings.push(trimmed);
			continue;
		}

		if (/^[A-Z][A-Za-z0-9 ,.'()-]+$/.test(trimmed) && !/  /.test(trimmed)) {
			headings.push(trimmed);
		}
	}

	return headings.slice(0, 24);
}

/** @param {string} route */
function hrefForRoute(route) {
	return {
		href: hrefFromRoute(route),
		compiled: isCompiledDocRoute(route)
	};
}

/** @param {string} markdown */
function stripFrontmatter(markdown) {
	return markdown.replace(/^\uFEFF?---\r?\n[\s\S]*?\r?\n---\r?\n?/, '');
}

/** @param {string} markdown */
function extractHeadings(markdown) {
	/** @type {string[]} */
	const headings = [];

	for (const line of stripFrontmatter(markdown).split('\n')) {
		const match = line.match(/^#{1,3}\s+(.+?)\s*#*\s*$/);
		if (!match) continue;
		headings.push(match[1].replace(/[*_`[\]()]/g, '').trim());
	}

	return headings;
}

/** @param {string} markdown */
function markdownToPlainText(markdown) {
	return stripFrontmatter(markdown)
		.replace(/```[\s\S]*?```/g, ' ')
		.replace(/`[^`]+`/g, ' ')
		.replace(/!\[[^\]]*]\([^)]+\)/g, ' ')
		.replace(/\[([^\]]+)]\([^)]+\)/g, '$1')
		.replace(/^#{1,6}\s+/gm, '')
		.replace(/^\s*[-*+]\s+/gm, '')
		.replace(/^\s*\d+\.\s+/gm, '')
		.replace(/[*_~>|]/g, ' ')
		.replace(/\s+/g, ' ')
		.trim();
}

/** @param {string} a @param {string} b */
function compareNames(a, b) {
	return a.localeCompare(b, undefined, { numeric: true, sensitivity: 'base' });
}

/**
 * @param {import('node:fs').Dirent} a
 * @param {import('node:fs').Dirent} b
 */
function compareEntries(a, b) {
	if (a.isDirectory() !== b.isDirectory()) {
		return a.isDirectory() ? -1 : 1;
	}
	return compareNames(a.name, b.name);
}

/** @type {import('../src/lib/commandSearch.js').SearchPage[]} */
const searchPages = [];

/**
 * @param {string} dir
 * @param {string[]} groups
 */
async function buildTree(dir, groups = []) {
	const entries = await readdir(dir, { withFileTypes: true });
	const nodes = [];

	for (const entry of entries.sort(compareEntries)) {
		if (entry.name.startsWith('.')) continue;
		const fullPath = join(dir, entry.name);

		if (entry.isDirectory()) {
			const label = dirLabel(entry.name);
			const children = await buildTree(fullPath, [...groups, label]);
			if (!children.length) continue;

			const rel = relative(DOCS_ROOT, fullPath).replace(/\\/g, '/');
			nodes.push({
				id: rel,
				type: 'dir',
				label,
				children
			});
			continue;
		}

		if (!isDocFile(entry.name)) continue;

		const rel = relative(DOCS_ROOT, fullPath).replace(/\\/g, '/');
		const route = routeFromFile(rel);
		const link = hrefForRoute(route);
		const content = await readFile(fullPath, 'utf8');
		const headings = entry.name.endsWith('.txt')
			? extractRfcHeadings(content)
			: extractHeadings(content);
		const text = entry.name.endsWith('.txt')
			? content.replace(/\s+/g, ' ').trim()
			: markdownToPlainText(content);

		searchPages.push({
			label: /[-_](fa|ru|es)$/.test(route) && headings[0] ? headings[0] : fileLabel(route),
			href: link.href,
			group: groups.length ? groups.join(' › ') : 'Documentation',
			route,
			headings,
			text
		});

		nodes.push({
			id: route,
			type: 'file',
			label: /[-_](fa|ru|es)$/.test(route) && headings[0] ? headings[0] : fileLabel(route),
			route,
			href: link.href,
			compiled: link.compiled
		});
	}

	return nodes;
}

/** @param {string} raw */
function unquoteYaml(raw) {
	const value = raw.trim();
	if (
		(value.startsWith('"') && value.endsWith('"')) ||
		(value.startsWith("'") && value.endsWith("'"))
	) {
		try {
			return value.startsWith('"') ? JSON.parse(value) : value.slice(1, -1);
		} catch {
			return value.slice(1, -1);
		}
	}
	return value;
}

/** @param {string} markdown */
function extractDcpAbstract(markdown) {
	const body = stripFrontmatter(markdown);
	const lines = body.split(/\r?\n/);
	/** @type {string[]} */
	const collected = [];
	let capturing = false;
	for (const line of lines) {
		if (!capturing) {
			const match = line.match(/^>\s*\*\*Abstract:\*\*\s*(.*)$/i);
			if (match) {
				capturing = true;
				if (match[1].trim()) collected.push(match[1].trim());
			}
			continue;
		}
		if (!line.startsWith('>')) break;
		const inner = line.replace(/^>\s?/, '').trim();
		if (!inner) break;
		collected.push(inner);
	}
	return collected
		.join(' ')
		.replace(/\[([^\]]+)\]\([^)]+\)/g, '$1')
		.replace(/`([^`]+)`/g, '$1')
		.replace(/\*\*([^*]+)\*\*/g, '$1')
		.replace(/\s+/g, ' ')
		.trim();
}

/**
 * Parse docs/specs/specs.yml and attach abstracts from docs/specs/dcp-*.md.
 * @returns {Promise<Record<string, { id: string, shortname: string, title: string, category: string, type: string, status: string, version: string, href: string, headers: string[], abstract: string }>>}
 */
async function buildDcpSpecRegistry() {
	const yamlPath = join(DOCS_ROOT, 'specs/specs.yml');
	const raw = await readFile(yamlPath, 'utf8');
	/** @type {Record<string, any>} */
	const registry = {};
	/** @type {any} */
	let current = null;
	/** @type {string | null} */
	let listKey = null;

	for (const line of raw.split(/\r?\n/)) {
		const itemStart = line.match(/^  - id:\s*(.+)$/);
		if (itemStart) {
			current = {
				id: unquoteYaml(itemStart[1]),
				shortname: '',
				title: '',
				category: '',
				type: '',
				status: '',
				version: '',
				file: '',
				headers: []
			};
			registry[current.id] = current;
			listKey = null;
			continue;
		}
		if (!current) continue;

		const field = line.match(/^    ([a-z_]+):\s*(.*)$/);
		if (field) {
			const [, key, value] = field;
			if (key === 'headers') {
				listKey = value.trim() === '[]' ? null : 'headers';
			} else if (['shortname', 'title', 'category', 'type', 'status', 'version', 'file'].includes(key)) {
				current[key] = unquoteYaml(value);
				listKey = null;
			} else {
				listKey = null;
			}
			continue;
		}

		if (listKey === 'headers') {
			const listItem = line.match(/^      -\s+(.+)$/);
			if (listItem) current.headers.push(unquoteYaml(listItem[1]));
		}
	}

	/** @type {Record<string, any>} */
	const out = {};
	for (const id of Object.keys(registry).sort()) {
		const spec = registry[id];
		const relFromDocs = spec.file.replace(/^docs\//, '');
		const route = routeFromFile(relFromDocs);
		let abstract = '';
		try {
			const md = await readFile(join(DOCS_ROOT, relFromDocs), 'utf8');
			abstract = extractDcpAbstract(md);
		} catch {
			abstract = '';
		}
		out[id] = {
			id: spec.id,
			shortname: spec.shortname,
			title: spec.title,
			category: spec.category,
			type: spec.type,
			status: spec.status,
			version: spec.version,
			href: hrefFromRoute(route),
			headers: spec.headers,
			abstract
		};
	}
	return out;
}

/**
 * Extract the real title and first abstract paragraph from an IETF RFC plain-text file.
 * Fixes newer XML2RFC v3 files (RFC 8650+) where a leading BOM causes header lines to be
 * captured instead of the centered title block right before `Abstract`.
 * @param {string} rawText
 * @param {string} fallbackTitle
 */
function extractRfcMeta(rawText, fallbackTitle) {
	const lines = rawText.replace(/^\uFEFF/, '').split(/\r?\n/);
	const looksLikeHeader =
		!fallbackTitle ||
		/^Internet Engineering Task Force/i.test(fallbackTitle) ||
		/Request for Comments:/i.test(fallbackTitle) ||
		fallbackTitle.length > 140;

	let title = fallbackTitle;
	const abstractIdx = lines.findIndex((line, index) => index < 100 && /^Abstract\s*$/i.test(line.trim()));

	if (looksLikeHeader && abstractIdx > 0) {
		// Walk backward from `Abstract` past blank lines to grab the centered title paragraph.
		let end = abstractIdx - 1;
		while (end >= 0 && !lines[end].trim()) end -= 1;
		let start = end;
		while (start >= 0 && lines[start].trim()) start -= 1;
		const candidate = lines
			.slice(start + 1, end + 1)
			.map((l) => l.trim())
			.join(' ')
			.replace(/\s+/g, ' ')
			.trim();
		if (candidate && !/Request for Comments:|ISSN:|Category:/i.test(candidate)) {
			title = candidate;
		}
	}

	let abstract = '';
	if (abstractIdx >= 0) {
		const para = [];
		let started = false;
		for (let i = abstractIdx + 1; i < Math.min(lines.length, abstractIdx + 45); i += 1) {
			const trimmed = lines[i].trim();
			if (!trimmed) {
				if (started) break;
				continue;
			}
			if (/^(Status of This Memo|Copyright Notice|Table of Contents|1\.\s)/i.test(trimmed)) {
				break;
			}
			started = true;
			para.push(trimmed);
		}
		abstract = para.join(' ').replace(/\s+/g, ' ').trim();
		if (abstract.length > 260) {
			abstract = `${abstract.slice(0, 257).replace(/\s+\S*$/, '')}…`;
		}
	}

	return { title, abstract };
}

/**
 * Parse docs/rfc/rfcs.yml into a compact local offline RFC lookup map.
 * @returns {Promise<Record<string, { number: number, id: string, title: string, abstract: string, href: string, url: string, fileCount: number }>>}
 */
async function buildLocalRfcRegistry() {
	const yamlPath = join(DOCS_ROOT, 'rfc/rfcs.yml');
	const raw = await readFile(yamlPath, 'utf8');
	/** @type {Record<string, any>} */
	const registry = {};
	/** @type {any} */
	let current = null;

	for (const line of raw.split(/\r?\n/)) {
		const itemStart = line.match(/^  - rfc:\s*(\d+)\s*$/);
		if (itemStart) {
			const num = Number(itemStart[1]);
			current = {
				number: num,
				id: `RFC ${num}`,
				title: '',
				file: '',
				url: `https://datatracker.ietf.org/doc/html/rfc${num}`,
				fileCount: 0
			};
			registry[String(num)] = current;
			continue;
		}
		if (!current) continue;

		const field = line.match(/^    (title|file|url):\s*(.+)$/);
		if (field) {
			current[field[1]] = unquoteYaml(field[2]);
			continue;
		}

		if (/^      - path:\s+/.test(line)) {
			current.fileCount += 1;
		}
	}

	/** @type {Record<string, any>} */
	const out = {};
	for (const key of Object.keys(registry).sort((a, b) => Number(a) - Number(b))) {
		const rfc = registry[key];
		const relFromDocs = rfc.file.replace(/^docs\//, '');
		const route = routeFromFile(relFromDocs);
		let title = rfc.title;
		let abstract = '';
		try {
			const txt = await readFile(join(DOCS_ROOT, relFromDocs), 'utf8');
			const meta = extractRfcMeta(txt, rfc.title);
			title = meta.title;
			abstract = meta.abstract;
		} catch {
			// Keep YAML fallback if the plain-text file cannot be read.
		}
		out[key] = {
			number: rfc.number,
			id: rfc.id,
			title,
			abstract,
			href: hrefFromRoute(route),
			url: rfc.url,
			fileCount: rfc.fileCount
		};
	}
	return out;
}

async function main() {
	const generatedAt = new Date().toISOString();
	const tree = await buildTree(DOCS_ROOT);
	const payload = {
		generatedAt,
		index: {
			id: '__index__',
			label: 'Documentation',
			href: '/docs',
			compiled: true
		},
		tree
	};

	await mkdir(dirname(OUT_FILE), { recursive: true });
	await writeFile(OUT_FILE, `${JSON.stringify(payload, null, 2)}\n`, 'utf8');
	console.log(`Wrote ${OUT_FILE} (${tree.length} top-level entries)`);

	const searchPayload = {
		generatedAt,
		pages: searchPages.sort((a, b) => a.label.localeCompare(b.label))
	};

	await writeFile(SEARCH_OUT_FILE, `${JSON.stringify(searchPayload)}\n`, 'utf8');
	console.log(`Wrote ${SEARCH_OUT_FILE} (${searchPages.length} pages)`);

	const [dcpSpecs, localRfcs] = await Promise.all([
		buildDcpSpecRegistry(),
		buildLocalRfcRegistry()
	]);
	const protocolModule = `// Auto-generated by landing/scripts/generate-documentation-tree.mjs. Do not edit manually.\nexport const dcpSpecs = ${JSON.stringify(dcpSpecs, null, '\t')};\nexport const localRfcs = ${JSON.stringify(localRfcs, null, '\t')};\n`;
	await writeFile(PROTOCOL_REFS_OUT_FILE, protocolModule, 'utf8');
	console.log(
		`Wrote ${PROTOCOL_REFS_OUT_FILE} (${Object.keys(dcpSpecs).length} DCP specs, ${Object.keys(localRfcs).length} offline RFCs)`
	);
}

main().catch((error) => {
	console.error(error);
	process.exit(1);
});
