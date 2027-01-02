<script>
	import JsonRpcLinkedType from './JsonRpcLinkedType.svelte';
	import JsonRpcTryFields from './JsonRpcTryFields.svelte';
	import {
		defaultFor,
		enumVariants,
		formatInputValue,
		isFieldTable,
		jsonFieldKey,
		parseInputValue,
		shapeOf,
		variantValue
	} from '$lib/jsonrpc/samples.js';

	/** @type {{
	 *   id?: string,
	 *   rustType: string,
	 *   types?: import('$lib/jsonrpc/api.js').ApiType[],
	 *   value: unknown,
	 *   onValue: (value: unknown) => void,
	 *   capped?: boolean
	 * }} */
	let { id = '', rustType, types = [], value, onValue, capped = true } = $props();

	const typeByName = $derived(new Map(types.map((type) => [type.name, type])));
	const shape = $derived(shapeOf(rustType, typeByName));
	const table = $derived(isFieldTable(shape));

	/** @param {string} type */
	function useTextarea(type) {
		return (
			/[{}]/.test(type) ||
			/\bVec\b/.test(type) ||
			/\bHashMap\b/.test(type) ||
			/\bBTreeMap\b/.test(type) ||
			/\bMap\b/.test(type) ||
			type.length > 48
		);
	}

	/** @param {unknown} obj @param {string} name */
	function readField(obj, name) {
		if (!obj || typeof obj !== 'object' || Array.isArray(obj)) return undefined;
		const record = /** @type {Record<string, unknown>} */ (obj);
		const key = jsonFieldKey(name);
		if (Object.hasOwn(record, key)) return record[key];
		if (Object.hasOwn(record, name)) return record[name];
		return undefined;
	}

	/** @param {import('$lib/jsonrpc/api.js').ApiTypeField} field */
	function displayField(field) {
		if (value == null) return null;
		const found = readField(value, field.name);
		return found === undefined ? defaultFor(field.type, typeByName) : found;
	}

	/** @param {string} name @param {unknown} next */
	function setField(name, next) {
		if (!shape.type) return;
		/** @type {Record<string, unknown>} */
		const obj = {};
		for (const field of shape.type.fields) {
			const key = jsonFieldKey(field.name);
			if (field.name === name) obj[key] = next;
			else if (value == null) obj[key] = defaultFor(field.type, typeByName);
			else obj[key] = readField(value, field.name) ?? defaultFor(field.type, typeByName);
		}
		onValue(obj);
	}

	/** @param {number} index */
	function displayItem(index) {
		if (!Array.isArray(value)) return null;
		return value[index] ?? null;
	}

	/** @param {number} index @param {unknown} next */
	function setItem(index, next) {
		const items = shape.items ?? [];
		onValue(
			items.map((item, i) => {
				if (i === index) return next;
				if (Array.isArray(value) && i < value.length) return value[i];
				return defaultFor(item, typeByName);
			})
		);
	}

	/** @param {unknown} current @param {{ name: string }[]} variants */
	function chosenVariantName(current, variants) {
		if (typeof current === 'string' && variants.some((variant) => variant.name === current)) {
			return current;
		}
		if (current && typeof current === 'object' && !Array.isArray(current)) {
			const key = Object.keys(current)[0];
			if (variants.some((variant) => variant.name === key)) return key;
		}
		return '';
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant */
	function pickVariant(variant) {
		onValue(variantValue(variant, typeByName));
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant */
	function variantInner(variant) {
		if (!value || typeof value !== 'object' || Array.isArray(value)) return undefined;
		return /** @type {Record<string, unknown>} */ (value)[variant.name];
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant @param {{ name: string, type: string }} field */
	function variantFieldShown(variant, field) {
		const inner = variantInner(variant);
		if (!inner || typeof inner !== 'object' || Array.isArray(inner)) {
			return defaultFor(field.type, typeByName);
		}
		const record = /** @type {Record<string, unknown>} */ (inner);
		const key = jsonFieldKey(field.name);
		if (Object.hasOwn(record, key)) return record[key];
		return defaultFor(field.type, typeByName);
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant @param {{ name: string, type: string }} field @param {unknown} next */
	function setVariantField(variant, field, next) {
		const inner = variantInner(variant);
		/** @type {Record<string, unknown>} */
		const obj = {};
		for (const item of variant.fields) {
			const key = jsonFieldKey(item.name);
			if (item.name === field.name) obj[key] = next;
			else if (inner && typeof inner === 'object' && !Array.isArray(inner)) {
				const record = /** @type {Record<string, unknown>} */ (inner);
				obj[key] = Object.hasOwn(record, key) ? record[key] : defaultFor(item.type, typeByName);
			} else obj[key] = defaultFor(item.type, typeByName);
		}
		onValue({ [variant.name]: obj });
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant @param {number} index */
	function variantItemShown(variant, index) {
		const inner = variantInner(variant);
		if (variant.types.length === 1) return inner ?? null;
		if (!Array.isArray(inner)) return null;
		return inner[index] ?? null;
	}

	/** @param {import('$lib/jsonrpc/samples.js').EnumVariant} variant @param {number} index @param {unknown} next */
	function setVariantItem(variant, index, next) {
		if (variant.types.length === 1) {
			onValue({ [variant.name]: next });
			return;
		}
		const inner = variantInner(variant);
		onValue({
			[variant.name]: variant.types.map((item, i) => {
				if (i === index) return next;
				if (Array.isArray(inner) && i < inner.length) return inner[i];
				return defaultFor(item, typeByName);
			})
		});
	}

	/** @param {number} index @param {string} name */
	function controlId(index, name) {
		if (index === 0 && id) return id;
		return `${id || rustType}-${name}`;
	}
</script>

{#if table && shape.kind === 'enum' && shape.type}
	{@const variants = enumVariants(shape.type)}
	{@const chosenName = chosenVariantName(value, variants)}
	{@const chosen = variants.find((variant) => variant.name === chosenName)}
	<div class="stack">
		<select
			{id}
			value={chosenName}
			onchange={(event) => {
				const name = event.currentTarget.value;
				if (!name) {
					onValue(null);
					return;
				}
				const variant = variants.find((item) => item.name === name);
				if (variant) pickVariant(variant);
			}}
		>
			{#if shape.optional}
				<option value=""></option>
			{/if}
			{#each variants as variant (variant.name)}
				<option value={variant.name}>{variant.name}</option>
			{/each}
		</select>
		{#if chosen && chosen.kind === 'struct' && chosen.fields.length}
			<div class="variant-fields">
				{#each chosen.fields as field, index (field.name)}
					<div class="variant-field">
						<span class="field-label">
							<code>{field.name}</code>
							<span class="shape">{field.type}</span>
						</span>
						<JsonRpcTryFields
							id={controlId(index, field.name)}
							rustType={field.type}
							{types}
							value={variantFieldShown(chosen, field)}
							onValue={(next) => setVariantField(chosen, field, next)}
							capped={false}
						/>
					</div>
				{/each}
			</div>
		{:else if chosen && chosen.kind === 'tuple' && chosen.types.length}
			<div class="variant-fields">
				{#each chosen.types as item, index (`${index}-${item}`)}
					<div class="variant-field">
						<span class="field-label">
							<code>{index}</code>
							<span class="shape">{item}</span>
						</span>
						<JsonRpcTryFields
							id={controlId(index, String(index))}
							rustType={item}
							{types}
							value={variantItemShown(chosen, index)}
							onValue={(next) => setVariantItem(chosen, index, next)}
							capped={false}
						/>
					</div>
				{/each}
			</div>
		{/if}
	</div>
{:else if table && shape.kind === 'struct' && shape.type}
	<div class="editor" class:capped>
		{#if shape.optional && value != null}
			<button type="button" class="clear" onclick={() => onValue(null)}>Clear</button>
		{/if}
		<table class="fields">
			<thead>
				<tr>
					<th>Name</th>
					<th>Type</th>
				</tr>
			</thead>
			<tbody>
				{#each shape.type.fields as field, index (field.name)}
					<tr>
						<td><code>{field.name}</code></td>
						<td class="shape">
							<JsonRpcLinkedType text={field.type} spans={field.spans ?? []} {types} />
						</td>
					</tr>
					<tr>
						<td colspan="2">
							<JsonRpcTryFields
								id={controlId(index, field.name)}
								rustType={field.type}
								{types}
								value={displayField(field)}
								onValue={(next) => setField(field.name, next)}
								capped={false}
							/>
						</td>
					</tr>
				{/each}
			</tbody>
		</table>
	</div>
{:else if table && shape.kind === 'tuple' && shape.items}
	<div class="editor" class:capped>
		{#if shape.optional && value != null}
			<button type="button" class="clear" onclick={() => onValue(null)}>Clear</button>
		{/if}
		<table class="fields">
			<thead>
				<tr>
					<th>Name</th>
					<th>Type</th>
				</tr>
			</thead>
			<tbody>
				{#each shape.items as item, index (`${index}-${item}`)}
					<tr>
						<td><code>{index}</code></td>
						<td class="shape"><code>{item}</code></td>
					</tr>
					<tr>
						<td colspan="2">
							<JsonRpcTryFields
								id={controlId(index, String(index))}
								rustType={item}
								{types}
								value={displayItem(index)}
								onValue={(next) => setItem(index, next)}
								capped={false}
							/>
						</td>
					</tr>
				{/each}
			</tbody>
		</table>
	</div>
{:else if useTextarea(rustType)}
	<textarea
		{id}
		rows="3"
		spellcheck="false"
		autocomplete="off"
		value={formatInputValue(value)}
		oninput={(e) => onValue(parseInputValue(e.currentTarget.value, rustType))}
	></textarea>
{:else}
	<input
		{id}
		type="text"
		spellcheck="false"
		autocomplete="off"
		value={formatInputValue(value)}
		oninput={(e) => onValue(parseInputValue(e.currentTarget.value, rustType))}
	/>
{/if}

<style>
	.editor.capped {
		max-height: 22rem;
		overflow-x: hidden;
		overflow-y: auto;
	}

	.clear {
		display: block;
		margin: 0 0 0.35rem auto;
		padding: 0;
		border: none;
		background: none;
		color: var(--color-text-subtle);
		font: inherit;
		font-size: 0.75rem;
		font-weight: 600;
		cursor: pointer;
	}

	.clear:hover {
		color: var(--color-text);
	}

	.fields {
		width: 100%;
		border-collapse: collapse;
		table-layout: fixed;
		font-size: 0.8rem;
		line-height: 1.4;
	}

	th,
	td {
		padding: 0.4rem 0.5rem;
		border: 1px solid var(--color-border);
		text-align: left;
		vertical-align: top;
		overflow-wrap: anywhere;
	}

	th {
		background: var(--color-surface-raised);
		font-size: 0.68rem;
		font-weight: 700;
		letter-spacing: 0.06em;
		text-transform: uppercase;
		color: var(--color-text-subtle);
	}

	.shape {
		font-family: var(--font-mono);
		color: var(--color-text-subtle);
	}

	.shape :global(code),
	td code,
	.field-label code {
		font-family: var(--font-mono);
		font-size: 0.92em;
	}

	.stack,
	.variant-fields,
	.variant-field {
		display: flex;
		flex-direction: column;
		gap: 0.55rem;
		min-width: 0;
	}

	.field-label {
		display: flex;
		flex-wrap: wrap;
		align-items: baseline;
		gap: 0.35rem 0.55rem;
	}

	select,
	input[type='text'],
	textarea {
		width: 100%;
		box-sizing: border-box;
		margin: 0;
		padding: 0.45rem 0.6rem;
		border: 1px solid var(--color-border-input);
		border-radius: 0.4rem;
		background: var(--color-bg);
		color: var(--color-text);
		font-family: var(--font-mono);
		font-size: 0.82rem;
		line-height: 1.45;
		resize: vertical;
	}

	select:focus,
	input[type='text']:focus,
	textarea:focus {
		outline: none;
		border-color: var(--color-border-strong);
		box-shadow: 0 0 0 3px color-mix(in srgb, var(--color-text) 8%, transparent);
	}
</style>
