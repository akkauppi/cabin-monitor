import { build } from 'esbuild';
await Promise.all([
  build({
    entryPoints: ['apps/family/worker/index.ts'],
    outfile: 'dist/family.js',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  }),
  build({
    entryPoints: ['apps/gateway-api/src/index.ts'],
    outfile: 'dist/gateway.js',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  }),
  build({
    entryPoints: ['apps/dashboard/worker/index.ts'],
    outfile: 'dist/dashboard.js',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  }),
]);
