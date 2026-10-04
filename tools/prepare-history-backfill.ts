/** Prepare resumable SQL from metadata only; the caller chooses local or remote D1.
 * Input: Wrangler JSON for SELECT s.id AS sensor_id,z.timezone,
 * MIN(o.observed_at) AS first_at,MAX(o.observed_at) AS last_at
 * FROM observations o JOIN sensors s ON s.id=o.sensor_id
 * JOIN sites z ON z.id=s.site_id WHERE o.rollup_day_start IS NULL
 * AND o.observed_at IS NOT NULL GROUP BY s.id,z.timezone.
 * Usage: node --import tsx tools/prepare-history-backfill.ts ranges.json output.sql
 */
import { readFile, writeFile } from 'node:fs/promises';
import { pathToFileURL } from 'node:url';
import { calendarDay } from '../packages/backend/calendar';

export type BackfillRange = {
  sensor_id: number;
  timezone: string;
  first_at: number;
  last_at: number;
};
export function historyBackfill(ranges: BackfillRange[]) {
  const statements: string[] = [];
  for (const range of ranges) {
    if (
      !Number.isSafeInteger(range.sensor_id) ||
      range.sensor_id < 1 ||
      !Number.isSafeInteger(range.first_at) ||
      !Number.isSafeInteger(range.last_at) ||
      range.first_at < 1577836800 ||
      range.last_at < range.first_at ||
      range.last_at - range.first_at > 11 * 366 * 86400
    )
      throw new Error('Invalid backfill range');
    let at = range.first_at;
    while (at <= range.last_at) {
      const day = calendarDay(at, range.timezone);
      const timezone = "'" + day.timezone.replaceAll("'", "''") + "'";
      statements.push(
        `UPDATE observations SET rollup_day_start=${day.start},rollup_day_end=${day.end},rollup_timezone=${timezone} WHERE sensor_id=${range.sensor_id} AND observed_at>=${day.start} AND observed_at<${day.end} AND rollup_day_start IS NULL;`,
      );
      at = day.end;
    }
  }
  return statements;
}
if (
  process.argv[1] &&
  import.meta.url === pathToFileURL(process.argv[1]).href
) {
  const [, , input, output] = process.argv;
  if (!input || !output)
    throw new Error(
      'Usage: prepare-history-backfill.ts ranges.json output.sql',
    );
  const raw = JSON.parse(await readFile(input, 'utf8'));
  const ranges =
    Array.isArray(raw) && raw[0]?.results ? raw.flatMap((r) => r.results) : raw;
  const statements = historyBackfill(ranges);
  await writeFile(output, statements.join('\n') + '\n', { mode: 0o600 });
  console.log(
    `Prepared ${statements.length} guarded calendar-day updates; no observations are deleted.`,
  );
}
