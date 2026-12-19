<script>
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';
	import { posts } from '$lib/blog.js';
	import {
		estimateReadingMinutes,
		formatPostDate,
		selectPostsForLanguage
	} from '$lib/blogSource.js';
	import { langDir } from '$lib/i18n/index.js';
	import arrowRight from '$lib/icons/arrow-right.svg?raw';
	import arrowLeft from '$lib/icons/arrow-left.svg?raw';
	import newspaper from '$lib/icons/newspaper.svg?raw';

	const { siteLanguage, t, localize } = useSiteLanguage();

	const visiblePosts = $derived(selectPostsForLanguage(posts, siteLanguage.code).slice(0, 5));
	const featured = $derived(visiblePosts[0] ?? null);
	const secondary = $derived(visiblePosts.slice(1));
	const isRtl = $derived(siteLanguage.code === 'fa');
</script>

<section class="weblogs" id="blog" aria-labelledby="blog-heading">
	<div class="section-header">
		<div class="title-group">
			<p class="eyebrow">
				<span class="eyebrow-icon" aria-hidden="true">{@html newspaper}</span>
				<span>{t("Weblog")}</span>
			</p>
			<h2 id="blog-heading">{t("Latest from the blog")}</h2>
			<p class="lede">{t("Notes, protocol experiments, and engineering deep dives from Madcore.")}</p>
		</div>
		<div class="header-actions">
			<a class="header-chip rss-chip" href="/blog/rss.xml" title="RSS">
				<svg class="rss-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true">
					<path stroke-linecap="round" stroke-linejoin="round" d="M4 11a9 9 0 0 1 9 9M4 4a16 16 0 0 1 16 16" />
					<circle cx="5" cy="19" r="1.5" fill="currentColor" stroke="none" />
				</svg>
				<span>{t("RSS")}</span>
			</a>
			<a class="header-chip all-link" href={localize("/blog")}>
				<span>{t("All posts")}</span>
				<span class="arrow-icon" aria-hidden="true">{@html isRtl ? arrowLeft : arrowRight}</span>
			</a>
		</div>
	</div>

	{#if featured}
		<article class="post-card featured">
			<div class="card-top-bar">
				<span class="latest-badge">
					<span class="badge-dot" aria-hidden="true"></span>
					{t("Latest")}
				</span>
				<span class="meta-group">
					<time datetime={featured.date}>{formatPostDate(featured.date, siteLanguage.code)}</time>
					<span class="meta-sep" aria-hidden="true">·</span>
					<span>{estimateReadingMinutes(featured.body)} {t("min read")}</span>
				</span>
			</div>

			<a
				class="card-link"
				href={localize(`/blog/${featured.slug}`)}
				lang={featured.language}
				dir={langDir(featured.language ?? 'en')}
				aria-labelledby="featured-post-title"
			>
				<h3 id="featured-post-title">{featured.title}</h3>
				{#if featured.description}
					<p class="excerpt">{featured.description}</p>
				{/if}
			</a>

			<div class="card-footer">
				<div class="footer-left">
					{#if featured.author}
						<span class="author">{featured.author}</span>
					{/if}
					{#if featured.variants.length > 1 || featured.language !== siteLanguage.code}
						<div class="lang-pills" aria-label={t("Available translations")}>
							{#each featured.variants as variant (variant.slug)}
								<a
									href={localize(`/blog/${variant.slug}`)}
									lang={variant.language}
									hreflang={variant.language}
								>
									{(variant.language ?? 'en').toUpperCase()}
								</a>
							{/each}
						</div>
					{/if}
				</div>
				<span class="read-cta" aria-hidden="true">
					<span>{t("Read article")}</span>
					<span class="arrow-icon">{@html isRtl ? arrowLeft : arrowRight}</span>
				</span>
			</div>
		</article>

		{#if secondary.length > 0}
			<div class="secondary-grid" class:single={secondary.length === 1}>
				{#each secondary as post (post.slug)}
					<article class="post-card secondary">
						<div class="card-top-bar">
							<span class="meta-group">
								<time datetime={post.date}>{formatPostDate(post.date, siteLanguage.code)}</time>
								<span class="meta-sep" aria-hidden="true">·</span>
								<span>{estimateReadingMinutes(post.body)} {t("min read")}</span>
							</span>
						</div>

						<a
							class="card-link"
							href={localize(`/blog/${post.slug}`)}
							lang={post.language}
							dir={langDir(post.language ?? 'en')}
							aria-labelledby="post-title-{post.slug}"
						>
							<h3 id="post-title-{post.slug}">{post.title}</h3>
							{#if post.description}
								<p class="excerpt">{post.description}</p>
							{/if}
						</a>

						<div class="card-footer compact">
							<div class="footer-left">
								{#if post.variants.length > 1 || post.language !== siteLanguage.code}
									<div class="lang-pills" aria-label={t("Available translations")}>
										{#each post.variants as variant (variant.slug)}
											<a
												href={localize(`/blog/${variant.slug}`)}
												lang={variant.language}
												hreflang={variant.language}
											>
												{(variant.language ?? 'en').toUpperCase()}
											</a>
										{/each}
									</div>
								{/if}
							</div>
							<span class="read-cta" aria-hidden="true">
								<span>{t("Read article")}</span>
								<span class="arrow-icon">{@html isRtl ? arrowLeft : arrowRight}</span>
							</span>
						</div>
					</article>
				{/each}
			</div>
		{/if}
	{:else}
		<div class="empty-state">
			<p>{t("No posts yet.")}</p>
		</div>
	{/if}
</section>

<style>
	.weblogs {
		--blog-accent: #6b8afd;
		max-width: 42rem;
		margin: 0 auto;
		padding: 3.5rem 1.5rem 0;
	}

	:global(html[data-light]) .weblogs {
		--blog-accent: #3b5bdb;
	}

	:global(html[data-mad]) .weblogs {
		--blog-accent: #e63946;
	}

	.section-header {
		display: flex;
		flex-wrap: wrap;
		align-items: flex-end;
		justify-content: space-between;
		gap: 1rem 1.5rem;
		padding-top: 2rem;
		margin-bottom: 1.5rem;
		border-top: 1px solid var(--color-border);
	}

	.title-group {
		min-width: 0;
		flex: 1 1 18rem;
	}

	.eyebrow {
		display: inline-flex;
		align-items: center;
		gap: 0.4rem;
		margin: 0 0 0.5rem;
		font-family: var(--font-mono);
		font-size: 0.72rem;
		font-weight: 600;
		letter-spacing: 0.08em;
		text-transform: uppercase;
		color: var(--blog-accent);
	}

	:global(html[lang='fa']) .eyebrow {
		font-family: var(--font-sans);
		letter-spacing: 0;
	}

	.eyebrow-icon :global(svg) {
		display: block;
		width: 0.95rem;
		height: 0.95rem;
	}

	h2 {
		margin: 0 0 0.35rem;
		font-size: 1.45rem;
		font-weight: 650;
		letter-spacing: -0.025em;
		color: var(--color-text);
	}

	.lede {
		margin: 0;
		font-size: 0.9rem;
		line-height: 1.55;
		color: var(--color-text-muted);
	}

	.header-actions {
		display: inline-flex;
		align-items: center;
		gap: 0.5rem;
		flex-shrink: 0;
	}

	.header-chip {
		display: inline-flex;
		align-items: center;
		gap: 0.38rem;
		padding: 0.42rem 0.78rem;
		border: 1px solid var(--color-border);
		border-radius: 999px;
		background: var(--color-surface);
		color: var(--color-text-muted);
		font-size: 0.82rem;
		font-weight: 500;
		line-height: 1.2;
		text-decoration: none;
		transition:
			color 200ms ease,
			border-color 200ms ease,
			background-color 200ms ease;
	}

	.header-chip:hover {
		color: var(--color-text);
		border-color: var(--color-hover-border);
		background: var(--color-surface-raised);
		text-decoration: none;
	}

	.header-chip:focus-visible {
		outline: 2px solid var(--color-text);
		outline-offset: 3px;
	}

	.rss-icon {
		display: block;
		width: 0.82rem;
		height: 0.82rem;
		flex-shrink: 0;
	}

	.arrow-icon {
		display: inline-flex;
		transition: transform 200ms cubic-bezier(0.23, 1, 0.32, 1);
	}

	.arrow-icon :global(svg) {
		display: block;
		width: 0.9rem;
		height: 0.9rem;
	}

	.all-link:hover .arrow-icon,
	.post-card:hover .read-cta .arrow-icon {
		transform: translateX(3px);
	}

	:global(html[dir='rtl']) .all-link:hover .arrow-icon,
	:global(html[dir='rtl']) .post-card:hover .read-cta .arrow-icon {
		transform: translateX(-3px);
	}

	.post-card {
		position: relative;
		display: flex;
		flex-direction: column;
		border: 1px solid var(--color-border);
		border-radius: 0.9rem;
		background: var(--color-surface);
		overflow: hidden;
		transition:
			transform 220ms cubic-bezier(0.23, 1, 0.32, 1),
			border-color 220ms ease,
			background-color 220ms ease,
			box-shadow 220ms ease;
	}

	.post-card.featured {
		padding: 1.45rem 1.5rem 1.25rem;
		background:
			radial-gradient(
				120% 90% at 0% 0%,
				color-mix(in srgb, var(--blog-accent) 11%, transparent),
				transparent 62%
			),
			var(--color-surface);
	}

	:global(html[dir='rtl']) .post-card.featured {
		background:
			radial-gradient(
				120% 90% at 100% 0%,
				color-mix(in srgb, var(--blog-accent) 11%, transparent),
				transparent 62%
			),
			var(--color-surface);
	}

	.post-card.featured::before {
		content: '';
		position: absolute;
		inset-block-start: 0;
		inset-inline: 0;
		height: 2px;
		background: linear-gradient(
			90deg,
			var(--blog-accent),
			color-mix(in srgb, var(--blog-accent) 30%, transparent) 55%,
			transparent
		);
		opacity: 0.85;
		pointer-events: none;
	}

	:global(html[dir='rtl']) .post-card.featured::before {
		background: linear-gradient(
			270deg,
			var(--blog-accent),
			color-mix(in srgb, var(--blog-accent) 30%, transparent) 55%,
			transparent
		);
	}

	.post-card.secondary {
		padding: 1.15rem 1.25rem 1.05rem;
	}

	.post-card:hover {
		transform: translateY(-2px);
		border-color: var(--color-hover-border);
		background-color: var(--color-surface-raised);
		box-shadow: 0 14px 30px -18px var(--color-shadow);
	}

	.post-card:has(.card-link:focus-visible) {
		border-color: var(--color-hover-border);
		outline: 2px solid var(--color-text);
		outline-offset: 3px;
	}

	.card-top-bar {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		justify-content: space-between;
		gap: 0.5rem 0.75rem;
		margin-bottom: 0.85rem;
	}

	.latest-badge {
		display: inline-flex;
		align-items: center;
		gap: 0.38rem;
		padding: 0.2rem 0.6rem;
		border-radius: 999px;
		background: color-mix(in srgb, var(--blog-accent) 15%, transparent);
		border: 1px solid color-mix(in srgb, var(--blog-accent) 32%, transparent);
		color: var(--color-text);
		font-size: 0.72rem;
		font-weight: 600;
		letter-spacing: 0.02em;
	}

	.badge-dot {
		width: 0.42rem;
		height: 0.42rem;
		border-radius: 50%;
		background: var(--blog-accent);
	}

	.meta-group {
		display: inline-flex;
		align-items: center;
		gap: 0.4rem;
		font-size: 0.78rem;
		color: var(--color-text-subtle);
		font-variant-numeric: tabular-nums;
	}

	.meta-sep {
		opacity: 0.6;
	}

	.card-link {
		display: block;
		color: inherit;
		text-decoration: none;
	}

	.card-link::after {
		content: '';
		position: absolute;
		inset: 0;
		border-radius: inherit;
	}

	.card-link:focus-visible {
		outline: none;
	}

	.post-card.featured h3 {
		margin: 0 0 0.65rem;
		font-size: clamp(1.12rem, 2.4vw, 1.32rem);
		font-weight: 650;
		line-height: 1.35;
		letter-spacing: -0.02em;
		color: var(--color-text);
		text-wrap: balance;
	}

	.post-card.secondary h3 {
		margin: 0 0 0.45rem;
		font-size: 1.02rem;
		font-weight: 600;
		line-height: 1.38;
		letter-spacing: -0.015em;
		color: var(--color-text);
	}

	.excerpt {
		margin: 0;
		font-size: 0.9rem;
		line-height: 1.65;
		color: var(--color-text-muted);
	}

	.post-card.secondary .excerpt {
		font-size: 0.85rem;
		display: -webkit-box;
		-webkit-line-clamp: 3;
		line-clamp: 3;
		-webkit-box-orient: vertical;
		overflow: hidden;
	}

	.card-footer {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		justify-content: space-between;
		gap: 0.75rem;
		margin-top: 1.25rem;
		padding-top: 0.95rem;
		border-top: 1px solid color-mix(in srgb, var(--color-border) 85%, transparent);
	}

	.card-footer.compact {
		margin-top: auto;
		padding-top: 0.85rem;
		border-top: none;
	}

	.footer-left {
		display: inline-flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.55rem;
		min-width: 0;
	}

	.author {
		font-size: 0.8rem;
		color: var(--color-text-subtle);
	}

	.lang-pills {
		position: relative;
		z-index: 2;
		display: inline-flex;
		gap: 0.3rem;
	}

	.lang-pills a {
		padding: 0.14rem 0.42rem;
		border: 1px solid var(--color-border-strong);
		border-radius: 0.32rem;
		background: var(--color-bg);
		color: var(--color-text-muted);
		font-family: var(--font-mono);
		font-size: 0.68rem;
		font-weight: 600;
		text-decoration: none;
		transition: color 150ms ease, border-color 150ms ease;
	}

	.lang-pills a:hover {
		color: var(--color-text);
		border-color: var(--color-hover-border);
		text-decoration: none;
	}

	.read-cta {
		display: inline-flex;
		align-items: center;
		gap: 0.35rem;
		margin-inline-start: auto;
		font-size: 0.84rem;
		font-weight: 600;
		color: var(--color-text);
		transition: color 180ms ease;
	}

	.post-card:hover .read-cta {
		color: var(--blog-accent);
	}

	.secondary-grid {
		display: grid;
		grid-template-columns: minmax(0, 1fr);
		gap: 0.9rem;
		margin-top: 0.9rem;
	}

	@media (min-width: 600px) {
		.secondary-grid:not(.single) {
			grid-template-columns: repeat(2, minmax(0, 1fr));
		}
	}

	.empty-state {
		padding: 1.5rem;
		border: 1px dashed var(--color-border-strong);
		border-radius: 0.9rem;
		text-align: center;
		color: var(--color-text-subtle);
		font-size: 0.9rem;
	}

	.empty-state p {
		margin: 0;
	}

	@media (max-width: 520px) {
		.post-card.featured {
			padding: 1.2rem 1.15rem 1.05rem;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.header-chip,
		.arrow-icon,
		.post-card,
		.read-cta {
			transition: none;
		}
		.post-card:hover,
		.all-link:hover .arrow-icon,
		.post-card:hover .read-cta .arrow-icon {
			transform: none;
		}
	}
</style>
