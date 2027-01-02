<script>
	import { base } from '$app/paths';
	import { withBase } from '$lib/localizeSiteLinks.js';
	import CodeBlock from '$lib/components/CodeBlock.svelte';
	import JsonRpcLinkedType from './JsonRpcLinkedType.svelte';
	import JsonRpcTryIt from './JsonRpcTryIt.svelte';
	import { dedentSource } from '$lib/jsonrpc/api.js';
	import { renderMethodDoc } from '$lib/jsonrpc/docMarkdown.js';
	import {
		jsonRpcUi,
		setJsonRpcSideSplit,
		SIDE_SPLIT_MAX,
		SIDE_SPLIT_MIN,
		toggleJsonRpcPlaygroundOnly
	} from '$lib/jsonrpc/sidebar.svelte.js';

	/** @type {{ method: import('$lib/jsonrpc/api.js').ApiFunction, meta: import('$lib/jsonrpc/api.js').ApiMeta, methodNames: string[], typeNames: string[], types: import('$lib/jsonrpc/api.js').ApiType[] }} */
	let { method, meta, methodNames = [], typeNames = [], types = [] } = $props();

	let sideResizing = $state(false);
	/** @type {HTMLDivElement | undefined} */
	let sideRoot = $state();

	const knownMethods = $derived(new Set(methodNames));
	const knownTypes = $derived(new Set(typeNames));
	const docHtml = $derived(
		method.doc.length
			? renderMethodDoc(method.doc, {
					methodNames: knownMethods,
					typeNames: knownTypes,
					basePath: base
				})
			: ''
	);
	const cleanSource = $derived(method.source ? dedentSource(method.source) : '');

	/** @param {PointerEvent} event */
	function onSidePointerDown(event) {
		if (!sideRoot) return;
		const target = /** @type {HTMLElement} */ (event.currentTarget);
		const rect = sideRoot.getBoundingClientRect();
		target.setPointerCapture(event.pointerId);
		sideResizing = true;
		document.body.style.cursor = 'col-resize';
		document.body.style.userSelect = 'none';

		/** @param {PointerEvent} moveEvent */
		const onMove = (moveEvent) => {
			const ratio = ((moveEvent.clientX - rect.left) / rect.width) * 100;
			setJsonRpcSideSplit(ratio);
		};

		/** @param {PointerEvent} upEvent */
		const onUp = (upEvent) => {
			target.releasePointerCapture(upEvent.pointerId);
			sideResizing = false;
			document.body.style.cursor = '';
			document.body.style.userSelect = '';
			target.removeEventListener('pointermove', onMove);
			target.removeEventListener('pointerup', onUp);
			target.removeEventListener('pointercancel', onUp);
		};

		target.addEventListener('pointermove', onMove);
		target.addEventListener('pointerup', onUp);
		target.addEventListener('pointercancel', onUp);
	}

	/** @param {KeyboardEvent} event */
	function onSideKeydown(event) {
		if (event.key === 'ArrowLeft') {
			event.preventDefault();
			setJsonRpcSideSplit(jsonRpcUi.sideSplit - 2);
		} else if (event.key === 'ArrowRight') {
			event.preventDefault();
			setJsonRpcSideSplit(jsonRpcUi.sideSplit + 2);
		}
	}
</script>

<div class="method-page">
	<div
		class="method-layout"
		class:method-layout--side={!jsonRpcUi.playgroundOnly}
		class:method-layout--playground={jsonRpcUi.playgroundOnly}
		class:side-resizing={sideResizing}
		style="--side-split: {jsonRpcUi.sideSplit}%"
		bind:this={sideRoot}
	>
		{#if !jsonRpcUi.playgroundOnly}
			<article class="method-docs">
				<header class="method-header">
					<h1 id={method.name}>{method.name}</h1>
					<div class="endpoint-row" aria-label="RPC method">
						<span class="endpoint-badge">method</span>
						<code class="endpoint-name">{method.name}</code>
					</div>
					<div class="meta-row">
						<span class="version-badge">{meta.branch} ({meta.commitShort})</span>
						{#if method.section}
							<p class="section">{method.section}</p>
						{/if}
					</div>
				</header>

				{#if docHtml}
					<div class="doc-body">{@html docHtml}</div>
				{/if}

				<div class="dcp-bar" aria-label="Related DCP specifications">
					<span class="dcp-bar-label">DCP</span>
					{#if method.dcps?.length}
						<ul class="dcp-list">
							{#each method.dcps as dcp (dcp.id)}
								<li>
									<a
										class="dcp-pill"
										href={withBase(dcp.href)}
										data-protocol-ref={dcp.id}
									>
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

				<h2 id="parameters">Parameters</h2>
				{#if method.inputs.length}
					<div class="table-wrap">
						<table>
							<thead>
								<tr>
									<th>Name</th>
									<th>Type</th>
								</tr>
							</thead>
							<tbody>
								{#each method.inputs as input (input.name)}
									<tr>
										<td><code>{input.name}</code></td>
										<td>
											<JsonRpcLinkedType
												text={input.type}
												spans={input.spans ?? []}
												{types}
											/>
										</td>
									</tr>
								{/each}
							</tbody>
						</table>
					</div>
				{:else}
					<p class="muted">None</p>
				{/if}

				<h2 id="returns">Returns</h2>
				{#if method.output}
					<p class="return-type">
						<JsonRpcLinkedType
							text={method.output}
							spans={method.outputSpans ?? []}
							{types}
						/>
					</p>
				{:else}
					<p class="muted">Nothing</p>
				{/if}

				{#if cleanSource}
					<h2 id="source" class="source-heading">
						<span>Source</span>
						<a
							href={meta.sourceUrl}
							target="_blank"
							rel="noopener noreferrer"
							class="source-link"
						>
							api.rs ↗
						</a>
					</h2>
					<CodeBlock code={cleanSource} />
				{/if}
			</article>

			<div
				class="side-handle"
				role="slider"
				aria-orientation="vertical"
				aria-label="Resize documentation and playground"
				aria-valuenow={jsonRpcUi.sideSplit}
				aria-valuemin={SIDE_SPLIT_MIN}
				aria-valuemax={SIDE_SPLIT_MAX}
				tabindex="0"
				onpointerdown={onSidePointerDown}
				onkeydown={onSideKeydown}
			></div>
		{/if}

		<aside class="method-playground" aria-label="Try it">
			<div class="playground-panel">
				<div class="playground-head">
					<h2 id="try-it" class="playground-title">
						{jsonRpcUi.playgroundOnly ? method.name : 'Try it'}
					</h2>
					<button
						type="button"
						class="playground-toggle"
						aria-pressed={jsonRpcUi.playgroundOnly}
						onclick={toggleJsonRpcPlaygroundOnly}
					>
						{jsonRpcUi.playgroundOnly ? 'Show docs' : 'Playground only'}
					</button>
				</div>
				{#key method.name}
					<JsonRpcTryIt {method} {types} split={jsonRpcUi.playgroundOnly} />
				{/key}
			</div>
		</aside>
	</div>
</div>

<style>
	.method-page {
		container-type: inline-size;
		container-name: method;
		width: 100%;
		min-width: 0;
	}

	.method-layout {
		display: flex;
		flex-direction: column;
		gap: 1.5rem;
		min-width: 0;
	}

	.method-docs {
		min-width: 0;
		padding: 1.5rem 1.5rem 2.5rem;
	}

	.method-playground {
		min-width: 0;
		padding: 0 1.5rem 2.5rem;
	}

	.playground-panel {
		border: 1px solid var(--color-border);
		border-radius: 0.6rem;
		background: var(--color-surface);
		padding: 1rem 1.1rem 1.25rem;
	}

	.playground-head {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 0.75rem;
		margin-bottom: 1rem;
	}

	.playground-title {
		margin: 0;
		font-size: 0.72rem;
		font-weight: 700;
		letter-spacing: 0.08em;
		text-transform: uppercase;
		color: var(--color-text-subtle);
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}

	.method-layout--playground .playground-title {
		font-family: var(--font-mono);
		font-size: 0.85rem;
		letter-spacing: -0.01em;
		text-transform: none;
		color: var(--color-text);
	}

	.playground-toggle {
		flex-shrink: 0;
		padding: 0.25rem 0.6rem;
		border: 1px solid var(--color-border);
		border-radius: 0.35rem;
		background: var(--color-bg);
		color: var(--color-text-subtle);
		font: inherit;
		font-size: 0.72rem;
		font-weight: 600;
		cursor: pointer;
	}

	.playground-toggle:hover {
		background: var(--color-hover);
		color: var(--color-text);
		border-color: var(--color-border-strong);
	}

	.method-header {
		margin-bottom: 1.5rem;
	}

	.method-header h1 {
		margin: 0;
		font-family: var(--font-mono);
		font-size: clamp(1.3rem, 3vw, 1.65rem);
		font-weight: 650;
		line-height: 1.3;
		letter-spacing: -0.02em;
		overflow-wrap: anywhere;
	}

	.endpoint-row {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.5rem;
		margin-top: 0.6rem;
	}

	.endpoint-badge {
		padding: 0.12rem 0.45rem;
		border-radius: 0.25rem;
		background: color-mix(in srgb, var(--color-text) 10%, transparent);
		font-family: var(--font-mono);
		font-size: 0.68rem;
		font-weight: 700;
		letter-spacing: 0.04em;
		text-transform: uppercase;
		color: var(--color-text-subtle);
	}

	.endpoint-name {
		font-family: var(--font-mono);
		font-size: 0.86rem;
		color: var(--color-text);
		overflow-wrap: anywhere;
	}

	.meta-row {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.65rem;
		margin-top: 0.55rem;
	}

	.version-badge {
		padding: 0.14rem 0.48rem;
		border: 1px solid var(--color-border-strong);
		border-radius: 0.3rem;
		background: var(--color-surface);
		font-family: var(--font-mono);
		font-size: 0.74rem;
		color: var(--color-text-subtle);
	}

	.section {
		margin: 0;
		font-size: 0.85rem;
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

	.doc-body :global(a) {
		color: var(--color-ref-dcp, var(--color-text));
		text-underline-offset: 0.2em;
	}

	.method-docs h2 {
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

	td :global(code),
	.return-type :global(code) {
		padding: 0.12rem 0.35rem;
		border-radius: 0.25rem;
		background: var(--color-surface-code);
		color: var(--color-code-text);
	}

	.return-type {
		font-family: var(--font-mono);
		font-size: 0.9rem;
	}

	.muted {
		color: var(--color-text-subtle);
		font-size: 0.92rem;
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

	.side-handle {
		display: none;
	}

	@container method (min-width: 44rem) {
		.method-layout--side {
			display: grid;
			grid-template-columns: minmax(0, var(--side-split, 56%)) 0.75rem minmax(0, 1fr);
			align-items: stretch;
			gap: 0;
			height: calc(100dvh - 3rem);
			overflow: hidden;
		}

		.method-layout--side .method-docs {
			grid-column: 1;
			overflow: auto;
			padding: 1.5rem 1.5rem 3rem;
			scrollbar-width: thin;
			scrollbar-color: var(--color-scrollbar-thumb) transparent;
		}

		.method-layout--side .side-handle {
			display: block;
			position: relative;
			grid-column: 2;
			cursor: col-resize;
			touch-action: none;
		}

		.method-layout--side .side-handle::after {
			content: '';
			position: absolute;
			top: 0;
			bottom: 0;
			left: 50%;
			width: 1px;
			transform: translateX(-50%);
			background: var(--color-border);
		}

		.method-layout--side .side-handle:hover::after,
		.method-layout--side.side-resizing .side-handle::after {
			width: 2px;
			background: var(--color-ref-dcp, #7da2ff);
		}

		.method-layout--side .method-playground {
			grid-column: 3;
			display: flex;
			flex-direction: column;
			padding: 0;
			height: 100%;
			overflow: hidden;
		}

		.method-layout--side .playground-panel {
			display: flex;
			flex-direction: column;
			flex: 1;
			min-height: 0;
			padding: 0;
			border: none;
			border-radius: 0;
			background: var(--color-bg);
			overflow: hidden;
		}

		.method-layout--side .playground-head {
			flex-shrink: 0;
			height: 2.25rem;
			margin: 0;
			padding: 0 1rem;
			border-bottom: 1px solid var(--color-border);
		}

		.method-layout--side .playground-panel :global(.try-it) {
			flex: 1;
			min-height: 0;
			overflow: auto;
			padding: 1rem 1rem 1.5rem;
			scrollbar-width: thin;
			scrollbar-color: var(--color-scrollbar-thumb) transparent;
		}
	}

	.method-layout--playground {
		height: calc(100dvh - 3rem);
	}

	.method-layout--playground .method-playground {
		display: flex;
		flex-direction: column;
		flex: 1;
		min-height: 0;
		padding: 0;
	}

	.method-layout--playground .playground-panel {
		display: flex;
		flex-direction: column;
		flex: 1;
		min-height: 0;
		padding: 0;
		border: none;
		border-radius: 0;
		background: var(--color-bg);
	}

	.method-layout--playground .playground-head {
		flex-shrink: 0;
		height: 2.25rem;
		margin: 0;
		padding: 0 1.25rem;
		border-bottom: 1px solid var(--color-border);
	}
</style>
