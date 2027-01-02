/** @param {string} inner */
function firstTypeArg(inner) {
	let depth = 0;
	for (let i = 0; i < inner.length; i++) {
		const c = inner[i];
		if (c === '<') depth += 1;
		else if (c === '>') depth -= 1;
		else if (c === ',' && depth === 0) return inner.slice(0, i).trim();
	}
	return inner.trim();
}

/** @param {string} rustType @returns {unknown} */
export function defaultValueForType(rustType) {
	const t = rustType.trim();

	const option = t.match(/^Option\s*<([\s\S]+)>$/);
	if (option) return null;

	const result = t.match(/^Result\s*<([\s\S]+)>$/);
	if (result) return defaultValueForType(firstTypeArg(result[1]));

	if (/^Vec\s*</.test(t) || /^\[/.test(t)) return [];
	if (/^(HashMap|BTreeMap|Map)\s*</.test(t)) return {};

	if (/^(u8|u16|u32|u64|u128|usize|i8|i16|i32|i64|i128|isize|f32|f64)$/.test(t)) return 1;
	if (t === 'bool') return true;
	if (t === 'String' || t === 'str' || /^&('static\s+)?str$/.test(t) || t.startsWith("&'")) return '';
	if (t === '()') return null;

	return {};
}

/** @param {string} raw @param {string} rustType @returns {unknown} */
export function parseInputValue(raw, rustType) {
	const trimmed = raw.trim();
	const t = rustType.trim();

	if (/^Option\s*</.test(t) && (trimmed === '' || trimmed === 'null')) return null;

	if (trimmed === '') {
		if (t === 'String' || t === 'str' || /^&('static\s+)?str$/.test(t) || t.startsWith("&'")) {
			return '';
		}
		return defaultValueForType(t);
	}

	try {
		return JSON.parse(trimmed);
	} catch {
		return raw;
	}
}

/** @param {unknown} value @returns {string} */
export function formatInputValue(value) {
	if (value === null || value === undefined) return '';
	if (typeof value === 'string') return value;
	return JSON.stringify(value, null, 2);
}

/** Serde `rename_all = "camelCase"` key for a Rust field name. @param {string} name */
export function jsonFieldKey(name) {
	return name.replace(/_([a-z0-9])/g, (_, ch) => ch.toUpperCase());
}

/** @param {string} inner @param {string} sep */
function splitTop(inner, sep) {
	const parts = [];
	let depth = 0;
	let start = 0;
	for (let i = 0; i < inner.length; i++) {
		const c = inner[i];
		if (c === '<' || c === '(') depth += 1;
		else if (c === '>' || c === ')') depth -= 1;
		else if (c === sep && depth === 0) {
			parts.push(inner.slice(start, i).trim());
			start = i + 1;
		}
	}
	const last = inner.slice(start).trim();
	if (last) parts.push(last);
	return parts;
}

/** @param {string} rustType */
function splitTuple(rustType) {
	if (!rustType.startsWith('(') || !rustType.endsWith(')')) return null;
	const inner = rustType.slice(1, -1).trim();
	if (!inner.includes(',')) return null;
	return splitTop(inner, ',');
}

/**
 * @typedef {{
 *   optional: boolean,
 *   kind: 'struct' | 'enum' | 'tuple' | 'scalar',
 *   rustType: string,
 *   type?: import('./api.js').ApiType,
 *   items?: string[]
 * }} TypeShape
 */

/** @param {string} rustType @param {Map<string, import('./api.js').ApiType>} typeByName @returns {TypeShape} */
export function shapeOf(rustType, typeByName) {
	const t = rustType.trim();
	const option = t.match(/^Option\s*<([\s\S]+)>$/);
	if (option) {
		const inner = shapeOf(option[1], typeByName);
		return { ...inner, optional: true };
	}
	const items = splitTuple(t);
	if (items) return { optional: false, kind: 'tuple', rustType: t, items };
	const ident = t.match(/^([A-Za-z_][A-Za-z0-9_]*)$/);
	if (ident) {
		const found = typeByName.get(ident[1]);
		if (found?.kind === 'struct') {
			return { optional: false, kind: 'struct', rustType: t, type: found };
		}
		if (found?.kind === 'enum') {
			return { optional: false, kind: 'enum', rustType: t, type: found };
		}
	}
	return { optional: false, kind: 'scalar', rustType: t };
}

/** @param {TypeShape} shape */
export function isFieldTable(shape) {
	if (shape.kind === 'struct') return (shape.type?.fields.length ?? 0) > 0;
	if (shape.kind === 'tuple') return (shape.items?.length ?? 0) > 0;
	if (shape.kind === 'enum' && shape.type) return shape.type.fields.length > 0;
	return false;
}

/** @typedef {{ name: string, type: string }} VariantField */
/** @typedef {{ name: string, kind: 'unit' | 'struct' | 'tuple', fields: VariantField[], types: string[] }} EnumVariant */

/** @param {string} text @param {number} start @param {string} open @param {string} close */
function readBalanced(text, start, open, close) {
	let depth = 0;
	for (let i = start; i < text.length; i++) {
		if (text[i] === open) depth += 1;
		else if (text[i] === close) {
			depth -= 1;
			if (depth === 0) return { text: text.slice(start + 1, i), end: i + 1 };
		}
	}
	return { text: text.slice(start + 1), end: text.length };
}

/** @param {string} text @returns {VariantField[]} */
function parseFieldList(text) {
	const fields = [];
	for (const line of text.split('\n')) {
		const trimmed = line.trim();
		if (!trimmed || trimmed.startsWith('/') || trimmed.startsWith('#')) continue;
		const match = trimmed.match(
			/^(?:pub(?:\([^)]*\))?\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.+?)\s*,?\s*$/
		);
		if (!match) continue;
		fields.push({ name: match[1], type: match[2].replace(/,\s*$/, '').trim() });
	}
	return fields;
}

/** @param {string} source @returns {EnumVariant[]} */
function parseEnumSource(source) {
	const start = source.indexOf('{');
	const end = source.lastIndexOf('}');
	if (start < 0 || end <= start) return [];
	const body = source.slice(start + 1, end);
	const variants = [];
	let i = 0;

	function skipTrivia() {
		while (i < body.length) {
			if (/\s/.test(body[i])) {
				i += 1;
				continue;
			}
			if (body.startsWith('//', i)) {
				const nl = body.indexOf('\n', i);
				i = nl < 0 ? body.length : nl + 1;
				continue;
			}
			if (body.startsWith('/*', i)) {
				const close = body.indexOf('*/', i + 2);
				i = close < 0 ? body.length : close + 2;
				continue;
			}
			if (body[i] === '#' && body[i + 1] === '[') {
				i += 2;
				let depth = 1;
				while (i < body.length && depth) {
					if (body[i] === '[') depth += 1;
					else if (body[i] === ']') depth -= 1;
					i += 1;
				}
				continue;
			}
			break;
		}
	}

	while (i < body.length) {
		skipTrivia();
		if (i >= body.length) break;
		const nameMatch = body.slice(i).match(/^([A-Za-z_][A-Za-z0-9_]*)/);
		if (!nameMatch) {
			i += 1;
			continue;
		}
		const name = nameMatch[1];
		i += name.length;
		skipTrivia();
		if (body[i] === '{') {
			const inner = readBalanced(body, i, '{', '}');
			i = inner.end;
			variants.push({ name, kind: 'struct', fields: parseFieldList(inner.text), types: [] });
		} else if (body[i] === '(') {
			const inner = readBalanced(body, i, '(', ')');
			i = inner.end;
			variants.push({
				name,
				kind: 'tuple',
				fields: [],
				types: splitTop(inner.text, ',').filter(Boolean)
			});
		} else {
			variants.push({ name, kind: 'unit', fields: [], types: [] });
			if (body[i] === '=') {
				while (i < body.length && body[i] !== ',') i += 1;
			}
		}
		skipTrivia();
		if (body[i] === ',') i += 1;
	}

	return variants;
}

/** @param {import('./api.js').ApiType} apiType @returns {EnumVariant[]} */
export function enumVariants(apiType) {
	const parsed = parseEnumSource(apiType.source || '');
	if (parsed.length) return parsed;
	return (apiType.fields || []).map((field) => ({
		name: field.name,
		kind: /** @type {'unit' | 'struct'} */ (field.type === 'unit' ? 'unit' : 'struct'),
		fields: [],
		types: []
	}));
}

/** @param {EnumVariant} variant @param {Map<string, import('./api.js').ApiType>} typeByName @param {number} [depth] */
export function variantValue(variant, typeByName, depth = 0) {
	if (variant.kind === 'unit') return variant.name;
	if (variant.kind === 'tuple') {
		const items = variant.types.map((item) => defaultFor(item, typeByName, depth + 1));
		return { [variant.name]: items.length === 1 ? items[0] : items };
	}
	/** @type {Record<string, unknown>} */
	const obj = {};
	for (const field of variant.fields) {
		obj[jsonFieldKey(field.name)] = defaultFor(field.type, typeByName, depth + 1);
	}
	return { [variant.name]: obj };
}

/** @param {string} rustType @param {Map<string, import('./api.js').ApiType>} typeByName @param {number} [depth] @returns {unknown} */
export function defaultFor(rustType, typeByName, depth = 0) {
	if (depth > 6) return null;
	const shape = shapeOf(rustType, typeByName);
	if (shape.optional) return null;
	if (shape.kind === 'struct' && shape.type) {
		/** @type {Record<string, unknown>} */
		const obj = {};
		for (const field of shape.type.fields) {
			obj[jsonFieldKey(field.name)] = defaultFor(field.type, typeByName, depth + 1);
		}
		return obj;
	}
	if (shape.kind === 'enum' && shape.type) {
		const first = enumVariants(shape.type)[0];
		return first ? variantValue(first, typeByName, depth + 1) : null;
	}
	if (shape.kind === 'tuple' && shape.items) {
		return shape.items.map((item) => defaultFor(item, typeByName, depth + 1));
	}
	return defaultValueForType(rustType);
}

/** @param {string} methodName @param {unknown[]} paramsArray @param {number} [id] */
export function buildRpcRequest(methodName, paramsArray, id = 1) {
	return {
		jsonrpc: '2.0',
		id,
		method: methodName,
		params: paramsArray
	};
}

/** @param {string} value */
function shellSingleQuote(value) {
	return `'${String(value).replace(/'/g, `'\\''`)}'`;
}

/** @param {string} value */
function shellAccountsPath(value) {
	const path = String(value);
	if (path === '~') return '"$HOME"';
	if (path.startsWith('~/')) {
		return `"$HOME/${path.slice(2).replace(/"/g, '\\"')}"`;
	}
	return shellSingleQuote(path);
}

/** @typedef {{ accountsPath?: string, binaryPath?: string, useJq?: boolean }} SampleRuntimeOptions */

/** @param {SampleRuntimeOptions} [options] */
function resolveRuntime(options = {}) {
	return {
		accountsPath: options.accountsPath?.trim() || './accounts',
		binaryPath: options.binaryPath?.trim() || 'deltachat-rpc-server',
		useJq: options.useJq === true
	};
}

/** @param {{ jsonrpc: string, id: number, method: string, params: unknown[] }} request @param {SampleRuntimeOptions} [options] */
export function buildShellSample(request, options) {
	const { accountsPath, binaryPath, useJq } = resolveRuntime(options);
	const json = JSON.stringify(request);
	const escaped = json.replace(/'/g, `'\\''`);
	const binary = /^[A-Za-z0-9_./-]+$/.test(binaryPath) ? binaryPath : shellSingleQuote(binaryPath);
	const tail = useJq ? 'head -n 1 | jq .' : 'head -n 1';
	return `( printf '%s\\n' '${escaped}'; sleep 1 ) \\
  | DC_ACCOUNTS_PATH=${shellAccountsPath(accountsPath)} ${binary} \\
  | ${tail}`;
}

/** @param {unknown} value @returns {string} */
function pythonLiteral(value) {
	if (value === null || value === undefined) return 'None';
	if (value === true) return 'True';
	if (value === false) return 'False';
	if (typeof value === 'number') return Number.isFinite(value) ? String(value) : 'None';
	if (typeof value === 'string') return JSON.stringify(value);
	if (Array.isArray(value)) return `[${value.map(pythonLiteral).join(', ')}]`;
	if (typeof value === 'object') {
		const entries = Object.entries(value).map(
			([key, entry]) => `${JSON.stringify(key)}: ${pythonLiteral(entry)}`
		);
		return `{${entries.join(', ')}}`;
	}
	return 'None';
}

/** @param {string} name */
function camelRpcName(name) {
	return name.replace(/_([a-zA-Z0-9])/g, (_, char) => char.toUpperCase());
}

/** @param {{ jsonrpc: string, id: number, method: string, params: unknown[] }} request @param {SampleRuntimeOptions} [options] */
export function buildPythonLibrarySample(request, options) {
	const { accountsPath, binaryPath } = resolveRuntime(options);
	const args = request.params.map(pythonLiteral).join(', ');
	const call = args ? `rpc.${request.method}(${args})` : `rpc.${request.method}()`;
	return `from deltachat_rpc_client import Rpc

rpc = Rpc(
    accounts_dir=${pythonLiteral(accountsPath)},
    rpc_server_path=${pythonLiteral(binaryPath)},
)
rpc.start()
print(${call})
rpc.close()`;
}

/** @param {{ jsonrpc: string, id: number, method: string, params: unknown[] }} request @param {SampleRuntimeOptions} [options] */
export function buildJsLibrarySample(request, options) {
	const { accountsPath, binaryPath } = resolveRuntime(options);
	const args = request.params.map((value) => JSON.stringify(value)).join(', ');
	const call = args
		? `dc.rpc.${camelRpcName(request.method)}(${args})`
		: `dc.rpc.${camelRpcName(request.method)}()`;
	return `import { startDeltaChat } from "@deltachat/stdio-rpc-server";

process.env.DELTA_CHAT_RPC_SERVER = ${JSON.stringify(binaryPath)};
const dc = startDeltaChat(${JSON.stringify(accountsPath)});
console.log(await ${call});
dc.close();`;
}

/** @param {{ jsonrpc: string, id: number, method: string, params: unknown[] }} request @param {SampleRuntimeOptions} [options] */
export function buildPythonSample(request, options) {
	const { accountsPath, binaryPath, useJq } = resolveRuntime(options);
	const payload = JSON.stringify(request, null, 2).replace(/'''/g, "\\'\\'\\'");
	const accountsLiteral = JSON.stringify(accountsPath);
	const binaryLiteral = JSON.stringify(binaryPath);
	const printLine = useJq
		? `print(json.dumps(json.loads(proc.stdout.readline()), indent=2))`
		: `print(proc.stdout.readline(), end="")`;
	return `import json
import os
import subprocess

request = json.loads('''${payload}''')

env = os.environ.copy()
env["DC_ACCOUNTS_PATH"] = ${accountsLiteral}
proc = subprocess.Popen(
    [${binaryLiteral}],
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
    text=True,
    env=env,
)
assert proc.stdin and proc.stdout
proc.stdin.write(json.dumps(request) + "\\n")
proc.stdin.flush()
${printLine}
proc.terminate()`;
}

/** @param {{ jsonrpc: string, id: number, method: string, params: unknown[] }} request @param {SampleRuntimeOptions} [options] */
export function buildJsSample(request, options) {
	const { accountsPath, binaryPath, useJq } = resolveRuntime(options);
	const payload = JSON.stringify(request, null, 2);
	const accountsLiteral = JSON.stringify(accountsPath);
	const binaryLiteral = JSON.stringify(binaryPath);
	const onData = useJq
		? `proc.stdout.on("data", (chunk) => {
  const line = chunk.toString().trim();
  if (!line) return;
  console.log(JSON.stringify(JSON.parse(line), null, 2));
});`
		: `proc.stdout.on("data", (chunk) => process.stdout.write(chunk));`;
	return `import { spawn } from "node:child_process";

const request = ${payload};

const proc = spawn(${binaryLiteral}, [], {
  env: { ...process.env, DC_ACCOUNTS_PATH: ${accountsLiteral} },
  stdio: ["pipe", "pipe", "inherit"],
});
proc.stdin.write(JSON.stringify(request) + "\\n");
proc.stdin.end();
${onData}`;
}
