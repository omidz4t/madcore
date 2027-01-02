<script>
	import { base } from '$app/paths';
	import { withBase } from '$lib/localizeSiteLinks.js';
	import CodeBlock from '$lib/components/CodeBlock.svelte';
	import JsonRpcLinkedType from './JsonRpcLinkedType.svelte';
	import { dedentSource, githubTypeModuleSourceUrl } from '$lib/jsonrpc/api.js';
	import { renderMethodDoc } from '$lib/jsonrpc/docMarkdown.js';

	/** @type {{ type: import('$lib/jsonrpc/api.js').ApiType, meta: import('$lib/jsonrpc/api.js').ApiMeta, types: import('$lib/jsonrpc/api.js').ApiType[] }} */
	let { type, meta, types = [] } = $props();

	const typeNames = $derived(new Set(types.map((t) => t.name)));
	const docHtml = $derived(
		type.doc.length ? renderMethodDoc(type.doc, { typeNames, basePath: base }) : ''
	);
	const cleanSource = $derived(type.source ? dedentSource(type.source) : '');
	const fieldsHeading = $derived(type.kind === 'enum' ? 'Variants' : 'Fields');
	const sourceUrl = $derived(githubTypeModuleSourceUrl(meta, type.module));
</script>

<article class="type-view">
	<header class="type-header">
		<h1 id={type.name}>{type.name}</h1>
		<div class="meta-row">
			<span class="version-badge">{meta.branch} ({meta.commitShort})</span>
			<span class="kind-badge">{type.kind}</span>
			<p class="module">{type.module}.rs</p>
		</div>
	</header>

	{#if docHtml}
		<div class="doc-body">{@html docHtml}</div>
	{/if}

	<div class="dcp-bar" aria-label="Related DCP specifications">
		<span class="dcp-bar-label">DCP</span>
		{#if type.dcps?.length}
			<ul class="dcp-list">
				{#each type.dcps as dcp (dcp.id)}
					<li>
						<a class="dcp-pill" href={withBase(dcp.href)} data-protocol-ref={dcp.id}>
							<span class="dcp-id">{dcp.id}</span>
							<span class="dcp-title">{dcp.title}</span>
						</a>
					</li>
				{/each}
			</ul>
		{:else}
			<span class="dcp-empty">
				Local API ·
				<a href={withBase('/docs/specs/README')}>Browse DCP specs</a>
			</span>
		{/if}
	</div>

	{#if type.fields.length}
		<h2 id="fields">{fieldsHeading}</h2>
		<div class="table-wrap">
			<table>
				<thead>
					<tr>
						<th>Name</th>
						<th>{type.kind === 'enum' ? 'Shape' : 'Type'}</th>
					</tr>
				</thead>
				<tbody>
					{#each type.fields as field (field.name)}
						<tr>
							<td>
								<code>{field.name}</code>
								{#if field.doc?.length}
									<p class="field-doc">{field.doc.join(' ')}</p>
								{/if}
							</td>
							<td class="field-type">
								<JsonRpcLinkedType text={field.type} spans={field.spans ?? []} {types} />
							</td>
						</tr>
					{/each}
				</tbody>
			</table>
		</div>
	{/if}

	{#if cleanSource}
		<h2 id="source" class="source-heading">
			<span>Source</span>
			<a href={sourceUrl} target="_blank" rel="noopener noreferrer" class="source-link">
				{type.module}.rs ↗
			</a>
		</h2>
		<CodeBlock code={cleanSource} />
	{/if}
</article>

<style>
	.type-view {
		max-width: 52rem;
		margin: 0 auto;
		padding: 1.75rem 1.5rem 3.5rem;
	}

	.type-header {
		margin-bottom: 1.5rem;
	}

	h1 {
		margin: 0;
		font-family: var(--font-mono);
		font-size: clamp(1.35rem, 3vw, 1.65rem);
		font-weight: 650;
		line-height: 1.3;
		letter-spacing: -0.02em;
	}

	.meta-row {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.6rem;
		margin-top: 0.55rem;
	}

	.version-badge,
	.kind-badge {
		padding: 0.14rem 0.48rem;
		border: 1px solid var(--color-border-strong);
		border-radius: 0.3rem;
		background: var(--color-surface);
		font-family: var(--font-mono);
		font-size: 0.74rem;
		color: var(--color-text-subtle);
	}

	.module {
		margin: 0;
		font-family: var(--font-mono);
		font-size: 0.82rem;
		color: var(--color-text-subtle);
	}

	.doc-body {
		font-size: 0.94rem;
		line-height: 1.65;
		color: var(--color-text);
	}

	.doc-body :global(p) {
		margin: 0 0 0.85rem;
	}

	.doc-body :global(code) {
		padding: 0.1rem 0.32rem;
		border-radius: 0.25rem;
		background: var(--color-surface-code);
		font-family: var(--font-mono);
		font-size: 0.86em;
		color: var(--color-code-text);
	}

	h2 {
		margin: 2rem 0 0.8rem;
		padding-bottom: 0.45rem;
		border-bottom: 1px solid var(--color-border);
		font-size: 1.05rem;
		font-weight: 650;
	}

	.source-heading {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 0.75rem;
	}

	.source-link {
		font-family: var(--font-mono);
		font-size: 0.78rem;
		font-weight: 500;
		color: var(--color-text-subtle);
		text-decoration: none;
	}

	.source-link:hover {
		color: var(--color-text);
		text-decoration: underline;
	}

	.table-wrap {
		overflow-x: auto;
	}

	table {
		width: 100%;
		border-collapse: collapse;
		font-size: 0.88rem;
		line-height: 1.5;
	}

	th,
	td {
		padding: 0.55rem 0.75rem;
		border: 1px solid var(--color-border);
		text-align: left;
		vertical-align: top;
	}

	th {
		background: var(--color-surface-raised);
		font-weight: 600;
	}

	code {
		font-family: var(--font-mono);
		font-size: 0.88em;
	}

	.field-doc {
		margin: 0.3rem 0 0;
		font-size: 0.8rem;
		color: var(--color-text-subtle);
	}

	.field-type {
		font-family: var(--font-mono);
		font-size: 0.86rem;
	}

	td code,
	.field-type :global(code) {
		padding: 0.12rem 0.35rem;
		border-radius: 0.25rem;
		background: var(--color-surface-code);
		color: var(--color-code-text);
	}

	.dcp-bar {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.5rem 0.65rem;
		margin: 1rem 0 0.25rem;
	}

	.dcp-bar-label {
		flex-shrink: 0;
		font-family: var(--font-mono);
		font-size: 0.68rem;
		font-weight: 700;
		letter-spacing: 0.06em;
		text-transform: uppercase;
		color: var(--color-text-faint);
	}

	.dcp-empty {
		font-size: 0.8rem;
		color: var(--color-text-faint);
	}

	.dcp-empty a {
		color: var(--color-text-muted);
		text-underline-offset: 0.2em;
	}

	.dcp-empty a:hover {
		color: var(--color-text);
	}

	.dcp-list {
		margin: 0;
		padding: 0;
		list-style: none;
		display: flex;
		flex-wrap: wrap;
		gap: 0.45rem;
	}

	.dcp-pill {
		display: inline-flex;
		align-items: center;
		gap: 0.45rem;
		padding: 0.3rem 0.65rem;
		border: 1px solid var(--color-border);
		border-radius: 0.35rem;
		background: var(--color-surface);
		color: var(--color-text);
		font-size: 0.8rem;
		text-decoration: none;
		transition:
			border-color 0.12s ease,
			background-color 0.12s ease;
	}

	.dcp-pill:hover {
		border-color: var(--color-ref-dcp, var(--color-border-strong));
		background: var(--color-surface-raised);
	}

	.dcp-id {
		font-family: var(--font-mono);
		font-weight: 650;
		color: var(--color-ref-dcp, var(--color-text));
	}

	.dcp-title {
		color: var(--color-text-muted);
	}
</style>
