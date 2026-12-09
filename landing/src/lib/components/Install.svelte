<script>
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';
	const { siteLanguage, t } = useSiteLanguage();
	import CodeBlock from '$lib/components/CodeBlock.svelte';
	import arrowRight from '$lib/icons/arrow-right.svg?raw';
	import arrowLeft from '$lib/icons/arrow-left.svg?raw';
	import { repo } from '$lib/nav.js';

	const installCode = `git clone --recurse-submodules https://github.com/omidz4t/madcore.git
cd madcore

# Run the interactive CLI client (deltachat-repl)
cargo run --release -p deltachat-repl

# Or run the JSON-RPC server for TypeScript / Python / Qt SDKs
cargo run --release -p deltachat-rpc-server`;
</script>

<section class="install">
	<h2>{t("Quick Setup")}</h2>
	<p>{t("Clone the repository with submodules and build with Rust & Cargo:")}</p>
	<CodeBlock code={installCode} wrap class="install-code" />
	<p class="hint">
		{t("Need CMake, Cargo features, or C/Python/TypeScript/Qt bindings?")}
		<a href="/docs/wiki/Building-and-Installation" class="hint-link">
			{t("See Building & Installation")}
			<span class="icon" aria-hidden="true">{@html siteLanguage.code === 'fa' ? arrowLeft : arrowRight}</span>
		</a>
	</p>
	<p class="hint">
		{t("Want to test interactively from the terminal? Read the")}
		<a href="/docs/wiki/CLI-Client-Guide" class="hint-link">
			{t("CLI Client Guide")}
			<span class="icon" aria-hidden="true">{@html siteLanguage.code === 'fa' ? arrowLeft : arrowRight}</span>
		</a>
	</p>
</section>

<style>
	.install {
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

	.install :global(.install-code) {
		margin: 0 0 1rem;
		font-size: 0.8rem;
		line-height: 1.55;
		font-family: var(--font-mono);
	}

	.hint {
		font-size: 0.9rem;
		color: var(--color-text-subtle);
	}

	.hint a:hover,
	.hint-link:hover {
		color: var(--color-text);
	}

	.hint-link {
		display: inline-flex;
		align-items: center;
		gap: 0.3rem;
		color: inherit;
		text-decoration: none;
	}

	.hint-link:hover {
		text-decoration: underline;
	}

	.hint code {
		font-family: var(--font-mono);
		font-size: 0.85em;
	}

	.icon :global(svg) {
		display: block;
		width: 0.9rem;
		height: 0.9rem;
	}
</style>
