import { createHash, randomBytes } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { parseArgs } from 'node:util';

const { values } = parseArgs({
  options: {
    output: { type: 'string', default: '.local' },
    'site-only': { type: 'boolean', default: false },
    'site-id': { type: 'string', default: 'site-demo' },
    'gateway-id': { type: 'string', default: 'gateway-demo' },
    'site-name': { type: 'string', default: 'Demonstration cabin' },
    owner: { type: 'string', default: 'owner@example.invalid' },
    viewer: { type: 'string', default: 'viewer@example.invalid' },
    sensors: {
      type: 'string',
      default:
        'CBB8334C884F,CBB8334C8850,CBB8334C8851,CBB8334C8852,CBB8334C8853',
    },
  },
});
const siteId = values['site-id'];
const gatewayId = values['gateway-id'];
if (![siteId, gatewayId].every((id) => /^[a-zA-Z0-9_-]{1,64}$/.test(id)))
  throw new Error('IDs must be 1–64 letters, numbers, underscores or hyphens');
const sensorIds = values.sensors
  .split(',')
  .map((id) => id.trim().toUpperCase());
if (
  sensorIds.length < 1 ||
  sensorIds.length > 5 ||
  new Set(sensorIds).size !== sensorIds.length ||
  sensorIds.some((id) => !/^[A-F0-9]{12}$/.test(id))
)
  throw new Error(
    'Supply 1–5 distinct, explicitly chosen 12-digit hexadecimal sensor IDs',
  );
for (const email of [values.owner, values.viewer])
  if (!/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(email))
    throw new Error('Invalid owner/viewer email');
if (values.owner.toLowerCase() === values.viewer.toLowerCase())
  throw new Error('Owner and viewer must differ');
const output = resolve(values.output);
await mkdir(output, { recursive: true, mode: 0o700 });
const quote = (value) => "'" + value.replaceAll("'", "''") + "'";
const siteStatements = [
  `INSERT INTO sites(id,name,timezone) VALUES(${quote(siteId)},${quote(values['site-name'])},'Europe/Helsinki') ON CONFLICT(id) DO NOTHING;`,
  `INSERT INTO user_roles(site_id,email,role) VALUES(${quote(siteId)},${quote(values.owner.toLowerCase())},'admin') ON CONFLICT DO NOTHING;`,
  `INSERT INTO user_roles(site_id,email,role) VALUES(${quote(siteId)},${quote(values.viewer.toLowerCase())},'viewer') ON CONFLICT DO NOTHING;`,
];
if (values['site-only']) {
  await writeFile(
    resolve(output, 'site.sql'),
    '-- PRIVATE owner-reviewed site and roles. No gateway credential or sensor registration.\n' +
      siteStatements.join('\n') +
      '\n',
    { mode: 0o600 },
  );
  console.log(
    `Site SQL: ${resolve(output, 'site.sql')}\nReview and apply explicitly. Existing site/roles are not overwritten.`,
  );
  process.exit(0);
}
const tokenPath = resolve(output, 'gateway-token');
let token;
try {
  token = (await readFile(tokenPath, 'utf8')).trim();
} catch (error) {
  if (error.code !== 'ENOENT') throw error;
  token = randomBytes(32).toString('base64url');
}
if (!/^[A-Za-z0-9_-]{43}$/.test(token))
  throw new Error(
    'Existing token file is malformed; do not overwrite credentials silently',
  );
const hash = createHash('sha256').update(token).digest('hex');
const sql =
  [
    '-- Generated private registration. Original tokens are stored separately. Review before --remote use.',
    'PRAGMA foreign_keys = ON;',
    `INSERT INTO sites(id,name,timezone) VALUES(${quote(siteId)},${quote(values['site-name'])},'Europe/Helsinki') ON CONFLICT(id) DO NOTHING;`,
    `INSERT INTO gateways(id,site_id,token_hash) VALUES(${quote(gatewayId)},${quote(siteId)},${quote(hash)}) ON CONFLICT(id) DO NOTHING;`,
    ...sensorIds.map(
      (id, i) =>
        `INSERT INTO sensors(site_id,gateway_id,external_id,name,display_order) SELECT ${quote(siteId)},${quote(gatewayId)},${quote(id)},${quote(`Sensor ${i + 1}`)},${i} WHERE NOT EXISTS(SELECT 1 FROM sensors WHERE gateway_id=${quote(gatewayId)} AND external_id=${quote(id)});`,
    ),
    `INSERT INTO user_roles(site_id,email,role) VALUES(${quote(siteId)},${quote(values.owner.toLowerCase())},'admin') ON CONFLICT DO NOTHING;`,
    `INSERT INTO user_roles(site_id,email,role) VALUES(${quote(siteId)},${quote(values.viewer.toLowerCase())},'viewer') ON CONFLICT DO NOTHING;`,
  ].join('\n') + '\n';
await writeFile(tokenPath, token + '\n', { mode: 0o600 });
await writeFile(resolve(output, 'seed.sql'), sql, { mode: 0o600 });
await writeFile(
  resolve(output, 'registration.json'),
  JSON.stringify(
    { site_id: siteId, gateway_id: gatewayId, sensor_ids: sensorIds },
    null,
    2,
  ) + '\n',
  { mode: 0o600 },
);
console.log(
  `Registration SQL: ${resolve(output, 'seed.sql')}\nPrivate gateway token: ${tokenPath}\nReview and apply SQL explicitly. Existing gateway registrations and roles are not overwritten.`,
);
