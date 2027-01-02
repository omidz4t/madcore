<script>
	import JsonRpcTypeView from '$lib/components/jsonrpc/JsonRpcTypeView.svelte';

	let { data } = $props();
</script>

<JsonRpcTypeView type={data.type} meta={data.api.meta} types={data.api.types} />
