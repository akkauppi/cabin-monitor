import {
  healthSchema,
  alertSettingsSchema,
  type GatewayHealth,
} from '../contracts/operations';
import { authenticateGateway } from './gateway-auth';
import { HttpError, json, readBoundedJson } from './http';
import { releases, updateForHealth } from './updates';

export async function heartbeat(
  request: Request,
  db: D1Database,
  now = Math.floor(Date.now() / 1000),
) {
  const gateway = await authenticateGateway(request, db);
  const result = healthSchema.safeParse(await readBoundedJson(request, 4096));
  if (!result.success) throw new HttpError(400, 'invalid_health');
  const h = result.data;
  if (h.gateway_id !== gateway.id) throw new HttpError(403, 'gateway_mismatch');
  const payload = JSON.stringify(h),
    bucket = now - (now % 300);
  await db.batch([
    db
      .prepare(
        `UPDATE gateways SET health_at=?,health_json=?,last_contact_at=?,firmware_version=?,boot_id=?,uptime_ms=?,queue_depth=?,oldest_queued_at=?
      WHERE id=? AND (health_at IS NULL OR health_at<=?)`,
      )
      .bind(
        now,
        payload,
        now,
        h.firmware_version,
        h.boot_id,
        h.uptime_ms,
        h.queue_depth,
        h.oldest_queued_at,
        gateway.id,
        now,
      ),
    db
      .prepare(
        `INSERT INTO gateway_health(gateway_id,bucket_at,received_at,boot_id,uptime_ms,queue_depth,minimum_heap,payload)
      VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(gateway_id,bucket_at) DO UPDATE SET received_at=excluded.received_at,boot_id=excluded.boot_id,
      uptime_ms=excluded.uptime_ms,queue_depth=MAX(gateway_health.queue_depth,excluded.queue_depth),
      minimum_heap=MIN(gateway_health.minimum_heap,excluded.minimum_heap),payload=excluded.payload
      WHERE excluded.received_at>=gateway_health.received_at`,
      )
      .bind(
        gateway.id,
        bucket,
        now,
        h.boot_id,
        h.uptime_ms,
        h.queue_depth,
        h.minimum_free_internal_heap_bytes,
        payload,
      ),
  ]);
  return json({
    schema_version: 1,
    server_time: now,
    update: await updateForHealth(db, h, now),
  });
}

export async function operationsStatus(
  db: D1Database,
  site: string,
  now = Math.floor(Date.now() / 1000),
) {
  const rows = await db.batch<Record<string, unknown>>([
    db
      .prepare(
        'SELECT bridge_minutes,sensor_minutes FROM alert_settings WHERE site_id=?',
      )
      .bind(site),
    db
      .prepare(
        `SELECT id,last_contact_at,health_at,health_json,operations_checked_at FROM gateways WHERE site_id=? AND revoked_at IS NULL ORDER BY id LIMIT 10`,
      )
      .bind(site),
    db
      .prepare(
        'SELECT subject,active,changed_at,message FROM alert_state WHERE site_id=? AND active=1 ORDER BY changed_at DESC LIMIT 50',
      )
      .bind(site),
    db
      .prepare(
        'SELECT id,subject,active,created_at,message FROM alert_events WHERE site_id=? ORDER BY id DESC LIMIT 50',
      )
      .bind(site),
    db
      .prepare(
        `SELECT u.* FROM gateway_updates u JOIN gateways g ON g.id=u.gateway_id WHERE g.site_id=? ORDER BY u.created_at DESC LIMIT 10`,
      )
      .bind(site),
    db
      .prepare(
        `SELECT h.gateway_id,COUNT(*) AS samples,COUNT(DISTINCT h.boot_id) AS boots,MIN(h.minimum_heap) AS minimum_heap,
      MAX(h.queue_depth) AS maximum_queue,MIN(h.received_at) AS first_at,MAX(h.received_at) AS last_at
      FROM gateway_health h JOIN gateways g ON g.id=h.gateway_id WHERE g.site_id=? AND h.bucket_at>=? GROUP BY h.gateway_id`,
      )
      .bind(site, now - 86400),
  ]);
  return {
    server_time: now,
    settings: rows[0].results[0] ?? { bridge_minutes: 15, sensor_minutes: 20 },
    gateways: rows[1].results.map(({ health_json, ...g }) => ({
      ...g,
      health: health_json
        ? (JSON.parse(String(health_json)) as GatewayHealth)
        : null,
    })),
    active: rows[2].results,
    events: rows[3].results,
    updates: rows[4].results,
    day: rows[5].results,
    releases,
  };
}
export async function saveAlertSettings(
  db: D1Database,
  site: string,
  body: unknown,
) {
  const input = alertSettingsSchema.safeParse(body);
  if (!input.success) throw new HttpError(400, 'invalid_alert_settings');
  await db
    .prepare(
      `INSERT INTO alert_settings(site_id,bridge_minutes,sensor_minutes) VALUES(?,?,?)
    ON CONFLICT(site_id) DO UPDATE SET bridge_minutes=excluded.bridge_minutes,sensor_minutes=excluded.sensor_minutes`,
    )
    .bind(site, input.data.bridge_minutes, input.data.sensor_minutes)
    .run();
  return input.data;
}
function state(
  db: D1Database,
  site: string,
  subject: string,
  active: boolean,
  message: string,
  now: number,
) {
  return db
    .prepare(
      `INSERT INTO alert_state(site_id,subject,active,changed_at,message) VALUES(?,?,?,?,?)
    ON CONFLICT(site_id,subject) DO UPDATE SET active=excluded.active,changed_at=excluded.changed_at,message=excluded.message
    WHERE alert_state.active<>excluded.active`,
    )
    .bind(site, subject, Number(active), now, message);
}
/** One bridge per tick bounds D1 Free invocation queries, even with many sites. */
export async function scheduledOperations(
  db: D1Database,
  now = Math.floor(Date.now() / 1000),
) {
  const g = await db
    .prepare(
      `SELECT g.id,g.site_id,g.last_contact_at,g.uptime_ms,g.health_at,g.health_json,
    COALESCE(a.bridge_minutes,15) AS bridge_minutes,COALESCE(a.sensor_minutes,20) AS sensor_minutes
    FROM gateways g LEFT JOIN alert_settings a ON a.site_id=g.site_id WHERE g.revoked_at IS NULL
    ORDER BY COALESCE(g.operations_checked_at,0),g.id LIMIT 1`,
    )
    .first<{
      id: string;
      site_id: string;
      last_contact_at: number | null;
      uptime_ms: number | null;
      health_at: number | null;
      health_json: string | null;
      bridge_minutes: number;
      sensor_minutes: number;
    }>();
  if (!g) return;
  const sensors = await db
    .prepare(
      `SELECT s.id,s.name,s.enabled,l.observed_at FROM sensors s LEFT JOIN latest_readings l ON l.sensor_id=s.id
    WHERE s.gateway_id=? AND s.enabled=1 ORDER BY s.id LIMIT 5`,
    )
    .bind(g.id)
    .all<{
      id: number;
      name: string;
      enabled: number;
      observed_at: number | null;
    }>();
  const offline =
    g.last_contact_at === null ||
    now - g.last_contact_at > g.bridge_minutes * 60;
  const writes = [
    state(
      db,
      g.site_id,
      `bridge:${g.id}:offline`,
      offline,
      offline
        ? 'Sillasta ei ole kuulunut määräajassa.'
        : 'Sillan yhteys palautui.',
      now,
    ),
  ];
  writes.push(
    db
      .prepare(
        `UPDATE alert_state SET active=0,changed_at=?,message='Anturi poistettiin seurannasta.'
    WHERE site_id=? AND active=1 AND subject LIKE 'sensor:%:missing' AND NOT EXISTS
    (SELECT 1 FROM sensors s WHERE s.site_id=? AND s.enabled=1 AND alert_state.subject='sensor:'||s.id||':missing')`,
      )
      .bind(now, g.site_id, g.site_id),
  );
  if (
    !offline &&
    g.health_json &&
    g.health_at &&
    now - g.health_at <= g.bridge_minutes * 60
  ) {
    const h = JSON.parse(g.health_json) as GatewayHealth;
    const problem =
      !h.storage_ready ||
      !h.ble_scanning ||
      !h.display_ready ||
      h.clock_quality === 'unknown' ||
      (h.queue_capacity > 0 && h.queue_depth >= h.queue_capacity * 0.8);
    writes.push(
      state(
        db,
        g.site_id,
        `bridge:${g.id}:health`,
        problem,
        problem
          ? 'Sillan toiminnassa on häiriö. Tarkista laitteen tila.'
          : 'Sillan toiminta palautui normaaliksi.',
        now,
      ),
    );
  }
  for (const sensor of sensors.results) {
    // A bridge outage explains missing sensors. Keep existing sensor alerts
    // open until actual fresh measurements arrive; avoid five duplicate alerts.
    if (offline && sensor.enabled) continue;
    const missing =
      sensor.enabled === 1 &&
      (sensor.observed_at === null
        ? (g.uptime_ms ?? 0) > g.sensor_minutes * 60000
        : now - sensor.observed_at > g.sensor_minutes * 60);
    writes.push(
      state(
        db,
        g.site_id,
        `sensor:${sensor.id}:missing`,
        missing,
        `${sensor.name}: ${missing ? 'tuoreita mittauksia ei ole saatu.' : sensor.enabled ? 'mittaukset palautuivat.' : 'anturi poistettiin seurannasta.'}`,
        now,
      ),
    );
  }
  writes.push(
    db
      .prepare('UPDATE gateways SET operations_checked_at=? WHERE id=?')
      .bind(now, g.id),
  );
  writes.push(
    db
      .prepare(
        `UPDATE gateway_updates SET status='expired',updated_at=? WHERE gateway_id=? AND expires_at<=?
    AND status IN ('queued','downloading','booting')`,
      )
      .bind(now, g.id, now),
  );
  // Bounded deletion: diagnostics 30 days, events 90 days / at most 500 per site.
  writes.push(
    db
      .prepare(
        `DELETE FROM gateway_health WHERE gateway_id=? AND bucket_at IN
    (SELECT bucket_at FROM gateway_health WHERE gateway_id=? AND bucket_at<? ORDER BY bucket_at LIMIT 400)`,
      )
      .bind(g.id, g.id, now - 30 * 86400),
  );
  writes.push(
    db
      .prepare(
        `DELETE FROM alert_events WHERE id IN (SELECT id FROM alert_events WHERE site_id=? AND
    (created_at<? OR id<=COALESCE((SELECT id FROM alert_events WHERE site_id=? ORDER BY id DESC LIMIT 1 OFFSET 500),-1)) ORDER BY id LIMIT 400)`,
      )
      .bind(g.site_id, now - 90 * 86400, g.site_id),
  );
  writes.push(
    db
      .prepare(
        'DELETE FROM alert_state WHERE site_id=? AND active=0 AND changed_at<?',
      )
      .bind(g.site_id, now - 90 * 86400),
  );
  await db.batch(writes);
}
