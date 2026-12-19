<script>
	import { posts } from '$lib/blog.js';
	import {
		estimateReadingMinutes,
		formatPostDate,
		selectPostsForLanguage
	} from '$lib/blogSource.js';
	import { langDir } from '$lib/i18n/index.js';
	import { useI18n } from '$lib/i18n/use.svelte.js';

	const i18n = useI18n();
	const visiblePosts = $derived(selectPostsForLanguage(posts, i18n.lang).slice(0, 5));
	const featured = $derived(visiblePosts[0] ?? null);
	const secondary = $derived(visiblePosts.slice(1));
</script>

<!-- Dispatches from the Madcore weblog, set on printed airmail paper. -->
<section class="dispatches" id="blog" aria-labelledby="dispatches-title">
	<div class="wrap">
		<header class="head">
			<div class="head-copy">
				<p class="kicker">
					<span class="stamp-tag">{i18n.t('blog_section_kicker')}</span>
				</p>
				<h2 id="dispatches-title">{i18n.t('blog_section_title')}</h2>
				<p class="lede">{i18n.t('blog_section_lede')}</p>
			</div>
			<div class="head-links">
				<a class="textlink" href="/blog">{i18n.t('blog_all_posts')}</a>
				<a class="textlink" href="/blog/rss.xml">{i18n.t('footer_rss')}</a>
			</div>
		</header>

		{#if featured}
			<article class="dispatch lead sheet">
				<div class="dispatch-bar">
					<span class="latest-tag">{i18n.t('blog_latest_badge')}</span>
					<span class="meta">
						<time datetime={featured.date}>{formatPostDate(featured.date, i18n.lang)}</time>
						<span aria-hidden="true">·</span>
						<span>{i18n.t('blog_read_time', { minutes: estimateReadingMinutes(featured.body) })}</span>
						{#if featured.author}
							<span aria-hidden="true">·</span>
							<span>{featured.author}</span>
						{/if}
					</span>
				</div>

				<a
					class="dispatch-link"
					href="/blog/{featured.slug}"
					lang={featured.language}
					dir={langDir(featured.language ?? 'en')}
					aria-labelledby="airmail-featured-post"
				>
					<h3 id="airmail-featured-post">{featured.title}</h3>
					{#if featured.description}
						<p class="excerpt">{featured.description}</p>
					{/if}
				</a>

				<div class="dispatch-foot">
					{#if featured.variants.length > 1 || featured.language !== i18n.lang}
						<div class="lang-tags" aria-label={i18n.t('blog_translations')}>
							{#each featured.variants as variant (variant.slug)}
								<a href="/blog/{variant.slug}" lang={variant.language} hreflang={variant.language}>
									{(variant.language ?? 'en').toUpperCase()}
								</a>
							{/each}
						</div>
					{/if}
					<span class="cta" aria-hidden="true">
						<span>{i18n.t('blog_read_article')}</span>
						<svg class="arrow" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2">
							<path d="M5 12h14m-6-6 6 6-6 6" />
						</svg>
					</span>
				</div>
			</article>

			{#if secondary.length > 0}
				<div class="grid" class:single={secondary.length === 1}>
					{#each secondary as post (post.slug)}
						<article class="dispatch secondary sheet">
							<div class="dispatch-bar">
								<span class="meta">
									<time datetime={post.date}>{formatPostDate(post.date, i18n.lang)}</time>
									<span aria-hidden="true">·</span>
									<span>{i18n.t('blog_read_time', { minutes: estimateReadingMinutes(post.body) })}</span>
								</span>
							</div>

							<a
								class="dispatch-link"
								href="/blog/{post.slug}"
								lang={post.language}
								dir={langDir(post.language ?? 'en')}
								aria-labelledby="airmail-post-{post.slug}"
							>
								<h3 id="airmail-post-{post.slug}">{post.title}</h3>
								{#if post.description}
									<p class="excerpt">{post.description}</p>
								{/if}
							</a>

							<div class="dispatch-foot">
								{#if post.variants.length > 1 || post.language !== i18n.lang}
									<div class="lang-tags" aria-label={i18n.t('blog_translations')}>
										{#each post.variants as variant (variant.slug)}
											<a href="/blog/{variant.slug}" lang={variant.language} hreflang={variant.language}>
												{(variant.language ?? 'en').toUpperCase()}
											</a>
										{/each}
									</div>
								{/if}
								<span class="cta" aria-hidden="true">
									<span>{i18n.t('blog_read_article')}</span>
									<svg class="arrow" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2">
										<path d="M5 12h14m-6-6 6 6-6 6" />
									</svg>
								</span>
							</div>
						</article>
					{/each}
				</div>
			{/if}
		{:else}
			<p class="empty sheet">{i18n.t('blog_empty')}</p>
		{/if}
	</div>
</section>

<style>
	.dispatches {
		padding-block: var(--section-gap) 0;
	}

	.head {
		display: flex;
		flex-wrap: wrap;
		align-items: flex-end;
		justify-content: space-between;
		gap: 1.5rem 2.5rem;
		margin-bottom: clamp(2rem, 4vw, 3rem);
	}

	.head-copy {
		max-width: 44rem;
	}

	.kicker {
		margin-bottom: 0.9rem;
	}

	.stamp-tag {
		display: inline-block;
		padding: 0.32rem 0.72rem 0.36rem;
		background: var(--red-field);
		color: var(--red-field-ink);
		font-family: var(--font-display);
		font-size: 0.9375rem;
		font-weight: 800;
		letter-spacing: 0.16em;
		line-height: 1;
		text-transform: uppercase;
	}

	:lang(fa) .stamp-tag {
		letter-spacing: 0;
	}

	h2 {
		font-size: var(--step-h2);
	}

	.lede {
		margin-top: 0.85rem !important;
		max-width: 38rem;
		color: var(--ink-2);
		font-size: var(--step-lead);
	}

	.head-links {
		display: inline-flex;
		flex-wrap: wrap;
		gap: 1.25rem;
		font-size: var(--step-body);
	}

	.dispatch {
		position: relative;
		display: flex;
		flex-direction: column;
		transition: transform var(--dur-ui) var(--ease-out);
	}

	.dispatch.lead {
		padding: calc(clamp(1.5rem, 3vw, 2.5rem) + 10px) clamp(1.5rem, 3vw, 2.5rem) clamp(1.5rem, 3vw, 2.5rem);
		border-block-end: 2px solid var(--ink);
	}

	.dispatch.lead::before {
		content: '';
		position: absolute;
		inset-block-start: 0;
		inset-inline: 0;
		height: 10px;
		background: var(--paper) var(--airmail);
		background-size: 32px 32px;
		pointer-events: none;
	}

	.dispatch.secondary {
		padding: clamp(1.25rem, 2.5vw, 1.85rem);
		border-block-start: 3px solid var(--ink);
		border-block-end: 1px solid color-mix(in oklab, var(--ink) 22%, transparent);
	}

	.dispatch-bar {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.6rem 1rem;
		margin-bottom: 1rem;
	}

	.latest-tag {
		display: inline-block;
		padding: 0.22rem 0.6rem 0.25rem;
		background: var(--blue-field);
		color: var(--blue-field-ink);
		font-family: var(--font-display);
		font-size: 0.875rem;
		font-weight: 800;
		letter-spacing: 0.14em;
		line-height: 1;
		text-transform: uppercase;
	}

	:lang(fa) .latest-tag {
		letter-spacing: 0;
	}

	.meta {
		display: inline-flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.45rem;
		color: var(--ink-2);
		font-size: var(--step-small);
		font-weight: 600;
	}

	.dispatch-link {
		display: block;
		color: inherit;
		text-decoration: none;
	}

	.dispatch-link::after {
		content: '';
		position: absolute;
		inset: 0;
		z-index: 1;
	}

	.dispatch-link:focus-visible {
		outline: none;
	}

	.dispatch:has(.dispatch-link:focus-visible) {
		outline: 3px solid var(--focus);
		outline-offset: 4px;
	}

	/* Long article headlines stay sentence-case in Sofia Sans for comfortable scanning. */
	.dispatch h3 {
		font-family: var(--font-text);
		font-weight: 800;
		letter-spacing: -0.015em;
		line-height: 1.25;
		text-transform: none;
		text-wrap: balance;
	}

	.dispatch.lead h3 {
		font-size: clamp(1.375rem, 1.15rem + 1.1vw, 2rem);
	}

	.dispatch.secondary h3 {
		font-size: clamp(1.15rem, 1.05rem + 0.4vw, 1.375rem);
	}

	.excerpt {
		margin-top: 0.75rem !important;
		max-width: 54rem;
		color: var(--ink-2);
		font-size: var(--step-body);
		line-height: 1.6;
	}

	.dispatch.secondary .excerpt {
		font-size: var(--step-small);
	}

	.dispatch-foot {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		justify-content: space-between;
		gap: 0.75rem 1.25rem;
		margin-top: auto;
		padding-top: 1.35rem;
	}

	.lang-tags {
		position: relative;
		z-index: 2;
		display: inline-flex;
		gap: 0.4rem;
	}

	.lang-tags a {
		padding: 0.2rem 0.5rem;
		border: 1px solid color-mix(in oklab, var(--ink) 30%, transparent);
		color: var(--ink);
		font-family: var(--font-code);
		font-size: 0.75rem;
		font-weight: 700;
		text-decoration: none;
	}

	.lang-tags a:hover {
		border-color: var(--red);
		color: var(--red);
	}

	.cta {
		display: inline-flex;
		align-items: center;
		gap: 0.45rem;
		margin-inline-start: auto;
		color: var(--ink);
		font-size: var(--step-small);
		font-weight: 700;
		text-decoration: underline;
		text-decoration-color: var(--red);
		text-decoration-thickness: 2px;
		text-underline-offset: 0.3em;
	}

	.cta .arrow {
		transition: transform var(--dur-ui) var(--ease-out);
	}

	:dir(rtl) .cta .arrow {
		scale: -1 1;
	}

	.grid {
		display: grid;
		grid-template-columns: repeat(2, minmax(0, 1fr));
		gap: clamp(1rem, 2vw, 1.5rem);
		margin-top: clamp(1rem, 2vw, 1.5rem);
	}

	.grid.single {
		grid-template-columns: minmax(0, 1fr);
	}

	.empty {
		padding: 2rem;
		border-block-start: 3px solid var(--ink);
		color: var(--ink-2);
	}

	@media (hover: hover) and (pointer: fine) and (prefers-reduced-motion: no-preference) {
		.dispatch:hover {
			transform: translateY(-3px);
		}

		.dispatch:hover .cta .arrow {
			transform: translateX(4px);
		}

		:dir(rtl) .dispatch:hover .cta .arrow {
			transform: translateX(-4px);
		}
	}

	@media (max-width: 780px) {
		.grid {
			grid-template-columns: minmax(0, 1fr);
		}
	}
</style>
