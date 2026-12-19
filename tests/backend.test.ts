import { getHistory } from '../packages/backend/history';
import {
  cleanupStorage,
  storageStatus,
  retentionPolicy,
  scheduledCleanup,
  RETENTION,
} from '../packages/backend/retention';
import { calendarDay } from '../packages/backend/calendar';
import { historyBackfill } from '../tools/prepare-history-backfill';
import { familyEnabled, setFamilyEnabled } from '../packages/backend/family';
import assert from 'node:assert/strict';
import { before, after, beforeEach, test } from 'node:test';
import { readFile, mkdir, mkdtemp, rm, readdir } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { createLocalJWKSet, exportJWK, generateKeyPair, SignJWT } from 'jose';
import {
  envelopeSchema,
  observationSchema,
  type Observation,
} from '../packages/contracts/index';
import { sha256, HttpError, readBoundedJson } from '../packages/backend/http';
import {
  authenticateHuman,
  requireAdministrator,
  verifyAccessToken,
} from '../packages/backend/auth';
import { getCurrent } from '../packages/backend/data';
import { ingest } from '../packages/backend/ingest';
import healthFixture from '../packages/contracts/fixtures/health-v1.json';
import {
  heartbeat,
  operationsStatus,
  scheduledOperations,
} from '../packages/backend/operations';
import {
  requestUpdate,
  cancelUpdate,
  releases,
  updateForHealth,
  firmwareAsset,
} from '../packages/backend/updates';
import { healthSchema } from '../packages/contracts/operations';

const fixture = JSON.parse(
  await readFile(
    new URL('../packages/contracts/fixtures/ingest-v1.json', import.meta.url),
    'utf8',
  ),
);
const token = 'synthetic_gateway_token_012345678901234567890123456789';
let mf: Miniflare;
let db: D1Database;
let keys: Awaited<ReturnType<typeof generateKeyPair>>;
let jwks: ReturnType<typeof createLocalJWKSet>;
let serial = 0;

function record(offsetSeconds = 0): Observation {
  const r = structuredClone(fixture.records[0]) as Observation;
  const now = Math.floor(Date.now() / 1000) - 60 + offsetSeconds;
  r.record_id = (++serial).toString(16).padStart(32, '0');
  r.window_start = now - 60;
  r.window_end = now;
  r.last_measurement_at = now - 2;
  r.last_packet_at = now - 1;
  return r;
}
async function post(
  records: unknown[],
  overrides: Record<string, unknown> = {},
  authorization = token,
) {
  return mf.dispatchFetch('https://gateway.test/v1/ingest', {
    method: 'POST',
    headers: {
      authorization: `Bearer ${authorization}`,
      'content-type': 'application/json',
    },
    body: JSON.stringify({ ...fixture, records, ...overrides }),
  });
}
async function count(table: string): Promise<number> {
  // Only test-owned constant table names are supplied here.
  return Number(
    (await db
      .prepare(`SELECT count(*) n FROM ${table}`)
      .first<{ n: number }>())!.n,
  );
}
before(async () => {
  await mkdir('.local', { recursive: true });
  await build({
    entryPoints: ['apps/gateway-api/src/index.ts'],
    outfile: '.local/backend-test-worker.mjs',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  });
  await build({
    entryPoints: ['apps/dashboard/worker/index.ts'],
    outfile: '.local/backend-test-dashboard.mjs',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  });
  await build({
    entryPoints: ['apps/family/worker/index.ts'],
    outfile: '.local/backend-test-family.mjs',
    bundle: true,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  });
  keys = await generateKeyPair('RS256', { extractable: true });
  const jwk = {
    ...(await exportJWK(keys.publicKey)),
    kid: 'test-key',
    alg: 'RS256',
  };
  jwks = createLocalJWKSet({ keys: [jwk] });
  mf = new Miniflare({
    workers: [
      {
        name: 'gateway',
        modules: true,
        scriptPath: '.local/backend-test-worker.mjs',
        compatibilityDate: '2026-07-30',
        d1Databases: { DB: 'backend-test' },
      },
      {
        name: 'dashboard',
        modules: true,
        scriptPath: '.local/backend-test-dashboard.mjs',
        compatibilityDate: '2026-07-30',
        d1Databases: { DB: 'backend-test' },
        bindings: {
          ACCESS_ISSUER: issuer,
          ACCESS_AUD: 'test-audience',
          DASHBOARD_HOSTNAME: 'localhost',
          SITE_ID: 'site-demo',
        },
        outboundService: async (request: Request) =>
          request.url === `${issuer}/cdn-cgi/access/certs`
            ? Response.json({ keys: [jwk] })
            : new Response('Blocked by test harness', { status: 403 }),
        serviceBindings: {
          ASSETS: async () =>
            new Response('private application asset', {
              headers: { 'Content-Type': 'text/html' },
            }),
        },
      },
      {
        name: 'family',
        modules: true,
        scriptPath: '.local/backend-test-family.mjs',
        compatibilityDate: '2026-07-30',
        d1Databases: { DB: 'backend-test' },
        bindings: { SITE_ID: 'site-demo', FAMILY_HOSTNAME: 'family.test' },
        serviceBindings: { ASSETS: async () => new Response('family asset') },
      },
    ],
  });
  db = (await mf.getD1Database('DB', 'gateway')) as unknown as D1Database;
  const migration = (
    await Promise.all(
      (await readdir('migrations'))
        .filter((f) => f.endsWith('.sql'))
        .sort()
        .map((f) => readFile(`migrations/${f}`, 'utf8')),
    )
  ).join('\n');
  // D1 exec treats newlines as statement separators: retain complete triggers.
  const statements = migration
    .replace(/^--.*$/gm, '')
    .split(/;\s*(?=(?:PRAGMA|CREATE|ALTER|DROP)\b)/i)
    .map((sql) => sql.trim())
    .filter(Boolean);
  for (const sql of statements) await db.prepare(sql).run();
});
after(async () => {
  await mf?.dispose();
});
beforeEach(async () => {
  await db.batch(
    [
      'enrollments',
      'enrollment_rate_limits',
      'evaluation_work',
      'latest_readings',
      'observations',
      'observation_receipts',
      'sensors',
      'user_roles',
      'gateways',
      'sites',
    ].map((t) => db.prepare(`DELETE FROM ${t}`)),
  );
  await db
    .prepare("INSERT INTO sites(id,name) VALUES('site-demo','Synthetic cabin')")
    .run();
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('gateway-demo','site-demo',?)",
    )
    .bind(await sha256(token))
    .run();
  await db
    .prepare(
      "INSERT INTO user_roles(site_id,email,role) VALUES('site-demo','viewer@example.test','viewer')",
    )
    .run();
  for (let i = 0; i < 5; i++)
    await db
      .prepare(
        'INSERT INTO sensors(site_id,gateway_id,external_id,name,display_order) VALUES(?,?,?,?,?)',
      )
      .bind(
        'site-demo',
        'gateway-demo',
        i === 0 ? 'CBB8334C884F' : `CBB8334C884${i}`,
        `Room ${i + 1}`,
        i,
      )
      .run();
});

test('versioned official-value fixture passes shared schema', () => {
  assert.equal(envelopeSchema.safeParse(fixture).success, true);
  assert.equal(observationSchema.safeParse(fixture.records[0]).success, true);
});
test('five-minute default window fits protocol bounds without truncating history', async () => {
  const r = record();
  r.window_start = r.window_end! - 300;
  r.monotonic_end_ms = r.monotonic_start_ms + 300_000;
  assert.equal((await post([r])).status, 200);
  r.record_id = record().record_id;
  r.monotonic_end_ms += 1;
  assert.equal((await post([r])).status, 207);
});
test('five registered sensors reach real D1 history and current readings', async () => {
  const records = Array.from({ length: 5 }, (_, i) => ({
    ...record(),
    sensor_id: i === 0 ? 'CBB8334C884F' : `CBB8334C884${i}`,
  }));
  const response = await post(records);
  assert.equal(response.status, 200);
  assert.deepEqual(
    ((await response.json()) as any).acknowledged,
    records.map((r) => r.record_id),
  );
  assert.equal(await count('observations'), 5);
  assert.equal(await count('latest_readings'), 5);
  assert.equal(await count('evaluation_work'), 5);
  const state = await getCurrent(db, 'site-demo');
  assert.equal(state.sensors.length, 5);
  assert.equal(state.sensors[0].latest!.latest.temperature_c, 24.3);
  assert.equal(state.sensors[0].interval_seconds, 300);
  assert.ok(Math.abs(state.server_time - Math.floor(Date.now() / 1000)) < 3);
});
test('lost acknowledgements and concurrent retry insert one history and work row', async () => {
  const r = record();
  const responses = await Promise.all(
    Array.from({ length: 8 }, () => post([r])),
  );
  for (const response of responses) {
    assert.equal(response.status, 200);
    assert.deepEqual(((await response.json()) as any).acknowledged, [
      r.record_id,
    ]);
  }
  assert.equal(await count('observations'), 1);
  assert.equal(await count('evaluation_work'), 1);
});
test('conflicting immutable ID is rejected and original value survives', async () => {
  const r = record();
  await post([r]);
  const changed = structuredClone(r);
  changed.latest.temperature_c = 10;
  changed.temperature = { count: 1, sum: 10, min: 10, max: 10 };
  const response = await post([changed]);
  assert.equal(response.status, 207);
  assert.deepEqual(((await response.json()) as any).rejected, [
    { record_id: r.record_id, code: 'record_conflict', retryable: false },
  ]);
  assert.equal(
    (await getCurrent(db, 'site-demo')).sensors[0].latest!.latest.temperature_c,
    24.3,
  );
});
test('concurrent conflicting writers commit exactly one immutable body', async () => {
  const first = record();
  const second = structuredClone(first);
  second.latest.rssi_dbm = -40;
  const responses = await Promise.all([post([first]), post([second])]);
  assert.deepEqual(responses.map((r) => r.status).sort(), [200, 207]);
  assert.equal(await count('observations'), 1);
  assert.equal(await count('evaluation_work'), 1);
});
test('backfilled cold window cannot overwrite warm current state', async () => {
  const warm = record();
  const cold = record(-3600);
  cold.latest.temperature_c = -15;
  cold.temperature = { count: 1, sum: -15, min: -15, max: -15 };
  await post([warm]);
  await post([cold]);
  const current = (await getCurrent(db, 'site-demo')).sensors[0].latest!;
  assert.equal(current.record_id, warm.record_id);
  assert.equal(current.latest.temperature_c, 24.3);
  assert.equal(await count('observations'), 2);
});
test('unknown-time observations are durable without becoming live', async () => {
  const unknown = record();
  unknown.clock_quality = 'unknown';
  unknown.window_start =
    unknown.window_end =
    unknown.last_measurement_at =
    unknown.last_packet_at =
      null;
  assert.equal((await post([unknown])).status, 200);
  assert.equal(await count('observations'), 1);
  assert.equal(await count('latest_readings'), 0);
});
test('partial acceptance acknowledges only valid registered records', async () => {
  const valid = record();
  const unregistered = { ...record(), sensor_id: 'AABBCCDDEEFF' };
  const malformed = { ...record(), latest: { temperature_c: 'hot' } };
  const response = await post([unregistered, malformed, valid]);
  assert.equal(response.status, 207);
  const body = (await response.json()) as any;
  assert.deepEqual(body.acknowledged, [valid.record_id]);
  assert.deepEqual(
    body.rejected.map((r: any) => r.code),
    ['sensor_not_registered', 'invalid_record'],
  );
  assert.equal(await count('observations'), 1);
});
test('empty windows cannot carry stale measurements into current state', async () => {
  const r = record();
  r.measurement_count = 0;
  const response = await post([r]);
  assert.equal(
    ((await response.json()) as any).rejected[0].code,
    'invalid_record',
  );
  assert.equal(await count('latest_readings'), 0);
});
test('inconsistent aggregate/current values are rejected', async () => {
  const r = record();
  r.temperature = { count: 1, sum: -10, min: -10, max: -10 };
  assert.equal((await post([r])).status, 207);
  r.latest.temperature_c = -10;
  r.last_packet_at = r.last_measurement_at! - 1;
  assert.equal((await post([r])).status, 207);
});
test('unavailable and questionable values remain null or explicitly flagged', async () => {
  const r = record();
  r.latest.temperature_c = null;
  r.temperature = { count: 0, sum: 0, min: null, max: null };
  r.quality_flags = 1 | 16;
  r.latest.humidity_pct = 110;
  r.humidity = { count: 1, sum: 110, min: 110, max: 110 };
  assert.equal((await post([r])).status, 200);
  const current = (await getCurrent(db, 'site-demo')).sensors[0].latest!;
  assert.equal(current.latest.temperature_c, null);
  assert.equal(current.latest.humidity_pct, 110);
  r.record_id = record().record_id;
  r.quality_flags = 0;
  assert.equal((await post([r])).status, 207);
});
test('expired and far-future windows are explicit terminal rejections', async () => {
  const response = await post([record(-91 * 86400), record(600)]);
  assert.deepEqual(
    ((await response.json()) as any).rejected.map((r: any) => r.code),
    ['expired_record', 'future_record'],
  );
});
test('invalid and revoked tokens cannot authenticate; payload cannot select site or gateway', async () => {
  assert.equal(
    (
      await post(
        [record()],
        {},
        'wrong_token_0123456789012345678901234567890123',
      )
    ).status,
    401,
  );
  assert.equal(
    (await post([record()], { gateway_id: 'other-gateway' })).status,
    403,
  );
  assert.equal((await post([record()], { site_id: 'other-site' })).status, 400);
  await db.prepare('UPDATE gateways SET revoked_at=1').run();
  assert.equal((await post([record()])).status, 401);
  assert.equal(await count('observations'), 0);
});
test('body and record limits fail before persistence', async () => {
  assert.equal(
    (await post(Array.from({ length: 21 }, () => record()))).status,
    400,
  );
  const response = await mf.dispatchFetch('https://gateway.test/v1/ingest', {
    method: 'POST',
    headers: {
      authorization: `Bearer ${token}`,
      'content-type': 'application/json',
    },
    body: JSON.stringify({ padding: 'x'.repeat(65_537) }),
  });
  assert.equal(response.status, 413);
  assert.equal(await count('observations'), 0);
});
test('body limit counts streamed bytes without trusting Content-Length', async () => {
  const stream = new ReadableStream<Uint8Array>({
    start(controller) {
      controller.enqueue(new TextEncoder().encode('{"padding":"'));
      controller.enqueue(new Uint8Array(65_536).fill(97));
      controller.enqueue(new TextEncoder().encode('"}'));
      controller.close();
    },
  });
  const request = new Request('https://gateway.test/v1/ingest', {
    method: 'POST',
    headers: { 'content-type': 'application/json' },
    body: stream,
    duplex: 'half',
  } as RequestInit);
  await assert.rejects(
    readBoundedJson(request, 65_536),
    (error: unknown) => error instanceof HttpError && error.status === 413,
  );
});
test('database rejects cross-site registration and sixth active sensor', async () => {
  await assert.rejects(
    db
      .prepare(
        "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('site-demo','gateway-demo','AABBCCDDEEFF','Sixth')",
      )
      .run(),
    /sensor_limit/,
  );
  await db
    .prepare(
      "INSERT INTO sites(id,name) VALUES('other-site','Other independent cabin')",
    )
    .run();
  await assert.rejects(
    db
      .prepare(
        "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('other-site','gateway-demo','AABBCCDDEEFF','Wrong site')",
      )
      .run(),
    /sensor_site_mismatch/,
  );
});
test('idempotent conflict inserts do not consume another slot at capacity', async () => {
  for (let i = 0; i < 2; i++) {
    await db
      .prepare(
        "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('site-demo','gateway-demo','CBB8334C884F','Ignored duplicate') ON CONFLICT(gateway_id,external_id) DO NOTHING",
      )
      .run();
  }
  assert.equal(await count('sensors'), 5);
});
test('generated registration seed applies twice to actual D1 at capacity', async () => {
  const output = await mkdtemp(join(tmpdir(), 'cabin-seed-test-'));
  try {
    execFileSync(process.execPath, ['tools/seed.mjs', '--output', output], {
      stdio: 'pipe',
    });
    const sql = await readFile(join(output, 'seed.sql'), 'utf8');
    await db.batch(
      [
        'enrollments',
        'enrollment_rate_limits',
        'evaluation_work',
        'latest_readings',
        'observations',
        'sensors',
        'user_roles',
        'gateways',
        'sites',
      ].map((t) => db.prepare(`DELETE FROM ${t}`)),
    );
    const statements = sql
      .split('\n')
      .map((line) => line.trim())
      .filter((line) => line && !line.startsWith('--'));
    for (let i = 0; i < 2; i++)
      await db.batch(statements.map((statement) => db.prepare(statement)));
    assert.equal(await count('sites'), 1);
    assert.equal(await count('gateways'), 1);
    assert.equal(await count('sensors'), 5);
    assert.equal(await count('user_roles'), 2);
  } finally {
    await rm(output, { recursive: true, force: true });
  }
});
test('individually authenticated bridge uploads only its assigned sensors', async () => {
  const bridgeToken = 'synthetic_bridge_token_0123456789012345678901234567890';
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('bridge-demo','site-demo',?)",
    )
    .bind(await sha256(bridgeToken))
    .run();
  await db
    .prepare(
      "UPDATE sensors SET gateway_id='bridge-demo' WHERE external_id='CBB8334C8841'",
    )
    .run();
  const primaryReading = record();
  const bridgeReading = { ...record(), sensor_id: 'CBB8334C8841' };
  const primaryResponse = (await (
    await post([primaryReading, bridgeReading])
  ).json()) as any;
  assert.deepEqual(primaryResponse.acknowledged, [primaryReading.record_id]);
  assert.equal(primaryResponse.rejected[0].code, 'sensor_not_registered');
  const bridgeResponse = (await (
    await post(
      [bridgeReading, primaryReading],
      { gateway_id: 'bridge-demo' },
      bridgeToken,
    )
  ).json()) as any;
  assert.deepEqual(bridgeResponse.acknowledged, [bridgeReading.record_id]);
  assert.equal(bridgeResponse.rejected[0].code, 'sensor_not_registered');
  assert.equal(
    (await post([primaryReading], { gateway_id: 'gateway-demo' }, bridgeToken))
      .status,
    403,
  );
  assert.equal(await count('observations'), 2);
  assert.equal(await count('evaluation_work'), 2);
  const current = await getCurrent(db, 'site-demo');
  assert.equal(current.gateways.length, 2);
  assert.equal(
    current.sensors.filter((sensor) => sensor.latest !== null).length,
    2,
  );
});
test('a site sensor cannot be independently registered to a second bridge', async () => {
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('bridge-demo','site-demo',?)",
    )
    .bind(await sha256('another_independent_bridge_token_01234567890123456789'))
    .run();
  for (const suffix of ['', ' ON CONFLICT DO NOTHING']) {
    await assert.rejects(
      db
        .prepare(
          "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('site-demo','bridge-demo','CBB8334C884F','Overlapping collector')" +
            suffix,
        )
        .run(),
      /sensor_already_assigned/,
    );
  }
  assert.equal(await count('sensors'), 5);
});
test('owner assignment changes preserve site identity and enforce active capacity', async () => {
  await db
    .prepare(
      "INSERT INTO sensors(site_id,gateway_id,external_id,name,enabled) VALUES('site-demo','gateway-demo','AABBCCDDEEFF','Inactive reserve',0)",
    )
    .run();
  await assert.rejects(
    db
      .prepare("UPDATE sensors SET enabled=1 WHERE external_id='AABBCCDDEEFF'")
      .run(),
    /sensor_limit/,
  );
  await db
    .prepare("UPDATE sensors SET enabled=0 WHERE external_id='CBB8334C8841'")
    .run();
  await db
    .prepare("UPDATE sensors SET enabled=1 WHERE external_id='AABBCCDDEEFF'")
    .run();
  await db
    .prepare(
      "INSERT INTO sites(id,name) VALUES('other-site','Other independent cabin')",
    )
    .run();
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('other-gateway','other-site',?)",
    )
    .bind(
      await sha256('another_independent_gateway_token_01234567890123456789'),
    )
    .run();
  await assert.rejects(
    db
      .prepare(
        "UPDATE sensors SET gateway_id='other-gateway' WHERE external_id='CBB8334C884F'",
      )
      .run(),
    /sensor_site_mismatch/,
  );
  await assert.rejects(
    db
      .prepare(
        "UPDATE sensors SET site_id='other-site',gateway_id='other-gateway' WHERE external_id='CBB8334C884F'",
      )
      .run(),
    /sensor_identity_immutable/,
  );
  await assert.rejects(
    db
      .prepare(
        "UPDATE sensors SET external_id='AABBCCDDEE00' WHERE external_id='CBB8334C884F'",
      )
      .run(),
    /sensor_identity_immutable/,
  );
});
test('failure in derived write rolls history back and never acknowledges', async () => {
  await db
    .prepare(
      "CREATE TRIGGER injected_failure BEFORE INSERT ON evaluation_work BEGIN SELECT RAISE(ABORT,'injected_failure'); END",
    )
    .run();
  try {
    const response = await post([record()]);
    const body = (await response.json()) as any;
    assert.deepEqual(body.acknowledged, []);
    assert.equal(body.rejected[0].code, 'storage_unavailable');
    assert.equal(body.rejected[0].retryable, true);
    assert.equal(await count('observations'), 0);
    assert.equal(await count('latest_readings'), 0);
  } finally {
    await db.prepare('DROP TRIGGER injected_failure').run();
  }
});
test('quota errors are distinct from generic storage failure', async () => {
  await db
    .prepare(
      "CREATE TRIGGER injected_quota BEFORE INSERT ON evaluation_work BEGIN SELECT RAISE(ABORT,'SQLITE_FULL simulated quota exhaustion'); END",
    )
    .run();
  try {
    const body = (await (await post([record()])).json()) as any;
    assert.deepEqual(body.acknowledged, []);
    assert.equal(body.rejected[0].code, 'quota_exhausted');
    assert.equal(body.rejected[0].retryable, true);
  } finally {
    await db.prepare('DROP TRIGGER injected_quota').run();
  }
});

const issuer = 'https://test-team.cloudflareaccess.com';
async function jwt(
  options: {
    issuer?: string;
    audience?: string;
    expiry?: number;
    key?: CryptoKey;
  } = {},
) {
  return new SignJWT({ email: 'Viewer@Example.test' })
    .setProtectedHeader({ alg: 'RS256', kid: 'test-key' })
    .setSubject('test-user')
    .setIssuedAt()
    .setIssuer(options.issuer ?? issuer)
    .setAudience(options.audience ?? 'test-audience')
    .setExpirationTime(options.expiry ?? Math.floor(Date.now() / 1000) + 60)
    .sign(options.key ?? keys.privateKey);
}
test('Access signature, issuer, audience, expiry and email are cryptographically checked', async () => {
  assert.equal(
    await verifyAccessToken(await jwt(), issuer, 'test-audience', jwks),
    'viewer@example.test',
  );
  for (const bad of [
    await jwt({ issuer: 'https://attacker.test' }),
    await jwt({ audience: 'other-app' }),
    await jwt({ expiry: 1 }),
    (await jwt()).slice(0, -5) + 'abcde',
  ]) {
    await assert.rejects(
      verifyAccessToken(bad, issuer, 'test-audience', jwks),
      (error: unknown) => error instanceof HttpError && error.status === 401,
    );
  }
});
test('forged email headers and alternate hostnames cannot bypass Access', async () => {
  const env = {
    DB: db,
    ACCESS_ISSUER: issuer,
    ACCESS_AUD: 'test-audience',
    DASHBOARD_HOSTNAME: 'localhost',
    SITE_ID: 'site-demo',
  };
  await assert.rejects(
    authenticateHuman(
      new Request('https://localhost/api/current', {
        headers: { 'Cf-Access-Authenticated-User-Email': 'owner@example.test' },
      }),
      env,
    ),
    (error: unknown) => error instanceof HttpError && error.status === 401,
  );
  await assert.rejects(
    authenticateHuman(new Request('https://preview.test/api/current'), env),
    (error: unknown) => error instanceof HttpError && error.status === 403,
  );
});
test('viewer cannot mutate; admin requires same-origin mutation intent', () => {
  const request = new Request('https://localhost/api/sensors/1', {
    method: 'PATCH',
    headers: { Origin: 'https://localhost', 'X-Cabin-Request': '1' },
  });
  assert.throws(
    () =>
      requireAdministrator(request, {
        siteId: 'site-demo',
        email: 'viewer@example.test',
        role: 'viewer',
      }),
    (error: unknown) => error instanceof HttpError && error.status === 403,
  );
  assert.doesNotThrow(() =>
    requireAdministrator(request, {
      siteId: 'site-demo',
      email: 'owner@example.test',
      role: 'admin',
    }),
  );
  assert.throws(() =>
    requireAdministrator(
      new Request(request, {
        headers: { Origin: 'https://attacker.test', 'X-Cabin-Request': '1' },
      }),
      { siteId: 'site-demo', email: 'owner@example.test', role: 'admin' },
    ),
  );
});
test('production configuration routes enforce verified admin, origin and site scope', async () => {
  const dashboard = await mf.getWorker('dashboard');
  const signed = await jwt();
  const headers = { 'Cf-Access-Jwt-Assertion': signed };
  const path = 'https://localhost/api/gateways/gateway-demo/configuration';
  assert.equal((await dashboard.fetch(path, { headers })).status, 403);
  assert.equal(
    (
      await dashboard.fetch(path, {
        method: 'PATCH',
        headers: { ...headers, 'Content-Type': 'application/json' },
        body: '{}',
      })
    ).status,
    403,
  );
  await db
    .prepare(
      "UPDATE user_roles SET role='admin' WHERE email='viewer@example.test'",
    )
    .run();
  const original = await dashboard.fetch(path, { headers });
  assert.equal(original.status, 200);
  const configuration = (await original.json()) as any;
  const body = JSON.stringify({
    expected_version: configuration.version,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: configuration.sensors.map((s: any, index: number) => ({
      ...s,
      name: `Configured ${index + 1}`,
    })),
  });
  const mutationHeaders = {
    ...headers,
    'Content-Type': 'application/json',
    'X-Cabin-Request': '1',
  };
  assert.equal(
    (
      await dashboard.fetch(path, {
        method: 'PATCH',
        headers: mutationHeaders,
        body,
      })
    ).status,
    403,
  );
  assert.equal(
    (
      await dashboard.fetch(path, {
        method: 'PATCH',
        headers: { ...mutationHeaders, Origin: 'https://attacker.test' },
        body,
      })
    ).status,
    403,
  );
  const allowed = await dashboard.fetch(path, {
    method: 'PATCH',
    headers: { ...mutationHeaders, Origin: 'https://localhost' },
    body,
  });
  assert.equal(allowed.status, 200, await allowed.clone().text());
  assert.equal(allowed.headers.get('Cache-Control'), 'private, no-store');
  assert.equal(((await allowed.json()) as any).sensors[0].name, 'Configured 1');
  assert.equal(
    (
      await dashboard.fetch(path, {
        method: 'PATCH',
        headers: { ...mutationHeaders, Origin: 'https://localhost' },
        body,
      })
    ).status,
    409,
  );
  await db
    .prepare("INSERT INTO sites(id,name) VALUES('other-site','Other site')")
    .run();
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('other-gateway','other-site',?)",
    )
    .bind(await sha256('other-gateway-secret'))
    .run();
  assert.equal(
    (
      await dashboard.fetch(
        'https://localhost/api/gateways/other-gateway/configuration',
        { headers },
      )
    ).status,
    404,
  );
  assert.equal(
    (
      await dashboard.fetch(
        'https://localhost/api/gateways/other-gateway/configuration',
        {
          method: 'PATCH',
          headers: { ...mutationHeaders, Origin: 'https://localhost' },
          body,
        },
      )
    ).status,
    409,
  );
});
test('production dashboard protects direct API and static URLs before serving assets', async () => {
  const dashboard = await mf.getWorker('dashboard');
  for (const path of [
    '/api/current',
    '/api/history',
    '/api/family',
    '/',
    '/assets/private.svg',
    '/manifest.webmanifest',
    '/icons/app-192.png',
  ]) {
    const response = await dashboard.fetch(`https://localhost${path}`);
    assert.equal(response.status, 401);
    assert.equal(response.headers.get('Cache-Control'), 'private, no-store');
    const spoof = await dashboard.fetch(`https://localhost${path}`, {
      headers: { 'Cf-Access-Authenticated-User-Email': 'viewer@example.test' },
    });
    assert.equal(spoof.status, 401);
  }
  const signed = await jwt();
  const headers = { 'Cf-Access-Jwt-Assertion': signed };
  assert.equal(
    (await dashboard.fetch('https://localhost/api/current', { headers }))
      .status,
    200,
  );
  assert.equal(
    (await dashboard.fetch('https://localhost/', { headers })).status,
    200,
  );
  const me = (await (
    await dashboard.fetch('https://localhost/api/me', { headers })
  ).json()) as any;
  assert.equal(me.role, 'viewer');
  const mutation = await dashboard.fetch('https://localhost/api/sensors/1', {
    method: 'PATCH',
    headers: { ...headers, 'X-Cabin-Request': '1' },
    body: '{}',
  });
  assert.equal(mutation.status, 405, await mutation.text()); // No legacy sensor-mutation route; owner edits use versioned gateway configuration.
  assert.equal(
    (await dashboard.fetch('https://preview.dashboard.test/', { headers }))
      .status,
    403,
  );
  assert.equal(
    (
      await dashboard.fetch('https://localhost/api/current', {
        headers: {
          'Cf-Access-Jwt-Assertion': await jwt({ audience: 'another-app' }),
        },
      })
    ).status,
    401,
  );
  await db.prepare('DELETE FROM user_roles').run();
  assert.equal(
    (await dashboard.fetch('https://localhost/', { headers })).status,
    403,
  );
});
test('missing or non-Access trusted issuer configuration fails closed', async () => {
  const base = {
    DB: db,
    ACCESS_ISSUER: issuer,
    ACCESS_AUD: 'test-audience',
    DASHBOARD_HOSTNAME: 'localhost',
    SITE_ID: 'site-demo',
  };
  for (const env of [
    { ...base, ACCESS_AUD: '' },
    { ...base, ACCESS_ISSUER: 'https://attacker.test' },
  ]) {
    await assert.rejects(
      authenticateHuman(new Request('https://localhost/'), env),
      (error: unknown) => error instanceof HttpError && error.status === 503,
    );
  }
});

test('history preserves weighted means and extremes, excludes unknown time and enforces bounds/site', async () => {
  const base = Math.floor((Date.now() / 1000 - 7200) / 300) * 300;
  const make = (
    offset: number,
    count: number,
    sum: number,
    min: number,
    max: number,
  ) => ({
    ...record(),
    window_start: base + offset - 60,
    window_end: base + offset,
    last_measurement_at: base + offset - 2,
    last_packet_at: base + offset - 1,
    measurement_count: count,
    temperature: { count, sum, min, max },
    humidity: { count: 1, sum: 40, min: 40, max: 40 },
    latest: {
      ...fixture.records[0].latest,
      temperature_c: max,
      humidity_pct: 40,
    },
  });
  const r1 = make(60, 2, 40, 10, 30),
    r2 = make(120, 1, 40, 40, 40),
    r3 = make(960, 1, -5, -5, -5);
  assert.equal((await post([r1, r2, r3])).status, 200);
  const unknown = {
    ...make(1200, 1, 9, 9, 9),
    clock_quality: 'unknown',
    window_start: null,
    window_end: null,
    last_measurement_at: null,
    last_packet_at: null,
  };
  assert.equal((await post([unknown])).status, 200);
  const id = (await db
    .prepare("SELECT id FROM sensors WHERE external_id='CBB8334C884F'")
    .first<{ id: number }>())!.id;
  const url = new URL(
    `https://localhost/api/history?sensor=${id}&from=${base}&to=${base + 1800}`,
  );
  const result = await getHistory(db, 'site-demo', url);
  assert.equal(result.bucket_seconds, 300);
  assert.equal(result.points.length, 2);
  assert.equal(result.points[0].temperature, 80 / 3);
  assert.equal(result.points[0].temperature_min, 10);
  assert.equal(result.points[0].temperature_max, 40);
  assert.equal(result.points[1].at - result.points[0].at, 900);
  assert.equal(result.first_available_at, base + 58);
  await assert.rejects(
    () => getHistory(db, 'another-site', url),
    (e: unknown) => e instanceof HttpError && e.status === 404,
  );
  for (const query of [
    `sensor=${id}&from=${base}&to=${base}`,
    `sensor=${id}&from=${base}&to=${base + 367 * 86400}`,
    `sensor=${id}&from=0&to=${base}`,
    `sensor=${id}&from=${base}&from=${base}&to=${base + 100}`,
    `sensor=1 OR 1=1&from=${base}&to=${base + 100}`,
    `sensor=${id}&from=${base}&to=${base + 100}&resolution=week`,
    `sensor=${id}&from=${base}&to=${base + 100}&resolution=day&resolution=day`,
  ])
    await assert.rejects(
      () =>
        getHistory(
          db,
          'site-demo',
          new URL('https://localhost/api/history?' + query),
        ),
      (e: unknown) => e instanceof HttpError && e.status === 400,
    );
  const dashboard = await mf.getWorker('dashboard');
  assert.equal(
    (
      await dashboard.fetch(url, {
        headers: { 'Cf-Access-Jwt-Assertion': await jwt() },
      })
    ).status,
    200,
  );
});

test('detail history aligns collection windows despite sample jitter and retains actual observation times and metric gaps', async () => {
  const base = Math.floor((Date.now() / 1000 - 3600) / 300) * 300;
  const windows = [
    [-295, 5, 4],
    [5, 305, 299],
    [305, 605, 604],
    [800, 1000, 999],
  ].map(([start, end, observed]) => ({
    ...record(),
    window_start: base + start,
    window_end: base + end,
    last_measurement_at: base + observed,
    last_packet_at: base + observed,
    monotonic_start_ms: (start + 300) * 1000,
    monotonic_end_ms: (end + 300) * 1000,
  }));
  // The second window contains temperature but no humidity. Its coverage must
  // not fill a humidity outage just because both metrics share an observation.
  windows[1].humidity = { count: 0, sum: 0, min: null, max: null };
  windows[1].latest.humidity_pct = null;
  windows[1].quality_flags |= 2;
  windows.forEach((r) => observationSchema.parse(r));
  const response = await post(windows);
  assert.equal(response.status, 200);
  assert.equal(((await response.json()) as any).acknowledged.length, 4);
  const id = (await getCurrent(db, 'site-demo')).sensors[0].id;
  const history = await getHistory(
    db,
    'site-demo',
    new URL(
      `https://localhost/api/history?sensor=${id}&from=${base - 300}&to=${base + 1200}`,
    ),
  );
  assert.deepEqual(
    history.points.map((p) => p.at),
    [base, base + 300, base + 600, base + 900],
  );
  assert.deepEqual(
    history.points.map((p) => [
      p.temperature_window_start,
      p.temperature_window_end,
    ]),
    [
      [base - 295, base + 5],
      [base + 5, base + 305],
      [base + 305, base + 605],
      [base + 800, base + 1000],
    ],
  );
  assert.deepEqual(
    history.points.map((p) => [p.humidity_window_start, p.humidity_window_end]),
    [
      [base - 295, base + 5],
      [null, null],
      [base + 305, base + 605],
      [base + 800, base + 1000],
    ],
  );
  assert.deepEqual(
    history.points.map((p) => p.temperature_observed_at),
    windows.map((r) => r.last_measurement_at),
  );
  assert.deepEqual(
    history.points.map((p) => p.humidity_observed_at),
    [base + 4, null, base + 604, base + 999],
  );
  assert.equal(history.points[1].humidity, null);
  assert.equal(history.points[0].samples, windows[0].measurement_count);
  assert.equal(
    history.points[0].temperature,
    windows[0].temperature.sum / windows[0].temperature.count,
  );
  assert.equal(history.points[0].temperature_min, windows[0].temperature.min);
  assert.equal(history.points[0].temperature_max, windows[0].temperature.max);
  assert.equal(
    history.points[0].humidity,
    windows[0].humidity.sum / windows[0].humidity.count,
  );

  // A second sensor's last sample is across the five-minute boundary, but it
  // belongs to exactly the same collection window and comparison interval.
  const second = (await getCurrent(db, 'site-demo')).sensors[1];
  const paired = {
    ...windows[1],
    record_id: record().record_id,
    sensor_id: second.external_id,
    last_measurement_at: base + 303,
    last_packet_at: base + 304,
  };
  assert.equal((await post([paired])).status, 200);
  const other = await getHistory(
    db,
    'site-demo',
    new URL(
      `https://localhost/api/history?sensor=${second.id}&from=${base - 300}&to=${base + 1200}`,
    ),
  );
  assert.equal(other.points[0].at, history.points[1].at);
  assert.equal(other.points[0].temperature_observed_at, base + 303);

  // The bucket key may equal the exclusive upper bound even though its actual
  // last observation is inside the range. Keep and plot that observation.
  const edge = await getHistory(
    db,
    'site-demo',
    new URL(
      `https://localhost/api/history?sensor=${id}&from=${base}&to=${base + 300}`,
    ),
  );
  assert.equal(edge.points.length, 2);
  assert.equal(edge.points[1].at, edge.to);
  assert.equal(edge.points[1].temperature_observed_at, base + 299);
});

test('family sharing defaults off, is admin/CSRF controlled, exposes only reads, and revokes immediately', async () => {
  const family = await mf.getWorker('family'),
    dashboard = await mf.getWorker('dashboard');
  assert.equal(await familyEnabled(db, 'site-demo'), false);
  assert.equal(
    (await family.fetch('https://family.test/api/current')).status,
    403,
  );
  const headers = { 'Cf-Access-Jwt-Assertion': await jwt() };
  const mutate = (h: Record<string, string>, body: unknown) =>
    dashboard.fetch('https://localhost/api/family', {
      method: 'PATCH',
      headers: { ...headers, 'Content-Type': 'application/json', ...h },
      body: JSON.stringify(body),
    });
  assert.equal(
    (
      await mutate(
        { Origin: 'https://localhost', 'X-Cabin-Request': '1' },
        { enabled: true },
      )
    ).status,
    403,
  );
  await db.prepare("UPDATE user_roles SET role='admin'").run();
  assert.equal((await mutate({}, { enabled: true })).status, 403);
  assert.equal(
    (
      await mutate(
        { Origin: 'https://attacker.test', 'X-Cabin-Request': '1' },
        { enabled: true },
      )
    ).status,
    403,
  );
  const admin = { Origin: 'https://localhost', 'X-Cabin-Request': '1' };
  assert.equal(
    (await mutate(admin, { enabled: true, site_id: 'other' })).status,
    400,
  );
  assert.equal((await mutate(admin, { enabled: true })).status, 200);
  const response = await family.fetch('https://family.test/api/current');
  assert.equal(response.status, 200);
  assert.equal(response.headers.get('Cache-Control'), 'private, no-store');
  assert.equal(response.headers.get('X-Robots-Tag'), 'noindex, nofollow');
  const data = (await response.json()) as any;
  assert.deepEqual(data.gateways, []);
  assert.deepEqual(data.site, {
    name: 'Mökin olosuhteet',
    timezone: 'Europe/Helsinki',
  });
  assert.ok(!JSON.stringify(data).includes('Synthetic cabin'));
  assert.equal(
    (await getCurrent(db, 'site-demo')).site.name,
    'Synthetic cabin',
  );
  assert.equal(data.sensors.length, 5);
  assert.ok(!JSON.stringify(data).includes('CBB8334C884F'));
  assert.equal((await family.fetch('https://family.test/api/me')).status, 200);
  const now = Math.floor(Date.now() / 1000);
  assert.equal(
    (
      await family.fetch(
        `https://family.test/api/history?sensor=${data.sensors[0].id}&from=${now - 86400}&to=${now}`,
      )
    ).status,
    200,
  );
  for (const path of [
    '/api/gateways/gateway-demo/configuration',
    '/api/gateways/gateway-demo/discovery',
    '/api/family',
    '/v1/ingest',
  ]) {
    assert.equal(
      (await family.fetch('https://family.test' + path)).status,
      404,
    );
    assert.equal(
      (
        await family.fetch('https://family.test' + path, {
          method: 'POST',
          body: '{}',
        })
      ).status,
      405,
    );
  }
  assert.equal((await family.fetch('https://wrong.test/')).status, 403);
  assert.equal((await mutate(admin, { enabled: false })).status, 200);
  for (const path of [
    '/',
    '/api/current',
    '/api/history',
    '/assets/app.js',
    '/manifest.webmanifest',
    '/icons/app-192.png',
  ])
    assert.equal(
      (await family.fetch('https://family.test' + path)).status,
      403,
    );
});

test('durable hour/day summaries preserve weighted extremes, retries, late data and missing fields', async () => {
  const base = Math.floor((Date.now() / 1000 - 7200) / 3600) * 3600;
  const make = (
    offset: number,
    count: number,
    sum: number,
    min: number,
    max: number,
  ) => ({
    ...record(),
    window_start: base + offset - 60,
    window_end: base + offset,
    last_measurement_at: base + offset - 2,
    last_packet_at: base + offset - 1,
    measurement_count: count,
    temperature: { count, sum, min, max },
    humidity: { count: 1, sum: 40, min: 40, max: 40 },
    latest: {
      ...fixture.records[0].latest,
      temperature_c: max,
      humidity_pct: 40,
    },
  });
  const newer = make(120, 1, 40, 40, 40),
    older = make(60, 2, 40, 10, 30);
  const retries = await Promise.all(
    Array.from({ length: 5 }, () => post([newer])),
  );
  for (const response of retries) assert.equal(response.status, 200);
  assert.equal((await post([older])).status, 200);
  const missing = {
    ...make(180, 1, 0, 0, 0),
    temperature: { count: 0, sum: 0, min: null, max: null },
    latest: {
      ...fixture.records[0].latest,
      temperature_c: null,
      humidity_pct: 40,
    },
    quality_flags: 1,
  };
  assert.equal((await post([missing])).status, 200);
  const rows = await db
    .prepare('SELECT * FROM history_rollups ORDER BY period')
    .all<any>();
  assert.equal(rows.results.length, 2);
  for (const r of rows.results) {
    assert.equal(r.temperature_count, 3);
    assert.equal(r.temperature_sum, 80);
    assert.equal(r.temperature_min, 10);
    assert.equal(r.temperature_max, 40);
    assert.equal(r.humidity_count, 3);
    assert.equal(r.samples, 4);
    assert.equal(r.first_observed_at, base + 58);
    assert.equal(r.last_observed_at, base + 178);
  }
  assert.equal(
    rows.results[0].bucket_at,
    calendarDay(base, 'Europe/Helsinki').start,
  );
  assert.equal(rows.results[1].bucket_at, base);
  const id = rows.results[0].sensor_id;
  const now = Math.floor(Date.now() / 1000);
  // Prove summaries are independent stored rows, not queries over raw history.
  await db.batch(
    ['evaluation_work', 'latest_readings', 'observations'].map((t) =>
      db.prepare(`DELETE FROM ${t}`),
    ),
  );
  for (const [days, resolution, option] of [
    [30, 'hour', ''],
    [30, 'day', '&resolution=day'],
    [365, 'day', ''],
  ] as const) {
    const result = await getHistory(
      db,
      'site-demo',
      new URL(
        `https://localhost/api/history?sensor=${id}&from=${now - days * 86400}&to=${now}${option}`,
      ),
    );
    assert.equal(result.resolution, resolution);
    assert.equal(result.points.length, 1);
    assert.equal(result.points[0].temperature, 80 / 3);
    assert.equal(result.points[0].temperature_min, 10);
    assert.equal(result.points[0].temperature_max, 40);
    assert.equal(result.first_available_at, base + 58);
    assert.ok(result.points[0].until > result.points[0].at);
  }
});

test('legacy backfill is repeatable, handles local midnight/DST and skips already aggregated records', async () => {
  const id = (await db
    .prepare("SELECT id FROM sensors WHERE external_id='CBB8334C884F'")
    .first<{ id: number }>())!.id;
  // Finland changes from UTC+2 to UTC+3 on 29 March 2026.
  const instants = [
    '2026-03-28T21:59:58Z',
    '2026-03-28T22:00:58Z',
    '2026-03-29T20:59:58Z',
    '2026-03-29T21:00:58Z',
  ].map((v) => Date.parse(v) / 1000);
  for (const at of instants) {
    const r = record();
    r.window_start = at - 58;
    r.window_end = at + 2;
    r.last_measurement_at = at;
    r.last_packet_at = at + 1;
    const payload = JSON.stringify(r);
    await db
      .prepare(
        `INSERT INTO observations(gateway_id,record_id,sensor_id,content_hash,observed_at,received_at,clock_quality,measurement_count,payload)
      VALUES('gateway-demo',?,?,?, ?,?,'synchronized',?,?)`,
      )
      .bind(
        r.record_id,
        id,
        await sha256(payload),
        at,
        at + 30,
        r.measurement_count,
        payload,
      )
      .run();
  }
  assert.equal(await count('history_rollups'), 0);
  const statements = historyBackfill([
    {
      sensor_id: id,
      timezone: 'Europe/Helsinki',
      first_at: instants[0],
      last_at: instants.at(-1)!,
    },
  ]);
  assert.equal(statements.length, 3);
  for (const sql of statements) await db.prepare(sql).run();
  const before = await db
    .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
    .all<any>();
  for (const sql of statements) await db.prepare(sql).run();
  assert.deepEqual(
    (
      await db
        .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
        .all()
    ).results,
    before.results,
  );
  const days = before.results.filter((r) => r.period === 'day');
  assert.equal(days.length, 3);
  assert.equal(days[1].bucket_end - days[1].bucket_at, 23 * 3600);
  assert.equal(
    days[1].temperature_count,
    2 * fixture.records[0].temperature.count,
  );
  assert.equal(days[1].temperature_min, fixture.records[0].temperature.min);
  assert.equal(days[1].temperature_max, fixture.records[0].temperature.max);
});

test('autumn repeated hours retain separate hourly extrema and one 25-hour daily summary', async () => {
  const first = Date.parse('2026-10-25T00:30:00Z') / 1000;
  const second = Date.parse('2026-10-25T01:30:00Z') / 1000;
  const records = [first, second].map((at, index) => {
    const r = record();
    r.window_start = at - 60;
    r.window_end = at;
    r.last_measurement_at = at - 2;
    r.last_packet_at = at - 1;
    const value = index === 0 ? -5 : 10;
    r.temperature = { count: 1, sum: value, min: value, max: value };
    r.latest.temperature_c = value;
    return r;
  });
  const request = () =>
    new Request('https://gateway.test/v1/ingest', {
      method: 'POST',
      headers: {
        authorization: `Bearer ${token}`,
        'content-type': 'application/json',
      },
      body: JSON.stringify({ ...fixture, records }),
    });
  for (let attempt = 0; attempt < 2; attempt++) {
    const result = await ingest(request(), { DB: db }, second + 30);
    const body = (await result.json()) as {
      acknowledged: string[];
      rejected: unknown[];
    };
    assert.equal(body.acknowledged.length, 2);
    assert.deepEqual(body.rejected, []);
  }
  const rows = (
    await db
      .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
      .all<any>()
  ).results;
  const hours = rows.filter((r) => r.period === 'hour');
  const days = rows.filter((r) => r.period === 'day');
  assert.equal(hours.length, 2);
  assert.equal(hours[1].bucket_at - hours[0].bucket_at, 3600);
  assert.deepEqual(
    hours.map((r) => r.temperature_min),
    [-5, 10],
  );
  assert.equal(days.length, 1);
  assert.equal(days[0].bucket_end - days[0].bucket_at, 25 * 3600);
  assert.equal(days[0].temperature_min, -5);
  assert.equal(days[0].temperature_max, 10);
  assert.equal(days[0].temperature_count, 2);
  assert.equal(days[0].temperature_sum, 5);
  const current = await getCurrent(db, 'site-demo');
  const sensor = current.sensors.find(
    (s) => s.latest?.record_id === records[1].record_id,
  )!;
  assert.equal(sensor.latest!.last_measurement_at, second - 2);
  assert.equal(sensor.latest!.latest.temperature_c, 10);
});

test('a failing daily summary rolls back the hourly summary and original observation before acknowledgement', async () => {
  await db
    .prepare(
      "CREATE TRIGGER fail_daily BEFORE INSERT ON history_rollups WHEN NEW.period='day' BEGIN SELECT RAISE(ABORT,'injected_daily_failure'); END",
    )
    .run();
  try {
    const response = await post([record()]);
    const body = (await response.json()) as any;
    assert.deepEqual(body.acknowledged, []);
    assert.equal(body.rejected[0].retryable, true);
    for (const table of [
      'observations',
      'history_rollups',
      'latest_readings',
      'evaluation_work',
    ])
      assert.equal(await count(table), 0);
  } finally {
    await db.prepare('DROP TRIGGER fail_daily').run();
  }
});

test('cleanup retains exact summaries/current state, deduplicates replay and still accepts new late windows', async () => {
  const old = record(-40 * 86400),
    current = record();
  assert.equal((await post([old, current])).status, 200);
  const before = (
    await db
      .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
      .all()
  ).results;
  const currentBefore = (await getCurrent(db, 'site-demo')).sensors[0].latest;
  const preview = await storageStatus(db, 'site-demo');
  assert.equal(preview.removable_details, 1);
  assert.equal(preview.blocked_details, 0);
  assert.ok(preview.removable_payload_bytes > 0);
  assert.equal((await cleanupStorage(db, 'site-demo')).details, 1);
  assert.equal(await count('observations'), 1);
  assert.equal(await count('evaluation_work'), 1);
  assert.equal(await count('observation_receipts'), 1);
  assert.deepEqual(
    (
      await db
        .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
        .all()
    ).results,
    before,
  );
  assert.deepEqual(
    (await getCurrent(db, 'site-demo')).sensors[0].latest,
    currentBefore,
  );
  for (const response of await Promise.all(
    Array.from({ length: 4 }, () => post([old])),
  ))
    assert.equal(response.status, 200);
  assert.equal(await count('observations'), 1);
  assert.deepEqual(
    (
      await db
        .prepare('SELECT * FROM history_rollups ORDER BY period,bucket_at')
        .all()
    ).results,
    before,
  );
  const conflicting = await post([
    { ...old, quality_flags: old.quality_flags + 1 },
  ]);
  assert.equal(
    ((await conflicting.json()) as any).rejected[0].code,
    'record_conflict',
  );
  const late = { ...old, record_id: record().record_id };
  assert.equal((await post([late])).status, 200);
  const id =
    preview.detail_rows && (await getCurrent(db, 'site-demo')).sensors[0].id;
  const at = old.last_measurement_at!;
  const history = await getHistory(
    db,
    'site-demo',
    new URL(
      `https://localhost/api/history?sensor=${id}&from=${at - 3600}&to=${at + 3600}`,
    ),
  );
  assert.equal(history.resolution, 'hour');
  assert.equal(history.points[0].samples, old.measurement_count * 2);
  assert.equal(history.points[0].temperature_min, old.temperature.min);
  assert.equal(history.points[0].humidity_max, old.humidity.max);
  assert.equal((await cleanupStorage(db, 'site-demo')).details, 1);
  assert.equal((await cleanupStorage(db, 'site-demo')).details, 0);
  assert.equal(await count('observation_receipts'), 2);
});

test('missing summary blocks deletion and a storage failure rolls back receipts, work, payload and cutoff', async () => {
  const old = record(-40 * 86400);
  await post([old, record()]);
  const saved = (await db
    .prepare(
      "SELECT * FROM history_rollups WHERE period='day' ORDER BY bucket_at LIMIT 1",
    )
    .first())!;
  await db
    .prepare("DELETE FROM history_rollups WHERE period='day' AND bucket_at=?")
    .bind(saved.bucket_at)
    .run();
  assert.equal((await storageStatus(db, 'site-demo')).blocked_details, 1);
  assert.equal((await cleanupStorage(db, 'site-demo')).details, 0);
  assert.equal(await count('observations'), 2);
  assert.equal(await count('observation_receipts'), 0);
  const columns = Object.keys(saved);
  await db
    .prepare(
      `INSERT INTO history_rollups(${columns.join(',')}) VALUES(${columns.map(() => '?').join(',')})`,
    )
    .bind(...Object.values(saved))
    .run();
  const cleanupNow = Math.floor(Date.now() / 1000);
  const policyBefore = await retentionPolicy(db, 'site-demo', cleanupNow);
  await db
    .prepare(
      "CREATE TRIGGER fail_retirement AFTER DELETE ON observations BEGIN SELECT RAISE(ABORT,'injected_retirement_failure'); END",
    )
    .run();
  try {
    await assert.rejects(
      cleanupStorage(db, 'site-demo', 1, cleanupNow),
      /injected_retirement_failure/,
    );
    assert.equal(await count('observations'), 2);
    assert.equal(await count('evaluation_work'), 2);
    assert.equal(await count('observation_receipts'), 0);
    assert.equal(
      (await retentionPolicy(db, 'site-demo', cleanupNow)).detailBefore,
      policyBefore.detailBefore,
    );
  } finally {
    await db.prepare('DROP TRIGGER fail_retirement').run();
  }
  assert.equal((await cleanupStorage(db, 'site-demo')).details, 1);
});

test('bounded cleanup resumes after interruption, pins old current values and ages unknown diagnostics by receipt', async () => {
  const old = record(-40 * 86400);
  // Bulk insert through the actual aggregation triggers; avoid hundreds of HTTP requests.
  await post([old]);
  const source = (await db.prepare('SELECT * FROM observations').first())!;
  const columns = Object.keys(source);
  for (let offset = 0; offset < RETENTION.batchSize + 3; offset += 20) {
    await db.batch(
      Array.from(
        { length: Math.min(20, RETENTION.batchSize + 3 - offset) },
        () => {
          const row = { ...source, record_id: record().record_id };
          return db
            .prepare(
              `INSERT INTO observations(${columns.join(',')}) VALUES(${columns.map(() => '?').join(',')})`,
            )
            .bind(...columns.map((c) => row[c as keyof typeof row]));
        },
      ),
    );
  }
  const unknown = record();
  unknown.clock_quality = 'unknown';
  unknown.window_start =
    unknown.window_end =
    unknown.last_measurement_at =
    unknown.last_packet_at =
      null;
  await post([unknown]);
  await db
    .prepare('UPDATE observations SET received_at=? WHERE record_id=?')
    .bind(Math.floor(Date.now() / 1000) - 40 * 86400, unknown.record_id)
    .run();
  const preview = await storageStatus(db, 'site-demo');
  assert.equal(preview.protected_current, 1);
  assert.equal(preview.removable_details, RETENTION.batchSize + 4);
  assert.equal(
    (await cleanupStorage(db, 'site-demo')).details,
    RETENTION.batchSize,
  );
  assert.equal((await storageStatus(db, 'site-demo')).removable_details, 4);
  await scheduledCleanup(db);
  assert.equal(await count('observations'), 1);
  assert.equal(await count('latest_readings'), 1);
  assert.equal((await storageStatus(db, 'site-demo')).removable_details, 0);
  assert.equal((await post([unknown])).status, 200);
  assert.equal(await count('observations'), 1);
  assert.equal((await retentionPolicy(db, 'site-demo')).detailDays, 30);
  await db.prepare('UPDATE gateways SET interval_seconds=60').run();
  assert.equal((await retentionPolicy(db, 'site-demo')).detailDays, 7);
});

test('cleanup bounds the outer deletes by expiry even when all stored keys are still live', async () => {
  const now = Math.floor(Date.now() / 1000);
  const sensor = (await getCurrent(db, 'site-demo')).sensors[0].id;
  const series = `WITH RECURSIVE n(i) AS (
    SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<2048)`;
  await db.batch([
    db
      .prepare(
        `${series} INSERT INTO observation_receipts
         SELECT 'gateway-demo',printf('%032x',i),'synthetic',?+i FROM n`,
      )
      .bind(now),
    ...['hour', 'day'].map((period) =>
      db
        .prepare(
          `${series} INSERT INTO history_rollups
           SELECT ?1,?2,?3,?4-i*?5,?4-(i-1)*?5,?4-i*?5,?4-i*?5,
                  1,1,2,2,2,1,40,40,40 FROM n`,
        )
        .bind(
          sensor,
          period,
          period === 'hour' ? 'UTC' : 'Europe/Helsinki',
          now,
          period === 'hour' ? 3600 : 86400,
        ),
    ),
  ]);

  // The local planner can choose a cheap primary-key lookup even when D1
  // would scan the target index. Check the outer range as well as row cost.
  const plans: D1PreparedStatement[] = [];
  let reads = 0;
  const measured = {
    prepare(sql: string) {
      const statement = db.prepare(sql);
      if (!/^DELETE FROM (observation_receipts|history_rollups)\b/.test(sql))
        return statement;
      return {
        bind(...args: unknown[]) {
          plans.push(db.prepare('EXPLAIN QUERY PLAN ' + sql).bind(...args));
          return statement.bind(...args);
        },
      };
    },
    async batch<T>(statements: D1PreparedStatement[]) {
      const results = await db.batch<T>(statements);
      for (const result of results) reads += result.meta.rows_read;
      return results;
    },
  } as D1Database;
  assert.deepEqual(
    await cleanupStorage(measured, 'site-demo', undefined, now),
    {
      details: 0,
      receipts: 0,
      hours: 0,
      days: 0,
    },
  );
  assert.ok(reads < 100, `idle cleanup read ${reads} rows`);
  assert.equal(plans.length, 3);
  for (const { results } of await db.batch<{ detail: string }>(plans)) {
    assert.match(
      results[0].detail,
      /^SEARCH (?:observation_receipts .*expires_at<|history_rollups .*period=.*bucket_end<)/,
    );
  }
});

test('receipt expiry keeps the exact cutoff and other sites and resumes after 400 keys', async () => {
  const now = Math.floor(Date.now() / 1000);
  await db.batch([
    db.prepare("INSERT INTO sites(id,name) VALUES('other','Other test site')"),
    db.prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('other','other',hex(zeroblob(32)))",
    ),
    db
      .prepare(
        `WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM n WHERE i<=?1)
         INSERT INTO observation_receipts SELECT 'gateway-demo',printf('%032x',i),'synthetic',?2-i FROM n`,
      )
      .bind(RETENTION.batchSize, now),
    db
      .prepare(
        "INSERT INTO observation_receipts VALUES('other','other','synthetic',?)",
      )
      .bind(now - 1000),
  ]);
  const run = () => cleanupStorage(db, 'site-demo', undefined, now);
  assert.equal((await run()).receipts, RETENTION.batchSize);
  assert.equal((await run()).receipts, 1);
  assert.equal((await run()).receipts, 0);
  assert.deepEqual(
    (
      await db
        .prepare(
          'SELECT gateway_id,expires_at FROM observation_receipts ORDER BY gateway_id',
        )
        .all()
    ).results,
    [
      { gateway_id: 'gateway-demo', expires_at: now },
      { gateway_id: 'other', expires_at: now - 1000 },
    ],
  );
});

test('five-year hourly and ten-year daily boundaries cannot be shortened by manual cleanup', async () => {
  const now = Math.floor(Date.now() / 1000);
  const id = (await getCurrent(db, 'site-demo')).sensors[0].id;
  const hourEnd = now - RETENTION.hourlyDays * 86400;
  const dayEnd = now - RETENTION.dailyDays * 86400;
  const retainedDay = calendarDay(hourEnd, 'Europe/Helsinki');
  async function summary(period: string, end: number) {
    const start = end - (period === 'hour' ? 3600 : 86400);
    await db
      .prepare(
        `INSERT INTO history_rollups VALUES(?,?,?,?,?,?,?,1,1,2,2,2,1,40,40,40)`,
      )
      .bind(
        id,
        period,
        period === 'hour' ? 'UTC' : 'Europe/Helsinki',
        start,
        end,
        end - 120,
        end - 60,
      )
      .run();
  }
  await summary('hour', hourEnd);
  await summary('hour', hourEnd + 3600);
  await summary('day', retainedDay.end);
  await summary('day', dayEnd);
  await summary('day', dayEnd + 86400);
  const outcome = await cleanupStorage(db, 'site-demo', 1, now);
  assert.equal(outcome.hours, 1);
  assert.equal(outcome.days, 1);
  const saved = (
    await db
      .prepare(
        'SELECT period,bucket_end FROM history_rollups ORDER BY period,bucket_end',
      )
      .all()
  ).results;
  assert.deepEqual(saved, [
    { period: 'day', bucket_end: dayEnd + 86400 },
    { period: 'day', bucket_end: retainedDay.end },
    { period: 'hour', bucket_end: hourEnd + 3600 },
  ]);
  const history = await getHistory(
    db,
    'site-demo',
    new URL(
      `https://localhost/api/history?sensor=${id}&from=${hourEnd - 3600}&to=${hourEnd + 3600}`,
    ),
  );
  assert.equal(history.resolution, 'day');
  assert.equal(history.points.length, 1);
});

test('cleanup endpoints enforce owner, same-origin confirmation and site scope; family cannot mutate', async () => {
  const dashboard = await mf.getWorker('dashboard'),
    family = await mf.getWorker('family');
  const headers = {
    'Cf-Access-Jwt-Assertion': await jwt(),
    'Content-Type': 'application/json',
  };
  const mutate = (extra: Record<string, string>, body: unknown) =>
    dashboard.fetch('https://localhost/api/storage/cleanup', {
      method: 'POST',
      headers: { ...headers, ...extra },
      body: JSON.stringify(body),
    });
  const body = { detail_days: 1, confirm: true };
  assert.equal(
    (await dashboard.fetch('https://localhost/api/storage', { headers }))
      .status,
    403,
  );
  assert.equal((await mutate({}, body)).status, 403);
  await db.prepare("UPDATE user_roles SET role='admin'").run();
  assert.equal((await mutate({}, body)).status, 403);
  const csrf = { Origin: 'https://localhost', 'X-Cabin-Request': '1' };
  assert.equal(
    (await mutate({ ...csrf, Origin: 'https://other.test' }, body)).status,
    403,
  );
  assert.equal((await mutate(csrf, { detail_days: 1 })).status, 400);
  assert.equal(
    (await mutate(csrf, { detail_days: 0, confirm: true })).status,
    400,
  );
  await post([record(-2 * 86400), record()]);
  const otherToken = 'other-site-synthetic-token-01234567890123456789';
  await db
    .prepare(
      "INSERT INTO sites(id,name) VALUES('other-site','Other synthetic site')",
    )
    .run();
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('other-gateway','other-site',?)",
    )
    .bind(await sha256(otherToken))
    .run();
  await db
    .prepare(
      "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('other-site','other-gateway','CBB8334C884F','Other sensor')",
    )
    .run();
  assert.equal(
    (
      await post(
        [record(-2 * 86400), record()],
        { gateway_id: 'other-gateway' },
        otherToken,
      )
    ).status,
    200,
  );
  const preview = await dashboard.fetch(
    'https://localhost/api/storage?days=1',
    { headers },
  );
  assert.equal(((await preview.json()) as any).removable_details, 1);
  assert.equal((await mutate(csrf, body)).status, 200);
  assert.equal(await count('observations'), 3);
  assert.equal((await storageStatus(db, 'other-site', 1)).removable_details, 1);
  assert.equal(
    (await db
      .prepare(
        "SELECT count(*) AS n FROM observations WHERE gateway_id='other-gateway'",
      )
      .first<{ n: number }>())!.n,
    2,
  );
  await assert.rejects(
    cleanupStorage(db, 'another-site', 1),
    (error: unknown) => error instanceof HttpError && error.status === 404,
  );
  await setFamilyEnabled(db, 'site-demo', { enabled: true });
  assert.equal(
    (await family.fetch('https://family.test/api/storage')).status,
    404,
  );
  assert.equal(
    (
      await family.fetch('https://family.test/api/storage/cleanup', {
        method: 'POST',
        body: JSON.stringify(body),
      })
    ).status,
    405,
  );
});

function healthRequest(
  overrides: Record<string, unknown> = {},
  authorization = token,
) {
  return new Request('https://gateway.test/v1/health', {
    method: 'POST',
    headers: {
      Authorization: `Bearer ${authorization}`,
      'Content-Type': 'application/json',
    },
    body: JSON.stringify({ ...healthFixture, ...overrides }),
  });
}
test('health is authenticated, independent of measurements, and bounded to five-minute diagnostic samples', async () => {
  const at = 1800000000;
  await assert.rejects(() => heartbeat(healthRequest({}, 'wrong'), db, at), {
    status: 401,
  });
  await assert.rejects(
    () => heartbeat(healthRequest({ gateway_id: 'other' }), db, at),
    { status: 403 },
  );
  await assert.rejects(
    () => heartbeat(healthRequest({ token: 'must_not_store' }), db, at),
    { status: 400 },
  );
  await assert.rejects(
    () => heartbeat(healthRequest({ free_internal_heap_bytes: -1 }), db, at),
    { status: 400 },
  );
  await heartbeat(
    healthRequest({ queue_depth: 10, minimum_free_internal_heap_bytes: 14000 }),
    db,
    at,
  );
  await heartbeat(
    healthRequest({ queue_depth: 2, minimum_free_internal_heap_bytes: 16000 }),
    db,
    at + 30,
  );
  assert.equal(await count('gateway_health'), 1);
  const sample = await db.prepare('SELECT * FROM gateway_health').first<any>();
  assert.equal(sample.minimum_heap, 14000);
  assert.equal(sample.queue_depth, 10);
  const status = await operationsStatus(db, 'site-demo', at + 30);
  assert.equal(status.gateways[0].health?.queue_depth, 2);
  assert.equal(await count('observations'), 0);
  assert.equal(await count('latest_readings'), 0);
  // A storage fault must still be reportable; journal statuses are signed.
  await heartbeat(
    healthRequest({ storage_ready: false, storage_status: -2 }),
    db,
    at + 301,
  );
  assert.equal(await count('gateway_health'), 2);
});
test('outages are deduplicated, stale sensor readings stay stale through bridge recovery, and recovery is recorded', async () => {
  const at = Math.floor(Date.now() / 1000);
  await db
    .prepare('UPDATE sensors SET enabled=0 WHERE external_id<>?')
    .bind(fixture.records[0].sensor_id)
    .run();
  await post([record()]);
  await heartbeat(healthRequest(), db, at);
  await scheduledOperations(db, at);
  assert.equal(await count('alert_events'), 0);
  await scheduledOperations(db, at + 1000);
  await scheduledOperations(db, at + 1100);
  let events = (await operationsStatus(db, 'site-demo', at + 1100)).events;
  assert.equal(events.length, 1);
  assert.match(String(events[0].subject), /offline$/);
  // The heartbeat recovers only the bridge, not the old sensor measurement.
  await heartbeat(healthRequest(), db, at + 1800);
  await scheduledOperations(db, at + 1800);
  events = (await operationsStatus(db, 'site-demo', at + 1800)).events;
  assert.equal(events.length, 3);
  assert.equal(events.filter((e) => e.active === 0).length, 1);
  assert.match(String(events[0].subject), /missing$/);
  await scheduledOperations(db, at + 1801);
  assert.equal(await count('alert_events'), 3);
  await db
    .prepare('UPDATE latest_readings SET observed_at=?')
    .bind(at + 1810)
    .run();
  await scheduledOperations(db, at + 1811);
  const status = await operationsStatus(db, 'site-demo', at + 1811);
  assert.equal(status.active.length, 0);
  assert.equal(status.events.length, 4);
});
test('diagnostic and event retention leaves temperature history untouched', async () => {
  const at = Math.floor(Date.now() / 1000);
  await post([record()]);
  await heartbeat(healthRequest(), db, at - 31 * 86400);
  await heartbeat(healthRequest(), db, at);
  await db
    .prepare(
      `WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<510)
    INSERT INTO alert_events(site_id,subject,active,created_at,message) SELECT 'site-demo','old',1,?,'old' FROM n`,
    )
    .bind(at - 91 * 86400)
    .run();
  await scheduledOperations(db, at);
  await scheduledOperations(db, at + 1);
  assert.equal(await count('gateway_health'), 1);
  assert.ok((await count('alert_events')) <= 5);
  assert.equal(await count('observations'), 1);
  assert.equal(await count('latest_readings'), 1);
});
test('OTA commands require a fresh assigned bridge, an available release and explicit confirmation; only one wins', async () => {
  const at = Math.floor(Date.now() / 1000);
  const release = {
    version: 'test-0.4.1',
    sha256: 'c'.repeat(64),
    elf_sha256: 'd'.repeat(64),
    size: 8192,
    board: 'waveshare-esp32s3-rlcd-4.2' as const,
  };
  releases.push(release);
  try {
    const request = { sha256: release.sha256, confirm: true };
    await assert.rejects(
      () => requestUpdate(db, 'site-demo', 'gateway-demo', request, at),
      { status: 409 },
    );
    await heartbeat(healthRequest(), db, at);
    await assert.rejects(
      () => requestUpdate(db, 'other-site', 'gateway-demo', request, at),
      { status: 404 },
    );
    await assert.rejects(
      () =>
        requestUpdate(
          db,
          'site-demo',
          'gateway-demo',
          { sha256: release.sha256 },
          at,
        ),
      { status: 400 },
    );
    await assert.rejects(
      () =>
        requestUpdate(
          db,
          'site-demo',
          'gateway-demo',
          { ...request, sha256: 'f'.repeat(64) },
          at,
        ),
      { status: 400 },
    );
    const attempts = await Promise.allSettled([
      requestUpdate(db, 'site-demo', 'gateway-demo', request, at),
      requestUpdate(db, 'site-demo', 'gateway-demo', request, at),
    ]);
    assert.equal(attempts.filter((a) => a.status === 'fulfilled').length, 1);
    await cancelUpdate(db, 'site-demo', 'gateway-demo', at);
    const update = (await requestUpdate(
      db,
      'site-demo',
      'gateway-demo',
      request,
      at,
    )) as any;
    const h = healthSchema.parse(healthFixture);
    const command = await updateForHealth(db, h, at + 1);
    assert.equal(command?.request_id, update.request_id);
    await assert.rejects(
      () => cancelUpdate(db, 'site-demo', 'gateway-demo', at + 1),
      { status: 409 },
    );
    // A lost response can be delivered again, but an acknowledged attempt is not restarted.
    assert.equal(
      (await updateForHealth(db, h, at + 2))?.request_id,
      update.request_id,
    );
    assert.equal(
      await updateForHealth(
        db,
        { ...h, ota_request_id: update.request_id, ota_status: 'downloading' },
        at + 3,
      ),
      null,
    );
    let assetRequested = false;
    const assets = {
      fetch: async (request: Request) => {
        assert.equal(request.headers.get('authorization'), null);
        assetRequested = true;
        return new Response(new Uint8Array(8192));
      },
    } as unknown as Fetcher;
    const assetRequest = new Request(
      `https://gateway.test/v1/firmware/${release.sha256}`,
      { headers: { Authorization: `Bearer ${token}` } },
    );
    const response = await firmwareAsset(
      assetRequest,
      db,
      assets,
      release.sha256,
      at + 3,
    );
    assert.equal(response.status, 200);
    assert.equal(assetRequested, true);
    assert.equal(response.headers.get('cache-control'), 'private, no-store');
    await assert.rejects(
      () =>
        firmwareAsset(
          new Request(assetRequest.url),
          db,
          assets,
          release.sha256,
          at + 3,
        ),
      { status: 401 },
    );
    await assert.rejects(
      () => firmwareAsset(assetRequest, db, assets, 'f'.repeat(64), at + 3),
      { status: 404 },
    );
    await updateForHealth(
      db,
      {
        ...h,
        ota_request_id: update.request_id,
        ota_status: 'failed',
        ota_detail: 'rolled_back',
      },
      at + 4,
    );
    assert.equal(
      (await db.prepare('SELECT status FROM gateway_updates').first<any>())
        .status,
      'failed',
    );
    await assert.rejects(
      () => firmwareAsset(assetRequest, db, assets, release.sha256, at + 4),
      { status: 404 },
    );
    assert.equal(await updateForHealth(db, h, at + 5), null);
    const retry = (await requestUpdate(
      db,
      'site-demo',
      'gateway-demo',
      request,
      at + 6,
    )) as any;
    assert.notEqual(retry.request_id, update.request_id);
    await updateForHealth(db, h, at + 7);
    await updateForHealth(
      db,
      { ...h, ota_request_id: retry.request_id, ota_status: 'confirmed' },
      at + 8,
    );
    assert.equal(
      (await db.prepare('SELECT status FROM gateway_updates').first<any>())
        .status,
      'downloading',
    );
    await updateForHealth(
      db,
      {
        ...h,
        elf_sha256: release.elf_sha256,
        ota_request_id: retry.request_id,
        ota_status: 'confirmed',
      },
      at + 9,
    );
    assert.equal(
      (await db.prepare('SELECT status FROM gateway_updates').first<any>())
        .status,
      'confirmed',
    );
  } finally {
    releases.splice(releases.indexOf(release), 1);
  }
});
test('operations remain owner-only, site scoped and CSRF protected; family cannot inspect health or update devices', async () => {
  const dashboard = await mf.getWorker('dashboard'),
    family = await mf.getWorker('family');
  await setFamilyEnabled(db, 'site-demo', { enabled: true });
  const headers = {
    'Cf-Access-Jwt-Assertion': await jwt(),
    'Content-Type': 'application/json',
  };
  assert.equal(
    (await dashboard.fetch('https://localhost/api/operations', { headers }))
      .status,
    403,
  );
  await db.prepare("UPDATE user_roles SET role='admin'").run();
  assert.equal(
    (await dashboard.fetch('https://localhost/api/operations', { headers }))
      .status,
    200,
  );
  const patch = (extra: Record<string, string>, body: unknown) =>
    dashboard.fetch('https://localhost/api/operations', {
      method: 'PATCH',
      headers: { ...headers, ...extra },
      body: JSON.stringify(body),
    });
  const settings = { bridge_minutes: 15, sensor_minutes: 20 };
  assert.equal((await patch({}, settings)).status, 403);
  const csrf = { Origin: 'https://localhost', 'X-Cabin-Request': '1' };
  assert.equal(
    (await patch(csrf, { ...settings, bridge_minutes: 1 })).status,
    400,
  );
  assert.equal((await patch(csrf, settings)).status, 200);
  assert.equal(
    (
      await dashboard.fetch(
        'https://localhost/api/gateways/gateway-demo/update',
        { method: 'POST', headers, body: '{}' },
      )
    ).status,
    403,
  );
  for (const path of [
    '/api/operations',
    '/api/gateways/gateway-demo/update',
    '/v1/health',
    '/v1/firmware/' + 'c'.repeat(64),
  ])
    assert.equal(
      (await family.fetch('https://family.test' + path)).status,
      404,
    );
});

test('replacing old sensor assignments closes old alerts and monitors newly enabled sensors beyond the first five rows', async () => {
  const at = Math.floor(Date.now() / 1000);
  await heartbeat(healthRequest(), db, at);
  await scheduledOperations(db, at);
  assert.equal((await operationsStatus(db, 'site-demo', at)).active.length, 5);
  await db.prepare('UPDATE sensors SET enabled=0').run();
  await db
    .prepare(
      "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('site-demo','gateway-demo','AABBCC112233','Uusi anturi')",
    )
    .run();
  await scheduledOperations(db, at + 1);
  const status = await operationsStatus(db, 'site-demo', at + 1);
  assert.equal(status.active.length, 1);
  assert.match(String(status.active[0].message), /Uusi anturi/);
});
