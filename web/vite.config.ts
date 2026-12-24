import { defineConfig } from 'vite';

export default defineConfig({
  // Both URLs serve the same console until the product homepage ships.
  // Root-relative assets and OTA downloads work at either depth on ampcat.io.
  base: '/',
  plugins: [{
    name: 'ampcat-monitor-entry',
    apply: 'build',
    enforce: 'post',
    generateBundle(_, bundle) {
      const page = bundle['index.html'];
      if (page?.type !== 'asset') this.error('Missing monitor HTML');
      this.emitFile({ type: 'asset', fileName: 'monitor/index.html', source: page.source });
    },
  }],
  server: {
    host: '127.0.0.1',
    port: 5173,
    strictPort: true,
  },
});
