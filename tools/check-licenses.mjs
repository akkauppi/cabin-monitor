import { readFile, mkdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';

// This inventory is a review guard, not a substitute for preserving license text.
// Do not broaden this set to make an unknown/copyleft dependency silently pass.
const allowed = new Set([
  'MIT',
  'ISC',
  'Apache-2.0',
  'BSD-2-Clause',
  'BSD-3-Clause',
  '0BSD',
  'CC0-1.0',
  'Unlicense',
  'BlueOak-1.0.0',
]);
const lock = JSON.parse(await readFile('package-lock.json', 'utf8'));
const reviewed = JSON.parse(
  await readFile('tools/license-review.json', 'utf8'),
).packages;
if (lock.lockfileVersion < 2 || !lock.packages)
  throw new Error('An npm v2/v3 lockfile is required');
const inventory = [];
const failures = [];
for (const [path, pkg] of Object.entries(lock.packages)) {
  if (!path || pkg.link) continue;
  const name = path.replace(/^.*node_modules\//, '');
  const review = reviewed[`${name}@${pkg.version}`];
  const exactReview = review && review.integrity === pkg.integrity;
  let license = pkg.license;
  if (!license) {
    try {
      license = JSON.parse(
        await readFile(resolve(path, 'package.json'), 'utf8'),
      ).license;
    } catch {
      /* Optional platform packages must still have audited lock metadata. */
    }
  }
  if (typeof license === 'object') license = license.type;
  if (!license && exactReview) license = review.license;
  const tokens =
    typeof license === 'string' ? license.match(/[A-Za-z0-9.+-]+|[()]/g) : null;
  const normalized =
    typeof license === 'string' ? license.replace(/\s/g, '') : '';
  const understood =
    !!tokens?.length &&
    tokens.join('') === normalized &&
    tokens.every(
      (token) => ['(', ')', 'OR', 'AND'].includes(token) || allowed.has(token),
    );
  // Every branch must be allowed. This deliberately rejects a mixed copyleft OR
  // expression until its intended redistribution license is explicitly reviewed.
  const developmentException = !!(
    pkg.dev &&
    exactReview &&
    review.development_only_exception &&
    review.license === license
  );
  const entry = {
    package: name,
    version: pkg.version,
    license: license ?? 'UNKNOWN',
    development: !!pkg.dev,
    optional: !!pkg.optional,
    reviewed_tool_only_exception: developmentException,
  };
  inventory.push(entry);
  if (
    (!understood && !developmentException) ||
    (exactReview && review.license !== license)
  )
    failures.push(entry);
}
await mkdir('.local', { recursive: true });
await writeFile(
  '.local/dependency-licenses.json',
  JSON.stringify(inventory, null, 2) + '\n',
);
if (failures.length) {
  console.error(
    'Unreviewed dependency licenses; update THIRD_PARTY_NOTICES.md and audit before changing policy:',
  );
  for (const entry of failures)
    console.error(`${entry.package}@${entry.version}: ${entry.license}`);
  process.exitCode = 1;
} else
  console.log(
    `Reviewed ${inventory.length} locked package entries; ${inventory.filter((p) => p.reviewed_tool_only_exception).length} exact development-only exceptions documented. Inventory: .local/dependency-licenses.json. Preserve upstream notices and do not redistribute tool binaries without a separate review.`,
  );
