import { HttpError } from './http';
import { calendarDay } from './calendar';
import { retentionPolicy } from './retention';

import type { History, HistoryPoint } from '../contracts/history';

/** Bounded, indexed, site-scoped history. Aggregate sums/counts, never averages
 * of averages. Empty/unknown-time observations cannot manufacture a reading. */
export async function getHistory(
  db: D1Database,
  siteId: string,
  url: URL,
): Promise<History> {
  const integer = (key: string) => {
    const values = url.searchParams.getAll(key);
    if (values.length !== 1 || !/^\d{1,12}$/.test(values[0]))
      throw new HttpError(400, 'invalid_history_range');
    return Number(values[0]);
  };
  const id = integer('sensor'),
    from = integer('from'),
    to = integer('to');
  if (
    id < 1 ||
    from < 1577836800 ||
    to <= from ||
    to - from > 366 * 86400 ||
    to > Math.floor(Date.now() / 1000) + 300
  )
    throw new HttpError(400, 'invalid_history_range');
  const resolutions = url.searchParams.getAll('resolution');
  if (
    resolutions.length > 1 ||
    (resolutions.length === 1 && resolutions[0] !== 'day')
  )
    throw new HttpError(400, 'invalid_history_range');
  const sensor = await db
    .prepare(
      'SELECT s.id,s.name,z.timezone FROM sensors s JOIN sites z ON z.id=s.site_id WHERE s.id=? AND s.site_id=? AND s.enabled=1',
    )
    .bind(id, siteId)
    .first<{ id: number; name: string; timezone: string }>();
  if (!sensor) throw new HttpError(404, 'sensor_not_found');
  const policy = await retentionPolicy(db, siteId);
  const requestedBucket =
    to - from <= 86400
      ? 300
      : to - from <= 7 * 86400
        ? 1800
        : to - from <= 31 * 86400
          ? 3600
          : 86400;
  // Old short-range requests still show retained history after detail/hourly
  // cleanup. Use one common resolution throughout the requested interval.
  const bucket = Math.max(
    resolutions[0] === 'day' ? 86400 : requestedBucket,
    from < policy.hourlyBefore
      ? 86400
      : from < policy.detailBefore
        ? 3600
        : 300,
  );
  const resolution =
    bucket < 3600 ? 'detail' : bucket === 3600 ? 'hour' : 'day';
  // Stored summaries cover complete hours/calendar days. Return their actual
  // bounds so the graph and inspected intervals describe precisely that data.
  const rangeFrom =
    resolution === 'detail'
      ? from
      : resolution === 'hour'
        ? Math.floor(from / 3600) * 3600
        : calendarDay(from, sensor.timezone).start;
  const rangeTo =
    resolution === 'detail'
      ? to
      : resolution === 'hour'
        ? Math.ceil(to / 3600) * 3600
        : calendarDay(to - 1, sensor.timezone).end;
  const historyQuery =
    resolution === 'detail'
      ? db
          .prepare(
            // Collection ends are shared by sensors; last-packet jitter must
            // not move one sensor into a different comparison bucket. Keep
            // observed_at for range filtering and the actual plotted position.
            `SELECT CAST(window_end / ?1 AS INTEGER) * ?1 AS at,
      (CAST(window_end / ?1 AS INTEGER) + 1) * ?1 AS until,
      SUM(json_extract(payload,'$.temperature.sum')) / NULLIF(1.0 * SUM(json_extract(payload,'$.temperature.count')),0) AS temperature,
      MIN(json_extract(payload,'$.temperature.min')) AS temperature_min,
      MAX(json_extract(payload,'$.temperature.max')) AS temperature_max,
      SUM(json_extract(payload,'$.humidity.sum')) / NULLIF(1.0 * SUM(json_extract(payload,'$.humidity.count')),0) AS humidity,
      MIN(json_extract(payload,'$.humidity.min')) AS humidity_min,
      MAX(json_extract(payload,'$.humidity.max')) AS humidity_max,
      MIN(CASE WHEN json_extract(payload,'$.temperature.count')>0 THEN window_start END) AS temperature_window_start,
      MAX(CASE WHEN json_extract(payload,'$.temperature.count')>0 THEN window_end END) AS temperature_window_end,
      MIN(CASE WHEN json_extract(payload,'$.humidity.count')>0 THEN window_start END) AS humidity_window_start,
      MAX(CASE WHEN json_extract(payload,'$.humidity.count')>0 THEN window_end END) AS humidity_window_end,
      MAX(CASE WHEN json_extract(payload,'$.temperature.count')>0 THEN observed_at END) AS temperature_observed_at,
      MAX(CASE WHEN json_extract(payload,'$.humidity.count')>0 THEN observed_at END) AS humidity_observed_at,
      SUM(measurement_count) AS samples
      FROM observations WHERE sensor_id=?2 AND observed_at>=?3 AND observed_at<?4
      GROUP BY at ORDER BY at LIMIT 746`,
          )
          .bind(bucket, id, from, to)
      : db
          .prepare(
            `SELECT bucket_at AS at,bucket_end AS until,
      temperature_sum / NULLIF(1.0 * temperature_count,0) AS temperature,
      temperature_min,temperature_max,
      humidity_sum / NULLIF(1.0 * humidity_count,0) AS humidity,
      humidity_min,humidity_max,samples
      FROM history_rollups WHERE sensor_id=? AND period=? AND timezone=? AND bucket_at>=? AND bucket_at<?
      ORDER BY bucket_at LIMIT 746`,
          )
          .bind(
            id,
            resolution,
            resolution === 'hour' ? 'UTC' : sensor.timezone,
            rangeFrom,
            rangeTo,
          );
  const results = await db.batch<Record<string, unknown>>([
    db
      .prepare(
        `SELECT MIN(first_at) AS first_at FROM (
          SELECT MIN(observed_at) AS first_at FROM observations WHERE sensor_id=?1 AND observed_at IS NOT NULL
          UNION ALL SELECT MIN(first_observed_at) AS first_at FROM history_rollups WHERE sensor_id=?1
        )`,
      )
      .bind(id),
    historyQuery,
  ]);
  return {
    sensor: { id: sensor.id, name: sensor.name },
    from: rangeFrom,
    to: rangeTo,
    bucket_seconds: bucket,
    resolution,
    first_available_at:
      (results[0].results[0]?.first_at as number | null) ?? null,
    points: results[1].results as unknown as HistoryPoint[],
  };
}
