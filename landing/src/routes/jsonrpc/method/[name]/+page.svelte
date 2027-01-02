<script>
	import JsonRpcMethodView from '$lib/components/jsonrpc/JsonRpcMethodView.svelte';

	let { data } = $props();
</script>

<JsonRpcMethodView
	method={data.method}
	meta={data.api.meta}
	methodNames={data.methodNames}
	typeNames={data.typeNames}
	types={data.api.types}
/>
