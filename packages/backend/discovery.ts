import { discoveryReportSchema } from '../contracts/discovery';
import { authenticateGateway } from './gateway-auth';
import { HttpError, json, readBoundedJson } from './http';

type Row = {
  request_id: string;
  expires_at: number;
  reported_at: number | null;
  completed_at: number | null;
  candidates_json: string;
};
const seconds = () => Math.floor(Date.now() / 1000);

async function scope(db: D1Database, siteId: string, gatewayId: string) {
  if (
    !(await db
      .prepare(
        'SELECT id FROM gateways WHERE id=? AND site_id=? AND revoked_at IS NULL',
      )
      .bind(gatewayId, siteId)
      .first())
  )
    throw new HttpError(404, 'gateway_not_found');
}
async function read(db: D1Database, gatewayId: string, now: number) {
  await db
    .prepare(
      'DELETE FROM gateway_discovery WHERE gateway_id=? AND expires_at<=?',
    )
    .bind(gatewayId, now)
    .run();
  return db
    .prepare(
      'SELECT request_id,expires_at,reported_at,completed_at,candidates_json FROM gateway_discovery WHERE gateway_id=? AND expires_at>?',
    )
    .bind(gatewayId, now)
    .first<Row>();
}
function state(row: Row | null) {
  return {
    request_id: row?.request_id ?? null,
    status: !row
      ? 'idle'
      : row.completed_at !== null
        ? 'complete'
        : row.reported_at !== null
          ? 'scanning'
          : 'waiting',
    expires_at: row?.expires_at ?? null,
    reported_at: row?.reported_at ?? null,
    candidates: row ? JSON.parse(row.candidates_json) : [],
  };
}
export async function getDiscovery(
  db: D1Database,
  siteId: string,
  gatewayId: string,
  now = seconds(),
) {
  await scope(db, siteId, gatewayId);
  return state(await read(db, gatewayId, now));
}
export async function startDiscovery(
  db: D1Database,
  siteId: string,
  gatewayId: string,
  now = seconds(),
) {
  await scope(db, siteId, gatewayId);
  const id = crypto.randomUUID().replaceAll('-', '');
  await db
    .prepare(
      `INSERT INTO gateway_discovery(gateway_id,request_id,requested_at,expires_at)
    VALUES(?,?,?,?) ON CONFLICT(gateway_id) DO UPDATE SET request_id=excluded.request_id,
    requested_at=excluded.requested_at,expires_at=excluded.expires_at,reported_at=NULL,
    completed_at=NULL,candidates_json='[]'`,
    )
    .bind(gatewayId, id, now, now + 300)
    .run();
  return state(await read(db, gatewayId, now));
}
export async function cancelDiscovery(
  db: D1Database,
  siteId: string,
  gatewayId: string,
) {
  await scope(db, siteId, gatewayId);
  await db
    .prepare('DELETE FROM gateway_discovery WHERE gateway_id=?')
    .bind(gatewayId)
    .run();
  return state(null);
}
export async function pollDiscovery(
  request: Request,
  db: D1Database,
  now = seconds(),
) {
  const gateway = await authenticateGateway(request, db);
  const parsed = discoveryReportSchema.safeParse(
    await readBoundedJson(request, 8192),
  );
  if (!parsed.success) throw new HttpError(400, 'invalid_discovery_report');
  const body = parsed.data;
  if (body.request_id) {
    await db
      .prepare(
        `UPDATE gateway_discovery SET reported_at=?,candidates_json=?,
      completed_at=CASE WHEN ? THEN ? ELSE NULL END
      WHERE gateway_id=? AND request_id=? AND expires_at>? AND completed_at IS NULL`,
      )
      .bind(
        now,
        JSON.stringify(body.candidates),
        body.finished ? 1 : 0,
        now,
        gateway.id,
        body.request_id,
        now,
      )
      .run();
  }
  const row = await read(db, gateway.id, now);
  await db
    .prepare(
      'UPDATE gateways SET last_contact_at=? WHERE id=? AND (last_contact_at IS NULL OR last_contact_at<?)',
    )
    .bind(now, gateway.id, now)
    .run();
  return json({
    schema_version: 1,
    configuration_version: gateway.config_version,
    discovery:
      row && row.completed_at === null
        ? {
            request_id: row.request_id,
            seconds: Math.min(60, row.expires_at - now),
          }
        : null,
  });
}
