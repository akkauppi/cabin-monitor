import assert from 'node:assert/strict';
import { before, after, beforeEach, test } from 'node:test';
import { readFile, readdir, mkdtemp, rm } from 'node:fs/promises';
import { join } from 'node:path';
import { tmpdir } from 'node:os';
import { execFileSync } from 'node:child_process';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { sha256, HttpError } from '../packages/backend/http';
import { enroll } from '../packages/backend/enrollment';
import {
  startDiscovery,
  getDiscovery,
  cancelDiscovery,
  pollDiscovery,
} from '../packages/backend/discovery';
import {
  readGatewayConfiguration,
  updateGatewayConfiguration,
} from '../packages/backend/configuration';
import {
  gatewayConfigurationSchema,
  enrollmentSchema,
} from '../packages/contracts/index';

let mf: Miniflare;
let db: D1Database;
const token = 'e'.repeat(43),
  device = 'd'.repeat(43),
  redemption = 'a'.repeat(32);
const now = () => Math.floor(Date.now() / 1000);
const payload = {
  schema_version: 1,
  enrollment_token: token,
  device_token: device,
  redemption_id: redemption,
};
const sensor = (suffix = '01') => ({
  sensor_id: `AABBCCDDEE${suffix}`,
  name: 'Living room',
  display_order: 0,
  low_temperature_c: null,
  high_temperature_c: null,
  high_humidity_pct: null,
});
function request(body: unknown = payload, ip = '192.0.2.1') {
  return new Request('https://gateway.test/v1/enroll', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', 'CF-Connecting-IP': ip },
    body: JSON.stringify(body),
  });
}
async function post(body: unknown = payload, ip = '192.0.2.1') {
  return mf.dispatchFetch('https://gateway.test/v1/enroll', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', 'CF-Connecting-IP': ip },
    body: JSON.stringify(body),
  });
}
async function getConfig(authorization = device, version?: number) {
  return mf.dispatchFetch(
    `https://gateway.test/v1/config${version === undefined ? '' : `?version=${version}`}`,
    { headers: { Authorization: `Bearer ${authorization}` } },
  );
}
before(async () => {
  const worker = await build({
    entryPoints: ['apps/gateway-api/src/index.ts'],
    bundle: true,
    write: false,
    format: 'esm',
    platform: 'browser',
    target: 'es2022',
  });
  mf = new Miniflare({
    modules: true,
    script: worker.outputFiles[0].text,
    compatibilityDate: '2026-07-30',
    d1Databases: { DB: 'provisioning-test' },
  });
  db = (await mf.getD1Database('DB')) as unknown as D1Database;
  for (const file of (await readdir('migrations'))
    .filter((f) => f.endsWith('.sql'))
    .sort()) {
    const sql = await readFile(`migrations/${file}`, 'utf8');
    for (const statement of sql
      .replace(/^--.*$/gm, '')
      .split(/;\s*(?=(?:PRAGMA|CREATE|ALTER|DROP)\b)/i)
      .map((s) => s.trim())
      .filter(Boolean))
      await db.prepare(statement).run();
  }
});
after(async () => {
  await mf?.dispose();
});
beforeEach(async () => {
  for (const table of [
    'enrollments',
    'enrollment_rate_limits',
    'evaluation_work',
    'latest_readings',
    'observations',
    'observation_receipts',
    'sensors',
    'gateways',
    'sites',
  ])
    await db.prepare(`DELETE FROM ${table}`).run();
  await db.prepare("INSERT INTO sites(id,name) VALUES('cabin','Cabin')").run();
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('bridge','cabin',?)",
    )
    .bind(await sha256('placeholder_random_discarded'))
    .run();
  await db
    .prepare(
      "INSERT INTO enrollments(token_hash,gateway_id,created_at,expires_at) VALUES(?,'bridge',?,?)",
    )
    .bind(await sha256(token), now() - 60, now() + 600)
    .run();
});

test('versioned fixtures validate without production credentials', async () => {
  gatewayConfigurationSchema.parse(
    JSON.parse(
      await readFile(
        'packages/contracts/fixtures/configuration-v1.json',
        'utf8',
      ),
    ),
  );
  enrollmentSchema.parse(
    JSON.parse(
      await readFile('packages/contracts/fixtures/enrollment-v1.json', 'utf8'),
    ),
  );
});
test('owner discovery is bounded, authenticated, temporary and never registers or records neighbors', async () => {
  await post();
  const idle = {
    schema_version: 1,
    request_id: null,
    finished: false,
    candidates: [],
  };
  const poll = (body: unknown = idle, authorization = device) =>
    mf.dispatchFetch('https://gateway.test/v1/discovery', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        Authorization: `Bearer ${authorization}`,
      },
      body: JSON.stringify(body),
    });
  assert.equal(((await (await poll()).json()) as any).discovery, null);
  assert.equal((await poll(idle, 'wrong')).status, 401);
  const start = await startDiscovery(db, 'cabin', 'bridge');
  assert.equal(start.status, 'waiting');
  assert.equal(
    ((await (await poll()).json()) as any).discovery.request_id,
    start.request_id,
  );
  const candidate = {
    sensor_id: 'AABBCCDDEEFF',
    temperature_c: 21.5,
    humidity_pct: 48,
    rssi_dbm: -60,
    last_packet_age_ms: 100,
  };
  const report = {
    ...idle,
    request_id: start.request_id,
    candidates: [candidate],
  };
  assert.equal(
    (await poll({ ...report, candidates: Array(17).fill(candidate) })).status,
    400,
  );
  assert.equal(
    (await poll({ ...report, candidates: [candidate, candidate] })).status,
    400,
  );
  assert.equal(
    (
      await poll({
        ...report,
        candidates: [{ ...candidate, sensor_id: 'bad' }],
      })
    ).status,
    400,
  );
  assert.equal((await poll(report)).status, 200);
  const preview = await getDiscovery(db, 'cabin', 'bridge');
  assert.equal(preview.status, 'scanning');
  assert.deepEqual(preview.candidates, [candidate]);
  for (const table of [
    'sensors',
    'observations',
    'latest_readings',
    'evaluation_work',
  ])
    assert.equal(
      (await db.prepare(`SELECT count(*) n FROM ${table}`).first<any>()).n,
      0,
    );
  assert.equal(
    ((await (await poll({ ...report, finished: true })).json()) as any)
      .discovery,
    null,
  );
  assert.equal((await getDiscovery(db, 'cabin', 'bridge')).status, 'complete');
  const newer = await startDiscovery(db, 'cabin', 'bridge');
  await poll(report); // An in-flight result cannot overwrite the new request.
  assert.equal(
    (await getDiscovery(db, 'cabin', 'bridge')).request_id,
    newer.request_id,
  );
  assert.deepEqual((await getDiscovery(db, 'cabin', 'bridge')).candidates, []);
  await assert.rejects(
    startDiscovery(db, 'other-site', 'bridge'),
    (error: any) => error.status === 404,
  );
  await assert.rejects(
    getDiscovery(db, 'other-site', 'bridge'),
    (error: any) => error.status === 404,
  );
  await assert.rejects(
    cancelDiscovery(db, 'other-site', 'bridge'),
    (error: any) => error.status === 404,
  );
  await getDiscovery(db, 'cabin', 'bridge', now() + 301);
  assert.equal(
    (await db.prepare('SELECT count(*) n FROM gateway_discovery').first<any>())
      .n,
    0,
  );
});
test('expired and foreign gateway discovery reports cannot populate a preview', async () => {
  await post();
  const old = await startDiscovery(db, 'cabin', 'bridge', now() - 301);
  const body = {
    schema_version: 1,
    request_id: old.request_id,
    finished: false,
    candidates: [],
  };
  const response = await pollDiscovery(
    new Request('https://gateway.test/v1/discovery', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        Authorization: `Bearer ${device}`,
      },
      body: JSON.stringify(body),
    }),
    db,
  );
  assert.equal(((await response.json()) as any).discovery, null);
  assert.equal((await getDiscovery(db, 'cabin', 'bridge')).status, 'idle');
});
test('enrollment installs only hashes and safely recovers a lost response', async () => {
  const first = await post();
  assert.equal(first.status, 200, await first.clone().text());
  const body = (await first.json()) as any;
  assert.equal(body.gateway_id, 'bridge');
  assert.equal(body.configuration.measurement_interval_seconds, 300);
  assert.deepEqual(body.configuration.sensors, []);
  const repeated = await post();
  assert.deepEqual(await repeated.json(), body);
  const persisted = await db
    .prepare('SELECT token_hash FROM gateways')
    .first<{ token_hash: string }>();
  assert.equal(persisted!.token_hash, await sha256(device));
  assert.equal((await getConfig()).status, 200);
  assert.equal((await getConfig(token)).status, 401);
  assert.ok(!JSON.stringify(body).includes(device));
});
test('concurrent different device redemptions have exactly one winner', async () => {
  const candidates = [
    payload,
    { ...payload, device_token: 'f'.repeat(43), redemption_id: 'b'.repeat(32) },
  ];
  const responses = await Promise.all(candidates.map((body) => post(body)));
  assert.deepEqual(responses.map((r) => r.status).sort(), [200, 401]);
  const stored = await db
    .prepare('SELECT token_hash FROM gateways')
    .first<{ token_hash: string }>();
  const winner = responses.findIndex((r) => r.status === 200);
  assert.equal(
    stored!.token_hash,
    await sha256(candidates[winner].device_token),
  );
});
test('concurrent retries of the same saved proof all recover the same gateway', async () => {
  const responses = await Promise.all(Array.from({ length: 5 }, () => post()));
  assert.ok(responses.every((r) => r.status === 200));
  const rows = await db
    .prepare('SELECT count(*) n FROM gateways')
    .first<{ n: number }>();
  assert.equal(rows!.n, 1);
});
test('expired, revoked and guessed credentials cannot enroll', async () => {
  await db
    .prepare('UPDATE enrollments SET expires_at=?')
    .bind(now() - 1)
    .run();
  assert.equal((await post()).status, 401);
  await db
    .prepare('UPDATE enrollments SET expires_at=?,revoked_at=?')
    .bind(now() + 600, now())
    .run();
  assert.equal((await post()).status, 401);
  assert.equal(
    (await post({ ...payload, enrollment_token: 'x'.repeat(43) })).status,
    401,
  );
  await db.prepare('UPDATE enrollments SET revoked_at=NULL').run();
  await db.prepare('UPDATE gateways SET revoked_at=?').bind(now()).run();
  assert.equal((await post()).status, 401);
});
test('bound proof recovers after enrollment expiry but not revocation or rotation', async () => {
  assert.equal((await post()).status, 200);
  await db
    .prepare('UPDATE enrollments SET expires_at=?')
    .bind(now() - 1)
    .run();
  assert.equal((await post()).status, 200);
  assert.equal(
    (await post({ ...payload, redemption_id: 'c'.repeat(32) })).status,
    401,
  );
  await db
    .prepare('UPDATE gateways SET token_hash=?')
    .bind(await sha256('r'.repeat(43)))
    .run();
  assert.equal((await post()).status, 401);
  assert.equal((await getConfig()).status, 401);
  assert.equal((await getConfig('r'.repeat(43))).status, 200);
  await db.prepare('UPDATE gateways SET revoked_at=?').bind(now()).run();
  assert.equal((await getConfig('r'.repeat(43))).status, 401);
});
test('credential install failure rolls back single-use claim and can retry', async () => {
  await db
    .prepare(
      "CREATE TRIGGER injected_enrollment_failure BEFORE UPDATE OF token_hash ON gateways BEGIN SELECT RAISE(ABORT,'injected_enrollment_failure'); END",
    )
    .run();
  try {
    const failed = await post();
    assert.equal(failed.status, 503);
    const row = await db
      .prepare('SELECT redeemed_at FROM enrollments')
      .first<{ redeemed_at: number | null }>();
    assert.equal(row!.redeemed_at, null);
  } finally {
    await db.prepare('DROP TRIGGER injected_enrollment_failure').run();
  }
  assert.equal((await post()).status, 200);
});
test('enrollment size/schema limits reject untrusted site and credential reuse', async () => {
  assert.equal((await post({ ...payload, site_id: 'attacker' })).status, 400);
  assert.equal((await post({ ...payload, device_token: token })).status, 400);
  assert.equal(
    (await post({ ...payload, extra: 'x'.repeat(1024) })).status,
    413,
  );
  const result = await db
    .prepare('SELECT redeemed_at FROM enrollments')
    .first<{ redeemed_at: number | null }>();
  assert.equal(result!.redeemed_at, null);
});
test('atomic rate limiter bounds concurrent attempts and resets next minute', async () => {
  const bad = { ...payload, enrollment_token: 'x'.repeat(43) };
  const responses = await Promise.all(
    Array.from({ length: 14 }, () => post(bad)),
  );
  assert.equal(responses.filter((r) => r.status === 401).length, 10);
  assert.equal(responses.filter((r) => r.status === 429).length, 4);
  assert.ok(
    Number(
      responses.find((r) => r.status === 429)!.headers.get('Retry-After'),
    ) > 0,
  );
  const saved = await db
    .prepare('SELECT count(*) n FROM enrollment_rate_limits')
    .first<{ n: number }>();
  assert.equal(saved!.n, 1);
  assert.equal((await enroll(request(), db, now() + 61)).status, 200);
});
test('configuration remains scoped, conditional, versioned and contact-only', async () => {
  await post();
  const initial = await readGatewayConfiguration(db, 'bridge');
  assert.equal((await getConfig(device, initial.version)).status, 304);
  const updated = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: initial.version,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor()],
  });
  assert.ok(updated.version > initial.version);
  assert.equal((await getConfig(device, initial.version)).status, 200);
  const received = (await (await getConfig()).json()) as any;
  assert.deepEqual(received.sensors, [sensor()]);
  assert.equal((await getConfig(device, updated.version)).status, 304);
  const contact = await db
    .prepare('SELECT last_contact_at FROM gateways')
    .first<{ last_contact_at: number }>();
  assert.ok(contact!.last_contact_at > 0);
  assert.equal(
    (await db
      .prepare('SELECT count(*) n FROM latest_readings')
      .first<{ n: number }>())!.n,
    0,
  );
  await assert.rejects(
    readGatewayConfiguration(db, 'bridge', 'other-site'),
    (e: unknown) => e instanceof HttpError && e.status === 404,
  );
});
test('simultaneous owner configurations cannot overwrite with stale versions', async () => {
  const version = (await readGatewayConfiguration(db, 'bridge')).version;
  const change = {
    expected_version: version,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor()],
  };
  const attempts = await Promise.allSettled([
    updateGatewayConfiguration(db, 'cabin', 'bridge', change),
    updateGatewayConfiguration(db, 'cabin', 'bridge', {
      ...change,
      sensors: [sensor('02')],
    }),
  ]);
  assert.equal(attempts.filter((r) => r.status === 'fulfilled').length, 1);
  const rejected = attempts.find(
    (r) => r.status === 'rejected',
  ) as PromiseRejectedResult;
  assert.ok(
    rejected.reason instanceof HttpError &&
      rejected.reason.code === 'configuration_version_conflict',
  );
  assert.equal(
    (await readGatewayConfiguration(db, 'bridge')).sensors.length,
    1,
  );
});
test('configuration validates profiles, names, duplicates and site capacity', async () => {
  const config = {
    expected_version: 1,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor()],
  };
  for (const invalid of [
    { ...config, upload_interval_seconds: 60 },
    { ...config, sensors: [sensor(), sensor()] },
    {
      ...config,
      sensors: [{ ...sensor(), name: 'Too long ' + 'x'.repeat(24) }],
    },
    {
      ...config,
      sensors: [{ ...sensor(), low_temperature_c: 10, high_temperature_c: 5 }],
    },
    {
      ...config,
      sensors: Array.from({ length: 6 }, (_, i) =>
        sensor(String(i).padStart(2, '0')),
      ),
    },
  ])
    await assert.rejects(
      updateGatewayConfiguration(db, 'cabin', 'bridge', invalid),
      (e: unknown) => e instanceof HttpError && e.status === 400,
    );
  await assert.rejects(
    updateGatewayConfiguration(db, 'other-site', 'bridge', config),
    (e: unknown) => e instanceof HttpError && e.status === 409,
  );
  assert.equal(
    (await readGatewayConfiguration(db, 'bridge')).sensors.length,
    0,
  );
});
test('owner CLI produces private expiring hashes usable by actual D1', async () => {
  const output = await mkdtemp(join(tmpdir(), 'cabin-enrollment-'));
  try {
    const logs = execFileSync(
      process.execPath,
      [
        'tools/enrollment.mjs',
        '--site-id',
        'cabin',
        '--gateway-id',
        'second-bridge',
        '--output',
        output,
      ],
      { encoding: 'utf8' },
    );
    const secret = (
      await readFile(join(output, 'enrollment-token'), 'utf8')
    ).trim();
    const sql = await readFile(join(output, 'enrollment.sql'), 'utf8');
    assert.equal(secret.length, 43);
    assert.ok(!sql.includes(secret));
    assert.ok(!logs.includes(secret));
    await db.batch(
      sql
        .split('\n')
        .filter((s) => s && !s.startsWith('--'))
        .map((s) => db.prepare(s)),
    );
    const response = await post({ ...payload, enrollment_token: secret });
    assert.equal(response.status, 200, await response.clone().text());
    assert.equal(((await response.json()) as any).gateway_id, 'second-bridge');
    assert.throws(() =>
      execFileSync(
        process.execPath,
        [
          'tools/enrollment.mjs',
          '--site-id',
          'cabin',
          '--gateway-id',
          'second-bridge',
          '--output',
          output,
        ],
        { stdio: 'pipe' },
      ),
    );
  } finally {
    await rm(output, { recursive: true, force: true });
  }
});

test('configuration failure restores the previous names, profile and enabled set', async () => {
  const original = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: 1,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor()],
  });
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('second','cabin',?)",
    )
    .bind(await sha256('second'))
    .run();
  await db
    .prepare(
      "INSERT INTO sensors(site_id,gateway_id,external_id,name) VALUES('cabin','second','AABBCCDDEE02','Other bridge')",
    )
    .run();
  await assert.rejects(
    updateGatewayConfiguration(db, 'cabin', 'bridge', {
      expected_version: original.version,
      measurement_interval_seconds: 60,
      upload_interval_seconds: 60,
      sensors: [{ ...sensor(), name: 'Changed' }, sensor('02')],
    }),
    (e: unknown) =>
      e instanceof HttpError && e.code === 'sensor_assignment_conflict',
  );
  assert.deepEqual(await readGatewayConfiguration(db, 'bridge'), original);
});

test('site limit is enforced across independent bridge configurations', async () => {
  const first = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: 1,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor('01'), sensor('02'), sensor('03'), sensor('04')],
  });
  await db
    .prepare(
      "INSERT INTO gateways(id,site_id,token_hash) VALUES('second','cabin',?)",
    )
    .bind(await sha256('second'))
    .run();
  await assert.rejects(
    updateGatewayConfiguration(db, 'cabin', 'second', {
      expected_version: 1,
      measurement_interval_seconds: 300,
      upload_interval_seconds: 300,
      sensors: [sensor('05'), sensor('06')],
    }),
    (e: unknown) =>
      e instanceof HttpError && e.code === 'sensor_assignment_conflict',
  );
  assert.equal(
    (await readGatewayConfiguration(db, 'second')).sensors.length,
    0,
  );
  assert.deepEqual(await readGatewayConfiguration(db, 'bridge'), first);
});

test('old cached configuration is invalidated by direct owner SQL changes', async () => {
  await post();
  const initial = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: 1,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [sensor()],
  });
  await db
    .prepare(
      "UPDATE sensors SET name='Outdoor',low_temperature_c=5 WHERE gateway_id='bridge'",
    )
    .run();
  const response = await getConfig(device, initial.version);
  assert.equal(response.status, 200);
  const result = (await response.json()) as any;
  assert.ok(result.version > initial.version);
  assert.equal(result.sensors[0].name, 'Outdoor');
  assert.equal(result.sensors[0].low_temperature_c, 5);
  await db
    .prepare("UPDATE gateways SET interval_seconds=60 WHERE id='bridge'")
    .run();
  assert.ok(
    (await readGatewayConfiguration(db, 'bridge')).version > result.version,
  );
});

test('changing the profile acknowledges the committed update despite trigger writes', async () => {
  const initial = await readGatewayConfiguration(db, 'bridge');
  const faster = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: initial.version,
    measurement_interval_seconds: 60,
    upload_interval_seconds: 60,
    sensors: [sensor()],
  });
  assert.equal(faster.measurement_interval_seconds, 60);
  assert.equal(faster.upload_interval_seconds, 60);
  assert.ok(faster.version > initial.version);
  const slower = await updateGatewayConfiguration(db, 'cabin', 'bridge', {
    expected_version: faster.version,
    measurement_interval_seconds: 300,
    upload_interval_seconds: 300,
    sensors: [],
  });
  assert.equal(slower.measurement_interval_seconds, 300);
  assert.equal(slower.sensors.length, 0);
  assert.ok(slower.version > faster.version);
});

test('Finnish sensor names retain their Unicode characters and character limit', async () => {
  const { sensorConfigurationSchema } =
    await import('../packages/contracts/index');
  assert.equal(
    sensorConfigurationSchema.safeParse({ ...sensor(), name: 'Sisällä' })
      .success,
    true,
  );
  assert.equal(
    sensorConfigurationSchema.safeParse({
      ...sensor(),
      name: 'ÄäÖöÅå'.repeat(4),
    }).success,
    true,
  );
  assert.equal(
    sensorConfigurationSchema.safeParse({ ...sensor(), name: 'ä'.repeat(25) })
      .success,
    false,
  );
  assert.equal(
    sensorConfigurationSchema.safeParse({ ...sensor(), name: 'bad\nname' })
      .success,
    false,
  );
});
