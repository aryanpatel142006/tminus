import { readFileSync } from 'node:fs';
import { defineConfig } from 'vite';

// Link previews need a full address. Vercel provides it; anywhere else set SITE_URL.
const host = process.env.VERCEL_PROJECT_PRODUCTION_URL;
const site = process.env.SITE_URL ?? (host ? `https://${host}` : '');
const all = JSON.parse(readFileSync(new URL('./vercel.json', import.meta.url), 'utf8')).headers[0].headers;

export default defineConfig({
  build: { target: 'es2022', assetsInlineLimit: 0 },
  // The preview server sends the same headers as the real site.
  preview: { headers: Object.fromEntries(all.map((h: { key: string; value: string }) => [h.key, h.value])) },
  plugins: [{ name: 'site-address', transformIndexHtml: (html) => html.replaceAll('%SITE%', site) }],
});
