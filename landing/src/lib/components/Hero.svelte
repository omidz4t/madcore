<script>
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';
	const { siteLanguage, t, localize } = useSiteLanguage();
	import LanguageSwitcher from './LanguageSwitcher.svelte';
	import { posts } from '$lib/blog.js';
	import { selectPostsForLanguage } from '$lib/blogSource.js';
	import { langDir } from '$lib/i18n/index.js';
	import { releases } from '$lib/releases.js';
	import Button from '$lib/components/Button.svelte';
	import PerformanceCta from '$lib/components/PerformanceCta.svelte';
	import MadGlitchText from '$lib/components/MadGlitchText.svelte';
	import MadmailLogo from '$lib/components/MadmailLogo.svelte';
	import NavLinks from '$lib/components/NavLinks.svelte';
	import arrowRight from '$lib/icons/arrow-right.svg?raw';
	import arrowLeft from '$lib/icons/arrow-left.svg?raw';
	import { heroNav, repo } from '$lib/nav.js';

	const latest = releases[0] ?? null;
	const latestPost = $derived(selectPostsForLanguage(posts, siteLanguage.code)[0] ?? null);

	let { onDeltachat = () => {} } = $props();
</script>

<section class="hero">
	<div class="hero-language"><LanguageSwitcher id="home-language" /></div>
	<MadmailLogo class="hero-logo" interactive transitionName="madmail-logo" />
	<h1><MadGlitchText text="madcore" /></h1>
	<p class="subtitle">
		{t("Experimental Rust chatmail core.")}
		<button type="button" class="hashtag" onclick={onDeltachat}>#deltachat</button>
	</p>
	<p class="tagline">
		{t("Experimental fork of")}
		<button type="button" class="link" onclick={onDeltachat}>{t("chatmail/core")}</button>{t(" — Rust engine, SDKs, WebXDC, and offline RFCs. Not for production.")}
	</p>
	<NavLinks links={heroNav} class="nav" ariaLabel="Site navigation" />
	<div class="actions">
		<Button href={repo} variant="primary">{t("Source on GitHub")}</Button>
		<Button href="/docs/quick-setup">{t("Quick Start")}</Button>
	</div>
	<PerformanceCta />
	{#if latestPost}
		<a class="latest-post-pill" href={localize(`/blog/${latestPost.slug}`)}>
			<span class="pill-badge">
				<span class="pill-dot" aria-hidden="true"></span>
				{t("Blog")}
			</span>
			<span class="pill-title" lang={latestPost.language} dir={langDir(latestPost.language ?? 'en')}>
				{latestPost.title}
			</span>
			<span class="pill-arrow" aria-hidden="true">{@html siteLanguage.code === 'fa' ? arrowLeft : arrowRight}</span>
		</a>
	{/if}
	{#if latest}
		<a class="latest-release" href="/releases">{latest.tag_name}</a>
	{/if}
</section>

<style>
	.hero-language { position: absolute; top: 1rem; right: 1.5rem; }
	.hero {
		display: flex;
		flex-direction: column;
		align-items: center;
		justify-content: center;
		min-height: 100vh;
		min-height: 100dvh;
		padding: 2rem 1.5rem;
		text-align: center;
	}

	:global(.hero-logo) {
		margin-bottom: 0.5rem;
	}

	h1 {
		margin: 0 0 2rem;
		font-size: clamp(2rem, 6vw, 2.75rem);
		font-weight: 700;
		letter-spacing: 0;
		text-transform: lowercase;
		color: var(--color-text);
	}

	.subtitle {
		max-width: 34rem;
		margin: 0 0 1rem;
		font-size: 1.15rem;
		line-height: 1.5;
		color: var(--color-text);
	}

	.hashtag {
		padding: 0;
		border: none;
		background: none;
		font: inherit;
		color: var(--color-text);
		cursor: pointer;
	}

	.hashtag:hover {
		color: var(--color-text);
		text-decoration: underline;
	}

	.tagline {
		max-width: 34rem;
		margin: 0 0 1.75rem;
		font-size: 0.875rem;
		line-height: 1.5;
		color: var(--color-text-muted);
	}

	.link {
		padding: 0;
		border: none;
		background: none;
		font: inherit;
		color: inherit;
		cursor: pointer;
	}

	.link:hover {
		color: var(--color-text);
		text-decoration: underline;
	}

	:global(.nav) {
		display: flex;
		flex-wrap: wrap;
		justify-content: center;
		gap: 0.35rem 1.25rem;
		margin-bottom: 2rem;
	}

	:global(.nav a) {
		font-size: 0.95rem;
		color: var(--color-text-subtle);
		text-decoration: none;
	}

	:global(.nav a:hover) {
		color: var(--color-text);
		text-decoration: underline;
	}

	.latest-post-pill {
		--pill-accent: #6b8afd;
		display: inline-flex;
		align-items: center;
		gap: 0.6rem;
		max-width: min(34rem, calc(100vw - 2.5rem));
		margin-top: 0.5rem;
		padding-block: 0.38rem;
		padding-inline: 0.45rem 0.85rem;
		border: 1px solid var(--color-border);
		border-radius: 999px;
		background: linear-gradient(
			135deg,
			color-mix(in srgb, var(--color-surface) 92%, var(--pill-accent)),
			var(--color-surface)
		);
		color: var(--color-text);
		font-size: 0.83rem;
		line-height: 1.3;
		text-decoration: none;
		transition:
			border-color 200ms ease,
			background-color 200ms ease,
			transform 200ms ease;
	}

	:global(html[data-light]) .latest-post-pill {
		--pill-accent: #3b5bdb;
	}

	:global(html[data-mad]) .latest-post-pill {
		--pill-accent: #e63946;
	}

	.latest-post-pill:hover {
		border-color: var(--color-hover-border);
		background: var(--color-surface-raised);
		transform: translateY(-1px);
		text-decoration: none;
	}

	.latest-post-pill:focus-visible {
		outline: 2px solid var(--color-text);
		outline-offset: 3px;
	}

	.pill-badge {
		display: inline-flex;
		align-items: center;
		gap: 0.35rem;
		flex-shrink: 0;
		padding: 0.16rem 0.55rem;
		border-radius: 999px;
		background: color-mix(in srgb, var(--pill-accent) 18%, transparent);
		color: var(--color-text);
		font-size: 0.72rem;
		font-weight: 600;
		letter-spacing: 0.02em;
	}

	.pill-dot {
		width: 0.4rem;
		height: 0.4rem;
		border-radius: 50%;
		background: var(--pill-accent);
	}

	.pill-title {
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
		color: var(--color-text-muted);
		transition: color 200ms ease;
	}

	.latest-post-pill:hover .pill-title {
		color: var(--color-text);
	}

	.pill-arrow {
		flex-shrink: 0;
		color: var(--color-text-subtle);
		transition: transform 200ms ease, color 200ms ease;
	}

	.pill-arrow :global(svg) {
		display: block;
		width: 0.85rem;
		height: 0.85rem;
	}

	.latest-post-pill:hover .pill-arrow {
		color: var(--color-text);
		transform: translateX(2px);
	}

	:global(html[dir='rtl']) .latest-post-pill:hover .pill-arrow {
		transform: translateX(-2px);
	}

	@media (prefers-reduced-motion: reduce) {
		.latest-post-pill,
		.pill-title,
		.pill-arrow {
			transition: none;
		}
		.latest-post-pill:hover,
		.latest-post-pill:hover .pill-arrow {
			transform: none;
		}
	}

	.latest-release {
		margin-top: 1rem;
		font-size: 0.9rem;
		color: var(--color-text-subtle);
		text-decoration: none;
	}

	.latest-release:hover {
		color: var(--color-text);
		text-decoration: underline;
	}

	.actions {
		display: flex;
		flex-wrap: wrap;
		justify-content: center;
		gap: 0.75rem;
	}
</style>
