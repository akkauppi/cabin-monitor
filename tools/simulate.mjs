import { createHash } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { parseArgs } from 'node:util';

const { values } = parseArgs({
  options: {
    endpoint: { type: 'string', default: 'http://127.0.0.1:8788/v1/ingest' },
    'token-file': { type: 'string', default: '.local/gateway-token' },
    registration: { type: 'string', default: '.local/registration.json' },
    seed: { type: 'string', default: '42' },
    start: { type: 'string' },
    windows: { type: 'string', default: '1' },
    interval: { type: 'string', default: '300' },
    scenario: { type: 'string', default: 'normal' },
    'print-only': { type: 'boolean', default: false },
  },
});
const scenarios = [
  'normal',
  'duplicate',
  'conflict',
  'backfill',
  'malformed',
  'outage',
  'unknown',
  'missing',
  'counter-wrap',
  'restart',
];
if (!scenarios.includes(values.scenario))
  throw new Error(`Scenario must be ${scenarios.join(', ')}`);
const windows = Number(values.windows);
const interval = Number(values.interval);
const seed = Number(values.seed);
if (!Number.isSafeInteger(windows) || windows < 1 || windows > 4320)
  throw new Error('windows must be 1–4320');
if (![60, 300].includes(interval))
  throw new Error('interval must be 60 or 300 seconds');
if (!Number.isInteger(seed) || seed < 0 || seed > 0xffffffff)
  throw new Error('seed must be an unsigned 32-bit integer');
let randomState = seed;
function random() {
  randomState = (Math.imul(1664525, randomState) + 1013904223) >>> 0;
  return randomState / 0x100000000;
}
const now = Math.floor(Date.now() / 1000);
const end =
  values.start === undefined
    ? now
    : Math.floor(Date.parse(values.start) / 1000) + windows * interval;
if (!Number.isSafeInteger(end))
  throw new Error('start must be an ISO-8601 timestamp');
const start = end - windows * interval;
const fallback = {
  gateway_id: 'gateway-demo',
  sensor_ids: [
    'CBB8334C884F',
    'CBB8334C8850',
    'CBB8334C8851',
    'CBB8334C8852',
    'CBB8334C8853',
  ],
};
const registration = await readFile(values.registration, 'utf8')
  .then(JSON.parse)
  .catch((error) => {
    if (error.code === 'ENOENT' && values['print-only']) return fallback;
    throw error;
  });
const template = JSON.parse(
  await readFile(
    new URL('../packages/contracts/fixtures/ingest-v1.json', import.meta.url),
    'utf8',
  ),
);
const id = (value) =>
  createHash('sha256')
    .update(`${seed}:${start}:${value}`)
    .digest('hex')
    .slice(0, 32);
const envelopes = [];
for (let w = 0; w < windows; w++) {
  const boot = id(values.scenario === 'restart' && w > 0 ? 'boot-2' : 'boot-1');
  const at = start + w * interval;
  const records = registration.sensor_ids.map((sensorId, i) => {
    const record = structuredClone(template.records[0]);
    const cold = values.scenario === 'backfill' && w < windows - 1;
    const temperature = Number(
      ((cold ? -5 : 21) + i * 0.6 + (random() - 0.5) * 2).toFixed(3),
    );
    const humidity = Number((42 + i + random() * 4).toFixed(3));
    Object.assign(record, {
      record_id: id(`record:${w}:${sensorId}`),
      sensor_id: sensorId,
      boot_id: boot,
      window_start: at,
      window_end: at + interval,
      last_measurement_at: at + interval - 2,
      last_packet_at: at + interval - 1,
      monotonic_start_ms: w * interval * 1000,
      monotonic_end_ms: (w + 1) * interval * 1000,
    });
    Object.assign(record.latest, {
      temperature_c: temperature,
      humidity_pct: humidity,
      rssi_dbm: -55 - i * 4,
      sequence:
        values.scenario === 'counter-wrap'
          ? (65534 + w) % 65535
          : values.scenario === 'restart'
            ? w === 0
              ? 500
              : w - 1
            : w % 65535,
    });
    record.temperature = {
      count: 1,
      sum: temperature,
      min: temperature,
      max: temperature,
    };
    record.humidity = { count: 1, sum: humidity, min: humidity, max: humidity };
    if (values.scenario === 'unknown') {
      record.clock_quality = 'unknown';
      record.window_start =
        record.window_end =
        record.last_measurement_at =
        record.last_packet_at =
          null;
    }
    if (values.scenario === 'missing') {
      record.latest.temperature_c = null;
      record.temperature = { count: 0, sum: 0, min: null, max: null };
      record.quality_flags = 1;
    }
    return record;
  });
  envelopes.push({
    ...template,
    gateway_id: registration.gateway_id,
    boot_id: boot,
    uptime_ms: (w + 1) * interval * 1000,
    queue_depth: (windows - w) * records.length,
    oldest_queued_at: values.scenario === 'unknown' ? null : start,
    records,
  });
}
// Reconnection starts with current state, then drains older windows in bounded requests.
if (['backfill', 'outage'].includes(values.scenario)) {
  envelopes.unshift(envelopes.pop());
  let remainingCount = 0;
  let oldest = Infinity;
  for (let i = envelopes.length - 1; i >= 0; i--) {
    remainingCount += envelopes[i].records.length;
    for (const record of envelopes[i].records)
      oldest = Math.min(oldest, record.window_start);
    envelopes[i].queue_depth = remainingCount;
    envelopes[i].oldest_queued_at = oldest;
  }
}
if (values.scenario === 'duplicate')
  envelopes.push(structuredClone(envelopes[0]));
if (values.scenario === 'conflict') {
  const conflict = structuredClone(envelopes[0]);
  conflict.records[0].latest.rssi_dbm -= 1;
  envelopes.push(conflict);
}
if (values.scenario === 'malformed')
  envelopes[0].records[0].latest.temperature_c = 'not-a-number';
const token = values['print-only']
  ? null
  : (await readFile(values['token-file'], 'utf8')).trim();
const endpoint = new URL(values.endpoint);
if (
  endpoint.protocol !== 'https:' &&
  !(
    endpoint.protocol === 'http:' &&
    ['localhost', '127.0.0.1', '[::1]'].includes(endpoint.hostname)
  )
)
  throw new Error('Only HTTPS or loopback HTTP is allowed');
let failed = false;
for (const [index, envelope] of envelopes.entries()) {
  if (values['print-only']) {
    console.log(JSON.stringify(envelope));
    continue;
  }
  let response;
  try {
    response = await fetch(endpoint, {
      method: 'POST',
      headers: {
        Authorization: `Bearer ${token}`,
        'Content-Type': 'application/json',
      },
      body: JSON.stringify(envelope),
      signal: AbortSignal.timeout(15_000),
    });
  } catch (error) {
    console.error(
      `Request ${index + 1}: transport failure (${error.name}); records remain unacknowledged`,
    );
    failed = true;
    continue;
  }
  const result = await response
    .json()
    .catch(() => ({ error: 'non_json_response' }));
  console.log(
    JSON.stringify({
      request: index + 1,
      scenario: values.scenario,
      status: response.status,
      ...result,
    }),
  );
  if (
    !response.ok ||
    (!['conflict', 'malformed'].includes(values.scenario) &&
      result.rejected?.length)
  )
    failed = true;
}
if (failed) process.exitCode = 1;
