import {
  envelopeSchema,
  observationSchema,
  LIMITS,
  stableJson,
  type IngestResponse,
} from '../contracts/index';
import { HttpError, json, readBoundedJson, sha256 } from './http';
import { authenticateGateway } from './gateway-auth';
import { calendarDay } from './calendar';

export interface GatewayEnv {
  DB: D1Database;
}
export async function ingest(
  request: Request,
  env: GatewayEnv,
  now = Math.floor(Date.now() / 1000),
): Promise<Response> {
  const gateway = await authenticateGateway(request, env.DB);
  const parsed = envelopeSchema.safeParse(
    await readBoundedJson(request, LIMITS.bodyBytes),
  );
  if (!parsed.success) throw new HttpError(400, 'invalid_envelope');
  const body = parsed.data;
  if (body.gateway_id !== gateway.id)
    throw new HttpError(403, 'gateway_mismatch');
  const registered = await env.DB.prepare(
    'SELECT id,external_id FROM sensors WHERE gateway_id=? AND site_id=? AND enabled=1 ORDER BY id LIMIT ?',
  )
    .bind(gateway.id, gateway.site_id, LIMITS.sensors)
    .all<{ id: number; external_id: string }>();
  const sensors = new Map(registered.results.map((s) => [s.external_id, s.id]));
  await env.DB.prepare(
    `UPDATE gateways SET last_contact_at=?,firmware_version=?,boot_id=?,uptime_ms=?,queue_depth=?,oldest_queued_at=? WHERE id=? AND revoked_at IS NULL AND (last_contact_at IS NULL OR last_contact_at<=?)`,
  )
    .bind(
      now,
      body.firmware_version,
      body.boot_id,
      body.uptime_ms,
      body.queue_depth,
      body.oldest_queued_at,
      gateway.id,
      now,
    )
    .run();
  const result: IngestResponse = {
    schema_version: 1,
    acknowledged: [],
    rejected: [],
    server_time: now,
  };
  let day: ReturnType<typeof calendarDay> | undefined;
  for (const raw of body.records) {
    const checked = observationSchema.safeParse(raw);
    const candidateId =
      raw !== null &&
      typeof raw === 'object' &&
      'record_id' in raw &&
      typeof raw.record_id === 'string' &&
      /^[a-f0-9]{32}$/.test(raw.record_id)
        ? raw.record_id
        : null;
    if (!checked.success) {
      result.rejected.push({
        record_id: candidateId,
        code: 'invalid_record',
        retryable: false,
      });
      continue;
    }
    const record = checked.data;
    const sensorId = sensors.get(record.sensor_id);
    if (sensorId === undefined) {
      result.rejected.push({
        record_id: record.record_id,
        code: 'sensor_not_registered',
        retryable: false,
      });
      continue;
    }
    const times = [
      record.window_start,
      record.window_end,
      record.last_measurement_at,
      record.last_packet_at,
    ].filter((t): t is number => t !== null);
    if (
      times.some(
        (t) => t < Math.max(1_577_836_800, now - LIMITS.replayDays * 86400),
      )
    ) {
      result.rejected.push({
        record_id: record.record_id,
        code: 'expired_record',
        retryable: false,
      });
      continue;
    }
    if (times.some((t) => t > now + LIMITS.futureSeconds)) {
      result.rejected.push({
        record_id: record.record_id,
        code: 'future_record',
        retryable: false,
      });
      continue;
    }
    const payload = stableJson(record);
    try {
      const at = record.last_measurement_at;
      if (at !== null && (!day || at < day.start || at >= day.end))
        day = calendarDay(at, gateway.timezone);
      // One bounded transaction per record; SQL triggers commit history, latest,
      // and durable evaluation work together. A retry's conflict check is in SQL.
      await env.DB.batch([
        env.DB.prepare(
          `INSERT INTO observations(gateway_id,record_id,sensor_id,content_hash,window_start,window_end,observed_at,last_packet_at,received_at,clock_quality,measurement_count,payload,rollup_day_start,rollup_day_end,rollup_timezone)
        VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(gateway_id,record_id) DO NOTHING`,
        ).bind(
          gateway.id,
          record.record_id,
          sensorId,
          await sha256(payload),
          record.window_start,
          record.window_end,
          record.last_measurement_at,
          record.last_packet_at,
          now,
          record.clock_quality,
          record.measurement_count,
          payload,
          at === null ? null : day!.start,
          at === null ? null : day!.end,
          at === null ? null : day!.timezone,
        ),
      ]);
      result.acknowledged.push(record.record_id);
    } catch (error) {
      const detail = String(error);
      const code = detail.includes('record_conflict')
        ? 'record_conflict'
        : detail.includes('sensor_not_registered')
          ? 'sensor_not_registered'
          : /quota|SQLITE_FULL|database or disk is full/i.test(detail)
            ? 'quota_exhausted'
            : 'storage_unavailable';
      result.rejected.push({
        record_id: record.record_id,
        code,
        retryable: code === 'storage_unavailable' || code === 'quota_exhausted',
      });
    }
  }
  return json(result, result.rejected.length ? 207 : 200);
}
