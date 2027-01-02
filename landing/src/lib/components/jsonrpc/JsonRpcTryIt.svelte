<script>
	import JsonRpcLinkedType from './JsonRpcLinkedType.svelte';
	import JsonRpcTryFields from './JsonRpcTryFields.svelte';
	import {
		buildJsLibrarySample,
		buildJsSample,
		buildPythonLibrarySample,
		buildPythonSample,
		buildRpcRequest,
		buildShellSample,
		defaultFor
	} from '$lib/jsonrpc/samples.js';

	/** @type {{ method: import('$lib/jsonrpc/api.js').ApiFunction, types?: import('$lib/jsonrpc/api.js').ApiType[], split?: boolean }} */
	let { method, types = [], split = false } = $props();

	let tab = $state(/** @type {'json' | 'shell' | 'python' | 'javascript'} */ ('json'));
	let sampleStyle = $state(/** @type {'raw' | 'library'} */ ('raw'));
	let copied = $state(false);

	const typeByName = $derived(new Map(types.map((type) => [type.name, type])));

	/** @type {Record<string, unknown>} */
	let overrides = $state({});

	/** @param {import('$lib/jsonrpc/api.js').ApiInput} input */
	function paramValue(input) {
		if (Object.hasOwn(overrides, input.name)) return overrides[input.name];
		return defaultFor(input.type, typeByName);
	}

	/** @param {string} name @param {unknown} value */
	function setParam(name, value) {
		overrides = { ...overrides, [name]: value };
	}

	const params = $derived(method.inputs.map((input) => paramValue(input)));
	const request = $derived(buildRpcRequest(method.name, params));
	const sampleOptions = { accountsPath: './accounts', binaryPath: 'deltachat-rpc-server', useJq: false };

	const sample = $derived.by(() => {
		if (tab === 'json') return JSON.stringify(request, null, 2);
		if (tab === 'shell') return buildShellSample(request, sampleOptions);
		if (tab === 'python') {
			return sampleStyle === 'library'
				? buildPythonLibrarySample(request, sampleOptions)
				: buildPythonSample(request, sampleOptions);
		}
		return sampleStyle === 'library'
			? buildJsLibrarySample(request, sampleOptions)
			: buildJsSample(request, sampleOptions);
	});

	/** @param {string} name */
	function fieldId(name) {
		return `try-${method.name}-${name}`;
	}

	async function copySample() {
		try {
			await navigator.clipboard.writeText(sample);
			copied = true;
			window.setTimeout(() => {
				copied = false;
			}, 1500);
		} catch {
			return;
		}
	}
</script>

<div class="try-it" class:split>
	<div class="try-inputs">
		{#if method.inputs.length}
			<div class="params">
				{#each method.inputs as input (input.name)}
					<div class="field">
						<span class="field-label">
							<label for={fieldId(input.name)}><code class="name">{input.name}</code></label>
							<span class="type-pill">
								<JsonRpcLinkedType text={input.type} spans={input.spans ?? []} {types} />
							</span>
						</span>
						<JsonRpcTryFields
							id={fieldId(input.name)}
							rustType={input.type}
							{types}
							value={paramValue(input)}
							onValue={(next) => setParam(input.name, next)}
						/>
					</div>
				{/each}
			</div>
		{:else}
			<p class="no-params">This method takes no parameters.</p>
		{/if}
	</div>

	<div class="try-output">
		<div class="sample-bar">
			<div class="tabs" role="tablist" aria-label="Snippet format">
				{#each [
					{ id: 'json', label: 'JSON' },
					{ id: 'shell', label: 'Shell' },
					{ id: 'python', label: 'Python' },
					{ id: 'javascript', label: 'JS' }
				] as item (item.id)}
					<button
						type="button"
						role="tab"
						class:active={tab === item.id}
						aria-selected={tab === item.id}
						onclick={() => (tab = /** @type {'json' | 'shell' | 'python' | 'javascript'} */ (item.id))}
					>
						{item.label}
					</button>
				{/each}
			</div>
			<div class="bar-actions">
				{#if tab === 'python' || tab === 'javascript'}
					<button
						type="button"
						class="style-toggle"
						onclick={() => (sampleStyle = sampleStyle === 'raw' ? 'library' : 'raw')}
					>
						{sampleStyle === 'raw' ? 'SDK' : 'Stdio'}
					</button>
				{/if}
				<button type="button" class="copy-btn" onclick={copySample}>
					{copied ? 'Copied' : 'Copy'}
				</button>
			</div>
		</div>
		<pre class="sample-code"><code>{sample}</code></pre>
	</div>
</div>

<style>
	.try-it {
		display: flex;
		flex-direction: column;
		gap: 1.15rem;
		min-width: 0;
	}

	.try-it.split {
		display: grid;
		grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
		gap: 1.25rem;
		align-items: start;
		padding: 1rem 1.25rem 1.5rem;
		overflow: auto;
	}

	@media (max-width: 780px) {
		.try-it.split {
			grid-template-columns: 1fr;
		}
	}

	.params {
		display: flex;
		flex-direction: column;
		gap: 0.9rem;
	}

	.field {
		display: flex;
		flex-direction: column;
		gap: 0.35rem;
		min-width: 0;
	}

	.field-label {
		display: flex;
		flex-wrap: wrap;
		align-items: baseline;
		justify-content: space-between;
		gap: 0.35rem 0.65rem;
		font-size: 0.8rem;
	}

	.name {
		font-family: var(--font-mono);
		font-weight: 600;
		color: var(--color-text);
	}

	.type-pill {
		font-family: var(--font-mono);
		font-size: 0.74rem;
		color: var(--color-text-subtle);
		overflow-wrap: anywhere;
	}

	.no-params {
		margin: 0;
		font-size: 0.85rem;
		color: var(--color-text-subtle);
	}

	.try-output {
		border: 1px solid var(--color-border);
		border-radius: 0.5rem;
		background: var(--color-surface);
		overflow: hidden;
		min-width: 0;
	}

	.sample-bar {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 0.5rem;
		padding: 0.3rem 0.5rem;
		border-bottom: 1px solid var(--color-border);
		background: var(--color-surface-raised);
	}

	.tabs {
		display: flex;
		align-items: center;
		gap: 0.15rem;
	}

	.tabs button {
		padding: 0.25rem 0.55rem;
		border: none;
		border-radius: 0.3rem;
		background: transparent;
		color: var(--color-text-subtle);
		font: inherit;
		font-size: 0.75rem;
		font-weight: 600;
		cursor: pointer;
	}

	.tabs button:hover {
		color: var(--color-text);
		background: var(--color-hover);
	}

	.tabs button.active {
		color: var(--color-text);
		background: var(--color-bg);
	}

	.bar-actions {
		display: flex;
		align-items: center;
		gap: 0.35rem;
	}

	.style-toggle,
	.copy-btn {
		padding: 0.22rem 0.55rem;
		border: 1px solid var(--color-border);
		border-radius: 0.3rem;
		background: var(--color-bg);
		color: var(--color-text-subtle);
		font: inherit;
		font-size: 0.72rem;
		font-weight: 600;
		cursor: pointer;
	}

	.style-toggle:hover,
	.copy-btn:hover {
		color: var(--color-text);
		border-color: var(--color-border-strong);
	}

	.sample-code {
		margin: 0;
		padding: 0.85rem 1rem;
		overflow-x: auto;
		font-family: var(--font-mono);
		font-size: 0.79rem;
		line-height: 1.5;
		color: var(--color-code-text);
		white-space: pre;
	}

	:global(html[data-airmail]) .try-output,
	:global(html[data-airmail]) .tabs button,
	:global(html[data-airmail]) .style-toggle,
	:global(html[data-airmail]) .copy-btn {
		border-radius: 0;
	}
</style>
