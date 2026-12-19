import { HttpError } from './http';
import type { StorageStatus } from '../contracts/storage';

export const RETENTION = {
  detailDays: 30,
  fastDetailDays: 7,
  // Conservative fixed horizons: never shorter than five/ten calendar years.
  hourlyDays: 5 * 366,
  dailyDays: 10 * 366,
  batchSize: 400,
  databaseLimitBytes: 500_000_000,
} as const;
const DAY = 86400;

export async function retentionPolicy(
  db: D1Database,
  siteId: string,
  now = Math.floor(Date.now() / 1000),
) {
  const site = await db
    .prepare(
      `SELECT r.detail_before,r.last_run_at,
    (SELECT MIN(interval_seconds) FROM gateways WHERE site_id=s.id AND revoked_at IS NULL) AS interval_seconds
    FROM sites s LEFT JOIN retention_state r ON r.site_id=s.id WHERE s.id=?`,
    )
    .bind(siteId)
    .first<{
      detail_before: number | null;
      last_run_at: number | null;
      interval_seconds: number | null;
    }>();
  if (!site) throw new HttpError(404, 'site_not_found');
  const detailDays =
    site.interval_seconds === 60
      ? RETENTION.fastDetailDays
      : RETENTION.detailDays;
  return {
    detailDays,
    detailBefore: Math.max(site.detail_before ?? 0, now - detailDays * DAY),
    hourlyBefore: now - RETENTION.hourlyDays * DAY,
    dailyBefore: now - RETENTION.dailyDays * DAY,
    lastRun: site.last_run_at,
  };
}

export function cleanupDays(value: unknown): number {
  if (value !== 1 && value !== 7 && value !== 30)
    throw new HttpError(400, 'invalid_cleanup_days');
  return value;
}

// Match the expiry expression index; undated diagnostics age by receipt.
// No source row is eligible while it is the current measurement.
const oldDetails = `COALESCE(o.observed_at,o.window_end,o.received_at)<?2`;
const siteSensors = `o.sensor_id IN (SELECT id FROM sensors WHERE site_id=?1)`;

export async function storageStatus(
  db: D1Database,
  siteId: string,
  days?: number,
  now = Math.floor(Date.now() / 1000),
): Promise<StorageStatus> {
  const policy = await retentionPolicy(db, siteId, now);
  const selected =
    days === undefined
      ? policy.detailDays
      : Math.min(policy.detailDays, cleanupDays(days));
  const before = Math.max(policy.detailBefore, now - selected * DAY);
  const [details, summaries] = await db.batch<Record<string, number | null>>([
    db
      .prepare(
        `SELECT count(*) AS detail_rows,
      COALESCE(SUM(CASE WHEN ${oldDetails} AND ready.observation_rowid IS NOT NULL THEN 1 ELSE 0 END),0) AS removable_details,
      COALESCE(SUM(CASE WHEN ${oldDetails} AND ready.observation_rowid IS NOT NULL THEN length(o.payload) ELSE 0 END),0) AS removable_payload_bytes,
      COALESCE(SUM(CASE WHEN ${oldDetails} AND l.sensor_id IS NOT NULL THEN 1 ELSE 0 END),0) AS protected_current,
      COALESCE(SUM(CASE WHEN ${oldDetails} AND ready.observation_rowid IS NULL AND l.sensor_id IS NULL THEN 1 ELSE 0 END),0) AS blocked_details
      FROM observations o LEFT JOIN retention_ready ready ON ${oldDetails} AND ready.observation_rowid=o.rowid
      LEFT JOIN latest_readings l ON l.sensor_id=o.sensor_id AND l.gateway_id=o.gateway_id AND l.record_id=o.record_id
      WHERE ${siteSensors}`,
      )
      .bind(siteId, before),
    db
      .prepare(
        `SELECT COALESCE(SUM(period='hour'),0) AS hourly_rows,COALESCE(SUM(period='day'),0) AS daily_rows
      FROM history_rollups WHERE sensor_id IN (SELECT id FROM sensors WHERE site_id=?)`,
      )
      .bind(siteId),
  ]);
  const row = details.results[0];
  return {
    policy: {
      detail_days: policy.detailDays,
      hourly_years: 5,
      daily_years: 10,
      hourly_days: RETENTION.hourlyDays,
      daily_days: RETENTION.dailyDays,
    },
    preview_days: selected,
    detail_before: before,
    last_run_at: policy.lastRun,
    database_bytes:
      Number.isFinite(details.meta.size_after) && details.meta.size_after > 0
        ? details.meta.size_after
        : null,
    database_limit_bytes: RETENTION.databaseLimitBytes,
    detail_rows: Number(row.detail_rows),
    hourly_rows: Number(summaries.results[0].hourly_rows),
    daily_rows: Number(summaries.results[0].daily_rows),
    removable_details: Number(row.removable_details),
    removable_payload_bytes: Number(row.removable_payload_bytes),
    protected_current: Number(row.protected_current),
    blocked_details: Number(row.blocked_details),
  };
}

/** One bounded transaction. Persist the requested cutoff so a closed browser,
 * interrupted invocation or partial batch is resumed by the scheduled job. */
export async function cleanupStorage(
  db: D1Database,
  siteId: string,
  days?: number,
  now = Math.floor(Date.now() / 1000),
) {
  const policy = await retentionPolicy(db, siteId, now);
  const cutoff =
    days === undefined
      ? policy.detailBefore
      : Math.max(policy.detailBefore, now - cleanupDays(days) * DAY);
  const result = await db.batch([
    db
      .prepare(
        `INSERT INTO retention_state(site_id,detail_before,last_run_at) VALUES(?,?,?)
      ON CONFLICT(site_id) DO UPDATE SET detail_before=MAX(detail_before,excluded.detail_before),last_run_at=excluded.last_run_at`,
      )
      .bind(siteId, cutoff, now),
    db
      .prepare(
        `DELETE FROM observations WHERE rowid IN (
      SELECT o.rowid FROM observations o INDEXED BY observations_retention
      WHERE ${siteSensors} AND ${oldDetails}
      AND EXISTS(SELECT 1 FROM retention_ready ready WHERE ready.observation_rowid=o.rowid)
      ORDER BY COALESCE(o.observed_at,o.window_end,o.received_at),o.sensor_id,o.rowid LIMIT ?3) RETURNING record_id`,
      )
      .bind(siteId, cutoff, RETENTION.batchSize),
    // Bound the outer deletes too. D1 can scan the entire target index
    // for a composite IN even when the indexed subquery finds no keys.
    db
      .prepare(
        `DELETE FROM observation_receipts INDEXED BY observation_receipts_expiry
      WHERE expires_at<?1 AND (gateway_id,record_id) IN (
      SELECT gateway_id,record_id FROM observation_receipts INDEXED BY observation_receipts_expiry
      WHERE expires_at<?1 AND gateway_id IN (SELECT id FROM gateways WHERE site_id=?2)
      ORDER BY expires_at LIMIT ?3) RETURNING record_id`,
      )
      .bind(now, siteId, RETENTION.batchSize),
    db
      .prepare(
        `DELETE FROM history_rollups INDEXED BY history_rollups_expiry
      WHERE period='hour' AND bucket_end<=?2 AND (sensor_id,period,timezone,bucket_at) IN (
      SELECT h.sensor_id,h.period,h.timezone,h.bucket_at FROM history_rollups h INDEXED BY history_rollups_expiry
      WHERE h.sensor_id IN (SELECT id FROM sensors WHERE site_id=?1) AND h.period='hour' AND h.bucket_end<=?2
      AND (h.bucket_end<=?3 OR (
        EXISTS(SELECT 1 FROM history_rollups d INDEXED BY history_rollups_expiry WHERE d.sensor_id=h.sensor_id AND d.period='day' AND d.bucket_at<=h.first_observed_at AND d.bucket_end>h.first_observed_at)
        AND EXISTS(SELECT 1 FROM history_rollups d INDEXED BY history_rollups_expiry WHERE d.sensor_id=h.sensor_id AND d.period='day' AND d.bucket_at<=h.last_observed_at AND d.bucket_end>h.last_observed_at)))
      ORDER BY h.bucket_at LIMIT ?4) RETURNING bucket_at`,
      )
      .bind(
        siteId,
        policy.hourlyBefore,
        policy.dailyBefore,
        RETENTION.batchSize,
      ),
    db
      .prepare(
        `DELETE FROM history_rollups INDEXED BY history_rollups_expiry
      WHERE period='day' AND bucket_end<=?2 AND (sensor_id,period,timezone,bucket_at) IN (
      SELECT sensor_id,period,timezone,bucket_at FROM history_rollups INDEXED BY history_rollups_expiry
      WHERE sensor_id IN (SELECT id FROM sensors WHERE site_id=?1)
      AND period='day' AND bucket_end<=?2 ORDER BY bucket_at LIMIT ?3) RETURNING bucket_at`,
      )
      .bind(siteId, policy.dailyBefore, RETENTION.batchSize),
  ]);
  return {
    details: result[1].results.length,
    receipts: result[2].results.length,
    hours: result[3].results.length,
    days: result[4].results.length,
  };
}

export async function scheduledCleanup(
  db: D1Database,
  now = Math.floor(Date.now() / 1000),
) {
  // Rotate sites fairly without unbounded work/subrequests in one invocation.
  const site = await db
    .prepare(
      `SELECT s.id FROM sites s LEFT JOIN retention_state r ON r.site_id=s.id
    ORDER BY COALESCE(r.last_run_at,0),s.id LIMIT 1`,
    )
    .first<{ id: string }>();
  if (site) await cleanupStorage(db, site.id, undefined, now);
}
