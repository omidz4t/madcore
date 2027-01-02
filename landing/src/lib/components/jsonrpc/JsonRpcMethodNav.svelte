<script>
	import { page } from '$app/state';
	import { stripBase, withBase } from '$lib/localizeSiteLinks.js';
	import {
		formatNavSectionTitle,
		methodHref,
		sidebarModeFromPath,
		typeHref
	} from '$lib/jsonrpc/api.js';
	import { highlightMatchSegments, queryTokens, searchItems } from '$lib/jsonrpc/search.js';
	import { closeJsonRpcSidebar } from '$lib/jsonrpc/sidebar.svelte.js';
	import magnifyingGlass from '$lib/icons/magnifying-glass.svg?raw';
	import chevronDown from '$lib/icons/chevron-down.svg?raw';
	import { SvelteSet } from 'svelte/reactivity';

	/** @type {{ api: import('$lib/jsonrpc/api.js').ApiData, methodSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[], typeSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[] }} */
	let { api, methodSearchIndex, typeSearchIndex } = $props();

	const typeModules = $derived(api.typeModules ?? []);
	const currentPath = $derived(stripBase(page.url.pathname));

	let sidebarMode = $state(/** @type {'methods' | 'types'} */ ('methods'));
	let query = $state('');
	const collapsed = new SvelteSet();

	$effect(() => {
		sidebarMode = sidebarModeFromPath(currentPath);
	});

	$effect(() => {
		sidebarMode;
		query = '';
		collapsed.clear();
	});

	const activeSearchIndex = $derived(
		sidebarMode === 'types' ? typeSearchIndex : methodSearchIndex
	);
	const filtered = $derived(searchItems(activeSearchIndex, query));
	const searchTokens = $derived(queryTokens(query));
	const showSections = $derived(!query.trim());

	const searchPlaceholder = $derived(
		sidebarMode === 'types' ? 'Filter types…' : 'Filter methods…'
	);
	const emptyLabel = $derived(
		sidebarMode === 'types' ? 'No types match.' : 'No methods match.'
	);

	const sectionKeys = $derived(
		sidebarMode === 'types'
			? typeModules.map((module) => module.module)
			: api.sections.map((section) => section.title)
	);

	const allCollapsed = $derived(
		sectionKeys.length > 0 && sectionKeys.every((key) => collapsed.has(key))
	);

	const activeSectionKey = $derived.by(() => {
		if (sidebarMode === 'methods') {
			const section = api.sections.find((entry) =>
				entry.functions.some((name) => methodHref(name) === currentPath)
			);
			return section?.title ?? null;
		}
		const module = typeModules.find((entry) =>
			entry.types.some((name) => typeHref(name) === currentPath)
		);
		return module?.module ?? null;
	});

	$effect(() => {
		currentPath;
		const key = activeSectionKey;
		if (key != null) collapsed.delete(key);
	});

	/** @param {string} key */
	function isCollapsed(key) {
		return collapsed.has(key);
	}

	/** @param {string} key */
	function toggleSection(key) {
		if (collapsed.has(key)) collapsed.delete(key);
		else collapsed.add(key);
	}

	function toggleAllSections() {
		if (allCollapsed) {
			collapsed.clear();
		} else {
			for (const key of sectionKeys) collapsed.add(key);
		}
	}

	function onNavigate() {
		closeJsonRpcSidebar();
	}
</script>

<div class="method-nav">
	<div class="nav-head">
		<div class="mode-switch" role="tablist" aria-label="Browse API methods or types">
			<button
				type="button"
				role="tab"
				class:active={sidebarMode === 'methods'}
				aria-selected={sidebarMode === 'methods'}
				onclick={() => (sidebarMode = 'methods')}
			>
				Methods ({api.functions.length})
			</button>
			<button
				type="button"
				role="tab"
				class:active={sidebarMode === 'types'}
				aria-selected={sidebarMode === 'types'}
				disabled={typeModules.length === 0}
				onclick={() => (sidebarMode = 'types')}
			>
				Types ({api.types.length})
			</button>
		</div>
		<label class="search">
			<span class="icon" aria-hidden="true">{@html magnifyingGlass}</span>
			<input
				type="search"
				placeholder={searchPlaceholder}
				bind:value={query}
				aria-label={searchPlaceholder}
				autocomplete="off"
				spellcheck="false"
			/>
		</label>
		{#if showSections}
			<button type="button" class="collapse-all" onclick={toggleAllSections}>
				{allCollapsed ? 'Expand all' : 'Collapse all'}
			</button>
		{/if}
	</div>

	<div
		class="list"
		role="navigation"
		aria-label={sidebarMode === 'types' ? 'API types' : 'API methods'}
	>
		{#if showSections}
			<a
				href={withBase('/jsonrpc')}
				class="overview-link"
				class:active={currentPath === '/jsonrpc'}
				onclick={onNavigate}
			>
				<span class="item-name">Overview</span>
				<span class="overview-tag">Index</span>
			</a>
		{/if}
		{#if sidebarMode === 'methods'}
			{#if showSections}
				{#each api.sections as section, i (section.title)}
					{@const open = !isCollapsed(section.title)}
					<section class="section" aria-labelledby="rpc-section-{i}">
						<button
							type="button"
							class="section-head"
							id="rpc-section-{i}"
							aria-expanded={open}
							onclick={() => toggleSection(section.title)}
						>
							<span class="section-chevron" class:collapsed={!open} aria-hidden="true"
								>{@html chevronDown}</span
							>
							<span class="section-title">{formatNavSectionTitle(section.title)}</span>
							<span class="section-count">{section.functions.length}</span>
						</button>
						{#if open}
							<ul class="section-list">
								{#each section.functions as name (name)}
									<li>
										<a
											href={withBase(methodHref(name))}
											class:active={currentPath === methodHref(name)}
											onclick={onNavigate}
											><span class="item-name">{name}</span></a
										>
									</li>
								{/each}
							</ul>
						{/if}
					</section>
				{/each}
			{:else if filtered.length}
				<ul class="filter-results">
					{#each filtered as item (item.id)}
						<li>
							<a
								href={withBase(item.href)}
								class:active={currentPath === item.href}
								onclick={onNavigate}
							>
								<span class="item-name">
									{#each highlightMatchSegments(item.label, searchTokens) as segment, i (i)}
										{#if segment.match}<mark class="match">{segment.text}</mark>{:else}{segment.text}{/if}
									{/each}
								</span>
								<span class="group">{formatNavSectionTitle(item.group)}</span>
							</a>
						</li>
					{/each}
				</ul>
			{:else}
				<p class="empty">{emptyLabel}</p>
			{/if}
		{:else if showSections}
			{#each typeModules as module, i (`${module.module}-${i}`)}
				{@const open = !isCollapsed(module.module)}
				<section class="section" aria-labelledby="rpc-type-section-{i}">
					<button
						type="button"
						class="section-head"
						id="rpc-type-section-{i}"
						aria-expanded={open}
						onclick={() => toggleSection(module.module)}
					>
						<span class="section-chevron" class:collapsed={!open} aria-hidden="true"
							>{@html chevronDown}</span
						>
						<span class="section-title">{formatNavSectionTitle(module.module)}</span>
						<span class="section-count">{module.types.length}</span>
					</button>
					{#if open}
						<ul class="section-list">
							{#each module.types as name (name)}
								<li>
									<a
										href={withBase(typeHref(name))}
										class:active={currentPath === typeHref(name)}
										onclick={onNavigate}
										><span class="item-name">{name}</span></a
									>
								</li>
							{/each}
						</ul>
					{/if}
				</section>
			{/each}
		{:else if filtered.length}
			<ul class="filter-results">
				{#each filtered as item (item.id)}
					<li>
						<a
							href={withBase(item.href)}
							class:active={currentPath === item.href}
							onclick={onNavigate}
						>
							<span class="item-name">
								{#each highlightMatchSegments(item.label, searchTokens) as segment, i (i)}
									{#if segment.match}<mark class="match">{segment.text}</mark>{:else}{segment.text}{/if}
								{/each}
							</span>
							<span class="group">{formatNavSectionTitle(item.group)}</span>
						</a>
					</li>
				{/each}
			</ul>
		{:else}
			<p class="empty">{emptyLabel}</p>
		{/if}
	</div>
</div>

<style>
	.method-nav {
		display: flex;
		flex-direction: column;
		width: 100%;
		min-width: 0;
		min-height: 0;
		height: 100%;
	}

	.nav-head {
		flex-shrink: 0;
		padding: 0 0.75rem 0.65rem;
	}

	.mode-switch {
		display: grid;
		grid-template-columns: 1fr 1fr;
		margin: 0 -0.75rem 0.65rem;
		border-bottom: 1px solid var(--color-border);
	}

	.mode-switch button {
		box-sizing: border-box;
		height: 2.25rem;
		padding: 0 0.5rem;
		border: none;
		border-bottom: 2px solid transparent;
		margin-bottom: -1px;
		background: transparent;
		font: inherit;
		font-size: 0.78rem;
		font-weight: 600;
		color: var(--color-text-muted);
		cursor: pointer;
		transition: color 0.12s ease, border-color 0.12s ease;
	}

	.mode-switch button:hover:not(:disabled) {
		color: var(--color-text);
	}

	.mode-switch button.active {
		color: var(--color-text);
		border-bottom-color: var(--color-text);
	}

	.search {
		display: flex;
		align-items: center;
		gap: 0.5rem;
		min-height: 2.15rem;
		padding: 0.35rem 0.6rem;
		border-radius: 0.35rem;
		background: var(--color-surface-code);
		color: var(--color-text-muted);
	}

	.search:focus-within {
		color: var(--color-text);
	}

	.icon :global(svg) {
		display: block;
		width: 0.9rem;
		height: 0.9rem;
		flex-shrink: 0;
		opacity: 0.7;
	}

	.search input {
		flex: 1;
		min-width: 0;
		padding: 0;
		border: none;
		background: transparent;
		color: var(--color-text);
		font: inherit;
		font-size: 0.8rem;
		outline: none;
	}

	.search input::placeholder {
		color: var(--color-text-faint);
	}

	.collapse-all {
		display: block;
		width: 100%;
		margin-top: 0.45rem;
		padding: 0.15rem 0.3rem;
		border: none;
		background: transparent;
		font: inherit;
		font-size: 0.72rem;
		font-weight: 500;
		text-align: left;
		color: var(--color-text-faint);
		cursor: pointer;
	}

	.collapse-all:hover {
		color: var(--color-text-subtle);
	}

	.list {
		flex: 1;
		min-height: 0;
		overflow-y: auto;
		padding: 0.35rem 0 1.25rem;
		scrollbar-gutter: stable;
		scrollbar-width: thin;
		scrollbar-color: var(--color-scrollbar-thumb) transparent;
	}

	.overview-link {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 0.5rem;
		margin: 0 0 0.45rem;
		padding: 0.35rem 1rem;
		border-inline-start: 2px solid transparent;
		border-bottom: 1px solid var(--color-border);
		font-size: 0.8rem;
		font-weight: 600;
		color: var(--color-text-muted);
		text-decoration: none;
	}

	.overview-link:hover {
		background: var(--color-hover);
		color: var(--color-text);
	}

	.overview-link.active {
		background: var(--color-surface);
		color: var(--color-text);
		border-inline-start-color: var(--color-doc-tree-active-indicator);
	}

	.overview-tag {
		font-size: 0.65rem;
		font-weight: 600;
		letter-spacing: 0.04em;
		text-transform: uppercase;
		color: var(--color-text-faint);
	}

	.section + .section {
		margin-top: 0.15rem;
	}

	.section-head {
		display: flex;
		align-items: flex-start;
		gap: 0.35rem;
		width: 100%;
		margin: 0;
		padding: 0.45rem 1rem 0.35rem;
		border: none;
		background: transparent;
		font: inherit;
		text-align: left;
		color: inherit;
		cursor: pointer;
	}

	.section-head:hover {
		background: var(--color-hover);
	}

	.section-chevron {
		display: inline-flex;
		flex-shrink: 0;
		align-items: center;
		justify-content: center;
		width: 0.75rem;
		height: 0.75rem;
		margin-top: 0.1rem;
		color: var(--color-text-faint);
		opacity: 0.7;
		transition: transform 0.12s ease;
	}

	.section-chevron.collapsed {
		transform: rotate(-90deg);
	}

	.section-chevron :global(svg) {
		display: block;
		width: 0.65rem;
		height: 0.65rem;
	}

	.section-title {
		flex: 1;
		min-width: 0;
		font-size: 0.64rem;
		font-weight: 600;
		letter-spacing: 0.08em;
		line-height: 1.35;
		text-transform: uppercase;
		color: var(--color-text-muted);
	}

	.section-count {
		flex-shrink: 0;
		margin-left: auto;
		font-family: var(--font-mono);
		font-size: 0.64rem;
		color: var(--color-text-faint);
	}

	.section-list,
	.filter-results {
		margin: 0;
		padding: 0;
		list-style: none;
	}

	.section-list a,
	.filter-results a {
		display: block;
		padding: 0.25rem 1rem;
		border-inline-start: 2px solid transparent;
		font-family: var(--font-mono);
		font-size: 0.75rem;
		line-height: 1.45;
		color: var(--color-text-muted);
		text-decoration: none;
	}

	.section-list a {
		padding-left: 2.05rem;
	}

	.item-name {
		display: block;
		overflow: hidden;
		text-overflow: ellipsis;
		white-space: nowrap;
	}

	.item-name mark.match {
		padding: 0 0.05em;
		border-radius: 0.15em;
		background: color-mix(in srgb, var(--color-ref-dcp, #7da2ff) 28%, transparent);
		color: var(--color-text);
	}

	.filter-results a {
		display: flex;
		flex-direction: column;
		gap: 0.12rem;
	}

	.filter-results .group {
		font-family: var(--font-sans);
		font-size: 0.68rem;
		color: var(--color-text-faint);
	}

	.section-list a:hover,
	.filter-results a:hover {
		background: var(--color-hover);
		color: var(--color-text);
	}

	.section-list a.active,
	.filter-results a.active {
		background: var(--color-surface);
		color: var(--color-text);
		border-inline-start-color: var(--color-doc-tree-active-indicator);
	}

	.empty {
		margin: 0;
		padding: 1.5rem 0.75rem;
		font-size: 0.85rem;
		color: var(--color-text-subtle);
		text-align: center;
	}
</style>
