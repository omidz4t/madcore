<script>
	import DocHeader from '$lib/components/DocHeader.svelte';
	import SiteFooter from '$lib/components/SiteFooter.svelte';
	import JsonRpcSidebar from './JsonRpcSidebar.svelte';

	/** @type {{ api: import('$lib/jsonrpc/api.js').ApiData, methodSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[], typeSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[], hideFooter?: boolean, children: import('svelte').Snippet }} */
	let { api, methodSearchIndex, typeSearchIndex, hideFooter = false, children } = $props();
</script>

<div class="jsonrpc-shell">
	<DocHeader currentHref="/jsonrpc" section="JSON-RPC" />

	<div class="jsonrpc-body">
		<JsonRpcSidebar {api} {methodSearchIndex} {typeSearchIndex} />

		<div class="jsonrpc-content">
			<main class="jsonrpc-main">
				{@render children()}
			</main>
			{#if !hideFooter}
				<SiteFooter />
			{/if}
		</div>
	</div>
</div>

<style>
	.jsonrpc-shell {
		min-height: 100vh;
		min-height: 100dvh;
		display: flex;
		flex-direction: column;
		padding-top: 3rem;
		background: var(--color-bg);
		color: var(--color-text);
		transition: var(--transition-theme);
	}

	.jsonrpc-body {
		display: flex;
		flex: 1;
		min-width: 0;
	}

	.jsonrpc-content {
		flex: 1;
		min-width: 0;
		display: flex;
		flex-direction: column;
	}

	.jsonrpc-main {
		flex: 1;
		min-width: 0;
	}
</style>
