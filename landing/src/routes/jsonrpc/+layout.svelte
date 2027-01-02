<script>
	import { page } from '$app/state';
	import { stripBase } from '$lib/localizeSiteLinks.js';
	import JsonRpcShell from '$lib/components/jsonrpc/JsonRpcShell.svelte';

	let { data, children } = $props();
	const isMethodPage = $derived(stripBase(page.url.pathname).startsWith('/jsonrpc/method/'));
</script>

<JsonRpcShell
	api={data.api}
	methodSearchIndex={data.methodSearchIndex}
	typeSearchIndex={data.typeSearchIndex}
	hideFooter={isMethodPage}
>
	{@render children()}
</JsonRpcShell>
