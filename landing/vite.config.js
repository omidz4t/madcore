import { writeFile } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { mdsvex } from 'mdsvex';
import adapter from '@sveltejs/adapter-static';
import { sveltekit } from '@sveltejs/kit/vite';
import { rehypeDocLinks } from './src/lib/rehypeDocLinks.js';
import { rehypeDocToc } from './src/lib/rehypeDocToc.js';
import { rehypeHeadingIds } from './src/lib/rehypeHeadingIds.js';
import { highlightMdsvex } from './src/lib/mdsvexHighlight.js';
import {
	remarkLandingLinks,
	remarkPlainPowershell,
	remarkProtocolRefs
} from './src/lib/remarkLandingLinks.js';
import { Features } from 'lightningcss';
import { defineConfig } from 'vite';

function generateDocumentationTree() {
	const result = spawnSync('node', ['scripts/generate-documentation-tree.mjs'], {
		stdio: 'inherit'
	});

	if (result.status !== 0) {
		throw new Error('Failed to generate documentation tree');
	}
}

const githubHeaders = { Accept: 'application/vnd.github+json' };
const githubToken = process.env.GITHUB_TOKEN || process.env.GH_TOKEN;
if (githubToken) githubHeaders.Authorization = `Bearer ${githubToken}`;

/** @param {string} repo */
async function fetchReleases(repo) {
	try {
		const response = await fetch(`https://api.github.com/repos/${repo}/releases?per_page=20`, { headers: githubHeaders });
		if (!response.ok) throw new Error(`HTTP ${response.status}`);
		const published = (await response.json()).filter((release) => !release.draft);
		if (!published.length && process.env.REQUIRE_RELEASES === 'true') {
			throw new Error('No published releases returned');
		}
		return published;
	} catch (error) {
		// Preserve the last working Pages deployment if GitHub is unavailable.
		if (process.env.REQUIRE_RELEASES === 'true') throw error;
		console.warn(`Unable to fetch ${repo} releases (${error.message}); using empty list.`);
		return [];
	}
}

// Generate one snapshot shared by static pages and the homepage.
// Include pre-releases (drafts are already excluded by fetchReleases).
const releases = await fetchReleases('omidz4t/madcore');
await writeFile(new URL('./src/lib/assets/releases.json', import.meta.url), JSON.stringify(releases));

const basePath = (process.env.BASE_PATH || '').replace(/\/+$/, '');

export default defineConfig({
	css: {
		lightningcss: {
			// Keep native light-dark(). The minifier's polyfill resolves it once on :root,
			// so tokens inherited into a `.sheet` (color-scheme: light) would keep their
			// dark values and text would vanish on paper. Chrome 123, Safari 17.5, Firefox 120.
			exclude: Features.LightDark
		}
	},
	build: {
		chunkSizeWarningLimit: 10000,
		rolldownOptions: {
			checks: {
				pluginTimings: false
			}
		}
	},
	server: {
		fs: {
			allow: ['..']
		}
	},
	plugins: [
		{
			name: 'generate-documentation-tree',
			buildStart() {
				generateDocumentationTree();
			}
		},
		sveltekit({
			paths: {
				base: basePath
			},
			compilerOptions: {
				// Force runes mode for the project, except for libraries. Can be removed in svelte 6.
				runes: ({ filename }) => filename.split(/[/\\]/).includes('node_modules') ? undefined : true
			},
			adapter: adapter({ fallback: '404.html' }),
			prerender: {
				// Links to missing pages are tolerated, but a page that crashes while
				// prerendering must fail the build instead of silently 404ing in production.
				handleHttpError: ({ status, message }) => {
					if (status === 404) return;
					throw new Error(message);
				},
				handleMissingId: 'ignore',
				// Empty blog or releases have no detail pages yet. Once an entry exists,
				// entries() prerenders it and the route is no longer unseen.
				handleUnseenRoutes: ({ routes }) => {
					const allowedEmpty = new Set(['/blog/[slug]', '/blog/[slug].md', '/blog/[slug]/source.md', '/releases/[tag]']);
					const unexpected = routes.filter((id) => !allowedEmpty.has(id));
					if (unexpected.length === 0) return;
					throw new Error(
						`Routes were not prerendered:\n${unexpected.map((id) => `  - ${id}`).join('\n')}`
					);
				}
			},
			preprocess: [
				mdsvex({
					extensions: ['.svx', '.md'],
					highlight: { highlighter: highlightMdsvex },
					remarkPlugins: [remarkPlainPowershell, remarkLandingLinks, remarkProtocolRefs],
					rehypePlugins: [rehypeHeadingIds, rehypeDocToc, rehypeDocLinks]
				})
			],
			extensions: ['.svelte', '.svx', '.md']
		})
	]
});
