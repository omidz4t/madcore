<script>
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';
	const { t } = useSiteLanguage();
</script>
<section class="about">
	<h2>{t("What is Madcore?")}</h2>
	<p><strong>Madcore</strong> {t('is an experimental fork of chatmail/core — the Rust library powering Delta Chat’s encrypted messaging, IMAP/SMTP engine, SQLite state, and WebXDC runtime.')}</p>
	<p>
		{t("This repository explores performance optimizations, multi-language SDKs (C, TypeScript, Python, Qt, JSON-RPC), and protocol experiments with AI-assisted changes. It is not intended for production use.")}
	</p>
</section>

<style>
	.about {
		max-width: 42rem;
		margin: 0 auto;
		padding: 3.5rem 1.5rem 0;
	}

	h2 {
		margin: 0 0 1.25rem;
		font-size: 1.35rem;
		font-weight: 600;
		letter-spacing: -0.02em;
		color: var(--color-text);
	}

	p {
		margin: 0 0 1rem;
		line-height: 1.65;
		color: var(--color-text);
	}

	p:last-child {
		margin-bottom: 0;
	}
</style>
