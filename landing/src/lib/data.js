import { repo } from '$lib/nav.js';

export const features = [
	{ title: 'Rust Core Engine', desc: 'Async IMAP, SMTP, SQLite state, and OpenPGP encryption in one Rust crate' },
	{ title: 'Performance Experiments', desc: 'Optimized chatlist loading, battery efficiency, and fast crypto release profiles' },
	{ title: 'End-to-End Encryption', desc: 'Autocrypt, SecureJoin verification, and post-quantum key experimentation' },
	{ title: 'Multi-Language SDKs', desc: 'C FFI, JSON-RPC server, TypeScript, Python, and Qt bindings in one repo' },
	{ title: 'WebXDC Runtime', desc: 'Peer-to-peer mini-apps running directly inside encrypted chats' },
	{ title: 'Interactive CLI REPL', desc: 'Full-featured deltachat-repl terminal client for testing and scripting' },
	{ title: 'Offline RFC Library', desc: 'All 54 referenced IETF RFCs indexed and mapped directly to source files' },
	{ title: 'Experimental Fork', desc: 'AI-assisted fork of chatmail/core for prototyping; not for production use' }
];

export const deltachatLinks = [
	{ label: 'Website', href: 'https://delta.chat' },
	{ label: 'Upstream Core', href: 'https://github.com/chatmail/core' },
	{ label: 'Forum', href: 'https://support.delta.chat' },
	{ label: 'Madmail Relay', href: 'https://github.com/themadorg/madmail' }
];

export const resources = [
	{ label: 'Performance', href: '/performance' },
	{ label: 'Documentation', href: '/docs' },
	{ label: 'Blog', href: '/blog' },
	{ label: 'Releases', href: '/releases' },
	{ label: 'RFC Library', href: '/docs/rfc/README' },
	{ label: 'GitHub', href: repo },
	{ label: 'Upstream Core', href: 'https://github.com/chatmail/core' },
	{ label: 'Delta Chat', href: 'https://delta.chat' },
	{ label: 'Madmail', href: 'https://github.com/themadorg/madmail' }
];
