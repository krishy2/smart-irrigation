import { defineConfig } from 'vite';
import preact from '@preact/preset-vite';
import { viteSingleFile } from 'vite-plugin-singlefile';

// One self-contained index.html: the firmware embeds it gzipped.
export default defineConfig(({ mode }) => ({
  plugins: [preact(), viteSingleFile()],
  define: { __MOCK__: JSON.stringify(mode === 'mock' || mode === 'sim'), __SIM__: JSON.stringify(mode === 'sim') },
  build: { target: 'es2020', cssCodeSplit: false, assetsInlineLimit: 100000000 },
  server: { proxy: process.env.DEVICE ? { '/api': { target: `http://${process.env.DEVICE}`, ws: true } } : undefined },
}));
