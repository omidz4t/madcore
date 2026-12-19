<script>
	import { browser } from '$app/environment';
	import { afterNavigate } from '$app/navigation';
	import { onMount, tick } from 'svelte';
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';
	import { lookupProtocolRef, protocolRefFromHref } from '$lib/protocolRefs.js';
	import arrowRight from '$lib/icons/arrow-right.svg?raw';
	import arrowLeft from '$lib/icons/arrow-left.svg?raw';

	const { siteLanguage, t, localize } = useSiteLanguage();

	/** @type {import('$lib/protocolRefs.js').ProtocolRef | null} */
	let active = $state(null);
	/** @type {HTMLAnchorElement | null} */
	let anchorEl = $state(null);
	/** @type {HTMLElement | null} */
	let cardEl = $state(null);
	let coords = $state({ top: 0, left: 0, placement: /** @type {'top' | 'bottom'} */ ('top') });
	let visible = $state(false);

	/** @type {ReturnType<typeof setTimeout> | null} */
	let openTimer = null;
	/** @type {ReturnType<typeof setTimeout> | null} */
	let closeTimer = null;
	/** @type {HTMLAnchorElement | null} */
	let suppressedTitleEl = null;

	const isRtl = $derived(siteLanguage.code === 'fa');

	function clearTimers() {
		if (openTimer) {
			clearTimeout(openTimer);
			openTimer = null;
		}
		if (closeTimer) {
			clearTimeout(closeTimer);
			closeTimer = null;
		}
	}

	/** Restore the native title tooltip attribute when leaving a link. */
	function restoreNativeTitle() {
		if (suppressedTitleEl && suppressedTitleEl.dataset.nativeTitle !== undefined) {
			suppressedTitleEl.setAttribute('title', suppressedTitleEl.dataset.nativeTitle);
			delete suppressedTitleEl.dataset.nativeTitle;
		}
		suppressedTitleEl = null;
	}

	/** @param {HTMLAnchorElement} el */
	function suppressNativeTitle(el) {
		if (suppressedTitleEl === el) return;
		restoreNativeTitle();
		const title = el.getAttribute('title');
		if (title) {
			el.dataset.nativeTitle = title;
			el.removeAttribute('title');
			suppressedTitleEl = el;
		}
	}

	function hideNow() {
		clearTimers();
		restoreNativeTitle();
		visible = false;
		active = null;
		anchorEl = null;
	}

	function scheduleClose(delay = 180) {
		if (openTimer) {
			clearTimeout(openTimer);
			openTimer = null;
		}
		if (closeTimer) clearTimeout(closeTimer);
		closeTimer = setTimeout(() => {
			hideNow();
		}, delay);
	}

	function cancelClose() {
		if (closeTimer) {
			clearTimeout(closeTimer);
			closeTimer = null;
		}
	}

	/** @param {EventTarget | null} target @returns {{ el: HTMLAnchorElement, ref: import('$lib/protocolRefs.js').ProtocolRef } | null} */
	function findProtocolAnchor(target) {
		if (!(target instanceof Element)) return null;
		if (target.closest('.protocol-popover, .modal, .doc-header, .doc-toc, nav.nav, header.nav')) {
			return null;
		}
		const link = target.closest(
			'a[data-protocol-ref], a[href*="/docs/specs/dcp-"], a[href*="/docs/rfc/drafts/rfc"]'
		);
		if (!(link instanceof HTMLAnchorElement)) return null;
		const id = link.dataset.protocolRef;
		const ref = (id ? lookupProtocolRef(id) : null) ?? protocolRefFromHref(link.getAttribute('href') ?? '');
		if (!ref) return null;
		return { el: link, ref };
	}

	function positionCard() {
		if (!browser || !anchorEl || !cardEl) return;
		const rect = anchorEl.getBoundingClientRect();
		if (rect.bottom < 0 || rect.top > window.innerHeight) {
			hideNow();
			return;
		}
		const cardRect = cardEl.getBoundingClientRect();
		const width = cardRect.width || Math.min(368, window.innerWidth - 24);
		const height = cardRect.height || 180;
		const gap = 10;
		const headerClearance = 60;

		let placement = /** @type {'top' | 'bottom'} */ ('top');
		let top = rect.top - height - gap;
		if (top < headerClearance) {
			placement = 'bottom';
			top = rect.bottom + gap;
			if (top + height > window.innerHeight - 12 && rect.top - height - gap > 12) {
				placement = 'top';
				top = rect.top - height - gap;
			}
		}

		const centeredLeft = rect.left + rect.width / 2 - width / 2;
		const left = Math.max(12, Math.min(centeredLeft, window.innerWidth - width - 12));

		coords = { top: Math.round(top), left: Math.round(left), placement };
	}

	/** @param {HTMLAnchorElement} el @param {import('$lib/protocolRefs.js').ProtocolRef} ref @param {number} delay */
	function scheduleOpen(el, ref, delay) {
		cancelClose();
		if (active?.id === ref.id && anchorEl === el && visible) {
			positionCard();
			return;
		}
		if (openTimer) clearTimeout(openTimer);
		const open = async () => {
			openTimer = null;
			suppressNativeTitle(el);
			anchorEl = el;
			active = ref;
			visible = true;
			await tick();
			positionCard();
		};
		if (delay <= 0) {
			void open();
		} else {
			openTimer = setTimeout(() => void open(), delay);
		}
	}

	/** @param {string} status */
	function statusTone(status) {
		const lower = status.toLowerCase();
		if (lower === 'stable' || lower === 'offline rfc') return 'green';
		if (lower === 'active') return 'blue';
		if (lower === 'draft') return 'amber';
		if (lower === 'experimental') return 'purple';
		return 'neutral';
	}

	afterNavigate(hideNow);

	onMount(() => {
		/** @param {PointerEvent} event */
		function onPointerOver(event) {
			if (event.pointerType === 'touch') return;
			const found = findProtocolAnchor(event.target);
			if (!found) return;
			suppressNativeTitle(found.el);
			scheduleOpen(found.el, found.ref, visible ? 40 : 130);
		}

		/** @param {PointerEvent} event */
		function onPointerOut(event) {
			if (event.pointerType === 'touch') return;
			const leaving = findProtocolAnchor(event.target);
			if (!leaving) return;
			const next = event.relatedTarget;
			if (next instanceof Element) {
				if (next.closest('.protocol-popover')) return;
				if (leaving.el.contains(next)) return;
			}
			scheduleClose(180);
		}

		/** @param {FocusEvent} event */
		function onFocusIn(event) {
			const found = findProtocolAnchor(event.target);
			if (found) {
				scheduleOpen(found.el, found.ref, 0);
				return;
			}
			if (event.target instanceof Element && event.target.closest('.protocol-popover')) {
				cancelClose();
			}
		}

		/** @param {FocusEvent} event */
		function onFocusOut(event) {
			const next = event.relatedTarget;
			if (next instanceof Element) {
				if (next.closest('.protocol-popover') || findProtocolAnchor(next)) return;
			}
			scheduleClose(80);
		}

		/** @param {KeyboardEvent} event */
		function onKeyDown(event) {
			if (event.key === 'Escape' && visible) {
				hideNow();
			}
		}

		function onViewportChange() {
			if (visible) positionCard();
		}

		document.addEventListener('pointerover', onPointerOver, true);
		document.addEventListener('pointerout', onPointerOut, true);
		document.addEventListener('focusin', onFocusIn, true);
		document.addEventListener('focusout', onFocusOut, true);
		window.addEventListener('keydown', onKeyDown);
		window.addEventListener('scroll', onViewportChange, { passive: true });
		window.addEventListener('resize', onViewportChange, { passive: true });

		return () => {
			hideNow();
			document.removeEventListener('pointerover', onPointerOver, true);
			document.removeEventListener('pointerout', onPointerOut, true);
			document.removeEventListener('focusin', onFocusIn, true);
			document.removeEventListener('focusout', onFocusOut, true);
			window.removeEventListener('keydown', onKeyDown);
			window.removeEventListener('scroll', onViewportChange);
			window.removeEventListener('resize', onViewportChange);
		};
	});
</script>

{#if visible && active}
	<div
		bind:this={cardEl}
		class="protocol-popover protocol-popover--{active.kind} placement-{coords.placement}"
		role="dialog"
		aria-label="{active.id}: {active.title}"
		style:top="{coords.top}px"
		style:left="{coords.left}px"
		onpointerenter={cancelClose}
		onpointerleave={() => scheduleClose(160)}
	>
		<div class="pr-top">
			<span class="pr-id pr-id--{active.kind}" lang="en" dir="ltr">{active.id}</span>
			{#if active.status}
				<span class="pr-status pr-status--{statusTone(active.status)}">
					<span class="pr-dot" aria-hidden="true"></span>
					{t(active.status)}
				</span>
			{/if}
			{#if active.kind === 'dcp' && active.category}
				<span class="pr-meta-chip" lang="en">{active.category}</span>
			{/if}
			{#if active.kind === 'dcp' && active.version}
				<span class="pr-version" lang="en" dir="ltr">v{active.version}</span>
			{:else if active.kind === 'rfc' && active.fileCount > 0}
				<span class="pr-version" dir="ltr">{active.fileCount} {t('files')}</span>
			{/if}
		</div>

		<h4 class="pr-title" lang="en" dir="ltr">{active.title}</h4>

		{#if active.abstract}
			<p class="pr-abstract" lang="en" dir="ltr">{active.abstract}</p>
		{/if}

		{#if active.kind === 'dcp' && active.headers.length > 0}
			<div class="pr-headers" lang="en" dir="ltr" aria-label="Wire headers">
				{#each active.headers.slice(0, 3) as header (header)}
					<code class="pr-header-pill">{header}</code>
				{/each}
				{#if active.headers.length > 3}
					<span class="pr-more">+{active.headers.length - 3}</span>
				{/if}
			</div>
		{/if}

		<div class="pr-footer">
			{#if active.external}
				<a
					class="pr-action"
					href={active.href}
					target="_blank"
					rel="noopener noreferrer"
					onclick={hideNow}
				>
					<span>{t('Open on IETF Datatracker')}</span>
					<svg class="pr-ext-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
						<path stroke-linecap="round" stroke-linejoin="round" d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
					</svg>
				</a>
			{:else}
				<a class="pr-action" href={localize(active.href)} onclick={hideNow}>
					<span>{active.kind === 'dcp' ? t('Open specification') : t('Read offline RFC')}</span>
					<span class="pr-arrow" aria-hidden="true">{@html isRtl ? arrowLeft : arrowRight}</span>
				</a>
				{#if active.ietfUrl}
					<a
						class="pr-secondary"
						href={active.ietfUrl}
						target="_blank"
						rel="noopener noreferrer"
						onclick={hideNow}
					>
						<span>IETF</span>
						<svg class="pr-ext-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" aria-hidden="true">
							<path stroke-linecap="round" stroke-linejoin="round" d="M13.5 6H5.25A2.25 2.25 0 0 0 3 8.25v10.5A2.25 2.25 0 0 0 5.25 21h10.5A2.25 2.25 0 0 0 18 18.75V10.5m-10.5 6L21 3m0 0h-5.25M21 3v5.25" />
						</svg>
					</a>
				{/if}
			{/if}
		</div>
	</div>
{/if}

<style>
	.protocol-popover {
		position: fixed;
		z-index: 95;
		width: min(23.5rem, calc(100vw - 1.5rem));
		padding: 0.95rem 1rem 0.85rem;
		border: 1px solid var(--color-border-strong);
		border-radius: 0.78rem;
		background: var(--color-modal-bg, var(--color-surface));
		color: var(--color-text);
		box-shadow: 0 18px 40px -14px var(--color-shadow, rgb(0 0 0 / 0.45));
		font-family: var(--font-sans);
		text-align: start;
		animation: pr-pop-in 140ms cubic-bezier(0.23, 1, 0.32, 1);
	}

	@keyframes pr-pop-in {
		from {
			opacity: 0;
			transform: translateY(4px);
		}
		to {
			opacity: 1;
			transform: translateY(0);
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.protocol-popover {
			animation: none;
		}
	}

	.pr-top {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.42rem;
		margin-bottom: 0.55rem;
	}

	.pr-id {
		display: inline-flex;
		align-items: center;
		padding: 0.14rem 0.48rem;
		border-radius: 0.34rem;
		font-family: var(--font-mono);
		font-size: 0.74rem;
		font-weight: 700;
		line-height: 1.3;
	}

	.pr-id--dcp {
		background: color-mix(in srgb, var(--color-ref-dcp, #7da2ff) 18%, transparent);
		border: 1px solid color-mix(in srgb, var(--color-ref-dcp, #7da2ff) 38%, transparent);
		color: var(--color-ref-dcp, #7da2ff);
	}

	.pr-id--rfc {
		background: color-mix(in srgb, var(--color-ref-rfc, #34d399) 16%, transparent);
		border: 1px solid color-mix(in srgb, var(--color-ref-rfc, #34d399) 36%, transparent);
		color: var(--color-ref-rfc, #34d399);
	}

	.pr-status {
		display: inline-flex;
		align-items: center;
		gap: 0.32rem;
		font-size: 0.73rem;
		font-weight: 600;
		color: var(--color-text-muted);
	}

	.pr-dot {
		width: 0.42rem;
		height: 0.42rem;
		border-radius: 50%;
		background: currentColor;
	}

	.pr-status--green .pr-dot {
		background: #22c55e;
	}

	.pr-status--blue .pr-dot {
		background: #60a5fa;
	}

	.pr-status--amber .pr-dot {
		background: #f59e0b;
	}

	.pr-status--purple .pr-dot {
		background: #c084fc;
	}

	.pr-meta-chip {
		padding: 0.1rem 0.4rem;
		border-radius: 999px;
		background: var(--color-surface-raised);
		color: var(--color-text-subtle);
		font-family: var(--font-mono);
		font-size: 0.68rem;
	}

	.pr-version {
		margin-inline-start: auto;
		font-family: var(--font-mono);
		font-size: 0.72rem;
		color: var(--color-text-subtle);
		font-variant-numeric: tabular-nums;
	}

	.pr-title {
		margin: 0 0 0.4rem;
		font-size: 0.94rem;
		font-weight: 650;
		line-height: 1.35;
		letter-spacing: -0.015em;
		color: var(--color-text);
	}

	.pr-abstract {
		margin: 0;
		font-size: 0.81rem;
		line-height: 1.55;
		color: var(--color-text-muted);
		display: -webkit-box;
		-webkit-line-clamp: 4;
		line-clamp: 4;
		-webkit-box-orient: vertical;
		overflow: hidden;
	}

	.pr-headers {
		display: flex;
		flex-wrap: wrap;
		align-items: center;
		gap: 0.3rem;
		margin-top: 0.6rem;
	}

	.pr-header-pill {
		padding: 0.1rem 0.38rem;
		border: 1px solid var(--color-border);
		border-radius: 0.28rem;
		background: var(--color-surface-code);
		color: var(--color-code-text);
		font-family: var(--font-mono);
		font-size: 0.69rem;
		line-height: 1.35;
	}

	.pr-more {
		font-family: var(--font-mono);
		font-size: 0.69rem;
		color: var(--color-text-subtle);
	}

	.pr-footer {
		display: flex;
		align-items: center;
		justify-content: space-between;
		gap: 0.75rem;
		margin-top: 0.75rem;
		padding-top: 0.65rem;
		border-top: 1px solid var(--color-border);
	}

	.pr-action {
		display: inline-flex;
		align-items: center;
		gap: 0.35rem;
		color: var(--color-text);
		font-size: 0.8rem;
		font-weight: 600;
		text-decoration: none;
	}

	.pr-action:hover {
		text-decoration: underline;
	}

	.protocol-popover--dcp .pr-action:hover {
		color: var(--color-ref-dcp, #7da2ff);
	}

	.protocol-popover--rfc .pr-action:hover {
		color: var(--color-ref-rfc, #34d399);
	}

	.pr-arrow :global(svg) {
		display: block;
		width: 0.85rem;
		height: 0.85rem;
	}

	.pr-secondary {
		display: inline-flex;
		align-items: center;
		gap: 0.22rem;
		font-size: 0.75rem;
		font-weight: 600;
		color: var(--color-text-subtle);
		text-decoration: none;
	}

	.pr-secondary:hover {
		color: var(--color-text);
		text-decoration: underline;
	}

	.pr-ext-icon {
		display: block;
		width: 0.82rem;
		height: 0.82rem;
		flex-shrink: 0;
	}

	:global(html[data-airmail]) .protocol-popover {
		border-radius: 0;
		border: 1px solid var(--ink);
		border-block-start: 4px solid var(--blue);
		background: var(--paper);
		box-shadow: 0 12px 24px -12px var(--color-shadow);
	}

	:global(html[data-airmail]) .protocol-popover--rfc {
		border-block-start-color: var(--red);
	}

	:global(html[data-airmail]) .pr-id,
	:global(html[data-airmail]) .pr-meta-chip,
	:global(html[data-airmail]) .pr-header-pill {
		border-radius: 0;
	}
</style>
