import type { Observation } from '../contracts/index';
import { HttpError } from './http';

export async function getCurrent(db: D1Database, siteId: string) {
  const results = await db.batch<Record<string, unknown>>([
    db.prepare('SELECT id,name,timezone FROM sites WHERE id=?').bind(siteId),
    db
      .prepare(
        'SELECT id,last_contact_at,firmware_version,boot_id,uptime_ms,queue_depth,oldest_queued_at,interval_seconds,config_version FROM gateways WHERE site_id=? ORDER BY id LIMIT 10',
      )
      .bind(siteId),
    db
      .prepare(
        `SELECT s.id,s.external_id,s.name,s.display_order,g.interval_seconds,l.payload,l.received_at
      FROM sensors s JOIN gateways g ON g.id=s.gateway_id
      LEFT JOIN latest_readings l ON l.sensor_id=s.id
      WHERE s.site_id=? AND s.enabled=1 ORDER BY s.display_order,s.id LIMIT 5`,
      )
      .bind(siteId),
  ]);
  const site = results[0].results[0];
  if (!site) throw new HttpError(404, 'site_not_found');
  return {
    server_time: Math.floor(Date.now() / 1000),
    site,
    gateways: results[1].results,
    sensors: results[2].results.map((row) => {
      const { payload, ...sensor } = row as {
        id: number;
        external_id: string;
        name: string;
        display_order: number;
        interval_seconds: 60 | 300;
        received_at: number | null;
        payload: string | null;
      };
      return {
        ...sensor,
        latest: payload ? (JSON.parse(String(payload)) as Observation) : null,
      };
    }),
  };
}
