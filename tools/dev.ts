/** Local-only test identity proxy. This file is never a Worker entry point. */
import {
  createServer,
  type IncomingMessage,
  type ServerResponse,
} from 'node:http';
import { readFile, mkdir, readdir } from 'node:fs/promises';
import { resolve, extname } from 'node:path';
import { spawnSync } from 'node:child_process';
import { Miniflare } from 'miniflare';
import { exportJWK, generateKeyPair, SignJWT } from 'jose';
import { build } from 'esbuild';

const root = process.cwd();
await mkdir('.local', { recursive: true });
if (
  spawnSync(process.execPath, ['tools/seed.mjs'], { stdio: 'inherit' })
    .status !== 0
)
  process.exit(1);
const registration = JSON.parse(
  await readFile('.local/registration.json', 'utf8'),
) as { site_id: string };
const bundled = await Promise.all(
  [
    'apps/gateway-api/src/index.ts',
    'apps/dashboard/worker/index.ts',
    'apps/family/worker/index.ts',
  ].map((entry) =>
    build({
      entryPoints: [entry],
      bundle: true,
      write: false,
      format: 'esm',
      platform: 'browser',
      target: 'es2022',
    }),
  ),
);
const { publicKey, privateKey } = await generateKeyPair('RS256', {
  extractable: true,
});
const jwk = {
  ...(await exportJWK(publicKey)),
  kid: 'local-development-key',
  alg: 'RS256',
  use: 'sig',
};
const issuer = 'https://local-development.cloudflareaccess.com';
const audience = 'cabin-local-only';
const mime: Record<string, string> = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'application/javascript',
  '.css': 'text/css',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.webmanifest': 'application/manifest+json',
};
const assets = async (request: Request) => {
  const pathname = decodeURIComponent(new URL(request.url).pathname);
  const assetRoot = resolve(root, 'apps/dashboard/dist');
  let file = resolve(assetRoot, '.' + pathname);
  if (file !== assetRoot && !file.startsWith(assetRoot + '/'))
    return new Response('Forbidden', { status: 403 });
  if (pathname === '/' || !extname(pathname))
    file = resolve(assetRoot, 'index.html');
  try {
    return new Response(await readFile(file), {
      headers: {
        'Content-Type': mime[extname(file)] ?? 'application/octet-stream',
      },
    });
  } catch {
    return new Response('Build dashboard first: npm run build', {
      status: 404,
    });
  }
};
const mf = new Miniflare({
  workers: [
    {
      name: 'family',
      modules: true,
      script: bundled[2].outputFiles[0].text,
      compatibilityDate: '2026-07-30',
      d1Databases: { DB: 'cabin-local' },
      bindings: { SITE_ID: registration.site_id, FAMILY_HOSTNAME: '127.0.0.1' },
      serviceBindings: { ASSETS: assets },
    },
    {
      name: 'gateway',
      modules: true,
      script: bundled[0].outputFiles[0].text,
      compatibilityDate: '2026-07-30',
      d1Databases: { DB: 'cabin-local' },
    },
    {
      name: 'dashboard',
      modules: true,
      script: bundled[1].outputFiles[0].text,
      compatibilityDate: '2026-07-30',
      d1Databases: { DB: 'cabin-local' },
      bindings: {
        ACCESS_ISSUER: issuer,
        ACCESS_AUD: audience,
        DASHBOARD_HOSTNAME: '127.0.0.1',
        SITE_ID: registration.site_id,
        FAMILY_ORIGIN: 'http://127.0.0.1:8790',
      },
      outboundService: async (request: Request) =>
        request.url === `${issuer}/cdn-cgi/access/certs`
          ? Response.json({ keys: [jwk] })
          : new Response('Local harness blocks external requests', {
              status: 403,
            }),
      serviceBindings: {
        ASSETS: assets,
      },
    },
  ],
});
const db = await mf.getD1Database('DB', 'gateway');
const migration = (
  await Promise.all(
    (await readdir('migrations'))
      .filter((f) => f.endsWith('.sql'))
      .sort()
      .map((f) => readFile(`migrations/${f}`, 'utf8')),
  )
).join('\n');
for (const sql of migration
  .replace(/^--.*$/gm, '')
  .split(/;\s*(?=(?:PRAGMA|CREATE|ALTER|DROP)\b)/i)
  .map((sql) => sql.trim())
  .filter(Boolean))
  await db.prepare(sql).run();
await db.exec(
  (await readFile('.local/seed.sql', 'utf8'))
    .replace(/^--.*$/gm, '')
    .replace(/\n/g, ' '),
);

async function relay(
  req: IncomingMessage,
  res: ServerResponse,
  port: number,
  workerName: string,
) {
  try {
    if (
      req.headers.host !== `127.0.0.1:${port}` &&
      req.headers.host !== `localhost:${port}`
    ) {
      res.writeHead(403).end('Loopback Host required');
      return;
    }
    if (
      req.headers.origin &&
      req.headers.origin !== `http://${req.headers.host}`
    ) {
      res.writeHead(403).end('Cross-origin development request refused');
      return;
    }
    const url = `http://127.0.0.1:${port}${req.url ?? '/'}`;
    const headers = new Headers();
    for (const [k, v] of Object.entries(req.headers))
      if (
        v &&
        ![
          'host',
          'connection',
          'content-length',
          'cf-access-jwt-assertion',
        ].includes(k)
      )
        headers.set(k, Array.isArray(v) ? v.join(',') : v);
    if (workerName === 'dashboard') {
      const token = await new SignJWT({
        email:
          port === 8789 ? 'owner@example.invalid' : 'viewer@example.invalid',
      })
        .setProtectedHeader({ alg: 'RS256', kid: jwk.kid })
        .setSubject(port === 8789 ? 'local-owner' : 'local-viewer')
        .setIssuer(issuer)
        .setAudience(audience)
        .setIssuedAt()
        .setExpirationTime('5m')
        .sign(privateKey);
      headers.set('Cf-Access-Jwt-Assertion', token);
    }
    const chunks: Buffer[] = [];
    let size = 0;
    for await (const chunk of req) {
      size += chunk.length;
      if (size > 65_536) {
        res.writeHead(413).end('Too large');
        return;
      }
      chunks.push(Buffer.from(chunk));
    }
    const worker = await mf.getWorker(workerName);
    const response = await worker.fetch(url, {
      method: req.method,
      headers: Object.fromEntries(headers),
      body: chunks.length ? Buffer.concat(chunks) : undefined,
    });
    res.writeHead(response.status, Object.fromEntries(response.headers));
    res.end(Buffer.from(await response.arrayBuffer()));
  } catch (error) {
    console.error(
      error instanceof Error ? error.message : 'Development request failed',
    );
    res.writeHead(500).end('Local runtime error');
  }
}
const servers = [
  [8787, 'dashboard'],
  [8788, 'gateway'],
  [8789, 'dashboard'],
  [8790, 'family'],
].map(([port, name]) =>
  createServer((req, res) => {
    void relay(req, res, Number(port), String(name));
  }).listen(Number(port), '127.0.0.1'),
);
console.log(
  'Local synthetic development only. Viewer http://127.0.0.1:8787 · Gateway http://127.0.0.1:8788 · Owner http://127.0.0.1:8789',
);
console.log(
  'Database is ephemeral. Run npm run simulate to send readings. Production authentication has no development bypass.',
);
async function stop() {
  for (const server of servers) server.close();
  await mf.dispose();
  process.exit(0);
}
process.on('SIGTERM', () => void stop());
process.on('SIGINT', () => void stop());
