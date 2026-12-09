import assert from 'node:assert/strict';
import test from 'node:test';
import { resolveHref, sourcePathFromFile, splitHash } from './docLinks.js';
import { renderMarkdown } from './renderMarkdown.js';

const WIKI_HOME = 'content/docs/wiki/Home.md';

test('splitHash keeps fragment separate from the path', () => {
	assert.deepEqual(splitHash('./Building-and-Installation.md#cmake'), {
		path: './Building-and-Installation.md',
		hash: '#cmake'
	});
});

test('sourcePathFromFile reads mdsvex filename fallbacks', () => {
	assert.equal(sourcePathFromFile({ filename: WIKI_HOME }), WIKI_HOME);
	assert.equal(sourcePathFromFile({ history: [WIKI_HOME] }), WIKI_HOME);
	assert.equal(sourcePathFromFile({}), '');
});

test('repo root paths become GitHub blob URLs', () => {
	const blob = 'https://github.com/omidz4t/madcore/blob/main/sdk/typescript/README.md';
	assert.equal(resolveHref('../../sdk/typescript/README.md', WIKI_HOME), blob);
	assert.equal(resolveHref('../../sdk/typescript/README.md#install', WIKI_HOME), `${blob}#install`);
});

test('wiki links keep hashes and resolve to /docs/wiki/', () => {
	assert.equal(
		resolveHref('CLI-Client-Guide', WIKI_HOME),
		'/docs/wiki/CLI-Client-Guide'
	);
	assert.equal(
		resolveHref('./Building-and-Installation.md#cargo', WIKI_HOME),
		'/docs/wiki/Building-and-Installation#cargo'
	);
	assert.equal(
		resolveHref('Home', WIKI_HOME),
		'/docs'
	);
});

test('relative RFC links resolve on the landing site', () => {
	assert.equal(resolveHref('../rfc/README.md', WIKI_HOME), '/docs/rfc/README');
	assert.equal(resolveHref('../rfc/drafts/rfc5321.txt', WIKI_HOME), '/docs/rfc/drafts/rfc5321');
});

test('links between translations retain their explicit destination language', () => {
	const fa = renderMarkdown('[English](debug-logging.md) · [Русский](debug-logging-ru.md#restart)', 'guide/debug-logging-fa');
	assert.match(fa, /href="\/docs\/guide\/debug-logging" hreflang="en"/);
	assert.match(fa, /href="\/docs\/guide\/debug-logging-ru#restart" hreflang="ru"/);
	const en = renderMarkdown('[فارسی](debug-logging-fa.md) · [Configuration](configuration.md)', 'guide/debug-logging');
	assert.match(en, /href="\/fa\/docs\/guide\/debug-logging-fa" hreflang="fa"/);
	assert.match(en, /href="\/docs\/guide\/configuration">Configuration/);
});
