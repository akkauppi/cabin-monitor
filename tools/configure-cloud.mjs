import { mkdir, writeFile } from 'node:fs/promises';
import { resolve, dirname } from 'node:path';
import { parseArgs } from 'node:util';
import { experimental_readRawConfig } from 'wrangler';

const { values } = parseArgs({
  options: {
    'database-id': { type: 'string' },
    'database-name': { type: 'string', default: 'cabin-monitor' },
    hostname: { type: 'string' },
    issuer: { type: 'string' },
    audience: { type: 'string' },
    'site-id': { type: 'string', default: 'site-demo' },
    'dashboard-name': { type: 'string', default: 'cabin-dashboard' },
    'gateway-name': { type: 'string', default: 'cabin-gateway-api' },
    'family-name': { type: 'string', default: 'cabin-family' },
    'family-hostname': { type: 'string' },
    output: { type: 'string', default: '.local/cloud' },
  },
});
if (!values['database-id'] || !/^[a-f0-9-]{36}$/i.test(values['database-id']))
  throw new Error('Provide the database UUID returned by wrangler d1 create');
if (
  !values.hostname ||
  !/^[a-z0-9.-]+$/.test(values.hostname) ||
  !values.hostname.includes('.')
)
  throw new Error('Provide the exact dashboard hostname, without scheme/path');
if (
  !values.issuer ||
  !/^https:\/\/[a-z0-9-]+\.cloudflareaccess\.com\/?$/.test(values.issuer)
)
  throw new Error(
    'Provide the trusted https://TEAM.cloudflareaccess.com issuer',
  );
if (!values.audience || !/^[a-f0-9]{64}$/.test(values.audience))
  throw new Error(
    'Provide the Access application audience tag (64 hexadecimal characters)',
  );
for (const key of [
  'database-name',
  'dashboard-name',
  'gateway-name',
  'family-name',
  'site-id',
])
  if (!/^[A-Za-z0-9_-]{1,64}$/.test(values[key]))
    throw new Error(`Invalid ${key}`);
if (
  values['family-hostname'] &&
  !/^[a-z0-9.-]+\.[a-z]{2,}$/.test(values['family-hostname'])
)
  throw new Error('Provide the exact family hostname');
const output = resolve(values.output);
await mkdir(output, { recursive: true, mode: 0o700 });
for (const app of [
  'dashboard',
  'gateway-api',
  ...(values['family-hostname'] ? ['family'] : []),
]) {
  const original = resolve(`apps/${app}/wrangler.jsonc`);
  // Use the pinned Wrangler parser: checked-in JSONC permits comments and
  // trailing commas. JSON.parse would reject valid deployment templates.
  const { rawConfig: config } = experimental_readRawConfig({
    config: original,
  });
  config.$schema = resolve('node_modules/wrangler/config-schema.json');
  config.main = resolve(dirname(original), config.main);
  config.name =
    values[
      app === 'dashboard'
        ? 'dashboard-name'
        : app === 'family'
          ? 'family-name'
          : 'gateway-name'
    ];
  config.d1_databases[0] = {
    ...config.d1_databases[0],
    database_name: values['database-name'],
    database_id: values['database-id'],
    migrations_dir: resolve('migrations'),
  };
  if (config.assets)
    config.assets.directory = resolve(
      dirname(original),
      config.assets.directory,
    );
  if (app === 'dashboard')
    config.vars = {
      ...config.vars,
      ACCESS_ISSUER: values.issuer.replace(/\/$/, ''),
      ACCESS_AUD: values.audience,
      DASHBOARD_HOSTNAME: values.hostname,
      SITE_ID: values['site-id'],
      ...(values['family-hostname']
        ? { FAMILY_ORIGIN: 'https://' + values['family-hostname'] }
        : {}),
    };
  if (app === 'family')
    config.vars = {
      SITE_ID: values['site-id'],
      FAMILY_HOSTNAME: values['family-hostname'],
    };
  const destination = resolve(output, `${app}.wrangler.json`);
  await writeFile(destination, JSON.stringify(config, null, 2) + '\n', {
    mode: 0o600,
  });
  console.log(`Prepared ${destination}`);
}
console.log(
  'No deployment performed. Review the configurations and Access policy before owner-controlled deployment.',
);
