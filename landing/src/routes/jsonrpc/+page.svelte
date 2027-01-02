<script>
	import JsonRpcOverview from '$lib/components/jsonrpc/JsonRpcOverview.svelte';

	let { data } = $props();
</script>

<JsonRpcOverview api={data.api} />
