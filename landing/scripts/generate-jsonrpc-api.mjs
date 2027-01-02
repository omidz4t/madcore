#!/usr/bin/env node

import { execSync } from 'node:child_process';
import { mkdir, readdir, readFile, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = dirname(fileURLToPath(import.meta.url));
const LANDING_ROOT = join(__dirname, '..');
const REPO_ROOT = join(LANDING_ROOT, '..');
const API_RS_FILE = join(REPO_ROOT, 'crates/deltachat-jsonrpc/src/api.rs');
const API_TYPES_DIR = join(REPO_ROOT, 'crates/deltachat-jsonrpc/src/api/types');
const SPECS_DIR = join(REPO_ROOT, 'docs/specs');
const CARGO_TOML_FILE = join(REPO_ROOT, 'Cargo.toml');
const OUTPUT_PATH = join(LANDING_ROOT, 'src/lib/assets/jsonrpc-api.json');

const REPO_URL = 'https://github.com/omidz4t/madcore';
const API_RS_REL_PATH = 'crates/deltachat-jsonrpc/src/api.rs';
const API_TYPES_REL_DIR = 'crates/deltachat-jsonrpc/src/api/types';

const SECTION_SEPARATOR = /^\s*\/\/ -+\s*$/;
const DOC_LINE = /^\s*\/\/\/\s?(.*)$/;
const ATTR_LINE = /^\s*#\[/;
const ASYNC_FN = /^\s*async fn\s+/;
const LINE_COMMENT = /^\s*\/\/\s?(.*)$/;
const PUB_TYPE = /^(?:pub(?:\([^)]*\))?\s+)?(struct|enum)\s+(\w+)/;

/**
 * @param {string} source
 * @returns {string}
 */
function extractRpcImplBlock(source) {
	const lines = source.split('\n');
	let implLineIdx = -1;

	for (let i = 0; i < lines.length - 1; i++) {
		if (/^#\[rpc\(/.test(lines[i]) && /^impl CommandApi \{/.test(lines[i + 1])) {
			implLineIdx = i + 1;
			break;
		}
	}

	if (implLineIdx === -1) {
		throw new Error('Could not find #[rpc] impl CommandApi block in api.rs');
	}

	let depth = 0;
	const blockLines = [];

	for (let i = implLineIdx; i < lines.length; i++) {
		const line = lines[i];
		blockLines.push(line);

		for (const ch of line) {
			if (ch === '{') depth++;
			if (ch === '}') depth--;
		}

		if (i > implLineIdx && depth === 0) {
			break;
		}
	}

	return blockLines.join('\n');
}

/**
 * @param {string} paramsStr
 * @returns {string[]}
 */
function splitParams(paramsStr) {
	const params = [];
	let current = '';
	let angle = 0;
	let paren = 0;
	let bracket = 0;

	for (const ch of paramsStr) {
		if (ch === '<') angle++;
		else if (ch === '>') angle--;
		else if (ch === '(') paren++;
		else if (ch === ')') paren--;
		else if (ch === '[') bracket++;
		else if (ch === ']') bracket--;
		else if (ch === ',' && angle === 0 && paren === 0 && bracket === 0) {
			if (current.trim()) params.push(current.trim());
			current = '';
			continue;
		}
		current += ch;
	}

	if (current.trim()) params.push(current.trim());
	return params;
}

/**
 * @param {string} param
 * @returns {{ name: string, type: string } | null}
 */
function parseParam(param) {
	const trimmed = param.trim();
	if (/^&mut\s+self$/.test(trimmed) || /^&self$/.test(trimmed)) {
		return null;
	}

	const match = trimmed.match(/^(_?\w+)\s*:\s*(.+)$/s);
	if (!match) return null;

	return { name: match[1], type: match[2].trim() };
}

/**
 * @param {string} signatureText
 */
function parseFunctionSignature(signatureText) {
	const normalized = signatureText.replace(/\s+/g, ' ').trim();
	const match = normalized.match(/^async fn\s+(\w+)\s*\(([\s\S]*?)\)(?:\s*->\s*([\s\S]+))?$/);

	if (!match) {
		throw new Error(`Could not parse function signature: ${normalized}`);
	}

	const inputs = splitParams(match[2])
		.map(parseParam)
		.filter((param) => param !== null);

	const output = match[3]?.trim().replace(/\s+\{$/, '') ?? null;

	return { name: match[1], inputs, output };
}

/**
 * @param {string} source
 */
export function parseApiRsSource(source) {
	const block = extractRpcImplBlock(source);
	const lines = block.split('\n');
	const functions = [];
	const sections = [];
	const sectionFunctions = new Map();

	let depth = 0;
	let currentSection = null;
	let pendingDoc = [];
	let signatureLines = [];
	let collectingSignature = false;
	let fnSourceStart = null;

	for (let i = 0; i < lines.length; i++) {
		const line = lines[i];
		const depthBefore = depth;

		for (const ch of line) {
			if (ch === '{') depth++;
			if (ch === '}') depth--;
		}

		if (depthBefore !== 1) {
			if (depthBefore > 1 && depth === 1) {
				if (fnSourceStart !== null && functions.length > 0) {
					functions[functions.length - 1].source = lines.slice(fnSourceStart, i + 1).join('\n');
				}
				fnSourceStart = null;
				pendingDoc = [];
				signatureLines = [];
				collectingSignature = false;
			}
			continue;
		}

		if (
			SECTION_SEPARATOR.test(line) &&
			i + 2 < lines.length &&
			SECTION_SEPARATOR.test(lines[i + 2])
		) {
			const titleMatch = lines[i + 1].match(/^\s*\/\/\s*(.+)\s*$/);
			if (titleMatch) {
				currentSection = titleMatch[1].trim();
				if (!sectionFunctions.has(currentSection)) {
					sectionFunctions.set(currentSection, []);
					sections.push({ title: currentSection, functions: sectionFunctions.get(currentSection) });
				}
				i += 2;
				continue;
			}
		}

		const docMatch = line.match(DOC_LINE);
		if (docMatch) {
			pendingDoc.push(docMatch[1]);
			continue;
		}

		if (ATTR_LINE.test(line)) {
			continue;
		}

		if (ASYNC_FN.test(line) || collectingSignature) {
			if (fnSourceStart === null) fnSourceStart = i;
			collectingSignature = true;
			signatureLines.push(line);

			if (line.includes('{')) {
				const signatureText = signatureLines.join('\n').replace(/\s*\{[\s\S]*$/, '');
				const parsed = parseFunctionSignature(signatureText);
				const fn = {
					name: parsed.name,
					section: currentSection,
					doc: [...pendingDoc],
					inputs: parsed.inputs,
					output: parsed.output,
					source: ''
				};

				functions.push(fn);
				if (currentSection) {
					sectionFunctions.get(currentSection)?.push(parsed.name);
				}

				pendingDoc = [];
				signatureLines = [];
				collectingSignature = false;
			}
		}
	}

	return { sections, functions };
}

/**
 * @param {string} body
 */
function parseStructFields(body) {
	const fields = [];
	let pendingFieldDoc = [];
	const lines = body.split('\n');
	let depth = 0;

	for (const line of lines) {
		const depthBefore = depth;
		for (const ch of line) {
			if (ch === '{') depth++;
			if (ch === '}') depth--;
		}

		if (depthBefore > 0) {
			const docMatch = line.match(DOC_LINE);
			if (docMatch) {
				pendingFieldDoc.push(docMatch[1]);
				continue;
			}

			if (ATTR_LINE.test(line) || /^\s*$/.test(line)) {
				continue;
			}

			const fieldMatch = line.match(/^\s*(?:pub\s+)?(\w+)\s*:\s*(.+?)(?:,\s*)?$/);
			if (fieldMatch) {
				fields.push({
					name: fieldMatch[1],
					type: fieldMatch[2].trim().replace(/,\s*$/, ''),
					...(pendingFieldDoc.length ? { doc: [...pendingFieldDoc] } : {})
				});
				pendingFieldDoc = [];
			}
		}
	}

	return fields;
}

/**
 * @param {string} body
 */
function parseEnumVariants(body) {
	const variants = [];
	const lines = body.split('\n');
	let depth = 0;

	for (const line of lines) {
		const trimmed = line.trim();
		if (!trimmed || trimmed.startsWith('#') || trimmed.startsWith('//')) continue;

		const depthBefore = depth;
		for (const ch of line) {
			if (ch === '{') depth++;
			if (ch === '}') depth--;
		}

		if (depthBefore !== 0) continue;

		const nameMatch = trimmed.match(/^(\w+)/);
		if (!nameMatch) continue;

		variants.push({
			name: nameMatch[1],
			type: trimmed.includes('{') ? 'struct' : trimmed.includes('(') ? 'tuple' : 'unit'
		});
	}

	return variants;
}

/**
 * @param {string} source
 * @param {string} moduleName
 */
export function parseTypesRsSource(source, moduleName) {
	const lines = source.split('\n');
	const types = [];
	let pendingDoc = [];
	let i = 0;

	while (i < lines.length) {
		const line = lines[i];

		const docMatch = line.match(DOC_LINE);
		if (docMatch) {
			pendingDoc.push(docMatch[1]);
			i++;
			continue;
		}

		const lineCommentMatch = line.match(LINE_COMMENT);
		if (lineCommentMatch && !line.match(DOC_LINE)) {
			pendingDoc.push(lineCommentMatch[1]);
			i++;
			continue;
		}

		if (/^\s*$/.test(line)) {
			if (pendingDoc.length) pendingDoc.push('');
			i++;
			continue;
		}

		if (ATTR_LINE.test(line)) {
			i++;
			continue;
		}

		const typeMatch = line.match(PUB_TYPE);
		if (typeMatch) {
			const kind = typeMatch[1];
			const name = typeMatch[2];
			const sourceStart = i;
			let depth = 0;
			let started = false;
			let end = i;

			for (let j = i; j < lines.length; j++) {
				for (const ch of lines[j]) {
					if (ch === '{') {
						depth++;
						started = true;
					}
					if (ch === '}') depth--;
				}

				if (started && depth === 0) {
					end = j;
					break;
				}
				if (!started && lines[j].trim().endsWith(';')) {
					end = j;
					break;
				}
			}

			const typeSource = lines.slice(sourceStart, end + 1).join('\n');
			const bodyMatch = typeSource.match(/\{([\s\S]*)\}\s*$/);
			const body = bodyMatch?.[1] ?? '';
			const fields =
				kind === 'struct' ? parseStructFields(`{${body}}`) : parseEnumVariants(body);

			const trimmedDoc = [...pendingDoc];
			while (trimmedDoc.length && trimmedDoc[trimmedDoc.length - 1] === '') {
				trimmedDoc.pop();
			}

			types.push({
				name,
				kind,
				module: moduleName,
				doc: trimmedDoc,
				fields,
				source: typeSource
			});

			pendingDoc = [];
			i = end + 1;
			continue;
		}

		pendingDoc = [];
		i++;
	}

	return types;
}

/** @param {string} name */
function escapeRegex(name) {
	return name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

/**
 * @param {string} typeStr
 * @param {ReadonlySet<string>} typeNames
 */
export function typeSpans(typeStr, typeNames) {
	if (!typeStr) return [];
	if (typeNames.size === 0) return [{ text: typeStr, type: null }];

	const names = [...typeNames].sort((a, b) => b.length - a.length);
	const re = new RegExp(`\\b(?:${names.map(escapeRegex).join('|')})\\b`, 'g');
	const spans = [];
	let last = 0;

	for (const match of typeStr.matchAll(re)) {
		const index = match.index ?? 0;
		if (index > last) spans.push({ text: typeStr.slice(last, index), type: null });
		spans.push({ text: match[0], type: match[0] });
		last = index + match[0].length;
	}

	if (last < typeStr.length) spans.push({ text: typeStr.slice(last), type: null });
	if (spans.length === 0) spans.push({ text: typeStr, type: null });
	return spans;
}

/** @param {Array<{ text: string, type: string | null }>} spans */
function hasLinkedType(spans) {
	return spans.some((span) => span.type);
}

/**
 * @param {{ functions?: any[], types?: any[] }} payload
 */
export function linkPayload(payload) {
	const typeNames = new Set((payload.types ?? []).map((type) => type.name));

	for (const fn of payload.functions ?? []) {
		for (const input of fn.inputs ?? []) {
			const spans = typeSpans(input.type, typeNames);
			if (hasLinkedType(spans)) input.spans = spans;
			else delete input.spans;
		}

		if (fn.output) {
			const spans = typeSpans(fn.output, typeNames);
			if (hasLinkedType(spans)) fn.outputSpans = spans;
			else delete fn.outputSpans;
		} else {
			delete fn.outputSpans;
		}
	}

	for (const type of payload.types ?? []) {
		for (const field of type.fields ?? []) {
			const spans = typeSpans(field.type, typeNames);
			if (hasLinkedType(spans)) field.spans = spans;
			else delete field.spans;
		}
	}

	return payload;
}

function readGitInfo() {
	try {
		const commit = execSync('git rev-parse HEAD', { cwd: REPO_ROOT, encoding: 'utf8' }).trim();
		const branch = execSync('git rev-parse --abbrev-ref HEAD', {
			cwd: REPO_ROOT,
			encoding: 'utf8'
		}).trim();
		return { commit, commitShort: commit.slice(0, 7), branch };
	} catch {
		return { commit: 'main', commitShort: 'main', branch: 'main' };
	}
}

async function readCrateVersion() {
	try {
		const toml = await readFile(CARGO_TOML_FILE, 'utf8');
		const match = toml.match(/^\s*version\s*=\s*"([^"]+)"/m);
		return match?.[1] ?? 'dev';
	} catch {
		return 'dev';
	}
}

function parseSpecFrontmatter(text) {
	const parts = text.split('---');
	if (parts.length < 3) return null;
	const fm = parts[1];
	/** @type {Record<string, any>} */
	const meta = {};
	let currentList = null;

	for (const raw of fm.split('\n')) {
		const trimmed = raw.trim();
		if (!trimmed || trimmed.startsWith('#')) continue;
		if (raw.startsWith('  - ') || raw.startsWith('- ')) {
			if (currentList) {
				meta[currentList].push(raw.split('- ', 1)[1]?.trim() ?? raw.slice(raw.indexOf('- ') + 2).trim());
			}
			continue;
		}
		const colon = raw.indexOf(':');
		if (colon === -1) continue;
		const key = raw.slice(0, colon).trim();
		const val = raw.slice(colon + 1).trim();
		if (val === '[]') {
			meta[key] = [];
			currentList = null;
		} else if (val === '') {
			meta[key] = [];
			currentList = key;
		} else {
			meta[key] = val.replace(/^['"]|['"]$/g, '');
			currentList = null;
		}
	}
	return meta;
}

async function readDcpLinks() {
	/** @type {Map<string, Array<{ id: string, title: string, status: string, href: string }>>} */
	const methodDcps = new Map();
	/** @type {Map<string, Array<{ id: string, title: string, status: string, href: string }>>} */
	const typeDcps = new Map();

	let entries = [];
	try {
		entries = await readdir(SPECS_DIR, { withFileTypes: true });
	} catch {
		return { methodDcps, typeDcps };
	}

	const specFiles = entries
		.filter((entry) => entry.isFile() && /^dcp-(?:\d{4}|x\d{3})\.md$/i.test(entry.name))
		.map((entry) => entry.name)
		.sort((a, b) => a.localeCompare(b));

	for (const file of specFiles) {
		const text = await readFile(join(SPECS_DIR, file), 'utf8');
		const meta = parseSpecFrontmatter(text);
		if (!meta?.id) continue;

		const ref = {
			id: String(meta.id),
			title: String(meta.title ?? meta.id),
			status: String(meta.status ?? ''),
			href: `/docs/specs/${file.replace(/\.md$/i, '')}`
		};

		for (const method of meta.jsonrpc_methods ?? []) {
			if (!methodDcps.has(method)) methodDcps.set(method, []);
			methodDcps.get(method).push(ref);
		}
		for (const typeName of meta.jsonrpc_types ?? []) {
			if (!typeDcps.has(typeName)) typeDcps.set(typeName, []);
			typeDcps.get(typeName).push(ref);
		}
	}

	return { methodDcps, typeDcps };
}

export async function generateJsonRpcApi() {
	const [apiSource, dirEntries, version, { methodDcps, typeDcps }] = await Promise.all([
		readFile(API_RS_FILE, 'utf8'),
		readdir(API_TYPES_DIR, { withFileTypes: true }),
		readCrateVersion(),
		readDcpLinks()
	]);

	const git = readGitInfo();
	const { sections, functions } = parseApiRsSource(apiSource);

	const moduleNames = dirEntries
		.filter((entry) => entry.isFile() && entry.name.endsWith('.rs') && entry.name !== 'mod.rs')
		.map((entry) => entry.name.replace(/\.rs$/, ''))
		.sort((a, b) => a.localeCompare(b));

	const typeModules = [];
	const types = [];

	for (const moduleName of moduleNames) {
		const source = await readFile(join(API_TYPES_DIR, `${moduleName}.rs`), 'utf8');
		const moduleTypes = parseTypesRsSource(source, moduleName);
		if (moduleTypes.length === 0) continue;

		typeModules.push({
			module: moduleName,
			sourcePath: `${API_TYPES_REL_DIR}/${moduleName}.rs`,
			sourceUrl: `${REPO_URL}/blob/${git.commit}/${API_TYPES_REL_DIR}/${moduleName}.rs`,
			types: moduleTypes.map((entry) => entry.name)
		});
		types.push(...moduleTypes);
	}

	for (const fn of functions) {
		const linked = methodDcps.get(fn.name);
		if (linked?.length) fn.dcps = linked;
	}
	for (const type of types) {
		const linked = typeDcps.get(type.name);
		if (linked?.length) type.dcps = linked;
	}

	const payload = linkPayload({
		meta: {
			version,
			branch: git.branch,
			commit: git.commit,
			commitShort: git.commitShort,
			sourcePath: API_RS_REL_PATH,
			sourceUrl: `${REPO_URL}/blob/${git.commit}/${API_RS_REL_PATH}`,
			typesDirUrl: `${REPO_URL}/blob/${git.commit}/${API_TYPES_REL_DIR}`,
			commitUrl: `${REPO_URL}/commit/${git.commit}`,
			generatedAt: new Date().toISOString()
		},
		sections,
		functions,
		typeModules,
		types
	});

	await mkdir(dirname(OUTPUT_PATH), { recursive: true });
	await writeFile(OUTPUT_PATH, `${JSON.stringify(payload, null, 2)}\n`, 'utf8');
	return payload;
}

const invokedDirectly =
	process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1];

if (invokedDirectly) {
	generateJsonRpcApi()
		.then((payload) => {
			console.log(
				`Generated jsonrpc-api.json (${payload.functions.length} methods, ${payload.types.length} types across ${payload.sections.length} sections)`
			);
		})
		.catch((error) => {
			console.error(error instanceof Error ? error.message : error);
			process.exitCode = 1;
		});
}
