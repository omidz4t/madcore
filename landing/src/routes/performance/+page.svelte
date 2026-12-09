<script>
	import DocHeader from '$lib/components/DocHeader.svelte';
	import SiteFooter from '$lib/components/SiteFooter.svelte';
	import CodeBlock from '$lib/components/CodeBlock.svelte';
	import Button from '$lib/components/Button.svelte';
	import { repo } from '$lib/nav.js';
	import { useSiteLanguage } from '$lib/siteLanguage.svelte.js';

	const { t } = useSiteLanguage();

	const highlights = [
		{
			metric: '2.8× – 20.3×',
			label: 'Faster chatlist loading',
			detail: 'Across core Chatlist::try_load(), summaries, and JSON-RPC items via trigger-maintained chat_last_msg (migration v172).'
		},
		{
			metric: '25 crates',
			label: 'Crypto & media at opt-level 3',
			detail: 'Pure-Rust AES, ChaCha/PGP, SHA, ML-KEM/ML-DSA, Brotli, and image crates compiled for speed while keeping global opt-level = "z".'
		},
		{
			metric: '8 dropped',
			label: 'Redundant SQLite indexes',
			detail: 'Migration v171 replaces 8 overlapping indexes with targeted covering and partial indexes plus prepared-statement caching.'
		},
		{
			metric: '0 ms poll',
			label: 'Event-driven idle & radio',
			detail: 'Replaces 10–100 ms sleep polling with tokio::sync::Notify, caps IMAP backoff at 5 min, and shuts down idle Iroh QUIC after 60 s.'
		}
	];

	const comparisonRows = [
		{
			area: 'Chatlist loading',
			upstream: 'Per-chat correlated subqueries and repeated msgs table scans across separate DB reads.',
			madcore: 'Trigger-maintained chat_last_msg table (v172), single read-connection consolidation, Rust-side sorting, and loose index scan for is:unread.'
		},
		{
			area: 'Chatlist summaries & JSON-RPC',
			upstream: 'Multiple DB round-trips per item, string column lookups, and repeated contact/last-message queries.',
			madcore: 'Single read connection in get_summary2(), zero-DB fast paths, integer column lookups, zero-alloc whitespace collapse, and deduplicated JSON-RPC queries.'
		},
		{
			area: 'Background radio & idle loops',
			upstream: '10–100 ms sleep polling in wait_for_work_done, 60 s re-polling on unsupported quota servers, and long-lived idle Iroh endpoints.',
			madcore: 'tokio::sync::Notify wakeups, fixed IMAP reconnect backoff (up to 5 min), 60 s Iroh QUIC idle shutdown, shared static RootCertStore, and 24 h SPKI write throttling.'
		},
		{
			area: 'OpenPGP & release profile',
			upstream: 'Global opt-level = "z" across crypto inner loops; repeated key parsing and DB connections held during decryption.',
			madcore: '25 crypto/compression/image crates overridden to opt-level = 3, bounded PublicKeyCache & SelfSecretKeyringCache, spawn_blocking decrypt, and zero-alloc Salted(SHA-256) fast path.'
		},
		{
			area: 'SQLite / SQLCipher',
			upstream: 'Redundant secondary indexes, uncached statements, and a Cartesian join in get_similar_chat_ids.',
			madcore: 'Migration v171 covering/partial indexes (8 redundant indexes dropped), prepare_cached (cap 128), 8 MiB journal_size_limit, PRAGMA optimize, and batched address book inserts.'
		},
		{
			area: 'Parsing & media',
			upstream: 'Allocating HTML escaping (escaper crate), full image decodes for dimensions, and oversized Brotli windows.',
			madcore: 'Zero-alloc encode_minimal_html, header-only image dimension checks, input-clamped Brotli lgwin, and in-memory blob deduplication hashing.'
		}
	];

	const sections = [
		{
			id: 'chatlist',
			tag: 'PR #13 · Migration v172',
			title: 'Chatlist loading, summaries & JSON-RPC (2.8× – 20.3×)',
			summary:
				'Chatlist loading is the hottest UI path in every Delta Chat frontend. Madcore eliminates per-chat subqueries and redundant round-trips across both the Rust core and deltachat-jsonrpc.',
			points: [
				'Added migration v172 creating a trigger-maintained chat_last_msg table so Chatlist::try_load() and get_last_message_for_chat() avoid per-chat correlated subqueries and full msgs lookups.',
				'Consolidated Chatlist::try_load() into single read-connection calls with Rust-side sorting, LIMIT 1 archived checks, a WITH RECURSIVE loose index scan for is:unread, and EXISTS + lazy param parsing for DC_GCL_FOR_FORWARDING.',
				'Consolidated Chatlist::get_summary2() into a single read connection with compact summary message loading, zero-DB fast paths, integer column lookups, zero-alloc whitespace collapsing, and single-pass truncation.',
				'Deduplicated last-message and single-chat contact queries in deltachat-jsonrpc get_chat_list_item_by_id(), Chat::get_profile_image(), and Chat::get_color().'
			]
		},
		{
			id: 'battery',
			tag: 'Battery & Radio',
			title: 'Fewer radio wakeups & idle CPU spikes',
			summary:
				'On mobile devices, unnecessary timer ticks and radio wakeups dominate standby power consumption. Madcore targets idle loops, network reconnects, and TLS overhead.',
			points: [
				'Fixed IMAP reconnect backoff timestamping after connect/login failure and raised max backoff to 5 minutes; hoisted transport last_rcvd updates out of per-UID fetch loops.',
				'Replaced 10–100 ms sleep polling in wait_for_work_done with event-driven tokio::sync::Notify, deduplicated ConnectivityStore and quota updates, and stopped 60 s re-polling on unsupported quota servers.',
				'Shut down idle Iroh QUIC/UDP endpoints after a 60 s grace period once all realtime channels are left, and forwarded maybe_network() from Accounts to Iroh.',
				'Deduplicated RecentlySeenLoop timers so they await indefinitely when idle, shared a static Arc<RootCertStore> across TLS handshakes, and throttled SPKI DB writes to once per 24 h.'
			]
		},
		{
			id: 'crypto',
			tag: 'OpenPGP & Cargo Profile',
			title: 'Faster cryptography without bloating the binary',
			summary:
				'Delta Chat compiles with opt-level = "z" to keep mobile binaries small, which slows down pure-Rust cryptographic inner loops. Madcore selectively overrides only the hot crates.',
			points: [
				'Compiled 25 pure-Rust crypto, compression, and image crates (aes, aes-gcm, curve25519-dalek, ed25519-dalek, pgp, rsa, sha2, ml-kem, ml-dsa, brotli, flate2, image, etc.) at opt-level = 3 while keeping global opt-level = "z".',
				'Added versioned bounded PublicKeyCache and SelfSecretKeyringCache, Aheader::from_str_cached, pre-verified certificate merging, and fingerprint deduplication in public_keyring.',
				'Moved plaintext extraction into spawn_blocking, released SQLite connections before decrypting, and added a zero-allocation stack fast path for Salted(SHA-256) trial decryption.'
			]
		},
		{
			id: 'sqlite',
			tag: 'SQLite & Parsing · Migration v171',
			title: 'Leaner indexes, statement caching & zero-alloc parsing',
			summary:
				'Every received message touches SQLite and MIME/HTML parsers. Madcore trims index write amplification and removes hot-path allocations.',
			points: [
				'Migration v171 adds covering index msgs_chat_hidden_ts (chat_id, hidden, timestamp, id, state), partial index msgs_ephemeral_timer, and tokens_namespc_id while dropping 8 redundant indexes.',
				'Tracked query_only per pooled SQLite connection, enabled prepare_cached (cap 128), set journal_size_limit = 8 MiB, ran PRAGMA optimize during housekeeping, and fixed a Cartesian join in get_similar_chat_ids.',
				'Removed the escaper dependency in favor of a zero-alloc-fast-path encode_minimal_html, optimized PlainText::to_html, dehtml, HTML CID rewriting, and format-flowed.',
				'Clamped Brotli lgwin to input size, hashed deduplicated blobs in memory, and switched to header-only image dimension checks.'
			]
		}
	];

	const benchCode = `git clone --recurse-submodules https://github.com/omidz4t/madcore.git
cd madcore

# Run the deterministic 500-chat / 50,000-message chatlist profiling benchmark
cargo run --release --example get_chatlist`;
</script>

<div class="perf-page">
	<DocHeader currentHref="/performance" section="Performance" />

	<main class="perf-main">
		<section class="perf-hero">
			<p class="eyebrow">{t('Benchmark & Engineering Notes')}</p>
			<h1>{t('Madcore vs Delta Chat Core')}</h1>
			<p class="lead">
				{t('Madcore is an experimental fork of')}
				<a href="https://github.com/chatmail/core" target="_blank" rel="noopener noreferrer">chatmail/core</a>
				{t('focused on measuring and removing bottlenecks across chatlist loading, background battery usage, OpenPGP cryptography, and SQLite queries.')}
			</p>
			<div class="hero-actions">
				<Button href="{repo}/commits/main" variant="primary">{t('View Commits on GitHub')}</Button>
				<Button href="/docs/wiki/Development-and-Testing">{t('Testing & Profiling Guide')}</Button>
			</div>
		</section>

		<section class="highlights" aria-label={t('Key performance highlights')}>
			{#each highlights as item}
				<article class="stat-card">
					<p class="stat-metric">{item.metric}</p>
					<h2>{item.label}</h2>
					<p class="stat-detail">{item.detail}</p>
				</article>
			{/each}
		</section>

		<section class="comparison">
			<h2>{t('Side-by-Side Comparison')}</h2>
			<p class="section-intro">
				{t('Summary of architectural and runtime changes in Madcore compared to upstream Delta Chat Core (chatmail/core).')}
			</p>
			<div class="table-wrap" role="region" aria-label={t('Madcore vs Delta Chat Core comparison table')}>
				<table>
					<thead>
						<tr>
							<th scope="col">{t('Area')}</th>
							<th scope="col">{t('Delta Chat Core (upstream)')}</th>
							<th scope="col">{t('Madcore (experimental)')}</th>
						</tr>
					</thead>
					<tbody>
						{#each comparisonRows as row}
							<tr>
								<th scope="row">{row.area}</th>
								<td>{row.upstream}</td>
								<td class="madcore-col">{row.madcore}</td>
							</tr>
						{/each}
					</tbody>
				</table>
			</div>
		</section>

		<section class="deep-dives">
			<h2>{t('What Changed Under the Hood')}</h2>
			<div class="dive-grid">
				{#each sections as sec}
					<article class="dive-card" id={sec.id}>
						<p class="dive-tag">{sec.tag}</p>
						<h3>{sec.title}</h3>
						<p class="dive-summary">{sec.summary}</p>
						<ul>
							{#each sec.points as point}
								<li>{point}</li>
							{/each}
						</ul>
					</article>
				{/each}
			</div>
		</section>

		<section class="reproduce">
			<h2>{t('Reproduce the Chatlist Benchmark')}</h2>
			<p class="section-intro">
				<code>tools/profiling/get_chatlist.rs</code>
				{t('includes a deterministic 500-chat / 50,000-message fallback benchmark suite so you can measure chatlist loading and summary throughput locally.')}
			</p>
			<CodeBlock code={benchCode} wrap class="bench-code" />
			<p class="disclaimer">
				<strong>{t('Experimental notice:')}</strong>
				{t('Madcore is an AI-assisted experimental fork of chatmail/core intended for research and benchmarking — not for production use.')}
			</p>
		</section>
	</main>

	<SiteFooter spacious />
</div>

<style>
	.perf-page {
		min-height: 100vh;
		min-height: 100dvh;
		display: flex;
		flex-direction: column;
		background: var(--color-bg);
		color: var(--color-text);
		transition: var(--transition-theme);
	}

	.perf-main {
		position: relative;
		z-index: 1;
		flex: 1;
		width: 100%;
		max-width: 64rem;
		margin: 0 auto;
		padding: 3rem 1.5rem 5rem;
		background: var(--color-bg);
	}

	.perf-hero {
		max-width: 46rem;
		margin-bottom: 3rem;
	}

	.eyebrow {
		margin: 0 0 0.75rem;
		font-family: var(--font-mono);
		font-size: 0.8rem;
		letter-spacing: 0.06em;
		text-transform: uppercase;
		color: var(--color-text-muted);
	}

	h1 {
		margin: 0 0 1rem;
		font-size: clamp(2rem, 5vw, 3rem);
		font-weight: 700;
		letter-spacing: -0.03em;
		line-height: 1.1;
	}

	.lead {
		margin: 0 0 1.75rem;
		font-size: 1.1rem;
		line-height: 1.65;
		color: var(--color-text-subtle);
	}

	.lead a {
		color: var(--color-text);
		text-underline-offset: 0.2em;
	}

	.hero-actions {
		display: flex;
		flex-wrap: wrap;
		gap: 0.75rem;
	}

	.highlights {
		display: grid;
		grid-template-columns: repeat(auto-fit, minmax(14rem, 1fr));
		gap: 1rem;
		margin-bottom: 3.5rem;
	}

	.stat-card {
		padding: 1.25rem;
		border: 1px solid var(--color-border);
		border-radius: 0.75rem;
		background: var(--color-surface);
	}

	.stat-metric {
		margin: 0 0 0.4rem;
		font-family: var(--font-mono);
		font-size: 1.6rem;
		font-weight: 700;
		letter-spacing: -0.02em;
		color: var(--color-text);
	}

	.stat-card h2 {
		margin: 0 0 0.45rem;
		font-size: 0.95rem;
		font-weight: 600;
		color: var(--color-text);
	}

	.stat-detail {
		margin: 0;
		font-size: 0.85rem;
		line-height: 1.55;
		color: var(--color-text-subtle);
	}

	.comparison,
	.deep-dives,
	.reproduce {
		margin-bottom: 3.5rem;
	}

	.comparison h2,
	.deep-dives h2,
	.reproduce h2 {
		margin: 0 0 0.75rem;
		font-size: 1.5rem;
		font-weight: 600;
		letter-spacing: -0.02em;
	}

	.section-intro {
		margin: 0 0 1.25rem;
		max-width: 48rem;
		line-height: 1.6;
		color: var(--color-text-subtle);
	}

	.section-intro code {
		font-family: var(--font-mono);
		font-size: 0.9em;
		color: var(--color-text);
	}

	.table-wrap {
		overflow-x: auto;
		border: 1px solid var(--color-border);
		border-radius: 0.75rem;
		background: var(--color-surface);
	}

	table {
		width: 100%;
		border-collapse: collapse;
		font-size: 0.9rem;
		line-height: 1.55;
	}

	th,
	td {
		padding: 0.9rem 1rem;
		text-align: left;
		vertical-align: top;
		border-bottom: 1px solid var(--color-border);
	}

	tbody tr:last-child th,
	tbody tr:last-child td {
		border-bottom: none;
	}

	thead th {
		font-size: 0.8rem;
		font-weight: 600;
		text-transform: uppercase;
		letter-spacing: 0.04em;
		color: var(--color-text-muted);
		background: var(--color-bg);
	}

	tbody th {
		font-weight: 600;
		white-space: nowrap;
		color: var(--color-text);
	}

	tbody td {
		color: var(--color-text-subtle);
	}

	tbody td.madcore-col {
		color: var(--color-text);
	}

	.dive-grid {
		display: grid;
		gap: 1.25rem;
	}

	.dive-card {
		padding: 1.5rem;
		border: 1px solid var(--color-border);
		border-radius: 0.75rem;
		background: var(--color-surface);
	}

	.dive-tag {
		margin: 0 0 0.5rem;
		font-family: var(--font-mono);
		font-size: 0.78rem;
		color: var(--color-text-muted);
	}

	.dive-card h3 {
		margin: 0 0 0.6rem;
		font-size: 1.15rem;
		font-weight: 600;
	}

	.dive-summary {
		margin: 0 0 1rem;
		font-size: 0.95rem;
		line-height: 1.6;
		color: var(--color-text-subtle);
	}

	.dive-card ul {
		margin: 0;
		padding-left: 1.25rem;
		display: grid;
		gap: 0.55rem;
		font-size: 0.9rem;
		line-height: 1.55;
		color: var(--color-text);
	}

	.reproduce :global(.bench-code) {
		margin: 0 0 1rem;
		font-size: 0.85rem;
		line-height: 1.55;
		font-family: var(--font-mono);
	}

	.disclaimer {
		margin: 0;
		padding: 0.9rem 1.1rem;
		border: 1px solid var(--color-border);
		border-radius: 0.6rem;
		background: var(--color-surface);
		font-size: 0.88rem;
		line-height: 1.55;
		color: var(--color-text-subtle);
	}

	.disclaimer strong {
		color: var(--color-text);
	}
</style>
