<script>
	import { browser } from '$app/environment';
	import JsonRpcMethodNav from './JsonRpcMethodNav.svelte';
	import MadmailLogo from '$lib/components/MadmailLogo.svelte';
	import {
		closeJsonRpcSidebar,
		jsonRpcUi,
		setJsonRpcSidebarWidth,
		SIDEBAR_WIDTH_MAX,
		SIDEBAR_WIDTH_MIN
	} from '$lib/jsonrpc/sidebar.svelte.js';
	import xMark from '$lib/icons/x-mark.svg?raw';
	import { fade } from 'svelte/transition';
	import { cubicInOut } from 'svelte/easing';

	/** @type {{ api: import('$lib/jsonrpc/api.js').ApiData, methodSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[], typeSearchIndex: import('$lib/jsonrpc/api.js').SearchItem[] }} */
	let { api, methodSearchIndex, typeSearchIndex } = $props();

	let resizing = $state(false);
	let startX = 0;
	let startWidth = 0;

	$effect(() => {
		if (!browser || !jsonRpcUi.sidebarOpen) return;
		/** @param {KeyboardEvent} event */
		const onKey = (event) => {
			if (event.key === 'Escape') closeJsonRpcSidebar();
		};
		document.addEventListener('keydown', onKey);
		return () => document.removeEventListener('keydown', onKey);
	});

	/** @param {PointerEvent} event */
	function onResizePointerDown(event) {
		const target = /** @type {HTMLElement} */ (event.currentTarget);
		target.setPointerCapture(event.pointerId);
		startX = event.clientX;
		startWidth = jsonRpcUi.sidebarWidth;
		resizing = true;
		document.body.style.cursor = 'col-resize';
		document.body.style.userSelect = 'none';

		/** @param {PointerEvent} moveEvent */
		const onMove = (moveEvent) => {
			setJsonRpcSidebarWidth(startWidth + (moveEvent.clientX - startX));
		};

		/** @param {PointerEvent} upEvent */
		const onUp = (upEvent) => {
			target.releasePointerCapture(upEvent.pointerId);
			resizing = false;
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
	function onResizeKeydown(event) {
		if (event.key === 'ArrowLeft') {
			event.preventDefault();
			setJsonRpcSidebarWidth(jsonRpcUi.sidebarWidth - 16);
		} else if (event.key === 'ArrowRight') {
			event.preventDefault();
			setJsonRpcSidebarWidth(jsonRpcUi.sidebarWidth + 16);
		}
	}
</script>

<div class="sidebar-slot" class:resizing style="--rpc-sidebar-width: {jsonRpcUi.sidebarWidth}px">
	<aside class="sidebar" aria-label="JSON-RPC API index">
		<div class="sidebar-inner">
			<JsonRpcMethodNav {api} {methodSearchIndex} {typeSearchIndex} />
		</div>
		<div
			class="resize-handle"
			role="separator"
			aria-orientation="vertical"
			aria-label="Resize API sidebar"
			aria-valuenow={jsonRpcUi.sidebarWidth}
			aria-valuemin={SIDEBAR_WIDTH_MIN}
			aria-valuemax={SIDEBAR_WIDTH_MAX}
			tabindex="0"
			onpointerdown={onResizePointerDown}
			onkeydown={onResizeKeydown}
		></div>
	</aside>
</div>

{#if jsonRpcUi.sidebarOpen}
	<button
		type="button"
		class="backdrop"
		aria-label="Close API sidebar"
		transition:fade={{ duration: 160, easing: cubicInOut }}
		onclick={closeJsonRpcSidebar}
	></button>
	<div
		class="sidebar-mobile"
		role="dialog"
		aria-modal="true"
		aria-label="JSON-RPC API index"
		transition:fade={{ duration: 160, easing: cubicInOut }}
	>
		<div class="sidebar-mobile-bar">
			<div class="mobile-brand">
				<MadmailLogo href="/" size="1.4rem" />
				<span>JSON-RPC API</span>
			</div>
			<button type="button" class="close" aria-label="Close" onclick={closeJsonRpcSidebar}>
				<span class="close-icon" aria-hidden="true">{@html xMark}</span>
			</button>
		</div>
		<div class="sidebar-mobile-body">
			<JsonRpcMethodNav {api} {methodSearchIndex} {typeSearchIndex} />
		</div>
	</div>
{/if}

<style>
	.sidebar-slot {
		display: none;
	}

	@media (min-width: 960px) {
		.sidebar-slot {
			display: block;
			flex: 0 0 var(--rpc-sidebar-width, 264px);
			width: var(--rpc-sidebar-width, 264px);
			min-width: 0;
			align-self: flex-start;
			position: sticky;
			top: 3rem;
			height: calc(100dvh - 3rem);
			border-right: 1px solid var(--color-border);
			background: var(--color-bg);
		}
	}

	.sidebar {
		display: flex;
		flex-direction: column;
		position: relative;
		width: 100%;
		height: 100%;
		min-width: 0;
		overflow: hidden;
		background: var(--color-bg);
	}

	.sidebar-inner {
		flex: 1;
		min-width: 0;
		min-height: 0;
		overflow: hidden;
	}

	.resize-handle {
		position: absolute;
		top: 0;
		right: -3px;
		bottom: 0;
		width: 6px;
		cursor: col-resize;
		z-index: 2;
		touch-action: none;
	}

	.resize-handle::after {
		content: '';
		position: absolute;
		top: 0;
		bottom: 0;
		left: 50%;
		width: 2px;
		transform: translateX(-50%);
		background: transparent;
		transition: background 0.15s ease;
	}

	.resize-handle:hover::after,
	.resize-handle:focus-visible::after,
	.sidebar-slot.resizing .resize-handle::after {
		background: var(--color-ref-dcp, #7da2ff);
	}

	.backdrop {
		position: fixed;
		inset: 0;
		z-index: 120;
		padding: 0;
		border: none;
		background: var(--color-overlay);
	}

	.sidebar-mobile {
		position: fixed;
		inset: 0;
		z-index: 121;
		display: flex;
		flex-direction: column;
		background: var(--color-bg);
	}

	.sidebar-mobile-bar {
		display: flex;
		align-items: center;
		justify-content: space-between;
		padding: 0.65rem 0.85rem;
		border-bottom: 1px solid var(--color-border);
	}

	.mobile-brand {
		display: flex;
		align-items: center;
		gap: 0.5rem;
		font-size: 0.85rem;
		font-weight: 600;
		color: var(--color-text);
	}

	.close {
		display: flex;
		align-items: center;
		justify-content: center;
		width: 2rem;
		height: 2rem;
		padding: 0;
		border: none;
		border-radius: 999px;
		background: var(--color-close-bg);
		color: var(--color-close-fg);
		cursor: pointer;
	}

	.close:hover {
		background: var(--color-close-hover-bg);
		color: var(--color-text);
	}

	.close-icon :global(svg) {
		display: block;
		width: 1rem;
		height: 1rem;
	}

	.sidebar-mobile-body {
		flex: 1;
		min-height: 0;
		overflow: hidden;
	}

	@media (min-width: 960px) {
		.backdrop,
		.sidebar-mobile {
			display: none;
		}
	}
</style>
