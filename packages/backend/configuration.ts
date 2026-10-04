import {
  configurationUpdateSchema,
  gatewayConfigurationSchema,
  type GatewayConfiguration,
  LIMITS,
} from '../contracts/index';
import { authenticateGateway } from './gateway-auth';
import { HttpError, json } from './http';

export async function readGatewayConfiguration(
  db: D1Database,
  gatewayId: string,
  siteId?: string,
): Promise<GatewayConfiguration> {
  // One statement observes the version and sensor set from the same snapshot.
  const rows = await db
    .prepare(
      `SELECT g.id,g.site_id,g.config_version,g.interval_seconds,s.external_id,s.name,s.display_order,s.low_temperature_c,s.high_temperature_c,s.high_humidity_pct
    FROM gateways g LEFT JOIN sensors s ON s.gateway_id=g.id AND s.site_id=g.site_id AND s.enabled=1
    WHERE g.id=? AND g.revoked_at IS NULL AND (? IS NULL OR g.site_id=?) ORDER BY s.display_order,s.id LIMIT ?`,
    )
    .bind(gatewayId, siteId ?? null, siteId ?? null, LIMITS.sensors + 1)
    .all<Record<string, unknown>>();
  const first = rows.results[0];
  if (!first) throw new HttpError(404, 'gateway_not_found');
  const parsed = gatewayConfigurationSchema.safeParse({
    schema_version: 1,
    version: first.config_version,
    gateway_id: first.id,
    site_id: first.site_id,
    measurement_interval_seconds: first.interval_seconds,
    upload_interval_seconds: first.interval_seconds,
    stale_after_seconds: 300,
    sensors: rows.results
      .filter((r) => r.external_id !== null)
      .map((r) => ({
        sensor_id: r.external_id,
        name: r.name,
        display_order: r.display_order,
        low_temperature_c: r.low_temperature_c,
        high_temperature_c: r.high_temperature_c,
        high_humidity_pct: r.high_humidity_pct,
      })),
  });
  if (!parsed.success) throw new HttpError(503, 'configuration_invalid');
  return parsed.data;
}

export async function getGatewayConfiguration(
  request: Request,
  db: D1Database,
  now = Math.floor(Date.now() / 1000),
) {
  const gateway = await authenticateGateway(request, db);
  const version = new URL(request.url).searchParams.get('version');
  if (
    version !== null &&
    (!/^[1-9][0-9]{0,9}$/.test(version) || Number(version) > 2_147_483_647)
  )
    throw new HttpError(400, 'invalid_version');
  const configuration = await readGatewayConfiguration(
    db,
    gateway.id,
    gateway.site_id,
  );
  await db
    .prepare(
      'UPDATE gateways SET last_contact_at=? WHERE id=? AND revoked_at IS NULL AND (last_contact_at IS NULL OR last_contact_at<?)',
    )
    .bind(now, gateway.id, now)
    .run();
  if (version !== null && Number(version) === configuration.version)
    return new Response(null, {
      status: 304,
      headers: {
        'Cache-Control': 'private, no-store',
        'X-Config-Version': String(configuration.version),
      },
    });
  return json(configuration);
}

/** Caller must enforce administrator identity, same origin and bounded body. */
export async function updateGatewayConfiguration(
  db: D1Database,
  siteId: string,
  gatewayId: string,
  input: unknown,
) {
  const parsed = configurationUpdateSchema.safeParse(input);
  if (!parsed.success) throw new HttpError(400, 'invalid_configuration');
  const body = parsed.data;
  const revision = crypto.randomUUID();
  const guarded =
    'EXISTS(SELECT 1 FROM gateways WHERE id=? AND site_id=? AND configuration_revision=?)';
  const scope = [gatewayId, siteId, revision];
  const statements = [
    db
      .prepare(
        'UPDATE gateways SET interval_seconds=?,config_version=config_version+1,configuration_revision=? WHERE id=? AND site_id=? AND config_version=? AND revoked_at IS NULL RETURNING configuration_revision',
      )
      .bind(
        body.measurement_interval_seconds,
        revision,
        gatewayId,
        siteId,
        body.expected_version,
      ),
    db
      .prepare(
        `UPDATE sensors SET enabled=0 WHERE gateway_id=? AND site_id=? AND ${guarded}`,
      )
      .bind(gatewayId, siteId, ...scope),
    ...body.sensors.map((s) =>
      db
        .prepare(
          `INSERT INTO sensors(site_id,gateway_id,external_id,name,display_order,enabled,low_temperature_c,high_temperature_c,high_humidity_pct)
      SELECT ?,?,?,?,?,1,?,?,? WHERE ${guarded}
      ON CONFLICT(gateway_id,external_id) DO UPDATE SET name=excluded.name,display_order=excluded.display_order,enabled=1,
        low_temperature_c=excluded.low_temperature_c,high_temperature_c=excluded.high_temperature_c,high_humidity_pct=excluded.high_humidity_pct`,
        )
        .bind(
          siteId,
          gatewayId,
          s.sensor_id,
          s.name,
          s.display_order,
          s.low_temperature_c,
          s.high_temperature_c,
          s.high_humidity_pct,
          ...scope,
        ),
    ),
  ];
  let result;
  try {
    result = await db.batch(statements);
  } catch (error) {
    if (
      /sensor_limit|sensor_already_assigned|sensor_site_mismatch/.test(
        String(error),
      )
    )
      throw new HttpError(409, 'sensor_assignment_conflict');
    throw error;
  }
  // D1 changes includes trigger writes (profile changes also advance version).
  // RETURNING identifies the winning row without confusing derived writes.
  if (result[0].results.length !== 1)
    throw new HttpError(409, 'configuration_version_conflict');
  return readGatewayConfiguration(db, gatewayId, siteId);
}
