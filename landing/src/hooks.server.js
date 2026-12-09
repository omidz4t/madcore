import { base } from '$app/paths';
import { posts } from '$lib/blog.js';
import { langDir } from '$lib/i18n/index.js';
import { localizedHref } from '$lib/localization.js';
import { pageLang } from '$lib/pageLang.js';
import { getAllDocRoutes } from '$lib/rawDocModules.js';

/** @param {string} pathname */
function stripBase(pathname) {
	if (base && (pathname === base || pathname.startsWith(`${base}/`))) {
		return pathname.slice(base.length) || '/';
	}
	return pathname;
}

/** @param {string} href */
function withBase(href) {
	if (!base || !href.startsWith('/') || href.startsWith('//')) return href;
	if (href === base || href.startsWith(`${base}/`) || href.startsWith(`${base}?`) || href.startsWith(`${base}#`)) {
		return href;
	}
	return href === '/' ? `${base}/` : `${base}${href}`;
}

/**
 * Prerendered pages carry their own language on <html> before hydration, so
 * crawlers and no-JS readers see /fa as Persian and right to left. Pages under
 * /fa also get their internal links pointed at the /fa edition, and root-relative
 * links are prefixed with `base` when deployed under a subpath (e.g. GitHub Pages).
 * @type {import('@sveltejs/kit').Handle}
 */
export function handle({ event, resolve }) {
	const path = stripBase(event.url.pathname);
	const lang = pageLang(path) ?? 'en';
	const persian = /^\/fa(?:\/|$)/.test(path);
	return resolve(event, {
		transformPageChunk: ({ html }) => {
			html = html.replace('<html lang="en" dir="ltr">', `<html lang="${lang}" dir="${langDir(lang)}">`);
			if (!persian && !base) return html;
			return html.replace(/<a\b[^>]*>/g, (tag) => {
				if (/\bdownload(?:\s|=|>)/.test(tag)) return tag;
				const keepLang = /\bhreflang=/.test(tag);
				return tag.replace(/\bhref="([^"]*)"/, (_, rawHref) => {
					let href = rawHref.replaceAll('&amp;', '&');
					if (persian && !keepLang) {
						href = localizedHref(stripBase(href), 'fa', getAllDocRoutes(), posts);
					}
					href = withBase(href);
					return `href="${href.replaceAll('&', '&amp;')}"`;
				});
			});
		}
	});
}
