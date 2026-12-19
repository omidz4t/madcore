import assert from 'node:assert/strict';
import test from 'node:test';
import {
	estimateReadingMinutes,
	formatPostDate,
	parseBlogSource,
	selectPostsForLanguage,
	sortPosts
} from './blogSource.js';

test('parseBlogSource reads title, date, description, and body', () => {
	const post = parseBlogSource(
		'shared-port.md',
		`---
title: Shared port
date: 2026-10-11
description: One listener on 443
---

The listener speaks first.
`
	);
	assert.equal(post.slug, 'shared-port');
	assert.equal(post.title, 'Shared port');
	assert.equal(post.date, '2026-10-11');
	assert.equal(post.description, 'One listener on 443');
	assert.equal(post.body, 'The listener speaks first.');
});

test('parseBlogSource rejects a bad slug, a missing title, and a bad date', () => {
	assert.throws(() => parseBlogSource('Shared Port.md', '---\ntitle: A\ndate: 2026-10-11\n---\n'), /slug/);
	assert.throws(() => parseBlogSource('post.md', '---\ndate: 2026-10-11\n---\n'), /title/);
	assert.throws(() => parseBlogSource('post.md', '---\ntitle: A\ndate: 11-10-2026\n---\n'), /date/);
	assert.throws(() => parseBlogSource('post.md', 'hello'), /frontmatter/);
});

test('sortPosts puts the newest date first', () => {
	const sorted = sortPosts([
		{ slug: 'b', date: '2026-01-01' },
		{ slug: 'a', date: '2026-02-01' },
		{ slug: 'c', date: '2026-02-01' }
	]);
	assert.deepEqual(
		sorted.map((post) => post.slug),
		['a', 'c', 'b']
	);
});

test('estimateReadingMinutes returns at least 1 and scales with word count', () => {
	assert.equal(estimateReadingMinutes(''), 1);
	assert.equal(estimateReadingMinutes('Short note.'), 1);
	assert.equal(estimateReadingMinutes('word '.repeat(500)), 3);
});

test('selectPostsForLanguage prefers active language, falls back to English, and collects variants', () => {
	const list = [
		{ slug: 'second', translation: 'second', language: 'en' },
		{ slug: 'first-en', translation: 'first', language: 'en' },
		{ slug: 'first-fa', translation: 'first', language: 'fa' }
	];
	const fa = selectPostsForLanguage(list, 'fa');
	assert.deepEqual(
		fa.map((p) => p.slug),
		['second', 'first-fa']
	);
	assert.equal(fa[1].variants.length, 2);

	const es = selectPostsForLanguage(list, 'es');
	assert.deepEqual(
		es.map((p) => p.slug),
		['second', 'first-en']
	);
});

test('formatPostDate renders valid ISO dates in UTC and passes invalid input through', () => {
	assert.equal(formatPostDate('2026-12-19', 'en'), 'Dec 19, 2026');
	assert.equal(formatPostDate('invalid', 'en'), 'invalid');
});
