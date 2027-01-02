<script>
	import { withBase } from '$lib/localizeSiteLinks.js';
	import { typeHref } from '$lib/jsonrpc/api.js';

	/** @type {{ text?: string, spans?: import('$lib/jsonrpc/api.js').TypeSpan[], types?: import('$lib/jsonrpc/api.js').ApiType[] }} */
	let { text = '', spans = [], types = [] } = $props();

	const typeByName = $derived(new Map(types.map((type) => [type.name, type])));
	const parts = $derived(spans.length ? spans : [{ text, type: /** @type {string | null} */ (null) }]);

	/** @type {{ type: import('$lib/jsonrpc/api.js').ApiType, top: number, left: number, flip: boolean } | null} */
	let hover = $state(null);

	/** @type {HTMLElement | undefined} */
	let noteEl = $state();

	/** @param {PointerEvent | FocusEvent} event @param {string | null} name */
	function showType(event, name) {
		if (!name) return;
		const type = typeByName.get(name);
		if (!type) return;
		const el = /** @type {HTMLElement} */ (event.currentTarget);
		const rect = el.getBoundingClientRect();
		const width = 280;
		const left = Math.max(8, Math.min(rect.left, window.innerWidth - width - 8));
		const spaceBelow = window.innerHeight - rect.bottom;
		const flip = spaceBelow < 200 && rect.top > spaceBelow;
		hover = {
			type,
			top: flip ? rect.top - 6 : rect.bottom + 6,
			left,
			flip
		};
	}

	/** @param {EventTarget | null} node */
	function staysOpen(node) {
		if (!(node instanceof Node)) return false;
		if (noteEl?.contains(node)) return true;
		return node instanceof Element && !!node.closest('a.type-ref');
	}

	/** @param {PointerEvent | FocusEvent} event */
	function hideType(event) {
		if (staysOpen(event.relatedTarget)) return;
		const current = /** @type {Node | null} */ (event.currentTarget);
		if (event.relatedTarget instanceof Node && current?.contains(event.relatedTarget)) return;
		hover = null;
	}

	/** @param {HTMLElement} node */
	function portal(node) {
		noteEl = node;
		document.body.append(node);
		return {
			destroy() {
				if (noteEl === node) noteEl = undefined;
				node.remove();
			}
		};
	}
</script>

{#each parts as part, index (index)}
	{#if part.type && typeByName.has(part.type)}
		<a
			class="type-ref"
			href={withBase(typeHref(part.type))}
			onpointerover={(event) => showType(event, part.type)}
			onpointerout={hideType}
			onfocusin={(event) => showType(event, part.type)}
			onfocusout={hideType}
		><code>{part.text}</code></a>
	{:else}
		{part.text}
	{/if}
{/each}

{#if hover}
	<div
		class="type-note"
		class:flip={hover.flip}
		role="tooltip"
		style="top: {hover.top}px; left: {hover.left}px"
		onpointerout={hideType}
		use:portal
	>
		<div class="type-note-head">
			<span class="type-note-name">{hover.type.name}</span>
			<span class="type-note-kind">{hover.type.kind}</span>
		</div>
		{#if hover.type.doc[0]}
			<p class="type-note-doc">{hover.type.doc[0]}</p>
		{/if}
		{#if hover.type.fields.length}
			<ul class="type-note-fields">
				{#each hover.type.fields.slice(0, 12) as field, index (`${field.name}-${index}`)}
					<li>
						<code>{field.name}</code>
						<span>{field.type}</span>
					</li>
				{/each}
				{#if hover.type.fields.length > 12}
					<li class="more">+{hover.type.fields.length - 12} more…</li>
				{/if}
			</ul>
		{/if}
	</div>
{/if}

<style>
	.type-ref {
		color: inherit;
		text-decoration: none;
		cursor: pointer;
	}

	.type-ref code {
		cursor: pointer;
		color: var(--color-ref-dcp, var(--color-code-text));
	}

	.type-ref:hover code,
	.type-ref:focus-visible code {
		background: var(--color-hover);
		color: var(--color-text);
		text-decoration: underline;
	}

	.type-note {
		position: fixed;
		z-index: 160;
		width: 18rem;
		max-width: calc(100vw - 16px);
		max-height: 18rem;
		overflow-x: hidden;
		overflow-y: auto;
		padding: 0.55rem 0.7rem;
		border: 1px solid var(--color-border-strong);
		border-radius: 0.45rem;
		background: var(--color-surface-raised);
		box-shadow: 0 10px 28px var(--color-shadow);
		color: var(--color-text);
		font-family: var(--font-sans);
		font-size: 0.75rem;
		line-height: 1.4;
	}

	.type-note::before {
		content: '';
		position: absolute;
		right: 0;
		left: 0;
		height: 0.7rem;
	}

	.type-note:not(.flip)::before {
		top: -0.7rem;
	}

	.type-note.flip::before {
		bottom: -0.7rem;
	}

	.type-note.flip {
		transform: translateY(-100%);
	}

	.type-note-head {
		display: flex;
		align-items: baseline;
		justify-content: space-between;
		gap: 0.6rem;
	}

	.type-note-name {
		min-width: 0;
		font-family: var(--font-mono);
		font-weight: 600;
		overflow-wrap: anywhere;
	}

	.type-note-kind {
		color: var(--color-text-faint);
		font-size: 0.68rem;
		letter-spacing: 0.04em;
		text-transform: uppercase;
	}

	.type-note-doc {
		margin: 0.35rem 0 0;
		color: var(--color-text-muted);
	}

	.type-note-fields {
		margin: 0.45rem 0 0;
		padding: 0;
		list-style: none;
	}

	.type-note-fields li {
		display: flex;
		justify-content: space-between;
		gap: 0.75rem;
		min-width: 0;
	}

	.type-note-fields li.more {
		margin-top: 0.2rem;
		color: var(--color-text-faint);
	}

	.type-note-fields code,
	.type-note-fields span {
		font-family: var(--font-mono);
		overflow-wrap: anywhere;
	}

	.type-note-fields code {
		flex: 0 1 auto;
	}

	.type-note-fields span {
		min-width: 0;
		color: var(--color-text-subtle);
		text-align: right;
	}
</style>
