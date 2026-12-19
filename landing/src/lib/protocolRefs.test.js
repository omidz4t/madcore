import assert from 'node:assert/strict';
import test from 'node:test';
import {
	currentRefIdFromRoute,
	dcpSpecs,
	findProtocolMatches,
	localRfcs,
	lookupProtocolRef,
	matchStandaloneProtocolCode,
	parseProtocolScheme,
	protocolRefFromHref
} from './protocolRefs.js';
import { renderMarkdown } from './renderMarkdown.js';
import { renderReleaseMarkdown } from './releaseMarkdown.js';

test('generated registry contains all 30 DCP specs with abstracts and local offline RFCs', () => {
	assert.equal(Object.keys(dcpSpecs).length, 30);
	assert.ok(Object.keys(localRfcs).length >= 54);
	for (const spec of Object.values(dcpSpecs)) {
		assert.ok(spec.title, `${spec.id} missing title`);
		assert.ok(spec.abstract, `${spec.id} missing abstract`);
		assert.match(spec.href, /^\/docs\/specs\/dcp-\d{4}$/);
	}
	assert.equal(localRfcs['9580'].title, 'OpenPGP');
	assert.equal(localRfcs['9078'].title, 'Reaction: Indicating Summary Reaction to a Message');
});

test('lookupProtocolRef resolves DCP specs, local RFCs, and external RFC fallbacks', () => {
	const dcp = lookupProtocolRef('DCP-0006');
	assert.ok(dcp);
	assert.equal(dcp.kind, 'dcp');
	assert.equal(dcp.href, '/docs/specs/dcp-0006');
	assert.equal(dcp.external, false);
	assert.ok(dcp.headers.includes('Secure-Join'));

	assert.equal(lookupProtocolRef('DCP-9999'), null);

	const localRfc = lookupProtocolRef('RFC 9580');
	assert.ok(localRfc);
	assert.equal(localRfc.kind, 'rfc');
	assert.equal(localRfc.href, '/docs/rfc/drafts/rfc9580');
	assert.equal(localRfc.external, false);

	const extRfc = lookupProtocolRef('RFC 6637');
	assert.ok(extRfc);
	assert.equal(extRfc.kind, 'rfc');
	assert.equal(extRfc.href, 'https://datatracker.ietf.org/doc/html/rfc6637');
	assert.equal(extRfc.external, true);
	assert.equal(extRfc.title, 'Elliptic Curve Cryptography (ECC) in OpenPGP');
});

test('parseProtocolScheme resolves dcp: and rfc: shorthand links with optional hashes', () => {
	assert.equal(parseProtocolScheme('dcp:0006')?.href, '/docs/specs/dcp-0006');
	assert.equal(parseProtocolScheme('dcp:DCP-0029#oklch')?.href, '/docs/specs/dcp-0029#oklch');
	assert.equal(parseProtocolScheme('dcp:6')?.href, '/docs/specs/dcp-0006');
	assert.equal(parseProtocolScheme('dcp:9999'), null);

	assert.equal(parseProtocolScheme('rfc:9580')?.href, '/docs/rfc/drafts/rfc9580');
	assert.equal(
		parseProtocolScheme('rfc:RFC-6637#section-8')?.href,
		'https://datatracker.ietf.org/doc/html/rfc6637#section-8'
	);
});

test('protocolRefFromHref detects DCP and RFC links with base paths and locale prefixes', () => {
	assert.equal(protocolRefFromHref('/madcore/docs/specs/dcp-0025')?.id, 'DCP-0025');
	assert.equal(protocolRefFromHref('/madcore/fa/docs/specs/dcp-0025#zip')?.id, 'DCP-0025');
	assert.equal(protocolRefFromHref('/madcore/docs/rfc/drafts/rfc2047')?.id, 'RFC 2047');
	assert.equal(protocolRefFromHref('https://datatracker.ietf.org/doc/html/rfc6637')?.id, 'RFC 6637');
	assert.equal(protocolRefFromHref('https://tools.ietf.org/html/rfc3501')?.id, 'RFC 3501');
	assert.equal(protocolRefFromHref('/docs/wiki/Home'), null);
});

test('findProtocolMatches extracts DCP and RFC mentions without matching paths or self-refs', () => {
	const matches = findProtocolMatches(
		'Covers DCP-0001..DCP-0030, DCP-0006, RFC 9580 §10.3.2.1, RFC-2047, and docs/specs/dcp-0006.md (not DCP-9999 or rfc724_mid).',
		{ currentRefId: 'DCP-0006' }
	);
	assert.deepEqual(
		matches.map((m) => m.ref.id),
		['DCP-0001', 'DCP-0030', 'RFC 9580', 'RFC 2047']
	);
});

test('matchStandaloneProtocolCode matches spec/RFC codespans and ignores code identifiers', () => {
	assert.equal(matchStandaloneProtocolCode('DCP-0029')?.ref.id, 'DCP-0029');
	assert.equal(matchStandaloneProtocolCode('DCP-0003 §4.5')?.ref.id, 'DCP-0003');
	assert.equal(matchStandaloneProtocolCode('RFC 9580 §10.3.2.1')?.ref.id, 'RFC 9580');
	assert.equal(matchStandaloneProtocolCode('DCP-0029', { currentRefId: 'DCP-0029' }), null);
	assert.equal(matchStandaloneProtocolCode('dcp_status_t'), null);
	assert.equal(matchStandaloneProtocolCode('docs/specs/dcp-0006.md'), null);
});

test('currentRefIdFromRoute derives canonical self-ref IDs', () => {
	assert.equal(currentRefIdFromRoute('specs/dcp-0006'), 'DCP-0006');
	assert.equal(currentRefIdFromRoute('content/docs/specs/dcp-0029.md'), 'DCP-0029');
	assert.equal(currentRefIdFromRoute('rfc/drafts/rfc9580'), 'RFC 9580');
	assert.equal(currentRefIdFromRoute('wiki/Home'), null);
});

test('renderReleaseMarkdown auto-links DCP/RFC prose, inline codespans, and dcp:/rfc: links while sparing headings and fenced code', () => {
	const md = [
		'## Overview of DCP-0006 and RFC 9580',
		'',
		'See `DCP-0029`, DCP-0006, RFC 9580, RFC 6637, [SecureJoin](dcp:0006#handshake), and [OpenPGP](rfc:9580).',
		'',
		'| Module | Spec |',
		'| :--- | :--- |',
		'| `dcp_color` | `DCP-0029` and `RFC 2047` |',
		'',
		'```text',
		'DCP-0006 RFC 9580 should stay plain inside fenced code',
		'```'
	].join('\n');

	const html = renderReleaseMarkdown(md, {
		baseUrl: 'https://omidz4t.github.io/madcore/blog/test',
		internalLinks: true,
		wrapTables: true
	});

	assert.match(html, /<h2>Overview of DCP-0006 and RFC 9580<\/h2>/);
	assert.match(html, /href="\/docs\/specs\/dcp-0029" class="protocol-ref protocol-ref--dcp protocol-ref--badge" data-protocol-ref="DCP-0029"/);
	assert.match(html, /href="\/docs\/specs\/dcp-0006" class="protocol-ref protocol-ref--dcp protocol-ref--badge" data-protocol-ref="DCP-0006"/);
	assert.match(html, /href="\/docs\/specs\/dcp-0006#handshake" class="protocol-ref protocol-ref--dcp" data-protocol-ref="DCP-0006"/);
	assert.match(html, /href="\/docs\/rfc\/drafts\/rfc9580" class="protocol-ref protocol-ref--rfc protocol-ref--badge" data-protocol-ref="RFC 9580"/);
	assert.match(html, /href="\/docs\/rfc\/drafts\/rfc2047" class="protocol-ref protocol-ref--rfc protocol-ref--badge" data-protocol-ref="RFC 2047"/);
	assert.match(html, /href="https:\/\/datatracker\.ietf\.org\/doc\/html\/rfc6637" class="protocol-ref protocol-ref--rfc protocol-ref--badge" data-protocol-ref="RFC 6637"/);
	assert.match(html, /<pre><code class="language-text">DCP-0006 RFC 9580 should stay plain inside fenced code/);
});

test('renderMarkdown auto-links cross-references in docs without self-linking the current spec', () => {
	const html = renderMarkdown(
		'# DCP-0006: SecureJoin\n\nDCP-0006 builds on `DCP-0003 §4.5`, RFC 9580, and [QR codes](dcp:0008).',
		'specs/dcp-0006'
	);
	assert.match(html, /<h1 id="dcp-0006-securejoin">DCP-0006: SecureJoin<\/h1>/);
	assert.doesNotMatch(html, /href="\/docs\/specs\/dcp-0006"/);
	assert.match(html, /href="\/docs\/specs\/dcp-0003" class="protocol-ref protocol-ref--dcp protocol-ref--badge" data-protocol-ref="DCP-0003"/);
	assert.match(html, /href="\/docs\/rfc\/drafts\/rfc9580" class="protocol-ref protocol-ref--rfc protocol-ref--badge" data-protocol-ref="RFC 9580"/);
	assert.match(html, /href="\/docs\/specs\/dcp-0008" class="protocol-ref protocol-ref--dcp" data-protocol-ref="DCP-0008"/);
});
