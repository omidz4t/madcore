<script>
	import { withBase } from '$lib/localizeSiteLinks.js';
	import { methodHref, typeHref } from '$lib/jsonrpc/api.js';
	import CodeBlock from '$lib/components/CodeBlock.svelte';
	import gitBranch from '$lib/icons/git-branch.svg?raw';
	import chevronRight from '$lib/icons/chevron-right.svg?raw';

	/** @type {{ api: import('$lib/jsonrpc/api.js').ApiData }} */
	let { api } = $props();

	const quickExample = `printf '{"jsonrpc":"2.0","id":1,"method":"get_system_info","params":[]}\\n' \\
  | DC_ACCOUNTS_PATH=./accounts deltachat-rpc-server | head -n 1`;
</script>

<div class="overview">
	<div class="version-meta">
		<span class="badge">
			<span class="branch-icon" aria-hidden="true">{@html gitBranch}</span>
			<span class="ref-path">
				<span>{api.meta.branch}</span>
				<span class="ref-sep" aria-hidden="true">{@html chevronRight}</span>
				<span>{api.meta.commitShort}</span>
			</span>
		</span>
		<span class="badge version">v{api.meta.version}</span>
	</div>

	<h1>JSON-RPC API</h1>
	<p class="intro">
		Reference for the latest Madcore JSON-RPC 2.0 interface, generated directly from
		<a href={api.meta.sourceUrl} target="_blank" rel="noopener noreferrer"><code>{api.meta.sourcePath}</code></a>
		at commit
		<a href={api.meta.commitUrl} target="_blank" rel="noopener noreferrer"><code>{api.meta.commitShort}</code></a>.
	</p>

	<p class="stats">
		{api.functions.length} methods · {api.types.length} types · {api.sections.length} sections
	</p>

	<div class="quickstart">
		<p class="quickstart-label">Quick stdio request</p>
		<CodeBlock code={quickExample} wrap />
	</div>

	{#each api.sections as section (section.title)}
		<section class="section-block">
			<div class="section-heading">
				<h2>{section.title}</h2>
				<span class="section-rule" aria-hidden="true"></span>
				<span class="section-count">{section.functions.length}</span>
			</div>
			<ul class="method-list">
				{#each section.functions as name (name)}
					<li>
						<a class="method-tag" href={withBase(methodHref(name))}>
							<code>{name}</code>
						</a>
					</li>
				{/each}
			</ul>
		</section>
	{/each}

	{#if api.typeModules.length}
		<section class="section-block types-block">
			<div class="section-heading">
				<h2>Types</h2>
				<span class="section-rule" aria-hidden="true"></span>
				<span class="section-count">{api.types.length}</span>
			</div>
			<ul class="method-list">
				{#each api.types as item (item.name)}
					<li>
						<a class="method-tag" href={withBase(typeHref(item.name))}>
							<code>{item.name}</code>
						</a>
					</li>
				{/each}
			</ul>
		</section>
	{/if}
</div>

<style>
	.overview {
		max-width: 56rem;
		padding: 2rem 1.5rem 3.5rem;
		margin: 0 auto;
	}

	.version-meta {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.5rem;
		margin: 0 0 1rem;
	}

	.badge {
		display: inline-flex;
		align-items: center;
		gap: 0.35rem;
		padding: 0.2rem 0.55rem;
		border: 1px solid var(--color-border);
		border-radius: 0.3rem;
		background: var(--color-surface);
		font-family: var(--font-mono);
		font-size: 0.75rem;
		color: var(--color-text);
	}

	.badge.version {
		color: var(--color-text-muted);
	}

	.branch-icon,
	.ref-sep {
		display: inline-flex;
		align-items: center;
		color: var(--color-text-muted);
	}

	.branch-icon :global(svg) {
		width: 0.85rem;
		height: 0.85rem;
	}

	.ref-sep :global(svg) {
		width: 0.75rem;
		height: 0.75rem;
	}

	.ref-path {
		display: inline-flex;
		align-items: center;
		gap: 0.15rem;
	}

	h1 {
		margin: 0 0 0.75rem;
		font-size: clamp(1.75rem, 4vw, 2.35rem);
		font-weight: 700;
		letter-spacing: -0.03em;
		line-height: 1.15;
	}

	.intro {
		max-width: 42rem;
		margin: 0 0 0.65rem;
		line-height: 1.6;
		color: var(--color-text-subtle);
	}

	.intro a {
		color: var(--color-text);
		text-underline-offset: 0.2em;
	}

	.intro code {
		font-family: var(--font-mono);
		font-size: 0.88em;
	}

	.stats {
		margin: 0 0 1.5rem;
		font-family: var(--font-mono);
		font-size: 0.8rem;
		color: var(--color-text-muted);
	}

	.quickstart {
		margin-bottom: 2.25rem;
	}

	.quickstart-label {
		margin: 0 0 0.5rem;
		font-size: 0.75rem;
		font-weight: 600;
		letter-spacing: 0.06em;
		text-transform: uppercase;
		color: var(--color-text-muted);
	}

	.section-block {
		margin-top: 2rem;
	}

	.section-heading {
		display: flex;
		align-items: center;
		gap: 0.75rem;
	}

	.section-heading h2 {
		margin: 0;
		flex-shrink: 0;
		font-size: 1.05rem;
		font-weight: 650;
		letter-spacing: -0.01em;
		color: var(--color-text);
	}

	.section-rule {
		flex: 1;
		height: 1px;
		min-width: 1rem;
		background: var(--color-border-strong);
	}

	.section-count {
		font-family: var(--font-mono);
		font-size: 0.75rem;
		color: var(--color-text-faint);
	}

	.method-list {
		margin: 0.75rem 0 0;
		padding: 0;
		list-style: none;
		display: flex;
		flex-wrap: wrap;
		gap: 0.45rem;
	}

	.method-tag {
		display: inline-block;
		padding: 0.32rem 0.65rem;
		border: 1px solid var(--color-border);
		border-radius: 0.35rem;
		background: var(--color-surface);
		text-decoration: none;
		color: var(--color-text-muted);
		transition:
			border-color 0.12s ease,
			color 0.12s ease,
			background-color 0.12s ease;
	}

	.method-tag:hover {
		border-color: var(--color-border-strong);
		background: var(--color-surface-raised);
		color: var(--color-text);
	}

	.method-tag code {
		font-family: var(--font-mono);
		font-size: 0.8rem;
		color: inherit;
	}

	:global(html[data-airmail]) .badge,
	:global(html[data-airmail]) .method-tag {
		border-radius: 0;
	}
</style>
