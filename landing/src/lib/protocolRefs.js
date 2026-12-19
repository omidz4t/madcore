import { dcpSpecs, localRfcs } from './assets/protocolRefs.generated.js';

export { dcpSpecs, localRfcs };

/** Well-known external IETF RFC titles not mirrored in docs/rfc/drafts/. */
/** @type {Record<string, string>} */
const WELL_KNOWN_EXTERNAL_RFCS = {
	5581: 'The Camellia Cipher in OpenPGP',
	6637: 'Elliptic Curve Cryptography (ECC) in OpenPGP',
	7253: 'The OCB Authenticated-Encryption Algorithm',
	7748: 'Elliptic Curves for Security',
	8032: 'Edwards-Curve Digital Signature Algorithm (EdDSA)',
	8439: 'ChaCha20 and Poly1305 for IETF Protocols',
	8551: 'Secure/Multipurpose Internet Mail Extensions (S/MIME) Version 4.0 Message Specification'
};

/**
 * @typedef {{
 *   id: string,
 *   kind: 'dcp' | 'rfc',
 *   title: string,
 *   shortname: string,
 *   category: string,
 *   type: string,
 *   status: string,
 *   version: string,
 *   headers: string[],
 *   abstract: string,
 *   href: string,
 *   external: boolean,
 *   ietfUrl: string | null,
 *   fileCount: number
 * }} ProtocolRef
 */

/** @param {string} id @returns {ProtocolRef | null} */
export function lookupProtocolRef(id) {
	if (!id || typeof id !== 'string') return null;
	const trimmed = id.trim();

	const dcpMatch = /^(?:DCP-)?(\d{1,4})$/i.exec(trimmed);
	if (dcpMatch && /^dcp-/i.test(trimmed)) {
		const key = `DCP-${dcpMatch[1].padStart(4, '0')}`;
		const spec = dcpSpecs[/** @type {keyof typeof dcpSpecs} */ (key)];
		if (!spec) return null;
		return {
			id: spec.id,
			kind: 'dcp',
			title: spec.title,
			shortname: spec.shortname,
			category: spec.category,
			type: spec.type,
			status: spec.status,
			version: spec.version,
			headers: spec.headers,
			abstract: spec.abstract,
			href: spec.href,
			external: false,
			ietfUrl: null,
			fileCount: 0
		};
	}

	const rfcMatch = /^RFC[\s-]?([1-9]\d{2,4})$/i.exec(trimmed);
	if (rfcMatch) {
		const num = rfcMatch[1];
		const local = localRfcs[/** @type {keyof typeof localRfcs} */ (num)];
		if (local) {
			return {
				id: local.id,
				kind: 'rfc',
				title: local.title,
				shortname: '',
				category: 'offline-rfc',
				type: 'IETF RFC',
				status: 'Offline RFC',
				version: '',
				headers: [],
				abstract: local.abstract,
				href: local.href,
				external: false,
				ietfUrl: local.url,
				fileCount: local.fileCount
			};
		}
		const url = `https://datatracker.ietf.org/doc/html/rfc${num}`;
		return {
			id: `RFC ${num}`,
			kind: 'rfc',
			title: WELL_KNOWN_EXTERNAL_RFCS[num] ?? `IETF Request for Comments ${num}`,
			shortname: '',
			category: 'ietf-rfc',
			type: 'IETF RFC',
			status: 'IETF RFC',
			version: '',
			headers: [],
			abstract: '',
			href: url,
			external: true,
			ietfUrl: url,
			fileCount: 0
		};
	}

	return null;
}

/**
 * Resolve shorthand Markdown URI schemes:
 * - `dcp:0006`, `dcp:DCP-0006`, `dcp:0006#section`
 * - `rfc:9580`, `rfc:RFC-9580`, `rfc:9580#section-10`
 * @param {string} href
 * @returns {(ProtocolRef & { hash: string }) | null}
 */
export function parseProtocolScheme(href) {
	if (!href || typeof href !== 'string') return null;

	const dcpScheme = /^dcp:(?:DCP-)?(\d{1,4})(#.*)?$/i.exec(href.trim());
	if (dcpScheme) {
		const ref = lookupProtocolRef(`DCP-${dcpScheme[1].padStart(4, '0')}`);
		if (!ref) return null;
		const hash = dcpScheme[2] ?? '';
		return { ...ref, href: `${ref.href}${hash}`, hash };
	}

	const rfcScheme = /^rfc:(?:RFC[-_\s]?)?([1-9]\d{2,4})(#.*)?$/i.exec(href.trim());
	if (rfcScheme) {
		const ref = lookupProtocolRef(`RFC ${rfcScheme[1]}`);
		if (!ref) return null;
		const hash = rfcScheme[2] ?? '';
		return { ...ref, href: `${ref.href}${hash}`, hash };
	}

	return null;
}

/**
 * Identify a DCP spec or RFC from any rendered or authored href.
 * Works with subpath bases (`/madcore/...`), `/fa/...` prefixes, and Datatracker URLs.
 * @param {string} href
 * @returns {ProtocolRef | null}
 */
export function protocolRefFromHref(href) {
	if (!href || typeof href !== 'string') return null;
	const fromScheme = parseProtocolScheme(href);
	if (fromScheme) return fromScheme;

	const clean = href.split(/[?#]/, 1)[0];

	const dcpPath = /\/docs\/specs\/dcp-(\d{4})(?:\.md)?$/i.exec(clean);
	if (dcpPath) {
		return lookupProtocolRef(`DCP-${dcpPath[1]}`);
	}

	const rfcPath = /\/docs\/rfc\/drafts\/rfc([1-9]\d{2,4})(?:\.txt)?$/i.exec(clean);
	if (rfcPath) {
		return lookupProtocolRef(`RFC ${rfcPath[1]}`);
	}

	const ietfUrl =
		/^https?:\/\/(?:datatracker\.ietf\.org\/doc\/html|tools\.ietf\.org\/html|www\.rfc-editor\.org\/rfc)\/rfc([1-9]\d{2,4})(?:\.txt)?\/?$/i.exec(
			clean
		);
	if (ietfUrl) {
		return lookupProtocolRef(`RFC ${ietfUrl[1]}`);
	}

	return null;
}

/**
 * Return the canonical protocol ref ID for a doc route (to prevent self-linking).
 * @param {string} route
 * @returns {string | null}
 */
export function currentRefIdFromRoute(route) {
	if (!route || typeof route !== 'string') return null;
	const normalized = route.replace(/\\/g, '/').replace(/^\/+/, '');
	const dcp = /(?:^|\/)specs\/dcp-(\d{4})(?:\.md)?$/i.exec(normalized);
	if (dcp) return `DCP-${dcp[1]}`;
	const rfc = /(?:^|\/)rfc\/drafts\/rfc([1-9]\d{2,4})(?:\.txt)?$/i.exec(normalized);
	if (rfc) return `RFC ${rfc[1]}`;
	return null;
}

/**
 * Match a standalone inline code span such as `` `DCP-0006` ``, `` `DCP-0003 §4.5` ``, or `` `RFC 9580` ``.
 * @param {string} codeText
 * @param {{ currentRefId?: string | null }} [options]
 * @returns {{ ref: ProtocolRef, raw: string } | null}
 */
export function matchStandaloneProtocolCode(codeText, { currentRefId = null } = {}) {
	if (!codeText || typeof codeText !== 'string') return null;
	const trimmed = codeText.trim();
	const match = /^(DCP-\d{4}|RFC[\s-][1-9]\d{2,4})(?:\s+§[\d.A-Za-z-]+)?$/.exec(trimmed);
	if (!match) return null;
	const ref = lookupProtocolRef(match[1]);
	if (!ref || ref.id === currentRefId) return null;
	return { ref, raw: codeText };
}

/**
 * Find all valid `DCP-NNNN` and `RFC NNNN` / `RFC-NNNN` mentions in a plain-text string.
 * @param {string} text
 * @param {{ currentRefId?: string | null }} [options]
 * @returns {{ start: number, end: number, raw: string, ref: ProtocolRef }[]}
 */
export function findProtocolMatches(text, { currentRefId = null } = {}) {
	if (!text || typeof text !== 'string') return [];
	const pattern = /(?<![A-Za-z0-9_/-])(DCP-\d{4}|RFC[\s-][1-9]\d{2,4})(?![A-Za-z0-9_])/g;
	/** @type {{ start: number, end: number, raw: string, ref: ProtocolRef }[]} */
	const matches = [];
	for (const match of text.matchAll(pattern)) {
		const raw = match[1];
		const ref = lookupProtocolRef(raw);
		if (!ref || ref.id === currentRefId) continue;
		const start = match.index ?? 0;
		matches.push({ start, end: start + raw.length, raw, ref });
	}
	return matches;
}

/**
 * Native tooltip fallback (accessible without JS and inside offline WebXDC exports).
 * @param {ProtocolRef} ref
 */
export function protocolRefTooltip(ref) {
	const suffix = ref.status ? ` (${ref.status})` : '';
	return `${ref.id} · ${ref.title}${suffix}`;
}

/**
 * Check whether rendered link text is a compact spec/RFC badge label (e.g. `DCP-0006`,
 * `DCP-0003 §4.5`, `RFC 9580`) rather than a multi-word prose link.
 * @param {string} text
 */
export function isCompactProtocolLabel(text) {
	const plain = String(text ?? '').replace(/<[^>]+>/g, '').trim();
	return /^(?:DCP-\d{4}|RFC[\s-][1-9]\d{2,4})(?:\s+§[\d.A-Za-z-]+)?$/i.test(plain);
}
