/** @typedef {{ text: string, type: string | null }} TypeSpan */
/** @typedef {{ id: string, title: string, status: string, href: string }} ApiDcpRef */
/** @typedef {{ name: string, type: string, spans?: TypeSpan[] }} ApiInput */
/** @typedef {{ name: string, section: string | null, doc: string[], inputs: ApiInput[], output: string | null, outputSpans?: TypeSpan[], source: string, dcps?: ApiDcpRef[] }} ApiFunction */
/** @typedef {{ title: string, functions: string[] }} ApiSection */
/** @typedef {{ name: string, type: string, doc?: string[], spans?: TypeSpan[] }} ApiTypeField */
/** @typedef {{ name: string, kind: 'struct' | 'enum', module: string, doc: string[], fields: ApiTypeField[], source: string, dcps?: ApiDcpRef[] }} ApiType */
/** @typedef {{ module: string, sourcePath: string, sourceUrl: string, types: string[] }} ApiTypeModule */
/** @typedef {{ version: string, branch: string, commit: string, commitShort: string, sourcePath: string, sourceUrl: string, typesDirUrl: string, commitUrl: string, generatedAt: string }} ApiMeta */
/** @typedef {{ meta: ApiMeta, sections: ApiSection[], functions: ApiFunction[], typeModules: ApiTypeModule[], types: ApiType[] }} ApiData */
/** @typedef {{ id: string, label: string, href: string, group: string, text: string, hint?: string }} SearchItem */

/** @param {string} text */
export function formatNavSectionTitle(text) {
	return text
		.replace(/_/g, ' ')
		.split(/\s+/)
		.filter(Boolean)
		.map((word) => word.charAt(0).toUpperCase() + word.slice(1))
		.join(' ');
}

/** @param {string} name */
export function methodHref(name) {
	return `/jsonrpc/method/${encodeURIComponent(name)}`;
}

/** @param {string} name */
export function typeHref(name) {
	return `/jsonrpc/type/${encodeURIComponent(name)}`;
}

/** @param {string} pathname @returns {'methods' | 'types'} */
export function sidebarModeFromPath(pathname) {
	return pathname.includes('/jsonrpc/type/') ? 'types' : 'methods';
}

/** @param {ApiData} api */
export function methodByName(api) {
	return new Map(api.functions.map((fn) => [fn.name, fn]));
}

/** @param {ApiData} api */
export function typeByName(api) {
	return new Map((api.types ?? []).map((type) => [type.name, type]));
}

/** @param {ApiData} api @returns {SearchItem[]} */
export function buildMethodSearchIndex(api) {
	return api.functions.map((fn) => ({
		id: `method:${fn.name}`,
		label: fn.name,
		href: methodHref(fn.name),
		group: fn.section ?? 'Uncategorized',
		text: [
			fn.doc.join(' '),
			fn.inputs.map((input) => `${input.name} ${input.type}`).join(' '),
			fn.output ?? '',
			(fn.dcps ?? []).map((dcp) => `${dcp.id} ${dcp.title}`).join(' ')
		].join(' ')
	}));
}

/** @param {ApiData} api @returns {SearchItem[]} */
export function buildTypeSearchIndex(api) {
	return (api.types ?? []).map((type) => ({
		id: `type:${type.name}`,
		label: type.name,
		href: typeHref(type.name),
		group: type.module,
		text: [
			type.doc.join(' '),
			type.kind,
			type.fields.map((field) => `${field.name} ${field.type}`).join(' '),
			(type.dcps ?? []).map((dcp) => `${dcp.id} ${dcp.title}`).join(' ')
		].join(' ')
	}));
}

/** @param {ApiMeta} meta @param {string} module */
export function githubTypeModuleSourceUrl(meta, module) {
	return `${meta.typesDirUrl}/${module}.rs`;
}

/** @param {string} source */
export function dedentSource(source) {
	const text = source.replace(/\n$/, '');
	const lines = text.split('\n');
	const nonEmpty = lines.filter((line) => line.trim().length > 0);
	if (nonEmpty.length === 0) return text;

	const minIndent = Math.min(
		...nonEmpty.map((line) => line.match(/^(\s*)/)?.[1].length ?? 0)
	);
	if (minIndent === 0) return text;

	return lines
		.map((line) => (line.trim().length === 0 ? '' : line.slice(minIndent)))
		.join('\n');
}
