/** Prepare owner-reviewed SQL and private setup credentials. Never deploys. */
import { createHash, randomBytes } from 'node:crypto';
import { mkdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { parseArgs } from 'node:util';

const { values } = parseArgs({
  options: {
    'site-id': { type: 'string' },
    'gateway-id': { type: 'string' },
    'expires-minutes': { type: 'string', default: '30' },
    output: { type: 'string' },
  },
});
for (const key of ['site-id', 'gateway-id'])
  if (!values[key] || !/^[A-Za-z0-9_-]{1,64}$/.test(values[key]))
    throw new Error(
      `Provide --${key} with 1–64 letters, numbers, underscores or hyphens`,
    );
const minutes = Number(values['expires-minutes']);
if (!Number.isInteger(minutes) || minutes < 1 || minutes > 1440)
  throw new Error('Expiry must be 1–1440 minutes');
const output = resolve(
  values.output ?? `.local/enrollment-${values['gateway-id']}`,
);
await mkdir(output, { recursive: true, mode: 0o700 });
const token = randomBytes(32).toString('base64url');
const hash = (v) => createHash('sha256').update(v).digest('hex');
const now = Math.floor(Date.now() / 1000);
const expires = now + minutes * 60;
const quote = (value) => "'" + value.replaceAll("'", "''") + "'";
const sql =
  [
    '-- PRIVATE owner-created registration. Apply migrations first. Existing gateway IDs fail instead of replacing credentials.',
    `INSERT INTO gateways(id,site_id,token_hash) VALUES(${quote(values['gateway-id'])},${quote(values['site-id'])},${quote(hash(randomBytes(32)))});`,
    `INSERT INTO enrollments(token_hash,gateway_id,created_at,expires_at) VALUES(${quote(hash(token))},${quote(values['gateway-id'])},${now},${expires});`,
  ].join('\n') + '\n';
// Never overwrite a previously issued credential or mix old SQL and new token.
await writeFile(resolve(output, 'enrollment-token'), token + '\n', {
  mode: 0o600,
  flag: 'wx',
});
await writeFile(resolve(output, 'enrollment.sql'), sql, {
  mode: 0o600,
  flag: 'wx',
});
await writeFile(
  resolve(output, 'registration.json'),
  JSON.stringify(
    {
      site_id: values['site-id'],
      gateway_id: values['gateway-id'],
      expires_at: expires,
    },
    null,
    2,
  ) + '\n',
  { mode: 0o600, flag: 'wx' },
);
console.log(
  `Prepared ${resolve(output, 'enrollment.sql')}\nPrivate setup credential: ${resolve(output, 'enrollment-token')}\nExpires ${new Date(expires * 1000).toISOString()}. No database changes made. Apply SQL before entering this credential in the physical setup portal.`,
);
